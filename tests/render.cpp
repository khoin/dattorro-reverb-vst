// Renders raw float32 stereo through the DSP core, for comparison with the JSFX.
// usage: render sampleRate blockSize in.f32 out.f32 changeAtBlock
#include "../Source/Dsp.h"
#include <cstdio>
#include <cstdlib>
#include <memory>

int main (int argc, char** argv)
{
    if (argc < 6) return 1;
    const double sr = atof (argv[1]);
    const int block = atoi (argv[2]), change = atoi (argv[5]);
    FILE* f = fopen (argv[3], "rb");
    std::vector<float> data;
    for (float x; fread (&x, 4, 1, f) == 1;) data.push_back (x);
    fclose (f);
    const size_t n = data.size() / 2;
    std::vector<double> l (n), r (n);
    for (size_t i = 0; i < n; ++i) { l[i] = data[i]; r[i] = data[n + i]; }

    plate::Reverb rv;
    rv.prepare (sr);
    plate::Params p;
    auto scope = std::make_unique<plate::Scope>();
    for (size_t o = 0, b = 0; o < n; o += (size_t) block, ++b)
    {
        if (change > 0 && (int) b == change)
        {
            p.sync = true; p.note = 7; p.bpm = 137; p.decay = 0.85;
            p.inHpf = 200; p.inLpf = 6000; p.tankHpf = 150; p.tankLpf = 3000;
            p.outHpf = 300; p.outLpf = 9000; p.inDiff1 = 0.5; p.decDiff2 = 0.65;
            p.excRate = 1.3; p.excDepth = 1.6; p.wetDb = -3; p.dryDb = -60;
        }
        if (change > 0 && (int) b == 2 * change)
        {
            p.sync = false; p.preDelayMs = 33.3; p.outHpf = 20; p.tankLpf = 20000;
        }
        rv.setParams (p);
        const int m = (int) std::min ((size_t) block, n - o);
        rv.process (&l[o], &r[o], &l[o], &r[o], m, scope.get());
    }
    f = fopen (argv[4], "wb");
    fwrite (l.data(), 8, n, f);
    fwrite (r.data(), 8, n, f);
    fclose (f);
}
