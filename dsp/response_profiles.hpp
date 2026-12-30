#ifndef BOMP_RESPONSE_PROFILES_HPP
#define BOMP_RESPONSE_PROFILES_HPP

#include <cmath>
#include <cstddef>
#include <cstring>

namespace bomp {

// Profiles are immutable, non-owning views; caller must retain backing arrays
// and IDs and must not mutate them during analysis. No hardware control.
// Evidence is supplied by the acquisition/verification layer, not inferred
// from a good digital tone fit, a typical datasheet or this calculation.
enum class ProfileEvidence { none, nominal, measured, user_target, synthetic };
enum class ProfileUse { field_analysis, synthetic_test };
enum class SpeakerChannel { unknown, mono, left, right };
enum class ResponseStatus {
    ok_for_analysis, uncalibrated, unverified, incompatible,
    invalid_curve, invalid_point, out_of_band
};

struct ResponsePoint {
    double hz, db, uncertaintyDb;
    bool valid; // only actual valid measurements or explicitly measured/reference targets
};

struct ResponseCurve {
    const ResponsePoint* points = nullptr;
    std::size_t count = 0;
    ProfileEvidence evidence = ProfileEvidence::none;
    const char* source = nullptr; // version/file/measurement ID, not user data
    double maxInterpolationOctaves = 1;
};

struct AcquisitionMeta {
    double sampleRateHz = 0; // actual acquisition rate, not nominal MCU setting
    double analogLowHz = 0, analogHighHz = 0; // independently established usable band
    double gainDb = 0;
    bool fixedGain = false, agcOff = false;
    ProfileEvidence bandEvidence = ProfileEvidence::none;
    const char* chainId = nullptr; // capsule + analog electronics + ADC identity/revision
    const char* bandSource = nullptr;
};

struct CalibrationProfile {
    const char* id = nullptr;
    AcquisitionMeta acquisition{};
    ResponseCurve response{}; // response of measurement chain alone, dB
};

struct SpeakerProfile {
    const char* id = nullptr;
    const char* speakerId = nullptr;
    const char* geometryId = nullptr; // position/orientation/room identity
    const char* calibrationId = nullptr;
    SpeakerChannel channel = SpeakerChannel::unknown;
    AcquisitionMeta acquisition{};
    double referenceHz = 1000; // explicit common point in the measured band
    ResponseCurve rawResponse{}; // output/input magnitude including mic chain
    ResponseCurve targetResponse{}; // desired response, independent of calibration
};

struct ResponseEstimate {
    ResponseStatus status = ResponseStatus::invalid_curve;
    bool rawAvailable = false, correctedAvailable = false;
    double rawRelativeDb = 0; // relative to reference; diagnostic, never corrected gain
    double correctedDb = 0, targetRelativeDb = 0, errorDb = 0;
    double uncertaintyDb = 0; // conservative sum of supplied point uncertainties;
                              // does not independently establish uncertainty of interpolation
};

struct AmplitudePoint {
    double hz, normalizedPeak;
    bool valid;
};

// A separately supplied ceiling map, not computed from response or THD.
// An available limit is not proof of safe output, nor an authorization to play.
struct AmplitudeLimitProfile {
    const char* speakerProfileId = nullptr;
    const AmplitudePoint* points = nullptr;
    std::size_t count = 0;
    const char* source = nullptr;
    ProfileEvidence evidence = ProfileEvidence::none;
};
struct PeakLimit {
    bool available = false;
    double peak = 0;
};

namespace response_detail {
constexpr std::size_t maxPoints = 1024;

inline bool nonempty(const char* x) { return x && *x; }
inline bool same(const char* a,const char* b) {
    return nonempty(a) && nonempty(b) && std::strcmp(a,b)==0;
}
inline bool finiteIn(double x,double low,double high) {
    return std::isfinite(x) && x>=low && x<=high;
}
inline bool validHz(double f) { return std::isfinite(f) && f>=1 && f<=192000; }
inline bool validSpan(double n) { return finiteIn(n,0.01,4); }
inline bool trusted(ProfileEvidence e,ProfileUse use) {
    // Test mode accepts only synthetic data. Never mix test and field evidence.
    return use==ProfileUse::synthetic_test ? e==ProfileEvidence::synthetic :
                                           e==ProfileEvidence::measured;
}
inline bool trustedTarget(ProfileEvidence e,ProfileUse use) {
    return use==ProfileUse::synthetic_test ? e==ProfileEvidence::synthetic :
                                           e==ProfileEvidence::user_target;
}
inline bool validChannel(SpeakerChannel c) {
    return c==SpeakerChannel::mono || c==SpeakerChannel::left || c==SpeakerChannel::right;
}
inline bool verifiedAcquisition(const AcquisitionMeta& a,ProfileUse use) {
    return finiteIn(a.sampleRateHz,8000,192000) &&
        validHz(a.analogLowHz) && validHz(a.analogHighHz) &&
        a.analogLowHz<a.analogHighHz && a.analogHighHz<0.45*a.sampleRateHz &&
        finiteIn(a.gainDb,-120,120) && a.fixedGain && a.agcOff &&
        trusted(a.bandEvidence,use) && nonempty(a.chainId) && nonempty(a.bandSource);
}
inline bool inBand(const AcquisitionMeta& a,double f) {
    return validHz(f) && f>=a.analogLowHz && f<=a.analogHighHz;
}
inline bool sameAcquisition(const AcquisitionMeta& a,const AcquisitionMeta& b) {
    // Compare recorded metadata exactly. A new gain or acquisition rate needs
    // its own calibration/verification, not an assumed equivalent response.
    return a.sampleRateHz==b.sampleRateHz && a.gainDb==b.gainDb &&
           a.fixedGain==b.fixedGain && a.agcOff==b.agcOff && same(a.chainId,b.chainId);
}
inline bool validCurve(const ResponseCurve& c) {
    if (!c.points || !c.count || c.count>maxPoints || !validSpan(c.maxInterpolationOctaves)
        || !nonempty(c.source)) return false;
    double previous=0;
    for (std::size_t i=0;i<c.count;++i) {
        const ResponsePoint& p=c.points[i];
        if (!validHz(p.hz) || p.hz<=previous || !finiteIn(p.db,-180,180) ||
            !finiteIn(p.uncertaintyDb,0,180)) return false;
        previous=p.hz;
    }
    return true;
}
inline double spanOctaves(double a,double b) {
    return std::log1p((b-a)/a)/std::log(2.0);
}
struct Sample {
    double db=0, uncertainty=0;
};
// Prevalidated, strictly ordered array. No extrapolation, no crossing points
// flagged invalid. Interpolation is in log-frequency / dB domain.
inline ResponseStatus sample(const ResponseCurve& c,double f,Sample& out) {
    if (!validHz(f) || f<c.points[0].hz || f>c.points[c.count-1].hz)
        return ResponseStatus::out_of_band;
    for (std::size_t i=0;i<c.count;++i) {
        const ResponsePoint& p=c.points[i];
        if (f==p.hz) {
            if (!p.valid) return ResponseStatus::invalid_point;
            out.db=p.db; out.uncertainty=p.uncertaintyDb;
            return ResponseStatus::ok_for_analysis;
        }
        if (f<p.hz) {
            const ResponsePoint& lo=c.points[i-1];
            const double span=spanOctaves(lo.hz,p.hz);
            if (!lo.valid || !p.valid || span<=0 || span>c.maxInterpolationOctaves)
                return ResponseStatus::invalid_point;
            const double t=spanOctaves(lo.hz,f)/span;
            out.db=lo.db+(p.db-lo.db)*t;
            out.uncertainty=lo.uncertaintyDb>p.uncertaintyDb? lo.uncertaintyDb:p.uncertaintyDb;
            return ResponseStatus::ok_for_analysis;
        }
    }
    return ResponseStatus::out_of_band;
}
inline ResponseStatus relative(const ResponseCurve& c,double f,double ref,
                              double& db,double& unc) {
    Sample x, anchor;
    auto s=sample(c,f,x);
    if (s!=ResponseStatus::ok_for_analysis) return s;
    s=sample(c,ref,anchor);
    if (s!=ResponseStatus::ok_for_analysis) return s;
    db=x.db-anchor.db;
    unc=x.uncertainty+anchor.uncertainty;
    return ResponseStatus::ok_for_analysis;
}
} // namespace response_detail

inline ResponseEstimate estimateResponse(double f,const SpeakerProfile& sp,
        const CalibrationProfile* cal,ProfileUse use=ProfileUse::field_analysis) {
    using namespace response_detail;
    ResponseEstimate out;
    if (!validCurve(sp.rawResponse) || !validHz(sp.referenceHz)) return out;
    double rawUnc=0;
    out.status=relative(sp.rawResponse,f,sp.referenceHz,out.rawRelativeDb,rawUnc);
    if (out.status!=ResponseStatus::ok_for_analysis) return out;
    out.rawAvailable=true;
    out.status=ResponseStatus::uncalibrated;
    if (!cal) return out;
    if (!validCurve(cal->response) || !validCurve(sp.targetResponse)) {
        out.status=ResponseStatus::invalid_curve; return out;
    }
    if (!verifiedAcquisition(sp.acquisition,use) || !verifiedAcquisition(cal->acquisition,use)
        || !trusted(sp.rawResponse.evidence,use) || !trusted(cal->response.evidence,use)
        || !trustedTarget(sp.targetResponse.evidence,use)) {
        out.status=ResponseStatus::unverified; return out;
    }
    if (!nonempty(sp.id) || !nonempty(sp.speakerId) || !nonempty(sp.geometryId)
        || !validChannel(sp.channel) || !same(sp.calibrationId,cal->id)
        || !sameAcquisition(sp.acquisition,cal->acquisition)) {
        out.status=ResponseStatus::incompatible; return out;
    }
    if (!inBand(sp.acquisition,f) || !inBand(cal->acquisition,f) ||
        !inBand(sp.acquisition,sp.referenceHz) || !inBand(cal->acquisition,sp.referenceHz)) {
        out.status=ResponseStatus::out_of_band; return out;
    }
    double micDb=0,micUnc=0,targetDb=0,targetUnc=0;
    out.status=relative(cal->response,f,sp.referenceHz,micDb,micUnc);
    if (out.status!=ResponseStatus::ok_for_analysis) return out;
    out.status=relative(sp.targetResponse,f,sp.referenceHz,targetDb,targetUnc);
    if (out.status!=ResponseStatus::ok_for_analysis) return out;
    out.correctedDb=out.rawRelativeDb-micDb;
    out.targetRelativeDb=targetDb;
    out.errorDb=out.correctedDb-out.targetRelativeDb;
    out.uncertaintyDb=rawUnc+micUnc+targetUnc;
    out.correctedAvailable=true;
    return out;
}

inline PeakLimit documentedPeakLimit(double f,const SpeakerProfile& sp,
        const AmplitudeLimitProfile& limits,ProfileUse use=ProfileUse::field_analysis) {
    using namespace response_detail;
    PeakLimit out;
    if (!verifiedAcquisition(sp.acquisition,use) || !inBand(sp.acquisition,f) ||
        !same(limits.speakerProfileId,sp.id) || !nonempty(sp.speakerId) ||
        !nonempty(sp.geometryId) || !validChannel(sp.channel) ||
        !trusted(limits.evidence,use) || !nonempty(limits.source) ||
        !limits.points || !limits.count || limits.count>maxPoints) return out;
    double previous=0;
    for (std::size_t i=0;i<limits.count;++i) {
        const AmplitudePoint& p=limits.points[i];
        if (!validHz(p.hz) || p.hz<=previous || !finiteIn(p.normalizedPeak,0,1))
            return out;
        previous=p.hz;
    }
    if (f<limits.points[0].hz || f>limits.points[limits.count-1].hz) return out;
    for (std::size_t i=0;i<limits.count;++i) {
        const AmplitudePoint& p=limits.points[i];
        if (f==p.hz) {
            if (p.valid) { out.available=true; out.peak=p.normalizedPeak; }
            return out;
        }
        // An unmeasured point between two ceiling measurements is not
        // certified safe. No interpolation until interval evidence exists.
        if (f<p.hz) return out;
    }
    return out;
}
} // namespace bomp
#endif
