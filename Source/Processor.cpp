#include "Processor.h"
#include "Editor.h"

namespace
{
using Range = juce::NormalisableRange<float>;
using Attr  = juce::AudioParameterFloatAttributes;

// Each range maps 0..1 the same way the matching on-screen control does,
// so host automation lanes and generic editors feel the same.
Range logHz()
{
    return { 20.0f, 20000.0f,
             [] (float, float, float k) { return 20.0f * std::pow (1000.0f, k); },
             [] (float, float, float v) { return juce::jlimit (0.0f, 1.0f, std::log (v / 20.0f) / std::log (1000.0f)); },
             [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, std::round (v)); } };
}

Range squared (float top)
{
    return { 0.0f, top,
             [top] (float, float, float k) { return k * k * top; },
             [top] (float, float, float v) { return std::sqrt (juce::jlimit (0.0f, 1.0f, v / top)); },
             [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, std::round (v * 10.0f) / 10.0f); } };
}

// Cubic in amplitude: -60 dB at the bottom, +6 dB at the top
Range faderDb()
{
    static const float span = std::pow (10.0f, 0.1f) - 0.1f;
    return { -60.0f, 6.0f,
             [] (float, float, float k) { return juce::jlimit (-60.0f, 6.0f, 60.0f * std::log10 (0.1f + k * span)); },
             [] (float, float, float v) { return juce::jlimit (0.0f, 1.0f, (std::pow (10.0f, v / 60.0f) - 0.1f) / span); },
             [] (float lo, float hi, float v) { return juce::jlimit (lo, hi, std::round (v * 100.0f) / 100.0f); } };
}

std::unique_ptr<juce::AudioParameterFloat> floatParam (const char* id, const char* name, Range range, float def,
                                                       const char* unit, int decimals)
{
    return std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { id, 1 }, name, range, def,
        Attr().withLabel (unit).withStringFromValueFunction ([decimals] (float v, int)
        {
            return decimals > 0 ? juce::String (v, decimals) : juce::String (juce::roundToInt (v));
        }));
}

juce::AudioProcessorValueTreeState::ParameterLayout layout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    auto add = [&l] (const char* id, const char* name, Range r, float def, const char* unit, int dec)
    {
        l.add (floatParam (id, name, r, def, unit, dec));
    };
    add ("preDelay", "Pre-delay", squared (1000.0f), 0.0f, "ms", 1);
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "sync", 1 }, "Pre-delay sync", false));
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "note", 1 }, "Pre-delay note",
           juce::StringArray { "1/32", "1/16T", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.", "1/4", "1/4.", "1/2" }, 5));
    add ("inHpf",    "Input HPF",  logHz(), 20.0f,    "Hz", 0);
    add ("inLpf",    "Input LPF",  logHz(), 20000.0f, "Hz", 0);
    add ("tankHpf",  "Tank HPF",   logHz(), 20.0f,    "Hz", 0);
    add ("tankLpf",  "Tank LPF",   logHz(), 20000.0f, "Hz", 0);
    add ("outHpf",   "Output HPF", logHz(), 20.0f,    "Hz", 0);
    add ("outLpf",   "Output LPF", logHz(), 20000.0f, "Hz", 0);
    add ("decay",    "Decay",            Range (0.0f, 1.0f),   0.5f,   "", 3);
    add ("inDiff1",  "Input diffusion 1", Range (0.0f, 0.998f), 0.75f,  "", 3);
    add ("inDiff2",  "Input diffusion 2", Range (0.0f, 0.998f), 0.625f, "", 3);
    add ("decDiff1", "Tank diffusion 1",  Range (0.0f, 0.998f), 0.7f,   "", 3);
    add ("decDiff2", "Tank diffusion 2",  Range (0.0f, 0.998f), 0.5f,   "", 3);
    add ("excRate",  "Excursion rate",   Range (0.0f, 2.0f, 0.001f), 0.5f, "Hz", 2);
    add ("excDepth", "Excursion depth",  Range (0.0f, 2.0f, 0.001f), 0.7f, "ms", 2);
    add ("wet",      "Wet",              faderDb(), -10.46f, "dB", 1);
    add ("dry",      "Dry",              faderDb(), -4.44f,  "dB", 1);
    return l;
}
} // namespace

PlateProcessor::PlateProcessor()
    : AudioProcessor (BusesProperties().withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "DattorroPlate", layout())
{
}

bool PlateProcessor::isBusesLayoutSupported (const BusesLayout& b) const
{
    const auto in = b.getMainInputChannelSet();
    return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

template <typename Sample>
void PlateProcessor::run (juce::AudioBuffer<Sample>& buffer)
{
    juce::ScopedNoDenormals noDenormals;

    if (panicRequest.exchange (false))
    {
        reverb.reset();
        scope.clear();
    }

    if (auto* head = getPlayHead())
        if (auto pos = head->getPosition())
            if (auto bpm = pos->getBpm())
                currentBpm.store (*bpm);

    plate::Params p;
    p.preDelayMs = value ("preDelay");
    p.sync = value ("sync") > 0.5f;
    p.note = juce::roundToInt (value ("note"));
    p.bpm = currentBpm.load();
    p.inHpf = value ("inHpf");       p.inLpf = value ("inLpf");
    p.tankHpf = value ("tankHpf");   p.tankLpf = value ("tankLpf");
    p.outHpf = value ("outHpf");     p.outLpf = value ("outLpf");
    p.decay = value ("decay");
    p.inDiff1 = value ("inDiff1");   p.inDiff2 = value ("inDiff2");
    p.decDiff1 = value ("decDiff1"); p.decDiff2 = value ("decDiff2");
    p.excRate = value ("excRate");   p.excDepth = value ("excDepth");
    p.wetDb = value ("wet");         p.dryDb = value ("dry");

    currentSampleRate.store (getSampleRate());
    reverb.setParams (p);

    const int n = buffer.getNumSamples();
    if (n == 0 || buffer.getNumChannels() < 2)
        return;

    auto* outL = buffer.getWritePointer (0);
    auto* outR = buffer.getWritePointer (1);
    const Sample* inR = getTotalNumInputChannels() > 1 ? outR : outL;
    reverb.process<Sample> (outL, inR, outL, outR, n, &scope);
}

double PlateProcessor::getTailLengthSeconds() const
{
    // Rough -60 dB estimate: each pass round the tank takes about 0.4 s and is scaled by decay
    const double decay = value ("decay");
    if (decay >= 0.999)
        return std::numeric_limits<double>::infinity();
    return 4.0 + (decay > 0.01 ? 0.4 * std::log (0.001) / std::log (decay) : 0.0);
}

void PlateProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, dest);
}

void PlateProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* PlateProcessor::createEditor() { return new PlateEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new PlateProcessor(); }
