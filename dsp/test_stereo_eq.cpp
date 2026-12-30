#include "stereo_eq.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
using namespace bomp;

static double response(StereoEq& e, double f) {
    e.reset();
    const double fs=e.settings().sampleRate;
    double in=0,out=0;
    for(int i=0;i<int(fs);++i) {
        int32_t l=int32_t(std::lround(200000*std::sin(6.283185307179586*f*i/fs))),r=0;
        const int32_t orig=l;
        e.processFrame(l,r);
        assert(r==0);
        if(i>fs/2){in+=double(orig)*orig;out+=double(l)*l;}
    }
    return 10*std::log10(out/in);
}
int main(){
    StereoEq e; EqSettings v;
    int32_t l=-8388608,r=8388607;
    e.processFrame(l,r);assert(l==-8388608 && r==8388607);
    v.bypass=false;assert(e.configure(v));
    l=1234567;r=-2345678;e.processFrame(l,r);assert(l==1234567&&r==-2345678);
    // Exact 24-bit saturation, incl. non-finite.
    assert(StereoEq::sat24(9e7f)==8388607);
    assert(StereoEq::sat24(-9e7f)==-8388608);
    assert(StereoEq::sat24(std::numeric_limits<float>::quiet_NaN())==0);
    v.lowDb=6;assert(e.configure(v));
    double low=response(e,25),high=response(e,12000);
    assert(low-high>5.5 && low-high<6.2);
    v.lowDb=0;v.midDb=6;assert(e.configure(v));
    assert(response(e,1000)-response(e,30)>5.5);
    v.midDb=0;v.highDb=-6;assert(e.configure(v));
    assert(response(e,100)-response(e,18000)>5.8);
    v.lowDb=12;v.midDb=12;v.highDb=12;assert(e.configure(v));
    assert(e.preamp()<0.017f && e.preamp()>0.015f);
    l=100000;r=0;e.processFrame(l,r);
    for(int i=0;i<96000;++i){l=0;r=0;e.processFrame(l,r);assert(r==0);}
    assert(std::abs(l)<=1);
    auto invalid=v;invalid.midHz=std::numeric_limits<float>::quiet_NaN();
    assert(!e.configure(invalid));assert(e.settings().midHz==v.midHz);
    invalid=v;invalid.highDb=13;assert(!e.configure(invalid));
    v.sampleRate=48000;assert(e.configure(v));
    v.sampleRate=32000;assert(e.configure(v));
    v.bypass=true;assert(e.configure(v));l=-7654321;r=7654321;
    e.processFrame(l,r);assert(l==-7654321&&r==7654321);
    std::puts("PASS: bypass, flat, stereo isolation, shelves/peak, impulse decay, headroom, saturation, config");
}
