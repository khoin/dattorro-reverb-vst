#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Dsp.h"

class PlateProcessor : public juce::AudioProcessor
{
public:
    PlateProcessor();

    void prepareToPlay (double sampleRate, int) override          { reverb.prepare (sampleRate); scope.clear(); }
    void releaseResources() override                              {}
    void reset() override                                         { reverb.reset(); }
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override   { run (b); }
    void processBlock (juce::AudioBuffer<double>& b, juce::MidiBuffer&) override  { run (b); }
    bool supportsDoublePrecisionProcessing() const override       { return true; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                               { return true; }

    const juce::String getName() const override                   { return JucePlugin_Name; }
    bool acceptsMidi() const override                             { return false; }
    bool producesMidi() const override                            { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override                                 { return 1; }
    int getCurrentProgram() override                              { return 0; }
    void setCurrentProgram (int) override                         {}
    const juce::String getProgramName (int) override              { return {}; }
    void changeProgramName (int, const juce::String&) override    {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // Used by the editor
    juce::AudioProcessorValueTreeState apvts;
    plate::Scope scope;
    std::atomic<bool> panicRequest { false };
    std::atomic<double> currentBpm { 120.0 }, currentSampleRate { 48000.0 };

private:
    template <typename Sample> void run (juce::AudioBuffer<Sample>&);
    float value (const char* id) const { return apvts.getRawParameterValue (id)->load(); }

    plate::Reverb reverb;
};
