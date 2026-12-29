// Dattorro plate reverb, DSP core. Plain C++17, no framework dependencies.
// Ported from a public-domain AudioWorklet implementation (DattorroReverb) by way
// of the JSFX version. Reverb DSP design: Jon Dattorro. This port was made with an LLM.
//
// PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace plate
{
struct Params
{
    double preDelayMs = 0.0;
    double inHpf = 20.0, inLpf = 20000.0;
    double tankHpf = 20.0, tankLpf = 20000.0;
    double outHpf = 20.0, outLpf = 20000.0;
    double decay = 0.5;
    double inDiff1 = 0.75, inDiff2 = 0.625;
    double decDiff1 = 0.7, decDiff2 = 0.5;
    double excRate = 0.5, excDepth = 0.7;   // Hz, ms
    double wetDb = -10.46, dryDb = -4.44;   // -60 = off
    bool sync = false;
    int note = 5;
    double bpm = 120.0;
};

inline double noteBeats (int i)
{
    static const double b[] = { 0.125, 1.0 / 6, 0.25, 1.0 / 3, 0.375, 0.5, 2.0 / 3, 0.75, 1.0, 1.5, 2.0 };
    return b[std::clamp (i, 0, 10)];
}

// Signals for the spectrum display: written by the audio thread, read by the UI.
struct Scope
{
    static constexpr int size = 8192;
    std::atomic<float> in[size] {}, tank[size] {};
    std::atomic<int> pos { 0 };

    void push (float a, float b) noexcept
    {
        const int p = pos.load (std::memory_order_relaxed);
        in[p].store (a, std::memory_order_relaxed);
        tank[p].store (b, std::memory_order_relaxed);
        pos.store ((p + 1) % size, std::memory_order_relaxed);
    }

    void clear() noexcept
    {
        for (int i = 0; i < size; ++i)
        {
            in[i].store (0.0f, std::memory_order_relaxed);
            tank[i].store (0.0f, std::memory_order_relaxed);
        }
    }
};

class Reverb
{
public:
    // Allocates. Not to be called while processing.
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        static const double times[12] = { 0.004771345, 0.003595309, 0.012734787, 0.009307483,
                                          0.022579886, 0.149625349, 0.060481839, 0.1249958,
                                          0.030509727, 0.141695508, 0.089244313, 0.106280031 };
        static const double tapTimes[14] = { 0.008937872, 0.099929438, 0.064278754, 0.067067639,
                                             0.066866033, 0.006283391, 0.035818689, 0.011861161,
                                             0.121870905, 0.041262054, 0.08981553, 0.070931756,
                                             0.011256342, 0.004065724 };
        for (int i = 0; i < 12; ++i)  d[i].init ((int) std::floor (times[i] * sr + 0.5));
        for (int i = 0; i < 14; ++i)  tap[i] = (int) std::floor (tapTimes[i] * sr + 0.5);
        pre.assign ((size_t) (4 * sr), 0.0);
        smooth = 1.0 - std::exp (-1.0 / (0.02 * sr));
        smoothDepth = 1.0 - std::exp (-1.0 / (0.1 * sr));
        fadeStep = 1.0 / (0.03 * sr);
        preW = 0;
        reset();
    }

    // Empties the pre-delay, the tank and every filter. Does not allocate.
    void reset() noexcept
    {
        std::fill (pre.begin(), pre.end(), 0.0);
        for (auto& line : d)  line.clear();
        inLpS = inHpS = 0;
        for (int i = 0; i < 2; ++i)  tankLpS[i] = tankHpS[i] = outLpS[i] = outHpS[i] = 0;
        excPhase = 0;
        primed = false;
    }

    // Call once per block, before process().
    void setParams (const Params& p) noexcept
    {
        const double bpm = p.bpm > 0 ? p.bpm : 120.0;
        const double preMs = p.sync ? noteBeats (p.note) * 60000.0 / bpm : p.preDelayMs;
        tPre = std::min ((int) std::floor (preMs * sr / 1000.0 + 0.5), (int) pre.size() - 1);

        t.inHpf = onePole (p.inHpf);      t.inLpf = onePole (p.inLpf);
        t.tankHpf = onePole (p.tankHpf);  t.tankLpf = onePole (p.tankLpf);
        t.outHpf = onePole (p.outHpf);    t.outLpf = onePole (p.outLpf);
        t.inHpfOn = p.inHpf > 20.5;       t.inLpfOn = p.inLpf < 19999.5;
        t.tankHpfOn = p.tankHpf > 20.5;   t.tankLpfOn = p.tankLpf < 19999.5;
        t.outHpfOn = p.outHpf > 20.5;     t.outLpfOn = p.outLpf < 19999.5;
        t.decay = p.decay;
        t.inDiff1 = std::min (p.inDiff1, 0.998);    t.inDiff2 = std::min (p.inDiff2, 0.998);
        t.decDiff1 = std::min (p.decDiff1, 0.998);  t.decDiff2 = std::min (p.decDiff2, 0.998);
        t.excInc = p.excRate / sr;
        t.excDepth = p.excDepth * sr / 1000.0;
        t.wet = p.wetDb > -60.0 ? std::pow (10.0, p.wetDb / 20.0) * 0.6 : 0.0;
        t.dry = p.dryDb > -60.0 ? std::pow (10.0, p.dryDb / 20.0) : 0.0;
        preDelayMsNow = std::min (tPre / sr * 1000.0, 4000.0);
    }

    double preDelayMsInUse() const noexcept { return preDelayMsNow; }

    // In-place processing is allowed (inL == outL and so on).
    template <typename Sample>
    void process (const Sample* inL, const Sample* inR, Sample* outL, Sample* outR, int n, Scope* scope) noexcept
    {
        if (! primed)
        {
            c = t;
            preCur = preNew = tPre;
            preFade = 1;
            primed = true;
        }

        const int preSize = (int) pre.size();

        for (int s = 0; s < n; ++s)
        {
            const double l = inL[s], r = inR[s];
            glide();

            if (preFade >= 1 && tPre != preCur)
            {
                preNew = tPre;
                preFade = 0;
            }

            const double mono = (l + r) * 0.5;
            pre[(size_t) preW] = mono;
            const double a = pre[(size_t) ((preW - preCur + preSize) % preSize)];
            const double b = pre[(size_t) ((preW - preNew + preSize) % preSize)];
            double x = a + (b - a) * preFade;
            preFade = std::min (preFade + fadeStep, 1.0);
            if (preFade >= 1)
                preCur = preNew;

            x = lowPass (x, inLpS, c.inLpf, c.inLpfOn);
            x = highPass (x, inHpS, c.inHpf, c.inHpfOn);

            // Input diffusers
            double v = d[0].write (x - c.inDiff1 * d[0].read());
            v = d[1].write (c.inDiff1 * (v - d[1].read()) + d[0].read());
            v = d[2].write (c.inDiff1 * v + d[1].read() - c.inDiff2 * d[2].read());
            v = d[3].write (c.inDiff2 * (v - d[3].read()) + d[2].read());
            const double split = c.inDiff2 * v + d[3].read();

            // Modulation (constants kept from the original)
            const double exc1 = c.excDepth * (1 + std::cos (excPhase * 6.2800));
            const double exc2 = c.excDepth * (1 + std::sin (excPhase * 6.2847));

            // Left tank
            double temp = d[4].write (split + c.decay * d[11].read() + c.decDiff1 * d[4].readCubic (exc1));
            d[5].write (d[4].readCubic (exc1) - c.decDiff1 * temp);
            x = lowPass (d[5].read(), tankLpS[0], c.tankLpf, c.tankLpfOn);
            x = highPass (x, tankHpS[0], c.tankHpf, c.tankHpfOn);
            temp = d[6].write (c.decay * x - c.decDiff2 * d[6].read());
            d[7].write (d[6].read() + c.decDiff2 * temp);

            // Right tank
            temp = d[8].write (split + c.decay * d[7].read() + c.decDiff1 * d[8].readCubic (exc2));
            d[9].write (d[8].readCubic (exc2) - c.decDiff1 * temp);
            x = lowPass (d[9].read(), tankLpS[1], c.tankLpf, c.tankLpfOn);
            x = highPass (x, tankHpS[1], c.tankHpf, c.tankHpfOn);
            temp = d[10].write (c.decay * x - c.decDiff2 * d[10].read());
            d[11].write (d[10].read() + c.decDiff2 * temp);

            // Output taps
            double wl = d[9].at (tap[0]) + d[9].at (tap[1]) - d[10].at (tap[2]) + d[11].at (tap[3])
                      - d[5].at (tap[4]) - d[6].at (tap[5]) - d[7].at (tap[6]);
            double wr = d[5].at (tap[7]) + d[5].at (tap[8]) - d[6].at (tap[9]) + d[7].at (tap[10])
                      - d[9].at (tap[11]) - d[10].at (tap[12]) - d[11].at (tap[13]);

            wl = lowPass (wl, outLpS[0], c.outLpf, c.outLpfOn);
            wl = highPass (wl, outHpS[0], c.outHpf, c.outHpfOn);
            wr = lowPass (wr, outLpS[1], c.outLpf, c.outLpfOn);
            wr = highPass (wr, outHpS[1], c.outHpf, c.outHpfOn);

            if (scope != nullptr)
                scope->push ((float) mono, (float) ((wl + wr) * 0.3));

            outL[s] = (Sample) (l * c.dry + wl * c.wet);
            outR[s] = (Sample) (r * c.dry + wr * c.wet);

            excPhase += c.excInc;
            preW = (preW + 1) % preSize;
            for (auto& line : d)  line.advance();
        }
    }

private:
    struct Delay
    {
        std::vector<double> buf;
        int mask = 0, w = 0, r = 0;

        void init (int len)   // effective delay is len - 1 samples, as in the original
        {
            int size = 1;
            while (size < len)  size *= 2;
            buf.assign ((size_t) size, 0.0);
            mask = size - 1;
            w = len - 1;
            r = 0;
        }
        void clear() noexcept                 { std::fill (buf.begin(), buf.end(), 0.0); }
        double write (double x) noexcept      { return buf[(size_t) w] = x; }
        double read() const noexcept          { return buf[(size_t) r]; }
        double at (int i) const noexcept      { return buf[(size_t) ((r + i) & mask)]; }
        void advance() noexcept               { w = (w + 1) & mask; r = (r + 1) & mask; }

        double readCubic (double i) const noexcept
        {
            const double fl = std::floor (i), f = i - fl;
            const int p = (int) fl + r - 1 + mask + 1;
            const double x0 = buf[(size_t) (p & mask)],       x1 = buf[(size_t) ((p + 1) & mask)];
            const double x2 = buf[(size_t) ((p + 2) & mask)], x3 = buf[(size_t) ((p + 3) & mask)];
            const double a = (3 * (x1 - x2) - x0 + x3) / 2;
            const double b = 2 * x2 + x0 - (5 * x1 + x3) / 2;
            const double cc = (x2 - x0) / 2;
            return (((a * f) + b) * f + cc) * f + x1;
        }
    };

    struct Coefs
    {
        double inHpf = 0, inLpf = 0, tankHpf = 0, tankLpf = 0, outHpf = 0, outLpf = 0;
        double inHpfOn = 0, inLpfOn = 0, tankHpfOn = 0, tankLpfOn = 0, outHpfOn = 0, outLpfOn = 0;
        double decay = 0, inDiff1 = 0, inDiff2 = 0, decDiff1 = 0, decDiff2 = 0;
        double excInc = 0, excDepth = 0, wet = 0, dry = 0;
    };

    void glide() noexcept
    {
        auto g = [this] (double& cur, double target) { cur += smooth * (target - cur); };
        g (c.inHpf, t.inHpf);          g (c.inLpf, t.inLpf);
        g (c.tankHpf, t.tankHpf);      g (c.tankLpf, t.tankLpf);
        g (c.inHpfOn, t.inHpfOn);      g (c.inLpfOn, t.inLpfOn);
        g (c.tankHpfOn, t.tankHpfOn);  g (c.tankLpfOn, t.tankLpfOn);
        g (c.outHpf, t.outHpf);        g (c.outLpf, t.outLpf);
        g (c.outHpfOn, t.outHpfOn);    g (c.outLpfOn, t.outLpfOn);
        g (c.decay, t.decay);
        g (c.inDiff1, t.inDiff1);      g (c.inDiff2, t.inDiff2);
        g (c.decDiff1, t.decDiff1);    g (c.decDiff2, t.decDiff2);
        g (c.excInc, t.excInc);
        c.excDepth += smoothDepth * (t.excDepth - c.excDepth);
        g (c.wet, t.wet);              g (c.dry, t.dry);
    }

    // One-pole (bilinear) coefficient: -3 dB at the chosen frequency
    double onePole (double f) const noexcept
    {
        const double g = std::tan (3.14159265358979323846 * std::min (f, 0.49 * sr) / sr);
        return g / (1 + g);
    }

    // The filters keep running when off; "on" only fades their effect in and out.
    static double lowPass (double x, double& s, double g, double on) noexcept
    {
        const double v = (x - s) * g, low = v + s;
        s = low + v;
        return x + on * (low - x);
    }
    static double highPass (double x, double& s, double g, double on) noexcept
    {
        const double v = (x - s) * g, low = v + s;
        s = low + v;
        return x - on * low;
    }

    double sr = 48000, smooth = 0, smoothDepth = 0, fadeStep = 0, preDelayMsNow = 0;
    Delay d[12];
    int tap[14] {};
    std::vector<double> pre;
    int preW = 0, preCur = 0, preNew = 0, tPre = 0;
    double preFade = 1, excPhase = 0;
    double inLpS = 0, inHpS = 0;
    double tankLpS[2] {}, tankHpS[2] {}, outLpS[2] {}, outHpS[2] {};
    Coefs c, t;
    bool primed = false;
};
} // namespace plate
