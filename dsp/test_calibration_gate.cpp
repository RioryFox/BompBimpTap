#include "calibration_gate.hpp"
#include <cassert>
#include <vector>
#include <iostream>
using namespace bomp;
struct Fixture {
    double hz[13]{};
    ResponsePoint mic[13]{},target[13]{};
    GatePlan p{};
    StereoEq desired,actual;
    Fixture(){
        EqSettings ideal;ideal.bypass=false;ideal.highDb=-4;assert(desired.configure(ideal));
        AcquisitionMeta a;a.sampleRateHz=96000;a.analogLowHz=125;a.analogHighHz=8000;
        a.fixedGain=true;a.agcOff=true;a.gainDb=40;a.bandEvidence=ProfileEvidence::synthetic;
        a.chainId="chain";a.bandSource="fixture";
        for(int i=0;i<13;++i){hz[i]=125*std::pow(2.,i/2.);mic[i]={hz[i],0,.001,true};target[i]=mic[i];}
        auto curve=[](const ResponsePoint* pts){ResponseCurve c;c.points=pts;c.count=13;c.evidence=ProfileEvidence::synthetic;c.source="fixture";return c;};
        p.lc.id="cal";p.lc.acquisition=a;p.lc.response=curve(mic);p.rc=p.lc;
        p.left.id="L";p.left.speakerId="speaker L";p.left.geometryId="fixture geometry";p.left.calibrationId="cal";
        p.left.channel=SpeakerChannel::left;p.left.acquisition=a;p.left.referenceHz=4000;p.left.targetResponse=curve(target);
        p.right=p.left;p.right.id="R";p.right.speakerId="speaker R";p.right.channel=SpeakerChannel::right;
        p.frequencies=hz;p.count=13;p.configuration=7;p.fit.lowHz=125;p.fit.highHz=8000;
        p.peakA=.02;p.peakB=.04;p.uncertaintyDb=.002;p.abaToleranceDb=.1;
        p.anchorToleranceDb=.15;p.shapeToleranceDb=.2;p.maxThdRatio=.03;
    }
    std::vector<float> raw(const CaptureToken& t,double adjustment=0,bool clip=false){
        double d=0,ref=0, applied=0;assert(desired.magnitudeDb(t.hz,d));assert(desired.magnitudeDb(p.left.referenceHz,ref));
        if(t.phase==GatePhase::verification)assert(actual.magnitudeDb(t.hz,applied));
        const double db=-20-(d-ref)+applied+adjustment;
        const double peak=t.stimulusPeak*std::pow(10.,db/20.);
        ToneConfig cfg;cfg.toneHz=t.hz;
        std::vector<float> x(requiredToneSamples(cfg));
        for(std::size_t i=0;i<x.size();++i)x[i]=float(peak*std::sin(tone_detail::twoPi*t.hz*i/96000));
        if(clip)x[0]=1;
        return x;
    }
    bool finish(SyntheticCalibrationGate& g,CaptureToken t,double adjustment=0,bool clip=false){
        auto x=raw(t,adjustment,clip);return g.complete(t,x.data(),x.size());
    }
    ApplyToken baseline(SyntheticCalibrationGate& g,uint64_t revision=1){
        assert(g.begin(p,revision,EqSettings{},true));
        CaptureToken first=g.request();assert(sameCapture(first,g.request()));assert(finish(g,first));
        assert(!finish(g,first)); // duplicate must not consume following capture
        while(g.state()==GateState::measuring_baseline)assert(finish(g,g.request()));
        assert(g.state()==GateState::awaiting_apply);return g.proposal();
    }
    void acknowledge(SyntheticCalibrationGate& g,ApplyToken t){
        assert(actual.configure(t.settings));assert(g.acknowledge(t,actual.settings(),true));
    }
    void verification(SyntheticCalibrationGate& g,double rightOffset=0){
        while(g.state()==GateState::measuring_post){
            auto t=g.request();if(!finish(g,t,t.channel==SpeakerChannel::right?rightOffset:0))break;
        }
    }
};
int main(){
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);f.acknowledge(g,a);
     double anchor=0;assert(f.actual.magnitudeDb(f.p.left.referenceHz,anchor));assert(anchor<-.5);
     auto t=g.request();auto stale=t;stale.revision--;assert(!f.finish(g,stale));
     stale=t;stale.phase=GatePhase::baseline;assert(!f.finish(g,stale));
     stale=t;stale.channel=SpeakerChannel::right;assert(!f.finish(g,stale));
     stale=t;stale.configuration++;assert(!f.finish(g,stale));
     assert(!g.syntheticEligible());f.verification(g);assert(g.syntheticEligible());
     g.activeRevisionChanged(a.revision+1);assert(!g.syntheticEligible());}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);f.acknowledge(g,a);
     auto old=g.request();g.cancel();auto b=f.baseline(g,1000);f.acknowledge(g,b);
     assert(sameSettings(a.settings,b.settings));assert(!f.finish(g,old));assert(!g.syntheticEligible());
     f.verification(g);assert(g.syntheticEligible());g.configurationChanged(8);assert(!g.syntheticEligible());}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);f.acknowledge(g,a);
     f.verification(g,-12);assert(g.state()==GateState::rejected);}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);f.acknowledge(g,a);
     // Reference-only level fault, stable during post A-B-A. The level gate
     // rejects it even if other measured points match the predicted response.
     while(g.state()==GateState::measuring_post){
        auto t=g.request();if(!f.finish(g,t,t.channel==SpeakerChannel::right&&t.hz==f.p.right.referenceHz?-12:0))break;
     }assert(g.state()==GateState::rejected);}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);auto wrong=a.settings;wrong.highDb=0;
     assert(!g.acknowledge(a,wrong,true));assert(g.state()==GateState::rejected);}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);assert(!g.acknowledge(a,a.settings,false));}
    {Fixture f;SyntheticCalibrationGate g;assert(g.begin(f.p,1,EqSettings{},true));
     auto t=g.request();assert(!f.finish(g,t,0,true));assert(g.state()==GateState::rejected);}
    {Fixture f;SyntheticCalibrationGate g;assert(g.begin(f.p,1,EqSettings{},true));
     while(g.state()==GateState::measuring_baseline){
        auto t=g.request();if(!f.finish(g,t,t.stimulusPeak==f.p.peakB?1:0))break;
     }assert(g.state()==GateState::rejected);}
    {Fixture f;SyntheticCalibrationGate g;auto a=f.baseline(g);f.acknowledge(g,a);
     auto t=g.request();g.timeout();assert(!f.finish(g,t));assert(!g.syntheticEligible());}
    {Fixture f;SyntheticCalibrationGate g;f.p.left.acquisition.bandEvidence=ProfileEvidence::measured;
     assert(!g.begin(f.p,1,EqSettings{},true));}
    {Fixture f;SyntheticCalibrationGate g;assert(!g.begin(f.p,1,EqSettings{},false));
     assert(g.begin(f.p,1,EqSettings{},true));auto t=g.request();assert(!f.finish(g,t,-100));
     assert(!g.syntheticEligible());assert(!g.begin(f.p,1,EqSettings{},true));}
    std::cout<<"calibration_gate: synthetic capture/fit/ACK/independent post verification PASS\n";
}
