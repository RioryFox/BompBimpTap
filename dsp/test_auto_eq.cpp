#include "auto_eq.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
using namespace bomp;

struct Fixture {
    ResponsePoint left[13]{}, right[13]{}, mic[13]{}, target[13]{};
    AcquisitionMeta acquisition{};
    CalibrationProfile cal{};
    SpeakerProfile l{},r{};
    FitQuality quality{};
    FitOptions options{};
    Fixture(bool common=true, int band=2, double fs=96000) {
        acquisition.sampleRateHz=fs;acquisition.analogLowHz=125;acquisition.analogHighHz=8000;
        acquisition.fixedGain=true;acquisition.agcOff=true;acquisition.gainDb=40;
        acquisition.bandEvidence=ProfileEvidence::synthetic;acquisition.chainId="synthetic";acquisition.bandSource="fixture";
        EqSettings ideal;ideal.sampleRate=float(fs);ideal.bypass=false;
        if(band==0) ideal.lowDb=-4; else if(band==1) ideal.midDb=-4; else ideal.highDb=-4;
        StereoEq eq;assert(eq.configure(ideal));double ref=0;assert(eq.magnitudeDb(500,ref));
        for(int i=0;i<13;++i) {
            double f=125*std::pow(2.,i/2.);
            double d=0;assert(eq.magnitudeDb(f,d));
            left[i]={f,-(d-ref),0.002,true};
            right[i]={f,common?-(d-ref):0.,0.002,true};
            mic[i]={f,0,0.001,true};target[i]={f,0,0.001,true};
        }
        cal.id="cal";cal.acquisition=acquisition;cal.response=curve(mic);
        l.id="left";l.speakerId="speaker-L";l.geometryId="fixture";l.calibrationId=cal.id;
        l.channel=SpeakerChannel::left;l.acquisition=acquisition;l.referenceHz=500;
        l.rawResponse=curve(left);l.targetResponse=curve(target);
        r=l;r.id="right";r.speakerId="speaker-R";r.channel=SpeakerChannel::right;r.rawResponse=curve(right);
        quality.evidence=ProfileEvidence::synthetic;quality.source="fixture";
        quality.measurementsValid=true;quality.linearityVerified=true;quality.unclipped=true;
        options.lowHz=125;options.highHz=8000;
    }
    static ResponseCurve curve(const ResponsePoint* p) {
        ResponseCurve c;c.points=p;c.count=13;c.evidence=ProfileEvidence::synthetic;c.source="fixture";return c;
    }
    FitResult fit(ProfileUse use=ProfileUse::synthetic_test) {
        return fitSharedCut(l,cal,quality,r,cal,quality,options,use);
    }
};
static void magnitudeTest() {
    EqSettings cfg;cfg.bypass=false;cfg.highDb=-6;
    StereoEq eq;assert(eq.configure(cfg));double gain=0;
    assert(eq.magnitudeDb(12000,gain));
    // Compare actual quantized/filter implementation against a steady tone.
    double input2=0,output2=0;
    for(int i=0;i<9600;++i){
        int32_t x=static_cast<int32_t>(1000000.*std::sin(6.283185307179586*12000.*i/96000.)), y=x;
        int32_t orig=x;eq.processFrame(x,y);
        if(i>=4800){input2+=double(orig)*orig;output2+=double(x)*x;}
    }
    assert(std::fabs(gain-10*std::log10(output2/input2))<.001);
    assert(!eq.magnitudeDb(48000,gain));
    cfg.bypass=true;assert(eq.configure(cfg));assert(eq.magnitudeDb(12000,gain)&&gain==0);
}
int main() {
    magnitudeTest();
    for(int band=0;band<3;++band){
        Fixture f(true,band);
        auto result=f.fit();assert(result.status==FitStatus::proposed && !result.settings.bypass);
        assert(result.settings.lowDb<=0 && result.settings.midDb<=0 && result.settings.highDb<=0);
        assert(result.leftGuaranteedMseImprovement>0 && result.rightGuaranteedMseImprovement>0);
        assert(result.settings.lowDb>=-6 && result.settings.midDb>=-6 && result.settings.highDb>=-6);
    }
    Fixture at48(true,2,48000);assert(at48.fit().status==FitStatus::proposed && at48.fit().settings.sampleRate==48000);
    Fixture one(false);
    assert(one.fit().status==FitStatus::no_shared_improvement && one.fit().settings.bypass);
    Fixture f;
    assert(f.fit(ProfileUse::field_analysis).status!=FitStatus::proposed);
    f.quality.unclipped=false;assert(f.fit().status==FitStatus::invalid_evidence);f.quality.unclipped=true;
    f.quality.linearityVerified=false;assert(f.fit().status==FitStatus::invalid_evidence);f.quality.linearityVerified=true;
    f.r.referenceHz=1000;assert(f.fit().status==FitStatus::incompatible);f.r.referenceHz=500;
    f.r.channel=SpeakerChannel::left;assert(f.fit().status==FitStatus::incompatible);f.r.channel=SpeakerChannel::right;
    f.right[4].valid=false;assert(f.fit().status!=FitStatus::proposed);f.right[4].valid=true;
    f.right[4].uncertaintyDb=100;assert(f.fit().status!=FitStatus::proposed);f.right[4].uncertaintyDb=.002;
    f.right[4].db=std::numeric_limits<double>::quiet_NaN();assert(f.fit().status!=FitStatus::proposed);
    Fixture shortGrid; shortGrid.l.rawResponse.count=4;assert(shortGrid.fit().status!=FitStatus::proposed);
    Fixture flat;for(auto& p:flat.left)p.db=0;for(auto& p:flat.right)p.db=0;assert(flat.fit().status==FitStatus::no_shared_improvement);
    Fixture rateMismatch;rateMismatch.r.acquisition.sampleRateHz=48000;assert(rateMismatch.fit().status==FitStatus::incompatible);
    Fixture bandUnknown;bandUnknown.cal.acquisition.bandEvidence=ProfileEvidence::none;assert(bandUnknown.fit().status!=FitStatus::proposed);
    Fixture badRange;badRange.options.highHz=9000;assert(badRange.fit().status!=FitStatus::proposed);
    Fixture badSettings;badSettings.options.maxCutDb=7;assert(badSettings.fit().status==FitStatus::invalid_input);
    std::cout<<"auto_eq: all synthetic checks PASS\n";
}
