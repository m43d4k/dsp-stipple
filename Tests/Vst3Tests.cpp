#include <juce_audio_processors_headless/juce_audio_processors_headless.h>

#include "Parameters.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
constexpr int blockSize = 64;
constexpr double sampleRate = 48000.0;

void expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

juce::AudioProcessorParameter& parameter(juce::AudioPluginInstance& plugin, const char* name)
{
    for (auto* candidate : plugin.getParameters())
        if (candidate->getName(128) == name)
            return *candidate;
    throw std::runtime_error(std::string("Missing VST3 parameter: ") + name);
}

void verifyParameters(juce::AudioPluginInstance& plugin)
{
    for (const auto& info : stipple::parameterInfo)
    {
        auto& control = parameter(plugin, info.name);
        const auto normalized = (info.initial - info.minimum) / (info.maximum - info.minimum);
        expect(control.isAutomatable(), "all Stipple controls are automatable");
        expect(std::abs(control.getValue() - normalized) < 0.0001f, "unexpected VST3 parameter default");
    }
}

void verifyProcessAndState(juce::AudioPluginInstance& plugin)
{
    auto& mode = parameter(plugin, "Mode");
    auto& probability = parameter(plugin, "Probability");
    auto& pitch = parameter(plugin, "Pitch");
    mode.setValueNotifyingHost(1.0f);
    pitch.setValueNotifyingHost(0.75f);
    parameter(plugin, "Sine Mix").setValueNotifyingHost(1.0f);
    parameter(plugin, "Sine Attack").setValueNotifyingHost(0.0f);
    parameter(plugin, "Pulse Mix").setValueNotifyingHost(0.0f);
    parameter(plugin, "Noise Mix").setValueNotifyingHost(0.0f);

    juce::AudioBuffer<float> audio(2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(127)), 25);
    plugin.processBlock(audio, midi);
    expect(midi.isEmpty(), "VST3 has no MIDI output");
    const auto* left = audio.getReadPointer(0);
    const auto* right = audio.getReadPointer(1);
    expect(std::all_of(left, left + 25, [](float sample) { return sample == 0.0f; }), "note sounded before its sample offset");
    expect(std::abs(left[25]) > 0.05f, "note did not sound at its sample offset");
    expect(std::equal(left, left + blockSize, right), "VST3 output is dual mono");

    juce::MemoryBlock saved;
    plugin.getStateInformation(saved);
    expect(saved.getSize() > 0, "state is empty");
    mode.setValueNotifyingHost(0.0f);
    pitch.setValueNotifyingHost(0.25f);
    probability.setValueNotifyingHost(0.0f);
    plugin.processBlock(audio, midi);

    plugin.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    plugin.processBlock(audio, midi);
    expect(mode.getValue() == 1.0f && probability.getValue() == 1.0f && std::abs(pitch.getValue() - 0.75f) < 0.0001f,
           "state restored the saved controls");
    expect(std::all_of(left, left + blockSize, [](float sample) { return sample == 0.0f; }), "state restore cleared the held note");

    probability.setValueNotifyingHost(0.0f);
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(127)), 5);
    midi.addEvent(juce::MidiMessage::noteOn(1, 72, static_cast<juce::uint8>(127)), 40);
    plugin.processBlock(audio, midi);
    expect(std::all_of(left, left + blockSize, [](float sample) { return sample == 0.0f; }), "block-level Probability suppressed both notes");
}
}

int main(int argc, char** argv)
{
    try
    {
        expect(argc == 2, "provide the Stipple VST3 path");
        const juce::ScopedJuceInitialiser_GUI juce;
        juce::VST3PluginFormatHeadless format;
        juce::OwnedArray<juce::PluginDescription> descriptions;
        format.findAllTypesForFile(descriptions, juce::String::fromUTF8(argv[1]));
        expect(descriptions.size() == 1 && descriptions[0]->isInstrument, "VST3 does not expose one instrument");
        expect(descriptions[0]->version == STIPPLE_EXPECTED_VERSION, "VST3 version differs from " STIPPLE_EXPECTED_VERSION);

        juce::String error;
        auto plugin = format.createInstanceFromDescription(*descriptions[0], sampleRate, blockSize, error);
        if (plugin == nullptr)
            throw std::runtime_error(error.toStdString());
        expect(plugin->acceptsMidi() && !plugin->producesMidi(), "VST3 MIDI bus configuration");
        expect(plugin->getTotalNumInputChannels() == 0 && plugin->getTotalNumOutputChannels() == 2, "VST3 audio bus configuration");
        plugin->prepareToPlay(sampleRate, blockSize);
        verifyParameters(*plugin);
        verifyProcessAndState(*plugin);
        plugin->releaseResources();
        std::cout << "Stipple VST3 loaded, rendered MIDI and restored state\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
