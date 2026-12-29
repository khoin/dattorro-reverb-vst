#include "Editor.h"

namespace
{
// Shown in the About window
const char* const kPluginName    = "Dattorro Plate";
const char* const kPluginVersion = "[0.0.1]";

const char* const kParamIds[] = { "preDelay", "inHpf", "inLpf", "tankHpf", "tankLpf", "decay", "inDiff1", "inDiff2",
                                  "decDiff1", "decDiff2", "excRate", "excDepth", "wet", "dry", "note",
                                  "outHpf", "outLpf" };

constexpr float linkGap = 0.13f;   // linked diffusion: diff 2 = diff 1 + linkGap

constexpr float plotL = 30, plotR = 760, plotW = plotR - plotL;
constexpr float specT = 60, specH = 224, specMid = specT + specH / 2;
constexpr float faderTop = 66, faderLen = 434;

struct KnobSpot { float x, y, r; };
const juce::Rectangle<float> panicButton (790, 8, 95, 26), aboutButton (688, 532, 72, 24),
                             closeButton (414, 374, 72, 26), aboutBox (230, 150, 440, 270);

float freqX (float f) { return plotL + std::log (f / 20.0f) / std::log (1000.0f) * plotW; }

juce::Font font (float size, bool bold = false)
{
    return juce::Font (juce::FontOptions ("Arial", size, bold ? juce::Font::bold : juce::Font::plain));
}
float textWidth (const juce::String& s, float size)
{
    return juce::GlyphArrangement::getStringWidth (font (size), s);
}
} // namespace

PlateEditor::PlateEditor (PlateProcessor& p) : AudioProcessorEditor (p), proc (p), fftData (2 * 8192), window (8192)
{
    for (int i = 0; i < 8192; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / 8192.0f);
    std::fill_n (dispIn, points, -120.0f);
    std::fill_n (dispTank, points, -120.0f);

    const int width = juce::jlimit (630, 1800, (int) proc.apvts.state.getProperty ("width", 900));
    setWantsKeyboardFocus (true);
    setResizable (true, true);
    setResizeLimits (630, 399, 1800, 1140);
    getConstrainer()->setFixedAspectRatio (900.0 / 570.0);
    setSize (width, juce::roundToInt (width * 570.0 / 900.0));
    startTimerHz (30);
}

PlateEditor::~PlateEditor() { release(); }

//==============================================================================
// Parameters

juce::RangedAudioParameter& PlateEditor::param (int id) const { return *proc.apvts.getParameter (kParamIds[id]); }
float PlateEditor::get (int id) const { return proc.apvts.getRawParameterValue (kParamIds[id])->load(); }
float PlateEditor::toNorm (int id, float v) const   { return param (id).convertTo0to1 (v); }
float PlateEditor::fromNorm (int id, float k) const { return param (id).convertFrom0to1 (k); }
float PlateEditor::defaultOf (int id) const         { return fromNorm (id, param (id).getDefaultValue()); }

int PlateEditor::partnerOf (int id) const
{
    if ((id == inDiff1 || id == inDiff2) && flag ("linkIn", false))     return id == inDiff1 ? inDiff2 : inDiff1;
    if ((id == decDiff1 || id == decDiff2) && flag ("linkTank", false)) return id == decDiff1 ? decDiff2 : decDiff1;
    return none;
}

void PlateEditor::write (int id, float v)
{
    auto& p = param (id);
    p.setValueNotifyingHost (p.convertTo0to1 (v));
}

void PlateEditor::setParam (int id, float v)
{
    const int other = partnerOf (id);
    if (other == none)
    {
        write (id, v);
        return;
    }
    const bool first = id == inDiff1 || id == decDiff1;
    const float low = juce::jlimit (0.0f, 0.998f - linkGap, first ? v : v - linkGap);
    write (first ? id : other, low);
    write (first ? other : id, low + linkGap);
}

void PlateEditor::grab (int id, float startNorm)
{
    release();
    active = id;
    dragNorm = startNorm;
    gesturePartner = partnerOf (id);
    param (id).beginChangeGesture();
    if (gesturePartner != none)
        param (gesturePartner).beginChangeGesture();
}

void PlateEditor::release()
{
    if (active == none)
        return;
    param (active).endChangeGesture();
    if (gesturePartner != none)
        param (gesturePartner).endChangeGesture();
    active = gesturePartner = none;
}

bool PlateEditor::flag (const char* name, bool def) const { return (bool) proc.apvts.state.getProperty (name, def); }
void PlateEditor::setFlag (const char* name, bool v)      { proc.apvts.state.setProperty (name, v, nullptr); }

void PlateEditor::toggleBool (const char* paramId)
{
    auto& p = *proc.apvts.getParameter (paramId);
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.getValue() > 0.5f ? 0.0f : 1.0f);
    p.endChangeGesture();
}

float PlateEditor::preDelayMsNow() const
{
    const double sr = juce::jmax (1.0, proc.currentSampleRate.load());
    const double ms = proc.apvts.getRawParameterValue ("sync")->load() > 0.5f
                        ? plate::noteBeats (juce::roundToInt (get (note))) * 60000.0 / juce::jmax (1.0, proc.currentBpm.load())
                        : (double) get (preDelay);
    return (float) juce::jmin (4000.0, std::floor (ms * sr / 1000.0 + 0.5) / sr * 1000.0);
}

//==============================================================================
// Spectrum analysis

void PlateEditor::analyse (const std::atomic<float>* ring, float* disp, float fall)
{
    constexpr int size = plate::Scope::size;
    const int start = proc.scope.pos.load();
    for (int i = 0; i < size; ++i)
        fftData[(size_t) i] = ring[(start + i) % size].load (std::memory_order_relaxed) * window[(size_t) i];
    std::fill (fftData.begin() + size, fftData.end(), 0.0f);
    fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

    const float sr = (float) proc.currentSampleRate.load();
    for (int p = 0; p < points; ++p)
    {
        const float fa = 20.0f * std::pow (1000.0f, (float) p / points);
        const float fb = 20.0f * std::pow (1000.0f, (float) (p + 1) / points);
        const float ba = juce::jmin (fa * size / sr, size / 2 - 2.0f);
        const float bb = juce::jmin (fb * size / sr, size / 2 - 2.0f);
        float peak = 0.0f;
        if (std::floor (bb) - std::floor (ba) < 1.0f)
        {
            const float b = (ba + bb) / 2.0f;
            const int j = (int) b;
            peak = fftData[(size_t) j] + (fftData[(size_t) j + 1] - fftData[(size_t) j]) * (b - (float) j);
        }
        else
        {
            for (int j = (int) ba + 1; j <= (int) bb; ++j)
                peak = juce::jmax (peak, fftData[(size_t) j]);
        }
        const float db = 20.0f * std::log10 (peak * 4.0f / size + 1.0e-9f);
        disp[p] = juce::jmax (db, disp[p] - fall);
    }
}

void PlateEditor::timerCallback()
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const float fall = (float) juce::jmin (now - lastFrame, 0.2) * 40.0f;
    lastFrame = now;
    if (flag ("spectrum", true))
    {
        analyse (proc.scope.in, dispIn, fall);
        analyse (proc.scope.tank, dispTank, fall);
    }
    repaint();
}

//==============================================================================
// Drawing primitives. Greys are given for the dark theme; the light theme remaps them.

juce::Colour PlateEditor::ink (float g) const
{
    if (! light)
        return juce::Colour::fromFloatRGBA (g, g, g, 1.0f);
    float t = (g - 0.13f) / 0.87f;
    if (t >= 0)
    {
        t = std::pow (t, 0.75f);
        return juce::Colour::fromFloatRGBA (0.816f + (0.04f - 0.816f) * t, 0.914f + (0.19f - 0.914f) * t,
                                            0.914f + (0.20f - 0.914f) * t, 1.0f);
    }
    t = juce::jmin (1.0f, -t * 9.0f);
    return juce::Colour::fromFloatRGBA (0.816f + 0.184f * t, 0.914f + 0.086f * t, 0.914f + 0.086f * t, 1.0f);
}

void PlateEditor::box (juce::Graphics& g, float x, float y, float w, float h, float grey) const
{
    g.setColour (ink (grey));
    g.fillRect (juce::Rectangle<float> (x, y, juce::jmax (0.0f, w), h));
}

void PlateEditor::text (juce::Graphics& g, float x, float y, const juce::String& s, float size, float grey,
                        float align, bool bold) const
{
    const auto f = font (size, bold);
    const float w = juce::GlyphArrangement::getStringWidth (f, s);
    g.setColour (ink (grey));
    g.setFont (f);
    g.drawText (s, juce::Rectangle<float> (x - w * align, y, w + 4.0f, f.getHeight()), juce::Justification::centredLeft, false);
}

void PlateEditor::line (juce::Graphics& g, float ax, float ay, float bx, float by, float width) const
{
    juce::Path p;
    p.startNewSubPath (ax, ay);
    p.lineTo (bx, by);
    g.strokePath (p, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void PlateEditor::triangle (juce::Graphics& g, float x, float tip, float side, float dir) const
{
    const float h = side * std::sqrt (3.0f) / 2.0f;
    juce::Path p;
    p.addTriangle (x, tip, x - side / 2, tip + dir * h, x + side / 2, tip + dir * h);
    g.fillPath (p);
}

//==============================================================================
// Panels and controls

void PlateEditor::drawSpectrum (juce::Graphics& g)
{
    // Drawn into an image at the screen's pixel size, so the marker lines can invert what is under them
    const float k = scale * g.getInternalContext().getPhysicalPixelScaleFactor();
    const int w = juce::jmax (1, juce::roundToInt (plotW * k)), h = juce::jmax (1, juce::roundToInt (specH * k));
    juce::Image img (juce::Image::ARGB, w, h, true, juce::SoftwareImageType());
    auto px = [k] (float v) { return juce::roundToInt (v * k); };
    {
        juce::Graphics ig (img);
        ig.fillAll (ink (0.09f));

        for (float step = 10.0f; step <= 1000.0f; step *= 10.0f)
            for (int i = 2; i <= 10; ++i)
            {
                const float f = (float) i * step;
                if (f >= 20.0f && f <= 20000.0f)
                {
                    ig.setColour (ink (i == 10 ? 0.34f : 0.17f));
                    ig.fillRect (px (freqX (f) - plotL), 0, juce::jmax (1, px (1.0f)), h);
                }
            }

        if (flag ("spectrum", true))
        {
            auto dbY = [&] (float db) { return px (juce::jlimit (0.0f, 1.0f, -db / 90.0f) * specH); };
            auto column = [&] (int x, int y0, int y1, int cw, float alpha)
            {
                if (y1 > y0 && cw > 0)
                {
                    ig.setColour (ink (0.95f).withAlpha (alpha));
                    ig.fillRect (x, y0, cw, y1 - y0);
                }
            };
            const float pw = plotW / points;
            for (int p = 0; p < points; ++p)
            {
                const int x0 = px ((float) p * pw), x1 = px ((float) (p + 1) * pw);
                const int yi = dbY (dispIn[p]), yt = dbY (dispTank[p]);
                column (x0, juce::jmax (yi, yt), h, x1 - x0, 0.3f);
                if (yi < yt)  column (x0, yi, yt, x1 - x0, 0.14f);
                else          column (x0, yt, yi, x1 - x0, 0.85f);
            }
        }
    }

    {
        juce::Image::BitmapData bits (img, juce::Image::BitmapData::readWrite);
        const float cr = light ? 0.9f : 1.0f, cg = light ? 1.14f : 1.0f;
        auto invert = [] (float add, juce::uint8 v)
        {
            return (juce::uint8) juce::jlimit (0, 255, juce::roundToInt (add * 255.0f) - (int) v);
        };
        auto marker = [&] (int id, float dash, float gap)
        {
            const float f = get (id);
            if (f <= 20.5f || f >= 19999.5f)
                return;
            const int x = px (freqX (f) - 1.0f - plotL), mw = juce::jmax (1, px (2.0f));
            for (float y = 0; y < specH; y += dash + gap)
                for (int yy = juce::jmax (0, px (y)); yy < juce::jmin (h, px (juce::jmin (y + dash, specH))); ++yy)
                    for (int xx = juce::jmax (0, x); xx < juce::jmin (w, x + mw); ++xx)
                    {
                        const auto c = bits.getPixelColour (xx, yy);
                        bits.setPixelColour (xx, yy, juce::Colour (invert (cr, c.getRed()), invert (cg, c.getGreen()),
                                                                   invert (cg, c.getBlue())));
                    }
        };
        // Two coincident inversions would cancel, so the second of a pair is skipped
        auto pair = [&] (int lo, int hi, float dash, float gap)
        {
            marker (lo, dash, gap);
            if (! juce::approximatelyEqual (get (lo), get (hi)))
                marker (hi, dash, gap);
        };
        pair (inHpf, inLpf, 12.0f, 5.0f);
        pair (tankHpf, tankLpf, 4.0f, 4.0f);
        pair (outHpf, outLpf, specH, 0.0f);
    }

    g.drawImage (img, juce::Rectangle<float> (plotL, specT, plotW, specH));

    text (g, freqX (100.0f) + 5,   specT + specH - 19, "100 Hz", 14, 1.0f);
    text (g, freqX (1000.0f) + 5,  specT + specH - 19, "1 kHz",  14, 1.0f);
    text (g, freqX (10000.0f) + 5, specT + specH - 19, "10 kHz", 14, 1.0f);

    if (flag ("spectrum", true))
    {
        auto swatch = [&] (float x, float alpha, const char* name)
        {
            g.setColour (ink (0.95f).withAlpha (alpha));
            g.fillRect (juce::Rectangle<float> (x, 17, 14, 10));
            text (g, x + 19, 14, name, 14, 0.85f);
        };
        swatch (330, 0.14f, "Input");
        swatch (402, 0.85f, "Reverb");
        swatch (488, 0.3f, "Both");
    }
}

void PlateEditor::drawRangeSlider (juce::Graphics& g, int lo, int hi, float edge, int dir) const
{
    const float lx = plotL + toNorm (lo, get (lo)) * plotW;
    const float hx = plotL + toNorm (hi, get (hi)) * plotW;

    if (dir == 0)
    {
        box (g, plotL, edge - 1, plotW, 2, 0.45f);
        box (g, lx, edge - 2, hx - lx, 4, 0.75f);
        for (auto [x, id] : { std::pair (lx, lo), std::pair (hx, hi) })
        {
            g.setColour (ink (active == id ? 1.0f : 0.85f));
            triangle (g, x, edge - 12.1f, 14, 1);
            triangle (g, x, edge + 12.1f, 14, -1);
        }
        return;
    }

    const float ty = dir < 0 ? edge - 4 : edge;
    box (g, plotL, ty, plotW, 4, 0.28f);
    box (g, lx, ty, hx - lx, 4, 0.75f);
    for (auto [x, id] : { std::pair (lx, lo), std::pair (hx, hi) })
    {
        g.setColour (ink (active == id ? 1.0f : 0.85f));
        triangle (g, x, edge, 18, (float) dir);
    }
}

void PlateEditor::drawHandleLabels (juce::Graphics& g, int lo, int hi, float y) const
{
    auto describe = [this] (int id, bool isHigh)
    {
        const float f = get (id);
        const juce::String prefix = isHigh ? "LPF " : "HPF ";
        if (isHigh ? f >= 19999.5f : f <= 20.5f)  return prefix + "off";
        if (f < 1000.0f)                          return prefix + juce::String (juce::roundToInt (f)) + " Hz";
        return prefix + juce::String (f / 1000.0f, 2) + " kHz";
    };
    const auto a = describe (lo, false), b = describe (hi, true);
    const float wl = textWidth (a, 15) + 8, wh = textWidth (b, 15) + 8;
    float l = juce::jmin (juce::jmax (plotL + toNorm (lo, get (lo)) * plotW - wl / 2, plotL), plotR - wl);
    float r = juce::jmin (juce::jmax (plotL + toNorm (hi, get (hi)) * plotW - wh / 2, plotL), plotR - wh);
    if (r < l + wl + 2)
    {
        const float mid = (l + wl + r) / 2;
        l = juce::jmin (juce::jmax (mid - wl - 1, plotL), plotR - wh - wl - 2);
        r = l + wl + 2;
    }
    box (g, l, y, wl, 18, 0.09f);
    box (g, r, y, wh, 18, 0.09f);
    text (g, l + 4, y + 1, a, 15, 0.95f);
    text (g, r + 4, y + 1, b, 15, 0.95f);
}

void PlateEditor::drawSideLabel (juce::Graphics& g, const juce::String& name, int lo, int hi, float edge, int dir) const
{
    const float w = textWidth (name, 15), h = 15;
    const float lx = plotL + toNorm (lo, get (lo)) * plotW;
    const float hx = plotL + toNorm (hi, get (hi)) * plotW;
    const float x = hx - lx - 18 >= w + 4 ? (lx + hx - w) / 2
                  : hx + 11 + w <= plotR  ? hx + 11
                                          : lx - 11 - w;
    const float y = dir < 0 ? edge - 6 - h : edge + 6;
    if (y >= specT && y < specT + specH)
        box (g, x - 3, y, w + 6, h, 0.09f);
    text (g, x, y, name, 15, 0.8f);
}

void PlateEditor::drawKnob (juce::Graphics& g, int id, float cx, float cy, float r, const juce::String& name) const
{
    const float v = get (id);
    const float width = r > 40 ? 8.0f : r > 25 ? 6.0f : 5.0f;
    const float a = (-0.75f + juce::jlimit (0.0f, 1.0f, toNorm (id, v)) * 1.5f) * juce::MathConstants<float>::pi;
    const float rad = r - 6;

    g.setColour (ink (0.6f));
    for (float t : { -0.75f, 0.75f })
    {
        const float s = std::sin (t * juce::MathConstants<float>::pi), c = std::cos (t * juce::MathConstants<float>::pi);
        line (g, cx + s * (r - 2), cy - c * (r - 2), cx + s * (r + 3), cy - c * (r + 3), 2.5f);
    }
    g.setColour (light ? juce::Colour::fromFloatRGBA (0.52f, 0.68f, 0.69f, 1.0f)
                       : juce::Colour::fromFloatRGBA (0.025f, 0.025f, 0.025f, 1.0f));
    g.fillEllipse (cx - rad, cy + 5 - rad, 2 * rad, 2 * rad);
    const bool held = active == id;
    g.setColour (light ? (held ? juce::Colours::white : juce::Colour::fromFloatRGBA (0.95f, 0.985f, 0.985f, 1.0f))
                       : ink (held ? 0.42f : 0.32f));
    g.fillEllipse (cx - rad, cy - rad, 2 * rad, 2 * rad);
    g.setColour (ink (0.97f));
    const float tip = rad - width / 2 - 2;
    line (g, cx, cy, cx + std::sin (a) * tip, cy - std::cos (a) * tip, width);

    juce::String value;
    if (id == note)
        value = param (note).getCurrentValueAsText() + "  (" + juce::String (juce::roundToInt (preDelayMsNow())) + " ms)";
    else if (id == preDelay)                     value = juce::String (v, 1) + " ms";
    else if (id == excRate)                      value = juce::String (v, 2) + " Hz";
    else if (id == excDepth)                     value = juce::String (v, 2) + " ms";
    else if (id >= inDiff1 && id <= decDiff2)    value = juce::String (v, 3);
    else                                         value = juce::String (v, 2);
    text (g, cx, cy + r + 7, name, 16, 0.7f, 0.5f);
    text (g, cx, cy + r + 26, value, 16, 0.95f, 0.5f);
}

void PlateEditor::drawTickBox (juce::Graphics& g, float x, float y, const juce::String& name, bool on) const
{
    box (g, x, y, 16, 16, 0.6f);
    box (g, x + 1.5f, y + 1.5f, 13, 13, 0.13f);
    if (on)
    {
        g.setColour (ink (0.97f));
        line (g, x + 3.5f, y + 8, x + 7, y + 12, 2.6f);
        line (g, x + 7, y + 12, x + 13, y + 4, 2.6f);
    }
    text (g, x + 22, y, name, 15, 0.8f);
}

void PlateEditor::drawLink (juce::Graphics& g, float cx, float cy, bool on) const
{
    g.setColour (ink (on ? 0.85f : 0.2f));
    g.fillRect (juce::Rectangle<float> (cx - 17, cy - 13, 34, 26));
    g.setColour (ink (on ? 0.1f : 0.7f));
    const float u = 0.707f, d = (on ? 4.5f : 7.5f) * u;
    for (float side : { -1.0f, 1.0f })
    {
        const float mx = cx + side * d, my = cy - side * d;
        juce::Path core, capsule;
        core.startNewSubPath (mx - 2.5f * u, my + 2.5f * u);
        core.lineTo (mx + 2.5f * u, my - 2.5f * u);
        juce::PathStrokeType (7.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
            .createStrokedPath (capsule, core);
        g.strokePath (capsule, juce::PathStrokeType (1.8f));
    }
}

void PlateEditor::drawFader (juce::Graphics& g, int id, float cx, const juce::String& name) const
{
    const float v = get (id);
    const float y = faderTop + (1.0f - juce::jlimit (0.0f, 1.0f, toNorm (id, v))) * faderLen;
    box (g, cx - 2, faderTop, 4, faderLen, 0.28f);
    box (g, cx - 2, y, 4, faderTop + faderLen - y, 0.75f);
    box (g, cx - 13, y - 6, 26, 12, active == id ? 1.0f : 0.85f);
    box (g, cx - 13, y - 0.5f, 26, 1, 0.2f);
    text (g, cx, 40, name, 16, 0.7f, 0.5f);
    text (g, cx, faderTop + faderLen + 14, v <= -60.0f ? juce::String ("off") : juce::String (v, 1), 16, 0.95f, 0.5f);
}

void PlateEditor::drawButton (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& name, float size) const
{
    box (g, r.getX(), r.getY(), r.getWidth(), r.getHeight(), 0.7f);
    box (g, r.getX() + 1.5f, r.getY() + 1.5f, r.getWidth() - 3, r.getHeight() - 3,
         r.contains (mouse) && mouseIsDown ? 0.4f : 0.13f);
    text (g, r.getCentreX(), r.getY() + (r.getHeight() - size) / 2 - 1, name, size, 0.95f, 0.5f);
}

void PlateEditor::drawAbout (juce::Graphics& g) const
{
    g.fillAll (juce::Colours::black.withAlpha (0.6f));
    box (g, aboutBox.getX(), aboutBox.getY(), aboutBox.getWidth(), aboutBox.getHeight(), 0.7f);
    box (g, aboutBox.getX() + 2, aboutBox.getY() + 2, aboutBox.getWidth() - 4, aboutBox.getHeight() - 4, 0.13f);
    const float y = aboutBox.getY();
    text (g, 450, y + 24, kPluginName, 16, 0.97f, 0.5f);
    text (g, 450, y + 50, kPluginVersion, 14, 0.7f, 0.5f);
    text (g, 450, y + 92, "Converted to JSFX with AI (Claude Sonnet 5.6) from KN's", 15, 0.9f, 0.5f);
    text (g, 450, y + 112, "version in JS following Jon Dattorro's paper: Effect Design Part 1.", 15, 0.9f, 0.5f);
    text (g, 450, y + 142, "(Journal of Audio Eng. Soc., Vol. 45, No 9, 1997 September)", 15, 0.9f, 0.5f);
    text (g, 450, y + 172, "Provided as is, without warranty.", 14, 0.7f, 0.5f);
    drawButton (g, closeButton, "Close", 15);
}

void PlateEditor::resized()
{
    scale = juce::jmin ((float) getWidth() / 900.0f, (float) getHeight() / 570.0f);
    offX = ((float) getWidth() - 900.0f * scale) / 2.0f;
    offY = ((float) getHeight() - 570.0f * scale) / 2.0f;
    proc.apvts.state.setProperty ("width", getWidth(), nullptr);
}

void PlateEditor::paint (juce::Graphics& g)
{
    light = flag ("light", false);
    g.fillAll (ink (0.13f));
    g.addTransform (juce::AffineTransform::scale (scale).translated (offX, offY));

    box (g, 782, 12, 1, 546, 0.3f);
    text (g, 30, 6, "DATTORRO PLATE", 28, 0.97f, 0.0f, true);

    drawSpectrum (g);
    drawRangeSlider (g, inHpf, inLpf, specT, -1);
    drawRangeSlider (g, tankHpf, tankLpf, specMid, 0);
    drawRangeSlider (g, outHpf, outLpf, specT + specH, 1);
    drawHandleLabels (g, inHpf, inLpf, specT + 3);
    drawHandleLabels (g, tankHpf, tankLpf, specMid + 15);
    drawHandleLabels (g, outHpf, outLpf, specT + specH + 22);
    drawSideLabel (g, "Input", inHpf, inLpf, specT, -1);
    drawSideLabel (g, "Tank", tankHpf, tankLpf, specMid + 3, -1);
    drawSideLabel (g, "Output", outHpf, outLpf, specT + specH, 1);

    const bool synced = proc.apvts.getRawParameterValue ("sync")->load() > 0.5f;
    drawKnob (g, inDiff1, 90, 390, 30, "Input diff 1");
    drawKnob (g, inDiff2, 200, 390, 30, "Input diff 2");
    drawKnob (g, decay, 395, 388, 52, "Decay");
    drawKnob (g, decDiff1, 590, 390, 30, "Tank diff 1");
    drawKnob (g, decDiff2, 700, 390, 30, "Tank diff 2");
    drawKnob (g, synced ? note : preDelay, 145, 503, 22, "Pre-delay");
    drawTickBox (g, 185, 495, "Sync", synced);
    drawTickBox (g, 560, 14, "Spectrum", flag ("spectrum", true));
    drawTickBox (g, 690, 14, "Light", light);
    drawLink (g, 145, 390, flag ("linkIn", false));
    drawLink (g, 645, 390, flag ("linkTank", false));
    drawKnob (g, excRate, 330, 503, 22, "Exc. rate");
    drawKnob (g, excDepth, 460, 503, 22, "Exc. depth");

    drawFader (g, wet, 808, "Wet");
    drawFader (g, dry, 866, "Dry");
    for (auto [db, name] : { std::pair (6.0f, "+6"), std::pair (0.0f, "0"), std::pair (-6.0f, "-6"),
                             std::pair (-12.0f, "-12"), std::pair (-24.0f, "-24"), std::pair (-36.0f, "-36"),
                             std::pair (-48.0f, "-48") })
    {
        const float y = faderTop + (1.0f - toNorm (wet, db)) * faderLen;
        box (g, 826, y, 14, 1, 0.35f);
        text (g, 833, y + 2, name, 12, 0.5f, 0.5f);
    }
    text (g, 837, 540, "dB", 13, 0.5f, 0.5f);

    drawButton (g, panicButton, "Panic!!", 16);
    drawButton (g, aboutButton, "About", 15);

    if (aboutOpen)
        drawAbout (g);
}

//==============================================================================
// Input

juce::Point<float> PlateEditor::toCanvas (juce::Point<float> p) const
{
    return { (p.x - offX) / scale, (p.y - offY) / scale };
}

void PlateEditor::mouseMove (const juce::MouseEvent& e) { mouse = toCanvas (e.position); }

void PlateEditor::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown() || e.mods.isPopupMenu())
        return;
    mouse = lastMouse = toCanvas (e.position);
    mouseIsDown = true;
    const float mx = mouse.x, my = mouse.y;

    if (aboutOpen)
    {
        if (closeButton.contains (mouse) || ! aboutBox.contains (mouse))
            aboutOpen = false;
        repaint();
        return;
    }

    // Range sliders: the nearer handle jumps to the pointer
    struct Track { int lo, hi; float edge; int dir; };
    for (auto t : { Track { inHpf, inLpf, specT, -1 }, Track { tankHpf, tankLpf, specMid, 0 },
                    Track { outHpf, outLpf, specT + specH, 1 } })
    {
        const float d = (my - t.edge) * (float) t.dir;
        if (mx < plotL - 10 || mx > plotR + 10 || (t.dir == 0 ? std::abs (my - t.edge) > 13 : (d < -2 || d > 22)))
            continue;
        const float lo = toNorm (t.lo, get (t.lo)), hi = toNorm (t.hi, get (t.hi));
        const float pos = juce::jlimit (0.0f, 1.0f, (mx - plotL) / plotW);
        const float dl = std::abs (pos - lo), dh = std::abs (pos - hi);
        const int pick = dl < dh ? t.lo : dl > dh ? t.hi : pos < lo ? t.lo : pos > hi ? t.hi : pos > 0.5f ? t.lo : t.hi;
        grab (pick, pos);
        setParam (pick, fromNorm (pick, pick == t.lo ? juce::jmin (pos, hi) : juce::jmax (pos, lo)));
        repaint();
        return;
    }

    const bool synced = proc.apvts.getRawParameterValue ("sync")->load() > 0.5f;
    for (auto [id, spot] : { std::pair (int (inDiff1), KnobSpot { 90, 390, 30 }), std::pair (int (inDiff2), KnobSpot { 200, 390, 30 }),
                             std::pair (int (decay), KnobSpot { 395, 388, 52 }), std::pair (int (decDiff1), KnobSpot { 590, 390, 30 }),
                             std::pair (int (decDiff2), KnobSpot { 700, 390, 30 }), std::pair (int (synced ? note : preDelay), KnobSpot { 145, 503, 22 }),
                             std::pair (int (excRate), KnobSpot { 330, 503, 22 }), std::pair (int (excDepth), KnobSpot { 460, 503, 22 }) })
    {
        if (mouse.getDistanceFrom ({ spot.x, spot.y }) <= spot.r + 6)
        {
            grab (id, toNorm (id, get (id)));
            repaint();
            return;
        }
    }

    auto onTick = [&] (float x, float y) { return mx >= x - 4 && mx <= x + 90 && my >= y - 4 && my <= y + 20; };
    auto onLink = [&] (float x, float y) { return std::abs (mx - x) <= 18 && std::abs (my - y) <= 14; };
    auto toggleLink = [this] (const char* name, int leader)
    {
        const bool on = ! flag (name, false);
        setFlag (name, on);
        if (on)
        {
            grab (leader, 0.0f);
            setParam (leader, get (leader));
            release();
        }
    };

    if (onTick (185, 495))       toggleBool ("sync");
    else if (onTick (560, 14))   setFlag ("spectrum", ! flag ("spectrum", true));
    else if (onTick (690, 14))   setFlag ("light", ! flag ("light", false));
    else if (onLink (145, 390))  toggleLink ("linkIn", inDiff1);
    else if (onLink (645, 390))  toggleLink ("linkTank", decDiff1);
    else if (panicButton.contains (mouse))
    {
        proc.panicRequest = true;
        std::fill_n (dispIn, points, -120.0f);
        std::fill_n (dispTank, points, -120.0f);
    }
    else if (aboutButton.contains (mouse))
    {
        aboutOpen = true;
        grabKeyboardFocus();
    }
    else
    {
        for (auto [id, cx] : { std::pair (int (wet), 808.0f), std::pair (int (dry), 866.0f) })
            if (std::abs (mx - cx) <= 18 && my >= faderTop - 8 && my <= faderTop + faderLen + 8)
            {
                const float k = juce::jlimit (0.0f, 1.0f, (faderTop + faderLen - my) / faderLen);
                grab (id, k);
                setParam (id, fromNorm (id, k));
            }
    }
    repaint();
}

void PlateEditor::mouseDrag (const juce::MouseEvent& e)
{
    mouse = toCanvas (e.position);
    const auto delta = mouse - lastMouse;
    lastMouse = mouse;
    if (active == none || delta.isOrigin())
        return;

    const bool range = (active >= inHpf && active <= tankLpf) || active >= outHpf;
    const float dist = range ? delta.x / plotW : -delta.y / ((active == wet || active == dry) ? faderLen : 200.0f);
    if (juce::exactlyEqual (dist, 0.0f))
        return;
    dragNorm = juce::jlimit (0.0f, 1.0f, dragNorm + dist * (e.mods.isShiftDown() ? 0.1f : 1.0f));

    float k = dragNorm;
    if (range)   // a handle stops at its partner
    {
        const bool isLow = active == inHpf || active == tankHpf || active == outHpf;
        const int other = active == inHpf ? inLpf : active == inLpf ? inHpf : active == tankHpf ? tankLpf
                        : active == tankLpf ? tankHpf : active == outHpf ? outLpf : outHpf;
        const float limit = toNorm (other, get (other));
        k = isLow ? juce::jmin (k, limit) : juce::jmax (k, limit);
    }
    setParam (active, fromNorm (active, k));
    repaint();
}

void PlateEditor::mouseUp (const juce::MouseEvent&)
{
    mouseIsDown = false;
    release();
    repaint();
}

void PlateEditor::mouseDoubleClick (const juce::MouseEvent&)
{
    if (active != none)
    {
        const int id = active;
        setParam (id, defaultOf (id));
        release();
        repaint();
    }
}

bool PlateEditor::keyPressed (const juce::KeyPress& k)
{
    if (aboutOpen && k == juce::KeyPress::escapeKey)
    {
        aboutOpen = false;
        repaint();
        return true;
    }
    return false;
}
