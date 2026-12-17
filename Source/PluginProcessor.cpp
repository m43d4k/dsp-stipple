#include "PluginProcessor.h"

#include "PluginEditor.h"

namespace stipple
{
namespace
{
constexpr auto stateType = "StippleState";
constexpr auto stateVersion = 1;

class ModulatedFloat final : public juce::AudioParameterFloat,
                             public clap_juce_extensions::clap_juce_parameter_capabilities
{
public:
    using juce::AudioParameterFloat::AudioParameterFloat;
    bool supportsMonophonicModulation() override { return true; }
};

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    std::unique_ptr<juce::AudioProcessorParameterGroup> group;
    for (std::size_t index = 0; index < parameterInfo.size(); ++index)
    {
        const auto startGroup = [&](const char* name)
        {
            if (group)
                layout.add(std::move(group));
            group = std::make_unique<juce::AudioProcessorParameterGroup>(name, name, "/");
        };
        switch (index)
        {
            case indexOf(Parameter::mode):        startGroup("MIDI"); break;
            case indexOf(Parameter::sineMix):     startGroup("Sine"); break;
            case indexOf(Parameter::pulseMix):    startGroup("Pulse"); break;
            case indexOf(Parameter::noiseMix):    startGroup("Noise"); break;
            case indexOf(Parameter::pitch):       startGroup("Pitch"); break;
            case indexOf(Parameter::probability): startGroup("Performance"); break;
            default: break;
        }
        const auto& info = parameterInfo[index];
        const juce::ParameterID id { info.id, 1 };
        if (index == indexOf(Parameter::mode))
        {
            group->addChild(std::make_unique<juce::AudioParameterChoice>(id, info.name, juce::StringArray { "Trigger", "Gate" }, 0));
        }
        else if (index == indexOf(Parameter::pitchEnvelope))
        {
            group->addChild(std::make_unique<juce::AudioParameterChoice>(id, info.name, juce::StringArray { "Off", "On" }, 0));
        }
        else
        {
            const auto attributes = juce::AudioParameterFloatAttributes().withLabel(info.unit)
                .withStringFromValueFunction([info](float value, int maxLength)
                {
                    const juce::String formatted(value, info.decimals);
                    return maxLength > 0 ? formatted.substring(0, maxLength) : formatted;
                });
            group->addChild(std::make_unique<ModulatedFloat>(id, info.name,
                         juce::NormalisableRange<float>(info.minimum, info.maximum, info.interval), info.initial, attributes));
        }
    }
    layout.add(std::move(group));
    return layout;
}

void handleMidi(Engine& engine, juce::MidiMessageMetadata event) noexcept
{
    if (event.numBytes != 3)
        return;

    const auto message = event.getMessage();
    if (message.isNoteOn())
        engine.noteOn(message.getChannel(), message.getNoteNumber(), message.getVelocity());
    else if (message.isNoteOff())
        engine.noteOff(message.getChannel(), message.getNoteNumber());
}
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, stateType, createLayout()),
      engine(static_cast<std::uint32_t>(juce::Random().nextInt()))
{
    for (std::size_t index = 0; index < values.size(); ++index)
        values[index] = state.getRawParameterValue(parameterInfo[index].id);
}

const juce::String PluginProcessor::getName() const
{
    return "Stipple";
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    engine.prepare(sampleRate);
    resetRequested.store(false, std::memory_order_relaxed);
    gateOverflows.store(0, std::memory_order_relaxed);
}

void PluginProcessor::releaseResources()
{
    reset();
}

void PluginProcessor::reset()
{
    resetRequested.store(true, std::memory_order_release);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.inputBuses.isEmpty() && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void PluginProcessor::beginProcessing() noexcept
{
    if (resetRequested.exchange(false, std::memory_order_acq_rel))
        engine.reset();
}

void PluginProcessor::finishProcessing() noexcept
{
    if (const auto overflows = engine.takeOverflows())
        gateOverflows.fetch_add(overflows, std::memory_order_relaxed);
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi)
{
    const juce::ScopedNoDenormals noDenormals;
    beginProcessing();
    engine.beginBlock(readSettings());
    auto event = midi.cbegin();
    const auto end = midi.cend();
    const auto channels = audio.getArrayOfWritePointers();

    for (int sample = 0; sample < audio.getNumSamples(); ++sample)
    {
        while (event != end && (*event).samplePosition <= sample)
            handleMidi(engine, *event++);

        const auto output = engine.renderSample();
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            channels[channel][sample] = output;
    }

    finishProcessing();
    midi.clear();
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new PluginEditor(*this);
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& data)
{
    auto snapshot = state.copyState();
    snapshot.setProperty("version", stateVersion, nullptr);
    if (const auto xml = snapshot.createXml())
        copyXmlToBinary(*xml, data);
}

void PluginProcessor::setStateInformation(const void* data, int size)
{
    const auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(stateType) || xml->getIntAttribute("version") != stateVersion)
        return;

    const juce::ScopedLock lock(getCallbackLock());
    state.replaceState(juce::ValueTree::fromXml(*xml));
    reset();
}

float PluginProcessor::value(Parameter parameter) const noexcept
{
    const auto index = indexOf(parameter);
    const auto base = values[index]->load(std::memory_order_relaxed);
    const auto& info = describe(parameter);
    return std::clamp(base + modulation[index], info.minimum, info.maximum);
}

bool PluginProcessor::isGateMode() const noexcept
{
    return value(Parameter::mode) >= 0.5f;
}

unsigned PluginProcessor::getGateOverflowCount() const noexcept
{
    return gateOverflows.load(std::memory_order_relaxed);
}

Settings PluginProcessor::readSettings() const noexcept
{
    Settings settings;
    settings.sources = {
        SourceSettings { value(Parameter::sineMix), value(Parameter::sineAttack), value(Parameter::sineDecay) },
        SourceSettings { value(Parameter::pulseMix), value(Parameter::pulseAttack), value(Parameter::pulseDecay) },
        SourceSettings { value(Parameter::noiseMix), value(Parameter::noiseAttack), value(Parameter::noiseDecay) }
    };
    settings.gateMode = isGateMode();
    settings.pulseWidth = value(Parameter::pulseWidth);
    settings.noiseColor = value(Parameter::noiseColor);
    settings.pitch = value(Parameter::pitch);
    settings.detune = value(Parameter::detune);
    settings.pitchEnvelope = value(Parameter::pitchEnvelope) >= 0.5f;
    settings.pitchAmount = value(Parameter::pitchAmount);
    settings.pitchDecayMs = value(Parameter::pitchDecay);
    settings.probability = value(Parameter::probability);
    settings.jitterMs = value(Parameter::jitter);
    settings.output = value(Parameter::output);
    return settings;
}
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new stipple::PluginProcessor();
}
