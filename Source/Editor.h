#pragma once
#include <juce_dsp/juce_dsp.h>
#include "Processor.h"

// The whole UI is one component drawn on a 900 x 570 design canvas, then scaled.
class PlateEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit PlateEditor (PlateProcessor&);
    ~PlateEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    enum Id { none = -1, preDelay, inHpf, inLpf, tankHpf, tankLpf, decay, inDiff1, inDiff2, decDiff1,
              decDiff2, excRate, excDepth, wet, dry, note, outHpf, outLpf, numIds };
    static constexpr int points = 365;

    void timerCallback() override;
    void analyse (const std::atomic<float>* ring, float* disp, float fall);

    juce::RangedAudioParameter& param (int id) const;
    float get (int id) const;
    float toNorm (int id, float v) const;
    float fromNorm (int id, float k) const;
    float defaultOf (int id) const;
    int partnerOf (int id) const;
    void setParam (int id, float v);
    void write (int id, float v);
    void grab (int id, float startNorm);
    void release();
    bool flag (const char* name, bool def) const;
    void setFlag (const char* name, bool v);
    void toggleBool (const char* paramId);
    float preDelayMsNow() const;

    juce::Colour ink (float g) const;
    void box (juce::Graphics&, float x, float y, float w, float h, float g) const;
    void text (juce::Graphics&, float x, float y, const juce::String&, float size, float g,
               float align = 0.0f, bool bold = false) const;
    void line (juce::Graphics&, float ax, float ay, float bx, float by, float width) const;
    void triangle (juce::Graphics&, float x, float tip, float side, float dir) const;

    void drawSpectrum (juce::Graphics&);
    void drawRangeSlider (juce::Graphics&, int lo, int hi, float edge, int dir) const;
    void drawHandleLabels (juce::Graphics&, int lo, int hi, float y) const;
    void drawSideLabel (juce::Graphics&, const juce::String&, int lo, int hi, float edge, int dir) const;
    void drawKnob (juce::Graphics&, int id, float cx, float cy, float r, const juce::String& name) const;
    void drawTickBox (juce::Graphics&, float x, float y, const juce::String& name, bool on) const;
    void drawLink (juce::Graphics&, float cx, float cy, bool on) const;
    void drawFader (juce::Graphics&, int id, float cx, const juce::String& name) const;
    void drawButton (juce::Graphics&, juce::Rectangle<float>, const juce::String&, float size) const;
    void drawAbout (juce::Graphics&) const;

    juce::Point<float> toCanvas (juce::Point<float>) const;

    PlateProcessor& proc;
    float scale = 1.0f, offX = 0.0f, offY = 0.0f;
    bool light = false, aboutOpen = false, mouseIsDown = false;
    juce::Point<float> mouse, lastMouse;
    int active = none, gesturePartner = none;
    float dragNorm = 0.0f;

    juce::dsp::FFT fft { 13 };
    std::vector<float> fftData, window;
    float dispIn[points], dispTank[points];
    double lastFrame = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlateEditor)
};
