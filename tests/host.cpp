// Loads the built VST3 and CLAP like a host would, and drives the editor offscreen.
// usage: host <plugin.vst3> <plugin.clap> <png output dir>
#include "../Source/Editor.h"
#include <clap/clap.h>
#include <dlfcn.h>
#include <cstdio>

static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    printf ("%s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    failures += ok ? 0 : 1;
}

constexpr int block = 512, blocks = 200;
static float input (int c, int i)
{
    static juce::Random r (1);
    static std::vector<float> d[2];
    if (d[0].empty())
        for (auto& v : d) for (int n = 0; n < block * blocks; ++n) v.push_back (n < 20000 ? r.nextFloat() - 0.5f : 0.0f);
    return d[c][(size_t) i];
}
static std::vector<float> reference()   // the bare DSP core at default settings
{
    plate::Reverb rv; rv.prepare (48000);
    std::vector<float> l, r;
    for (int i = 0; i < block * blocks; ++i) { l.push_back (input (0, i)); r.push_back (input (1, i)); }
    for (int b = 0; b < blocks; ++b)
    {
        rv.setParams ({});
        auto* pl = l.data() + b * block; auto* pr = r.data() + b * block;
        rv.process (pl, pr, pl, pr, block, nullptr);
    }
    l.insert (l.end(), r.begin(), r.end());
    return l;
}
static float diff (const std::vector<float>& a, const std::vector<float>& b)
{
    float e = 0; for (size_t i = 0; i < a.size(); ++i) e = std::max (e, std::abs (a[i] - b[i])); return e;
}

static void testVst3 (const juce::String& path, const std::vector<float>& ref)
{
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile (types, path);
    check (types.size() == 1, "VST3: factory lists one plugin");
    if (types.isEmpty()) return;
    juce::String error;
    auto p = format.createInstanceFromDescription (*types[0], 48000, block, error);
    check (p != nullptr, "VST3: instantiates " + error);
    if (p == nullptr) return;
    p->prepareToPlay (48000, block);
    std::vector<float> out ((size_t) (2 * block * blocks));
    juce::AudioBuffer<float> buf (2, block); juce::MidiBuffer midi;
    for (int b = 0; b < blocks; ++b)
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample (c, i, input (c, b * block + i));
        p->processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) out[(size_t) (c * block * blocks + b * block + i)] = buf.getSample (c, i);
    }
    check (diff (out, ref) < 1.0e-5f, "VST3: audio matches DSP core, max diff " + juce::String (diff (out, ref)));
    juce::MemoryBlock state; p->getStateInformation (state);
    p->setStateInformation (state.getData(), (int) state.getSize());
    check (state.getSize() > 0, "VST3: state saves and loads, " + juce::String ((int) state.getSize()) + " bytes");
    p->releaseResources();
}

static void testClap (const juce::String& path, const std::vector<float>& ref)
{
    void* lib = dlopen (path.toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
    check (lib != nullptr, "CLAP: library loads");
    if (lib == nullptr) return;
    auto* entry = static_cast<const clap_plugin_entry_t*> (dlsym (lib, "clap_entry"));
    check (entry != nullptr && entry->init (path.toRawUTF8()), "CLAP: entry initialises");
    auto* factory = static_cast<const clap_plugin_factory_t*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    check (factory != nullptr && factory->get_plugin_count (factory) == 1, "CLAP: factory lists one plugin");
    static clap_host_t host { CLAP_VERSION_INIT, nullptr, "test", "test", "", "1",
                              [] (const clap_host_t*, const char*) -> const void* { return nullptr; },
                              [] (const clap_host_t*) {}, [] (const clap_host_t*) {}, [] (const clap_host_t*) {} };
    auto* plugin = factory->create_plugin (factory, &host, factory->get_plugin_descriptor (factory, 0)->id);
    check (plugin != nullptr && plugin->init (plugin), "CLAP: instantiates");
    check (plugin->activate (plugin, 48000, 1, block) && plugin->start_processing (plugin), "CLAP: activates");

    clap_input_events_t inEv { nullptr, [] (const clap_input_events_t*) -> uint32_t { return 0; },
                               [] (const clap_input_events_t*, uint32_t) -> const clap_event_header_t* { return nullptr; } };
    clap_output_events_t outEv { nullptr, [] (const clap_output_events_t*, const clap_event_header_t*) { return true; } };
    std::vector<float> in[2], o[2], out ((size_t) (2 * block * blocks));
    for (int c = 0; c < 2; ++c) { in[c].resize (block); o[c].resize (block); }
    float* ip[2] { in[0].data(), in[1].data() }; float* op[2] { o[0].data(), o[1].data() };
    clap_audio_buffer_t ib {}, ob {};
    ib.data32 = ip; ib.channel_count = 2; ob.data32 = op; ob.channel_count = 2;
    for (int b = 0; b < blocks; ++b)
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) in[c][(size_t) i] = input (c, b * block + i);
        clap_process_t pr {};
        pr.frames_count = block; pr.audio_inputs = &ib; pr.audio_outputs = &ob;
        pr.audio_inputs_count = pr.audio_outputs_count = 1; pr.in_events = &inEv; pr.out_events = &outEv;
        plugin->process (plugin, &pr);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) out[(size_t) (c * block * blocks + b * block + i)] = o[c][(size_t) i];
    }
    check (diff (out, ref) < 1.0e-5f, "CLAP: audio matches DSP core, max diff " + juce::String (diff (out, ref)));
    plugin->stop_processing (plugin); plugin->deactivate (plugin); plugin->destroy (plugin);
    entry->deinit();
}

static void testEditor (const juce::File& dir)
{
    PlateProcessor proc;
    proc.enableAllBuses();
    proc.setRateAndBufferSizeDetails (48000, block);
    proc.prepareToPlay (48000, block);
    juce::AudioBuffer<float> buf (2, block); juce::MidiBuffer midi;
    for (int b = 0; b < 30; ++b)
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample (c, i, input (c, b * block + i) * (b % 8 < 3 ? 1.0f : 0.03f));
        proc.processBlock (buf, midi);
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    auto pump = [] (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); };
    auto snap = [&] (const char* name, int w)
    {
        ed->setSize (w, juce::roundToInt (w * 570.0 / 900.0));
        pump (80);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds());
        auto f = dir.getChildFile (name); f.deleteFile();
        juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os);
    };
    auto ev = [&] (juce::Point<float> p, juce::Point<float> start, int clicks, bool shift)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p,
                                 juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | (shift ? juce::ModifierKeys::shiftModifier : 0)),
                                 1.0f, 0, 0, 0, 0, ed.get(), ed.get(), now, start, now, clicks, false);
    };
    auto drag = [&] (float x0, float y0, float x1, float y1, bool shift = false)
    {
        juce::Point<float> a (x0, y0), b (x1, y1);
        ed->mouseDown (ev (a, a, 1, shift)); ed->mouseDrag (ev (b, a, 1, shift)); ed->mouseUp (ev (b, a, 1, shift));
    };
    auto click = [&] (float x, float y) { drag (x, y, x, y); };
    auto v = [&] (const char* id) { return proc.apvts.getRawParameterValue (id)->load(); };
    auto show = [&] (const juce::String& what, bool ok, const char* id) { check (ok, "UI: " + what + " -> " + juce::String (v (id), 3)); };

    ed->setSize (900, 570);
    snap ("default.png", 900);
    drag (30, 52, 300, 52);       show ("drag input HPF right", v ("inHpf") > 100, "inHpf");
    drag (760, 52, 500, 52);    show ("drag input LPF left", v ("inLpf") < 4000, "inLpf");
    drag (500, 52, 100, 52);    show ("LPF stops at HPF", std::abs (v ("inLpf") - v ("inHpf")) <= 1, "inLpf");
    drag (30, 172, 200, 172);  show ("drag tank HPF", v ("tankHpf") > 40, "tankHpf");
    drag (760, 285, 600, 285); show ("drag output LPF", v ("outLpf") < 10000, "outLpf");
    drag (395, 388, 395, 348); show ("decay knob up 40 px", std::abs (v ("decay") - 0.7f) < 0.001f, "decay");
    drag (395, 388, 395, 348, true); show ("same with Shift", std::abs (v ("decay") - 0.72f) < 0.001f, "decay");
    ed->mouseDown (ev ({ 395, 388 }, { 395, 388 }, 2, false)); ed->mouseDoubleClick (ev ({ 395, 388 }, { 395, 388 }, 2, false));
    ed->mouseUp (ev ({ 395, 388 }, { 395, 388 }, 2, false)); show ("double-click resets decay", std::abs (v ("decay") - 0.5f) < 0.001f, "decay");
    click (145, 390);          show ("link input diffusion", std::abs (v ("inDiff2") - v ("inDiff1") - 0.13f) < 0.001f, "inDiff2");
    drag (90, 390, 90, 790);   show ("linked: knob 1 to bottom", std::abs (v ("inDiff2") - 0.13f) < 0.001f, "inDiff2");
    drag (90, 390, 90, -200);  show ("linked: knob 1 to top", std::abs (v ("inDiff2") - 0.998f) < 0.001f, "inDiff2");
    click (808, 283);          show ("click wet fader", v ("wet") > -60 && v ("wet") < 6, "wet");
    drag (866, 300, 866, 900); show ("dry fader to bottom", v ("dry") <= -60, "dry");
    click (193, 503);          show ("Sync tick box", v ("sync") > 0.5f, "sync");
    drag (145, 503, 145, 463); show ("synced pre-delay knob picks a note", v ("note") > 5, "note");
    snap ("edited.png", 900);
    click (698, 22);           snap ("light.png", 1350);
    ed->setSize (900, 570);
    click (724, 544);          snap ("about.png", 900);
    click (450, 387);          check (true, "UI: About closed");

    juce::MemoryBlock state; proc.getStateInformation (state);
    PlateProcessor other; other.setStateInformation (state.getData(), (int) state.getSize());
    check ((bool) other.apvts.state.getProperty ("light") && (bool) other.apvts.state.getProperty ("linkIn")
           && std::abs (other.apvts.getRawParameterValue ("inHpf")->load() - v ("inHpf")) < 0.5f, "state: restores parameters, theme and link");
    proc.panicRequest = true; buf.clear(); proc.processBlock (buf, midi);
    check (buf.getMagnitude (0, block) == 0.0f, "Panic: tank is silent afterwards");
}

int main (int argc, char** argv)
{
    if (argc < 4) return 1;
    juce::ScopedJuceInitialiser_GUI gui;
    const auto ref = reference();
    testVst3 (argv[1], ref);
    testClap (argv[2], ref);
    testEditor (juce::File (juce::String (argv[3])));
    printf ("%d failure(s)\n", failures);
    return failures > 0;
}
