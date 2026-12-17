#include "PluginProcessor.h"

namespace stipple
{
void PluginProcessor::applyParameterEvent(const clap_event_header& header) noexcept
{
    if (header.space_id != CLAP_CORE_EVENT_SPACE_ID)
        return;

    if (header.type == CLAP_EVENT_PARAM_VALUE)
    {
        auto event = reinterpret_cast<const clap_event_param_value&>(header);
        if (!event.cookie)
            event.cookie = findParameterByParameterId(event.param_id);
        if (event.cookie)
            handleParameterChange(&event);
    }
    else if (header.type == CLAP_EVENT_PARAM_MOD)
    {
        const auto& event = reinterpret_cast<const clap_event_param_mod&>(header);
        auto* param = event.cookie ? static_cast<JUCEParameterVariant*>(event.cookie)
                                   : findParameterByParameterId(event.param_id);
        if (param && param->clapExtParameter && event.note_id == -1 && event.key == -1
            && event.channel == -1 && event.port_index == -1)
        {
            const auto index = static_cast<std::size_t>(param->processorParam->getParameterIndex());
            modulation[index] = static_cast<float>(event.amount);
        }
    }
}

void PluginProcessor::clap_direct_paramsFlush(const clap_input_events* in, const clap_output_events*) noexcept
{
    const auto count = in->size(in);
    for (uint32_t i = 0; i < count; ++i)
        applyParameterEvent(*in->get(in, i));
}

clap_process_status PluginProcessor::clap_direct_process(const clap_process* process) noexcept
{
    const juce::ScopedNoDenormals noDenormals;
    if (process->audio_outputs_count != 1 || process->audio_outputs[0].channel_count != 2
        || !process->audio_outputs[0].data32)
        return CLAP_PROCESS_ERROR;

    beginProcessing();
    auto& output = process->audio_outputs[0];
    output.constant_mask = 0;
    const auto* events = process->in_events;
    const auto count = events->size(events);
    uint32_t cursor = 0;
    bool settingsChanged = true;
    const auto updateSettings = [&]
    {
        if (std::exchange(settingsChanged, false))
            engine.beginBlock(readSettings());
    };
    const auto renderTo = [&](uint32_t end)
    {
        if (cursor < end)
            updateSettings();
        for (; cursor < end; ++cursor)
            output.data32[0][cursor] = output.data32[1][cursor] = engine.renderSample();
    };

    // Preserve host ordering, including parameter changes between simultaneous notes.
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto& header = *events->get(events, i);
        if (header.space_id != CLAP_CORE_EVENT_SPACE_ID || header.time >= process->frames_count)
            continue;
        renderTo(header.time);
        if (header.type == CLAP_EVENT_PARAM_VALUE || header.type == CLAP_EVENT_PARAM_MOD)
        {
            applyParameterEvent(header);
            settingsChanged = true;
            continue;
        }

        if (header.type == CLAP_EVENT_MIDI)
        {
            const auto& event = reinterpret_cast<const clap_event_midi&>(header);
            if (event.port_index != 0 || event.data[1] > 127 || event.data[2] > 127)
                continue;
            const auto status = event.data[0] & 0xf0;
            const int channel = (event.data[0] & 15) + 1;
            updateSettings();
            if (status == 0x90 && event.data[2] != 0)
                engine.noteOn(channel, event.data[1], event.data[2]);
            else if (status == 0x80 || status == 0x90)
                engine.noteOff(channel, event.data[1]);
        }
        else if (header.type == CLAP_EVENT_NOTE_ON || header.type == CLAP_EVENT_NOTE_OFF
                 || header.type == CLAP_EVENT_NOTE_CHOKE)
        {
            const auto& event = reinterpret_cast<const clap_event_note&>(header);
            const int minimum = header.type == CLAP_EVENT_NOTE_ON ? 0 : -1;
            if (event.port_index < minimum || event.port_index > 0 || event.channel < minimum
                || event.channel > 15 || event.key < minimum || event.key > 127)
                continue;
            const int channel = event.channel < 0 ? -1 : event.channel + 1;
            updateSettings();
            if (header.type == CLAP_EVENT_NOTE_ON)
                engine.noteOn(channel, event.key, event.velocity, event.note_id);
            else if (header.type == CLAP_EVENT_NOTE_OFF)
                engine.noteOff(channel, event.key, event.note_id);
            else
                engine.noteChoke(channel, event.key, event.note_id);
        }
    }
    renderTo(process->frames_count);
    finishProcessing();
    return CLAP_PROCESS_CONTINUE;
}
}
