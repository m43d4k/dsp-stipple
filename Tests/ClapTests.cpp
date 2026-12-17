#include <clap/clap.h>
#include "Parameters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
void expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct Events
{
    std::vector<const clap_event_header_t*> data;
    clap_input_events_t input {
        this,
        [](const clap_input_events_t* list) -> uint32_t {
            return static_cast<uint32_t>(static_cast<Events*>(list->ctx)->data.size());
        },
        [](const clap_input_events_t* list, uint32_t index) -> const clap_event_header_t* {
            return static_cast<Events*>(list->ctx)->data[index];
        }
    };
};

clap_event_param_value_t valueEvent(clap_id id, double value, uint32_t time = 0)
{
    clap_event_param_value_t event {};
    event.header = { sizeof(event), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
    event.param_id = id;
    event.note_id = event.port_index = event.channel = event.key = -1;
    event.value = value;
    return event;
}

struct Harness
{
    const clap_plugin_t* plugin;
    const clap_plugin_params_t* params;
    std::array<float, 64> left {}, right {};
    float* channels[2] { left.data(), right.data() };
    clap_output_events_t output { nullptr, [](const clap_output_events_t*, const clap_event_header_t*) { return true; } };

    clap_id id(const char* name) const
    {
        clap_param_info_t info {};
        for (uint32_t i = 0; i < params->count(plugin); ++i)
            if (params->get_info(plugin, i, &info) && std::strcmp(info.name, name) == 0)
                return info.id;
        throw std::runtime_error(std::string("Missing CLAP parameter ") + name);
    }

    double value(const char* name) const
    {
        double result {};
        expect(params->get_value(plugin, id(name), &result), "parameter value unavailable");
        return result;
    }

    void set(const char* name, double value)
    {
        auto event = valueEvent(id(name), value);
        Events events;
        events.data.push_back(&event.header);
        params->flush(plugin, &events.input, &output);
    }

    void process(Events& events)
    {
        left.fill(0);
        right.fill(0);
        clap_audio_buffer_t buffer {};
        buffer.data32 = channels;
        buffer.channel_count = 2;
        clap_process_t process {};
        process.steady_time = -1;
        process.frames_count = 64;
        process.audio_outputs = &buffer;
        process.audio_outputs_count = 1;
        process.in_events = &events.input;
        process.out_events = &output;
        expect(plugin->process(plugin, &process) != CLAP_PROCESS_ERROR, "CLAP processing failed");
        expect(left == right, "output must be dual mono");
        expect(std::all_of(left.begin(), left.end(), [](float x) { return std::isfinite(x); }), "non-finite output");
    }
};

void verify(Harness& h)
{
    expect(h.params->count(h.plugin) == stipple::parameterCount, "unexpected parameter count");
    for (uint32_t i = 0; i < stipple::parameterCount; ++i)
    {
        clap_param_info_t info {};
        expect(h.params->get_info(h.plugin, i, &info) && info.module[0], "missing parameter group");
        const bool continuous = std::strcmp(info.name, "Mode") && std::strcmp(info.name, "Pitch Env");
        expect(((info.flags & CLAP_PARAM_IS_MODULATABLE) != 0) == continuous, "unexpected modulation flags");
    }
    for (const auto& info : stipple::parameterInfo)
        expect(std::abs(h.value(info.name) - info.initial) < 0.0001, "unexpected natural-unit default");

    const auto* ports = static_cast<const clap_plugin_audio_ports_t*>(h.plugin->get_extension(h.plugin, CLAP_EXT_AUDIO_PORTS));
    clap_audio_port_info_t port {};
    expect(ports && ports->count(h.plugin, true) == 0 && ports->count(h.plugin, false) == 1,
           "instrument must have one output and no audio inputs");
    expect(ports->get(h.plugin, 0, false, &port) && port.channel_count == 2, "output must be stereo");
    const auto* notes = static_cast<const clap_plugin_note_ports_t*>(h.plugin->get_extension(h.plugin, CLAP_EXT_NOTE_PORTS));
    clap_note_port_info_t notePort {};
    expect(notes && notes->count(h.plugin, true) == 1 && notes->get(h.plugin, 0, true, &notePort)
           && (notePort.supported_dialects & CLAP_NOTE_DIALECT_CLAP), "native CLAP notes unavailable");

    h.set("Mode", 1);
    h.set("Sine Mix", 1);
    h.set("Sine Attack", 0);
    h.set("Pulse Mix", 0);
    h.set("Noise Mix", 0);
    expect(h.plugin->activate(h.plugin, 48000, 1, 64), "activation failed");
    expect(h.plugin->start_processing(h.plugin), "start processing failed");

    clap_event_note_t note {};
    note.header = { sizeof(note), 25, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0 };
    note.note_id = 7;
    note.port_index = note.channel = 0;
    note.key = 69;
    note.velocity = 1;
    auto probability = valueEvent(h.id("Probability"), 0, 40);
    Events events;
    events.data = { &note.header, &probability.header };
    h.process(events);
    expect(std::all_of(h.left.begin(), h.left.begin() + 25, [](float x) { return x == 0; }), "note sounded before sample offset");
    expect(std::abs(h.left[25]) > 0.05f, "later probability event affected earlier note");

    auto choke = note;
    choke.header.type = CLAP_EVENT_NOTE_CHOKE;
    choke.header.time = 12;
    events.data = { &choke.header };
    h.process(events);
    expect(std::any_of(h.left.begin(), h.left.begin() + 12, [](float x) { return x != 0; })
           && std::all_of(h.left.begin() + 12, h.left.end(), [](float x) { return x == 0; }),
           "note choke must silence the matching voice at its sample offset");

    h.plugin->reset(h.plugin);
    auto restore = valueEvent(h.id("Probability"), 100);
    probability.header.time = 8;
    events.data = { &restore.header, &probability.header, &note.header };
    h.process(events);
    expect(std::all_of(h.left.begin(), h.left.end(), [](float x) { return x == 0; }), "probability event did not affect subsequent note");

    h.plugin->reset(h.plugin);
    clap_event_param_mod_t modulation {};
    modulation.header = { sizeof(modulation), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, 0 };
    modulation.param_id = h.id("Output");
    modulation.note_id = modulation.port_index = modulation.channel = modulation.key = -1;
    modulation.amount = -h.value("Output");
    note.header.time = 0;
    events.data = { &restore.header, &modulation.header, &note.header };
    h.process(events);
    Events empty;
    for (int i = 0; i < 40; ++i)
        h.process(empty);
    expect(std::all_of(h.left.begin(), h.left.end(), [](float x) { return std::abs(x) < 0.00001f; }), "output modulation did not persist across blocks");
    expect(std::abs(h.value("Output") - 0.8) < 0.0001, "modulation overwrote stored parameter");
    modulation.amount = 0;
    events.data = { &modulation.header };
    h.process(events);
    for (int i = 0; i < 40; ++i)
        h.process(empty);
    expect(std::any_of(h.left.begin(), h.left.end(), [](float x) { return std::abs(x) > 0.01f; }), "removing modulation did not restore output");
    h.plugin->stop_processing(h.plugin);
    h.plugin->deactivate(h.plugin);

    const auto* state = static_cast<const clap_plugin_state_t*>(h.plugin->get_extension(h.plugin, CLAP_EXT_STATE));
    expect(state != nullptr, "state extension unavailable");
    std::vector<char> bytes;
    clap_ostream_t out { &bytes, [](const clap_ostream_t* stream, const void* data, uint64_t size) -> int64_t {
        auto& destination = *static_cast<std::vector<char>*>(stream->ctx);
        const auto* begin = static_cast<const char*>(data);
        destination.insert(destination.end(), begin, begin + size);
        return static_cast<int64_t>(size);
    } };
    expect(state->save(h.plugin, &out) && !bytes.empty(), "state save failed");
    h.set("Pitch", 12);
    struct Reader { const std::vector<char>& bytes; std::size_t offset = 0; } reader { bytes };
    clap_istream_t in { &reader, [](const clap_istream_t* stream, void* data, uint64_t size) -> int64_t {
        auto& source = *static_cast<Reader*>(stream->ctx);
        const auto count = std::min<std::size_t>(size, source.bytes.size() - source.offset);
        std::memcpy(data, source.bytes.data() + source.offset, count);
        source.offset += count;
        return static_cast<int64_t>(count);
    } };
    expect(state->load(h.plugin, &in), "state restore failed");
    expect(std::abs(h.value("Pitch")) < 0.0001 && std::abs(h.value("Output") - 0.8) < 0.0001,
           "state did not restore base values");
}
}

int main(int argc, char** argv)
{
    try
    {
        expect(argc == 2, "pass CLAP executable path");
        auto* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        if (!library)
            throw std::runtime_error(dlerror());
        const auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(library, "clap_entry"));
        expect(entry && entry->init(argv[1]), "CLAP entry initialization failed");
        const auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
        expect(factory && factory->get_plugin_count(factory) == 1, "expected one CLAP instrument");
        const auto* descriptor = factory->get_plugin_descriptor(factory, 0);
        expect(descriptor != nullptr, "missing descriptor");
        expect(descriptor->version && std::strcmp(descriptor->version, STIPPLE_EXPECTED_VERSION) == 0,
               "CLAP version differs from " STIPPLE_EXPECTED_VERSION);
        bool instrument = false;
        for (auto feature = descriptor->features; feature && *feature; ++feature)
            instrument |= std::strcmp(*feature, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0;
        expect(instrument, "CLAP instrument feature missing");
        clap_host_t host { CLAP_VERSION, nullptr, "Stipple tests", "m43d4k", "", "1",
            [](const clap_host_t*, const char*) -> const void* { return nullptr; },
            [](const clap_host_t*) {}, [](const clap_host_t*) {}, [](const clap_host_t*) {} };
        const auto* plugin = factory->create_plugin(factory, &host, descriptor->id);
        expect(plugin && plugin->init(plugin), "CLAP plugin initialization failed");
        const auto* params = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
        expect(params != nullptr, "parameter extension unavailable");
        Harness h { plugin, params };
        verify(h);
        plugin->destroy(plugin);
        entry->deinit();
        dlclose(library);
        std::cout << "CLAP tests passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
