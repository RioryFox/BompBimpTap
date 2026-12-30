#include "response_profiles.hpp"
#include <cassert>
#include <cmath>
#include <limits>
#include <iostream>

using namespace bomp;
static bool near(double a,double b) { return std::abs(a-b)<1e-8; }
static ResponseCurve curve(const ResponsePoint* points,std::size_t n,
                           ProfileEvidence evidence,const char* source) {
    ResponseCurve c;
    c.points=points; c.count=n; c.evidence=evidence; c.source=source;
    c.maxInterpolationOctaves=4;
    return c;
}
int main() {
    // All values are synthetic fixtures, never a real microphone calibration.
    const ResponsePoint mic[]={{100,-3,.2,true},{1000,1,.1,true},{10000,5,.3,true}};
    const ResponsePoint raw[]={{100,-6,.3,true},{1000,2,.1,true},{10000,10,.4,true}};
    const ResponsePoint target[]={{100,0,0,true},{1000,0,0,true},{10000,0,0,true}};
    AcquisitionMeta acquisition;
    acquisition.sampleRateHz=96000; acquisition.analogLowHz=100; acquisition.analogHighHz=10000;
    acquisition.gainDb=40; acquisition.fixedGain=true; acquisition.agcOff=true;
    acquisition.chainId="synthetic-chain"; acquisition.bandSource="fixture";
    acquisition.bandEvidence=ProfileEvidence::synthetic;
    CalibrationProfile cp;
    cp.id="synthetic-cal-1"; cp.acquisition=acquisition;
    cp.response=curve(mic,3,ProfileEvidence::synthetic,"fixture-mic");
    SpeakerProfile sp;
    sp.id="synthetic-speaker-1"; sp.speakerId="synthetic-speaker"; sp.geometryId="fixture-position";
    sp.calibrationId=cp.id; sp.channel=SpeakerChannel::left;
    sp.acquisition=acquisition; sp.referenceHz=1000;
    sp.rawResponse=curve(raw,3,ProfileEvidence::synthetic,"fixture-raw");
    sp.targetResponse=curve(target,3,ProfileEvidence::synthetic,"fixture-target");
    auto r=estimateResponse(100,sp,&cp,ProfileUse::synthetic_test);
    assert(r.status==ResponseStatus::ok_for_analysis && r.rawAvailable && r.correctedAvailable);
    assert(near(r.rawRelativeDb,-8) && near(r.correctedDb,-4));
    assert(near(r.targetRelativeDb,0) && near(r.errorDb,-4));
    assert(near(r.uncertaintyDb,.7));
    r=estimateResponse(10000,sp,&cp,ProfileUse::synthetic_test);
    assert(r.correctedAvailable && near(r.correctedDb,4) && near(r.errorDb,4));

    // Log midpoint gives arithmetic midpoint in dB.
    r=estimateResponse(std::sqrt(100.*1000.),sp,&cp,ProfileUse::synthetic_test);
    assert(r.correctedAvailable && near(r.correctedDb,-2));

    // No implicit synthetic or typical-datasheet profile as field calibration.
    r=estimateResponse(100,sp,&cp);
    assert(r.status==ResponseStatus::unverified && r.rawAvailable && !r.correctedAvailable);
    r=estimateResponse(100,sp,nullptr);
    assert(r.status==ResponseStatus::uncalibrated && r.rawAvailable && !r.correctedAvailable);

    // Independent band evidence is mandatory and must overlap at f and reference.
    cp.acquisition.bandEvidence=ProfileEvidence::none;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::unverified);
    cp.acquisition=acquisition; cp.acquisition.analogLowHz=200;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::out_of_band);
    cp.acquisition=acquisition; cp.acquisition.sampleRateHz=48000;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::incompatible);
    cp.acquisition=acquisition; cp.acquisition.gainDb=50;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::incompatible);
    cp.acquisition=acquisition; cp.acquisition.agcOff=false;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::unverified);
    cp.acquisition=acquisition; cp.id="different-profile";
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::incompatible);
    cp.id=sp.calibrationId;

    assert(!estimateResponse(99,sp,&cp,ProfileUse::synthetic_test).correctedAvailable);
    assert(!estimateResponse(10001,sp,&cp,ProfileUse::synthetic_test).correctedAvailable);
    assert(!estimateResponse(std::numeric_limits<double>::quiet_NaN(),sp,&cp,
                            ProfileUse::synthetic_test).correctedAvailable);

    // Failed measurements cannot be interpolated across.
    const ResponsePoint gap[]={{100,-3,.2,true},{1000,1,.1,false},{10000,5,.3,true}};
    sp.rawResponse=curve(gap,3,ProfileEvidence::synthetic,"fixture-gap");
    sp.referenceHz=100;
    r=estimateResponse(300,sp,&cp,ProfileUse::synthetic_test);
    assert(r.status==ResponseStatus::invalid_point && !r.correctedAvailable);
    sp.rawResponse=curve(raw,3,ProfileEvidence::synthetic,"fixture-raw");
    sp.referenceHz=1000;
    sp.rawResponse.maxInterpolationOctaves=1;
    assert(estimateResponse(300,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::invalid_point);
    sp.rawResponse.maxInterpolationOctaves=4;
    const ResponsePoint duplicate[]={{100,0,0,true},{100,1,0,true}};
    cp.response=curve(duplicate,2,ProfileEvidence::synthetic,"fixture-bad");
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::invalid_curve);
    cp.response=curve(mic,3,ProfileEvidence::synthetic,"fixture-mic");
    cp.response.evidence=ProfileEvidence::nominal;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::unverified);
    cp.response.evidence=ProfileEvidence::synthetic;
    cp.acquisition.analogHighHz=44000; // exceeds 0.45 Fs
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::unverified);
    cp.acquisition=acquisition;
    sp.geometryId=nullptr;
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::incompatible);
    sp.geometryId="fixture-position";

    // Amax is separate, never computed from THD, no unmeasured interpolation.
    const AmplitudePoint ap[]={{100,.2,true},{1000,.4,true},{10000,.1,true}};
    AmplitudeLimitProfile limits;
    limits.speakerProfileId=sp.id; limits.points=ap; limits.count=3;
    limits.source="fixture-limits"; limits.evidence=ProfileEvidence::synthetic;
    assert(!documentedPeakLimit(300,sp,limits).available);
    assert(!documentedPeakLimit(300,sp,limits,ProfileUse::synthetic_test).available);
    auto limit=documentedPeakLimit(100,sp,limits,ProfileUse::synthetic_test);
    assert(limit.available && near(limit.peak,.2));
    assert(!documentedPeakLimit(20,sp,limits,ProfileUse::synthetic_test).available);
    limits.speakerProfileId="other";
    assert(!documentedPeakLimit(100,sp,limits,ProfileUse::synthetic_test).available);
    limits.speakerProfileId=sp.id;
    assert(documentedPeakLimit(10000,sp,limits,ProfileUse::synthetic_test).available);
    const ResponsePoint nanCurve[]={{100,0,0,true},{1000,
        std::numeric_limits<double>::quiet_NaN(),0,true}};
    cp.response=curve(nanCurve,2,ProfileEvidence::synthetic,"fixture-nan");
    assert(estimateResponse(100,sp,&cp,ProfileUse::synthetic_test).status==ResponseStatus::invalid_curve);
    cp.response=curve(mic,3,ProfileEvidence::synthetic,"fixture-mic");

    // Mock the field gate's metadata branch using synthetic arrays; this is
    // a unit test of the evidence contract, NOT physical evidence or a profile.
    SpeakerProfile mockFieldSp=sp;
    CalibrationProfile mockFieldCal=cp;
    mockFieldSp.acquisition.bandEvidence=ProfileEvidence::measured;
    mockFieldCal.acquisition.bandEvidence=ProfileEvidence::measured;
    mockFieldSp.rawResponse.evidence=ProfileEvidence::measured;
    mockFieldCal.response.evidence=ProfileEvidence::measured;
    mockFieldSp.targetResponse.evidence=ProfileEvidence::user_target;
    assert(estimateResponse(100,mockFieldSp,&mockFieldCal).correctedAvailable);
    assert(!estimateResponse(100,mockFieldSp,&mockFieldCal,ProfileUse::synthetic_test).correctedAvailable);
    mockFieldCal.acquisition.chainId="other-chain";
    assert(estimateResponse(100,mockFieldSp,&mockFieldCal).status==ResponseStatus::incompatible);
    std::cout << "response profiles: all synthetic checks PASS\n";
}
