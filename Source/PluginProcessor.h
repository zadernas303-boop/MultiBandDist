#pragma once
#include <JuceHeader.h>
#include <array>

class MultiBandDistAudioProcessor : public juce::AudioProcessor
{
public:
    MultiBandDistAudioProcessor();
    ~MultiBandDistAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MultiBandDist"; }
    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    static constexpr int kBands = 3;

    struct BandParams
    {
        std::atomic<float> *drive, *type, *comp, *out, *time, *fb, *tone, *mute;
    };
    std::array<BandParams, kBands> bp {};
    std::atomic<float> *xo1 = nullptr, *xo2 = nullptr;

    struct Band
    {
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> drive, outGain;
        juce::SmoothedValue<float> delaySamples, feedback;
        std::vector<float> dl[2];
        int w = 0;
        float damp[2] {}, dcX[2] {}, dcY[2] {};
        float dcR = 0.999f;
    };
    std::array<Band, kBands> bands;
    std::array<juce::AudioBuffer<float>, kBands> bandBuf;

    // Crossovers Linkwitz-Riley 4e ordre (IIR = latence zéro) + all-pass de compensation de phase
    using LR = juce::dsp::LinkwitzRileyFilter<float>;
    LR xover1, xover2, apLow2;

    void processBand (int b, int numSamples, int numCh);
    double sr = 44100.0;
    int delayLen = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MultiBandDistAudioProcessor)
};
