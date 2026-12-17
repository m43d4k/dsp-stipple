#include "Engine.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
constexpr double pi = 3.14159265358979323846;

void expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void near(double actual, double expected, const char* message)
{
    expect(std::abs(actual - expected) < 1e-7, message);
}

void gateTracksChannelAndOldestNote()
{
    stipple::NoteScheduler scheduler(12);
    scheduler.prepare(48000);
    scheduler.noteOn(1, 60, 50);
    auto frame = scheduler.advance();
    expect(frame.gate && frame.gate->starts && frame.trigger, "first note opens both modes");

    scheduler.noteOn(1, 60, 100);
    frame = scheduler.advance();
    expect(frame.gate && frame.gate->velocity == 100 && !frame.gate->starts, "same note updates gated velocity");
    scheduler.noteOn(2, 60, 80);
    frame = scheduler.advance();
    expect(frame.gate && frame.gate->velocity == 80, "latest channel takes priority");

    scheduler.noteOff(1, 60);
    frame = scheduler.advance();
    expect(!frame.gate && !frame.trigger, "oldest note on channel one releases silently");
    scheduler.noteOff(2, 60);
    frame = scheduler.advance();
    expect(frame.gate && frame.gate->velocity == 100 && !frame.gate->starts, "returns to channel one's remaining note");
    scheduler.noteOff(1, 60);
    frame = scheduler.advance();
    expect(frame.gate && frame.gate->velocity == 0, "last note closes gate");
}

void gatePairsRejectedAndOverflowingNotes()
{
    stipple::NoteScheduler scheduler(12);
    scheduler.prepare(48000);
    scheduler.setControls(0, 0);
    scheduler.noteOn(1, 60, 50);
    for (int i = 0; i < 126; ++i)
        scheduler.noteOn(1, 61, 100);
    expect(!scheduler.advance().gate, "zero probability rejects notes");

    scheduler.setControls(100, 0);
    scheduler.noteOn(1, 60, 100);
    expect(scheduler.advance().gate.value().velocity == 100, "valid note fills last slot");
    scheduler.noteOn(1, 60, 80);
    const auto overflow = scheduler.advance();
    expect(overflow.trigger && !overflow.gate, "Trigger continues through Gate overflow");
    expect(scheduler.takeOverflows() == 1, "first overflow is reported once");

    scheduler.noteOff(1, 61);
    scheduler.noteOn(1, 60, 90);
    expect(!scheduler.advance().gate, "overflow remains behind earlier notes with the same key");
    scheduler.noteOff(1, 60);
    expect(!scheduler.advance().gate, "rejected note retains its own Note Off");
    scheduler.noteOff(1, 60);
    expect(scheduler.advance().gate.value().velocity == 0, "accepted note releases next");
    scheduler.noteOff(1, 60);
    scheduler.noteOff(1, 60);
    expect(!scheduler.advance().gate, "overflow notes release silently");
    scheduler.noteOn(1, 60, 95);
    expect(scheduler.advance().gate.value().velocity == 95, "new notes are accepted after the overflow is drained");
}

void jitterPreservesGateDurationAndBoundaries()
{
    for (const int rate : { 44100, 48000, 96000 })
    {
        stipple::NoteScheduler scheduler(21);
        scheduler.prepare(rate);
        scheduler.setControls(100, 5);
        const int maxDelay = rate / 200;
        std::vector<int> times;
        std::vector<int> velocities;
        for (int sample = 0; sample <= maxDelay + 12; ++sample)
        {
            if (sample == 5)
                scheduler.noteOn(1, 60, 100);
            if (sample == 6)
                scheduler.setControls(100, 0);
            if (sample == 7)
                scheduler.noteOn(1, 65, 80);
            if (sample == 9)
                scheduler.noteOff(1, 65);
            if (sample == 12)
                scheduler.noteOff(1, 60);
            if (const auto gate = scheduler.advance().gate)
            {
                times.push_back(sample);
                velocities.push_back(gate->velocity);
            }
        }
        expect(times.size() == 4 && times[0] > 5 && times[0] <= maxDelay + 5, "Gate delay is nonzero and bounded");
        expect(times[1] - times[0] == 2 && times[2] - times[0] == 4 && times[3] - times[0] == 7,
               "overlapping notes share the delay even when Jitter changes");
        expect(velocities == std::vector { 100, 80, 100, 0 }, "Gate preserves the note order and duration");
    }
}

void triggerKeepsOrderAtTheSameSample()
{
    stipple::NoteScheduler scheduler(21);
    scheduler.prepare(48000);
    scheduler.setControls(100, 5);
    scheduler.noteOn(1, 60, 100);
    expect(!scheduler.advance().trigger, "fixture starts with a delayed Trigger");
    scheduler.setControls(100, 0);
    scheduler.noteOn(1, 61, 90);
    scheduler.noteOn(1, 62, 70);
    for (int sample = 1; sample <= 240; ++sample)
    {
        if (const auto trigger = scheduler.advance().trigger)
        {
            expect(trigger->note == 62 && trigger->velocity == 70 && trigger->starts,
                   "the last Trigger at one output sample determines the voice");
            return;
        }
    }
    throw std::runtime_error("delayed trigger was lost");
}

void phaseAndEnvelopeContinueAcrossRetrigger(bool gateMode)
{
    stipple::Engine engine(10);
    engine.prepare(48000);
    stipple::Settings parameters;
    parameters.gateMode = gateMode;
    parameters.sources = { stipple::SourceSettings { 1.0, 1.0, 4.0 }, { 0.3, 1.0, 4.0 }, { 0.0 } };
    parameters.output = 1;
    engine.beginBlock(parameters);
    engine.noteOn(1, 69, 127);

    const auto attack = 1.0 - std::exp(-1.0 / 48.0);
    const auto decay = std::exp(-1.0 / 192.0);
    double amplitude = 0.0;
    double target = 1.0;
    double phase = 0.0;
    int note = 69;
    for (int i = 0; i < 130; ++i)
    {
        if (i == 68 && gateMode)
        {
            engine.noteOff(1, 69);
            target = 0.0;
        }
        if (i == 95)
        {
            note = 76;
            engine.noteOn(1, note, 83);
            engine.beginBlock(parameters);
            target = 83.0 / 127.0;
        }
        if (!gateMode && i != 0 && i != 95)
            target *= decay;

        amplitude = gateMode && target == 0.0 ? amplitude * decay : amplitude + (target - amplitude) * attack;
        const auto sample = 0.2 * amplitude * (std::sin(2.0 * pi * phase) + (phase < 0.25 ? 0.3 : -0.3));
        near(engine.renderSample(), sample, "render must keep the envelope and shared phase across retrigger");
        phase = std::fmod(phase + 440 * std::exp2((note - 69) / 12.0) / 48000, 1.0);
    }
}

void idlePhaseStartsOnMidiNote60()
{
    stipple::Engine engine(10);
    engine.prepare(48000);
    stipple::Settings parameters;
    parameters.sources = { stipple::SourceSettings { 1.0, 0.0 }, { 0.0 }, { 0.0 } };
    parameters.output = 1.0;
    engine.beginBlock(parameters);
    for (int i = 0; i < 23; ++i)
        near(engine.renderSample(), 0.0, "idle voice is silent");
    engine.noteOn(1, 69, 127);
    const auto idlePhase = 23 * 440 * std::exp2(-9.0 / 12.0) / 48000;
    near(engine.renderSample(), 0.2 * std::sin(2 * pi * idlePhase), "phase advances even before the first note");
}

void pitchEnvelopeUsesTheOnePercentDecayTime()
{
    stipple::Engine engine(10);
    engine.prepare(48000);
    stipple::Settings parameters;
    parameters.gateMode = true;
    parameters.pitchEnvelope = true;
    parameters.pitchAmount = 12;
    parameters.pitchDecayMs = 10;
    parameters.sources = { stipple::SourceSettings { 1.0, 0.0 }, { 0.0 }, { 0.0 } };
    parameters.output = 1.0;
    engine.beginBlock(parameters);

    constexpr int warmup = 4096;
    for (int i = 0; i < warmup; ++i)
        engine.renderSample();
    auto phase = std::fmod(warmup * 440 * std::exp2(-9.0 / 12.0) / 48000, 1.0);
    engine.noteOn(1, 69, 127);
    for (int i = 0; i <= 481; ++i)
    {
        near(engine.renderSample(), 0.2 * std::sin(2 * pi * phase), "pitch envelope's exponential decay differs from the reference");
        phase = std::fmod(phase + 440 * std::exp2(std::pow(0.01, i / 480.0)) / 48000, 1.0);
    }
}

void noiseColorMaintainsRms()
{
    for (const auto color : { 0.0, 0.5, 1.0 })
    {
        stipple::Engine engine(10);
        engine.prepare(48000);
        stipple::Settings parameters;
        parameters.gateMode = true;
        parameters.sources = { stipple::SourceSettings { 0.0 }, { 0.0 }, { 1.0, 0.0 } };
        parameters.output = 1.0;
        parameters.noiseColor = color;
        engine.beginBlock(parameters);
        engine.noteOn(1, 60, 127);
        for (int i = 0; i < 1024; ++i)
            engine.renderSample();

        double squares = 0.0;
        for (int i = 0; i < 48000; ++i)
        {
            const double sample = engine.renderSample();
            squares += sample * sample;
        }
        expect(std::abs(std::sqrt(squares / 48000) - 0.2 / std::sqrt(3.0)) < 0.004,
               "Noise Color changes RMS beyond the expected sampling variance");
    }
}
}

void nativeNotes()
{
    stipple::NoteScheduler scheduler(12);
    scheduler.prepare(48000);
    scheduler.noteOn(1, 60, 0.123456, 101);
    near(scheduler.advance().gate->velocity / 127.0, 0.123456, "native velocity is preserved");
    scheduler.noteOn(1, 60, 0.8, 102);
    scheduler.advance();
    scheduler.noteOff(1, 60, 102);
    near(scheduler.advance().gate->velocity / 127.0, 0.123456, "Note ID releases latest same-key note");
    scheduler.noteOff(-1, -1, 101);
    expect(scheduler.advance().gate->velocity == 0, "Note ID supports wildcard key and channel");

    scheduler.noteOn(1, 61, 0.5, 201);
    scheduler.advance();
    scheduler.noteOn(1, 61, 0.9, 202);
    scheduler.advance();
    scheduler.noteOff(1, 61, -1);
    expect(scheduler.advance().gate->velocity == 0, "native wildcard ID releases all matching notes");

    scheduler.noteOn(1, 60, 0.0, 301);
    scheduler.advance();
    scheduler.noteOn(1, 62, 0.5, 302);
    scheduler.advance();
    scheduler.noteOff(1, 62, 302);
    expect(scheduler.advance().gate->noteId == 301, "zero velocity is a held CLAP note");
    scheduler.noteOff(1, 60, 301);
    scheduler.advance();

    scheduler.reset();
    for (int i = 0; i < 128; ++i) scheduler.noteOn(1, 60, 0.5, i);
    scheduler.advance();
    scheduler.noteOn(1, 60, 0.5, 1000);
    scheduler.advance();
    scheduler.noteOff(1, 60, 0);
    scheduler.advance();
    scheduler.noteOn(1, 60, 0.75, 1001);
    near(scheduler.advance().gate->velocity / 127.0, 0.75, "identified overflow does not block future Gate notes");
    scheduler.noteOff(-1, -1, -1);
    scheduler.advance();

    stipple::Engine engine(12);
    engine.prepare(48000);
    stipple::Settings settings;
    engine.beginBlock(settings);
    engine.noteOn(1, 60, 0.8, 7);
    for (int i = 0; i < 40; ++i) engine.renderSample();
    engine.noteChoke(-1, -1, 8);
    bool audible = false;
    for (int i = 0; i < 40; ++i) audible |= engine.renderSample() != 0;
    expect(audible, "unrelated choke preserves voice");
    engine.noteChoke(-1, -1, 7);
    for (int i = 0; i < 40; ++i) expect(engine.renderSample() == 0, "choke silences immediately");
    settings.jitterMs = 5;
    engine.beginBlock(settings);
    engine.noteOn(1, 60, 0.8, 9);
    engine.noteChoke();
    for (int i = 0; i < 300; ++i) expect(engine.renderSample() == 0, "choke cancels pending notes");
}

int main()
{
    try
    {
        nativeNotes();
        gateTracksChannelAndOldestNote();
        gatePairsRejectedAndOverflowingNotes();
        jitterPreservesGateDurationAndBoundaries();
        triggerKeepsOrderAtTheSameSample();
        phaseAndEnvelopeContinueAcrossRetrigger(false);
        phaseAndEnvelopeContinueAcrossRetrigger(true);
        idlePhaseStartsOnMidiNote60();
        pitchEnvelopeUsesTheOnePercentDecayTime();
        noiseColorMaintainsRms();
        std::cout << "10 Stipple engine scenarios passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
