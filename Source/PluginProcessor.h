#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <clap-juce-extensions/clap-juce-extensions.h>

#include "Parameters.h"

namespace stipple
{
class PluginProcessor final : public juce::AudioProcessor,
                              public clap_juce_extensions::clap_juce_audio_processor_capabilities
{
public:
    PluginProcessor();

    const juce::String getName() const override;
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 6.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void prepareToPlay(double sampleRate, int maxBlockSize) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    using AudioProcessor::processBlock;
    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    void getStateInformation(juce::MemoryBlock& data) override;
    void setStateInformation(const void* data, int size) override;

    juce::AudioProcessorValueTreeState state;
    bool isGateMode() const noexcept;
    unsigned getGateOverflowCount() const noexcept;

private:
    bool supportsDirectProcess() override { return true; }
    clap_process_status clap_direct_process(const clap_process*) noexcept override;
    bool supportsDirectParamsFlush() override { return true; }
    void clap_direct_paramsFlush(const clap_input_events*, const clap_output_events*) noexcept override;
    void applyParameterEvent(const clap_event_header&) noexcept;
    void beginProcessing() noexcept;
    void finishProcessing() noexcept;
    Settings readSettings() const noexcept;
    float value(Parameter parameter) const noexcept;

    std::array<std::atomic<float>*, parameterCount> values {};
    std::array<float, parameterCount> modulation {};
    Engine engine;
    std::atomic<bool> resetRequested { false };
    std::atomic<unsigned> gateOverflows { 0 };
};
}
