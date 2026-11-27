#include "PluginProcessor.h"

namespace
{
    constexpr float kRef = 0.5f;          // niveau de référence (-6 dBFS) pour la compensation de gain
    constexpr float kMaxDelayMs = 50.0f;

    // 0 = Tube, 1 = Soft clip, 2 = Hard clip
    inline float shape (float x, int type) noexcept
    {
        switch (type)
        {
            case 0: // Tube : tanh avec biais -> saturation asymétrique (harmoniques paires + impaires)
            {
                constexpr float bias = 0.25f;
                return std::tanh (x + bias) - std::tanh (bias);
            }
            case 1: // Soft clip cubique
            {
                x = juce::jlimit (-1.0f, 1.0f, x);
                return 1.5f * (x - (x * x * x) * (1.0f / 3.0f));
            }
            default: // Hard clip
                return juce::jlimit (-1.0f, 1.0f, x);
        }
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout MultiBandDistAudioProcessor::createLayout()
{
    using namespace juce;
    using F = AudioParameterFloat;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;

    p.push_back (std::make_unique<F> (ParameterID { "xover1", 1 }, "Crossover 1", NormalisableRange<float> (40.0f, 2000.0f, 0.0f, 0.4f),   200.0f,  AudioParameterFloatAttributes().withLabel ("Hz")));
    p.push_back (std::make_unique<F> (ParameterID { "xover2", 1 }, "Crossover 2", NormalisableRange<float> (500.0f, 16000.0f, 0.0f, 0.4f), 3000.0f, AudioParameterFloatAttributes().withLabel ("Hz")));

    for (int b = 1; b <= kBands; ++b)
    {
        auto id = [b] (const String& s) { return ParameterID { "b" + String (b) + "_" + s, 1 }; };
        auto nm = [b] (const String& s) { return "B" + String (b) + " " + s; };

        p.push_back (std::make_unique<F> (id ("drive"), nm ("Drive"),  NormalisableRange<float> (0.0f, 40.0f, 0.1f), 12.0f, AudioParameterFloatAttributes().withLabel ("dB")));
        p.push_back (std::make_unique<AudioParameterChoice> (id ("type"), nm ("Algo"), StringArray { "Tube", "Soft Clip", "Hard Clip" }, 0));
        p.push_back (std::make_unique<AudioParameterBool>   (id ("comp"), nm ("Gain Comp"), true));
        p.push_back (std::make_unique<F> (id ("out"),   nm ("Output"), NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f, AudioParameterFloatAttributes().withLabel ("dB")));
        p.push_back (std::make_unique<F> (id ("dtime"), nm ("Delay Time"),     NormalisableRange<float> (0.2f, kMaxDelayMs, 0.0f, 0.4f), 5.0f, AudioParameterFloatAttributes().withLabel ("ms")));
        p.push_back (std::make_unique<F> (id ("fb"),    nm ("Delay Feedback"), NormalisableRange<float> (0.0f, 110.0f, 0.1f), 0.0f, AudioParameterFloatAttributes().withLabel ("%")));
        p.push_back (std::make_unique<F> (id ("dtone"), nm ("Delay Damping"),  NormalisableRange<float> (500.0f, 20000.0f, 0.0f, 0.3f), 8000.0f, AudioParameterFloatAttributes().withLabel ("Hz")));
        p.push_back (std::make_unique<AudioParameterBool> (id ("mute"), nm ("Mute"), false));
    }
    return { p.begin(), p.end() };
}

MultiBandDistAudioProcessor::MultiBandDistAudioProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    xo1 = apvts.getRawParameterValue ("xover1");
    xo2 = apvts.getRawParameterValue ("xover2");

    for (int b = 0; b < kBands; ++b)
    {
        auto g = [&] (const char* s) { return apvts.getRawParameterValue ("b" + juce::String (b + 1) + "_" + s); };
        bp[(size_t) b] = { g ("drive"), g ("type"), g ("comp"), g ("out"), g ("dtime"), g ("fb"), g ("dtone"), g ("mute") };
    }
}

bool MultiBandDistAudioProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    auto out = l.getMainOutputChannelSet();
    return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
           && out == l.getMainInputChannelSet();
}

void MultiBandDistAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    sr = sampleRate;
    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) samplesPerBlock, 2 };

    for (auto* f : { &xover1, &xover2, &apLow2 })
        f->prepare (spec);
    xover1.setType (LR::Type::lowpass);
    xover2.setType (LR::Type::lowpass);
    apLow2.setType (LR::Type::allpass);

    delayLen = (int) std::ceil (sampleRate * (kMaxDelayMs + 3.0f) * 0.001) + 4;

    for (int b = 0; b < kBands; ++b)
    {
        auto& B = bands[(size_t) b];
        auto& P = bp[(size_t) b];

        for (auto& d : B.dl) d.assign ((size_t) delayLen, 0.0f);
        B.w = 0;
        for (int c = 0; c < 2; ++c) B.damp[c] = B.dcX[c] = B.dcY[c] = 0.0f;
        B.dcR = 1.0f - juce::MathConstants<float>::twoPi * 10.0f / (float) sampleRate;

        B.drive.reset   (sampleRate, 0.02);
        B.outGain.reset (sampleRate, 0.02);
        B.delaySamples.reset (sampleRate, 0.05);
        B.feedback.reset (sampleRate, 0.02);

        B.drive.setCurrentAndTargetValue   (juce::Decibels::decibelsToGain (P.drive->load()));
        B.outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (P.out->load()));
        B.delaySamples.setCurrentAndTargetValue ((float) (P.time->load() * 0.001 * sampleRate));
        B.feedback.setCurrentAndTargetValue (P.fb->load() * 0.01f);

        bandBuf[(size_t) b].setSize (2, samplesPerBlock);
    }
    setLatencySamples (0);   // IIR + pas d'oversampling = latence zéro
}

void MultiBandDistAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numCh = juce::jmin (buffer.getNumChannels(), 2);
    const int n     = buffer.getNumSamples();

    // --- fréquences de crossover (toujours f1 < f2) ---
    const float nyq = 0.45f * (float) sr;
    const float f1 = juce::jlimit (20.0f, nyq, xo1->load());
    const float f2 = juce::jlimit (20.0f, nyq, juce::jmax (xo2->load(), f1 * 1.25f));
    xover1.setCutoffFrequency (f1);
    xover2.setCutoffFrequency (f2);
    apLow2.setCutoffFrequency (f2);

    for (auto& bb : bandBuf) bb.setSize (2, n, false, false, true);

    // --- découpe en 3 bandes : LP1 | LP2(HP1) | HP2(HP1), la bande basse passe dans un all-pass à f2 ---
    for (int ch = 0; ch < numCh; ++ch)
    {
        const float* in = buffer.getReadPointer (ch);
        float* o0 = bandBuf[0].getWritePointer (ch);
        float* o1 = bandBuf[1].getWritePointer (ch);
        float* o2 = bandBuf[2].getWritePointer (ch);

        for (int i = 0; i < n; ++i)
        {
            float low1, high1, low2, high2;
            xover1.processSample (ch, in[i], low1, high1);
            xover2.processSample (ch, high1, low2, high2);

            o0[i] = apLow2.processSample (ch, low1);
            o1[i] = low2;
            o2[i] = high2;
        }
    }

    buffer.clear();
    for (int b = 0; b < kBands; ++b)
    {
        if (bp[(size_t) b].mute->load() > 0.5f)
            continue;

        processBand (b, n, numCh);
        for (int ch = 0; ch < numCh; ++ch)
            buffer.addFrom (ch, 0, bandBuf[(size_t) b], ch, 0, n);
    }
}

void MultiBandDistAudioProcessor::processBand (int bi, int n, int numCh)
{
    auto& B = bands[(size_t) bi];
    auto& P = bp[(size_t) bi];

    const int  type = (int) P.type->load();
    const bool comp = P.comp->load() > 0.5f;

    B.drive.setTargetValue   (juce::Decibels::decibelsToGain (P.drive->load()));
    B.outGain.setTargetValue (juce::Decibels::decibelsToGain (P.out->load()));
    B.delaySamples.setTargetValue (juce::jlimit (1.0f, (float) (delayLen - 3), (float) (P.time->load() * 0.001 * sr)));
    B.feedback.setTargetValue (P.fb->load() * 0.01f);       // 0 .. 1.10
    const float dampA = 1.0f - std::exp (-juce::MathConstants<float>::twoPi * P.tone->load() / (float) sr);

    float* x[2] = { bandBuf[(size_t) bi].getWritePointer (0), numCh > 1 ? bandBuf[(size_t) bi].getWritePointer (1) : nullptr };

    for (int i = 0; i < n; ++i)
    {
        const float g  = B.drive.getNextValue();
        const float D  = B.delaySamples.getNextValue();
        const float fb = B.feedback.getNextValue();
        const float og = B.outGain.getNextValue();

        // Compensation : un signal à -6 dBFS garde le même niveau quel que soit le drive
        const float cg = comp ? kRef / juce::jmax (1.0e-4f, std::abs (shape (g * kRef, type))) : 1.0f;

        float rp = (float) B.w - D;
        if (rp < 0.0f) rp += (float) delayLen;
        const int   i0 = (int) rp;
        const float fr = rp - (float) i0;
        const int   i1 = (i0 + 1 >= delayLen) ? 0 : i0 + 1;

        for (int ch = 0; ch < numCh; ++ch)
        {
            auto& buf = B.dl[ch];

            // sortie retardée de la boucle (signal DÉJÀ distordu), adoucie par le passe-bas de damping
            const float del = buf[(size_t) i0] + fr * (buf[(size_t) i1] - buf[(size_t) i0]);
            B.damp[ch] += dampA * (del - B.damp[ch]);

            // ---- boucle : (entrée * drive + feedback) -> DISTORSION -> compensation -> retour dans le delay ----
            const float u  = g * x[ch][i] + fb * B.damp[ch];
            const float y  = shape (u, type) * cg;

            // bloqueur de DC dans la boucle (tube asymétrique + feedback = le DC s'accumulerait sinon)
            const float yo = y - B.dcX[ch] + B.dcR * B.dcY[ch];
            B.dcX[ch] = y;
            B.dcY[ch] = yo;

            buf[(size_t) B.w] = yo;
            x[ch][i] = yo * og;
        }
        if (++B.w >= delayLen) B.w = 0;
    }
}

void MultiBandDistAudioProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, dest);
}

void MultiBandDistAudioProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MultiBandDistAudioProcessor(); }
