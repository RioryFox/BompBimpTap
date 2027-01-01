#include "tone_measurement.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

using namespace bomp;

static constexpr double pi = 3.14159265358979323846;
static bool near(double a, double b, double error) { return std::abs(a-b) <= error; }
static std::vector<float> signal(double fs, double f, std::size_t n,
                                  double a, double dc=0, double h2=0,
                                  double other=0) {
    std::vector<float> x(n);
    for (std::size_t i=0; i<n; ++i) {
        const double t=2*pi*double(i)/fs;
        x[i]=float(dc + a*std::sin(f*t+0.37) + h2*std::cos(2*f*t-0.21)
                   + other*std::sin(1.37*f*t));
    }
    return x;
}
int main() {
    ToneConfig cfg;
    cfg.sampleRateHz=96000; cfg.toneHz=1000;
    auto x=signal(cfg.sampleRateHz,cfg.toneHz,4096,0.2,0.12,0.002);
    auto m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok);
    assert(near(m.dc,0.12,1e-6));
    assert(near(m.fundamentalPeak,0.2,1e-6));
    assert(m.thdAvailable && m.harmonicsUsed==5);
    assert(near(m.thdRatio,0.01,1e-6));
    assert(m.residualSnrDb>90);

    // Non-bin-centred frequency, nonzero DC and harmonic phase.
    cfg.sampleRateHz=48000; cfg.toneHz=743.7;
    x=signal(cfg.sampleRateHz,cfg.toneHz,1021,0.15,-0.13,0.003);
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok && near(m.fundamentalPeak,0.15,1e-6));
    assert(near(m.thdRatio,0.02,1e-6));

    // The sample count must be long enough at the low end; 4096 at 96k is not.
    cfg.sampleRateHz=96000; cfg.toneHz=20;
    assert(requiredToneSamples(cfg)==38400);
    x=signal(cfg.sampleRateHz,cfg.toneHz,4096,0.2);
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::too_short);
    x=signal(cfg.sampleRateHz,cfg.toneHz,requiredToneSamples(cfg),0.2,0.2,0.002);
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok && near(m.fundamentalPeak,0.2,1e-6));
    assert(near(m.thdRatio,0.01,1e-6));

    // Raw rails test before Hann (even samples with zero window weight).
    x.front()=1.0f; x.back()=-1.0f;
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::clipped && m.clippedSamples==2);
    assert(!m.thdAvailable);

    // Normalized unipolar ADC input has different clipping rails and DC bias.
    cfg.toneHz=1000; cfg.lowClip=0.005; cfg.highClip=0.995;
    x=signal(cfg.sampleRateHz,cfg.toneHz,2048,0.1,0.373,0.001);
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok && near(m.dc,0.373,1e-6));
    assert(near(m.fundamentalPeak,0.1,1e-6));
    x.front()=0.f;
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::clipped);
    x.front()=std::numeric_limits<float>::quiet_NaN();
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::invalid_sample);

    cfg.lowClip=-0.995; cfg.highClip=0.995;
    x=signal(cfg.sampleRateHz,cfg.toneHz,2048,0.0,0.1);
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::too_quiet);
    x=signal(cfg.sampleRateHz,cfg.toneHz,2048,0.1,0,0,0.09);
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::low_snr);

    // THD cannot be estimated beyond the trusted passband.
    cfg.sampleRateHz=48000; cfg.toneHz=19000;
    x=signal(cfg.sampleRateHz,cfg.toneHz,2048,0.1);
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok && m.harmonicsUsed==1 && !m.thdAvailable);
    assert(near(m.fundamentalPeak,0.1,1e-6));

    cfg.toneHz=10000;
    x=signal(cfg.sampleRateHz,cfg.toneHz,2048,0.1,0,0.001);
    m=measureTone(x.data(),x.size(),cfg);
    assert(m.status==ToneStatus::ok && m.harmonicsUsed==2 && m.thdAvailable);
    assert(near(m.thdRatio,0.01,1e-6));
    std::vector<float> oversized(262145);
    assert(measureTone(oversized.data(),oversized.size(),cfg).status==ToneStatus::too_long);

    cfg.toneHz=24000;
    assert(requiredToneSamples(cfg)==0);
    assert(measureTone(x.data(),x.size(),cfg).status==ToneStatus::invalid_config);
    cfg.toneHz=1000;
    assert(measureTone(nullptr,2048,cfg).status==ToneStatus::invalid_sample);
    cfg.harmonics=0;
    assert(requiredToneSamples(cfg)==0);
    cfg.harmonics=5; cfg.highClip=cfg.lowClip;
    assert(requiredToneSamples(cfg)==0);
    cfg.highClip=0.995; cfg.minCycles=0;
    assert(requiredToneSamples(cfg)==0);
    cfg.minCycles=8; cfg.toneHz=0.001;
    assert(requiredToneSamples(cfg)==0);

    std::cout << "tone measurement: all synthetic checks PASS\n";
}
