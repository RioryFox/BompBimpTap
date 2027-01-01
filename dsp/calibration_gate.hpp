#ifndef BOMP_CALIBRATION_GATE_HPP
#define BOMP_CALIBRATION_GATE_HPP
#include "auto_eq.hpp"
#include "tone_measurement.hpp"
#include <cstdint>
#include <limits>

namespace bomp {
// Host synthetic controller, serialized events only. Not a real-time driver,
// hardware mute control, or permission to play. Keep one instance alive until
// all callbacks drain. ID exhaustion permanently fails closed.
enum class GatePhase { baseline, verification };
enum class GateState { idle, measuring_baseline, awaiting_apply, measuring_post,
                       synthetic_eligible, rejected };
struct GatePlan {
    SpeakerProfile left{},right{}; // target, identity and acquisition, raw replaced
    CalibrationProfile lc{},rc{};
    FitOptions fit{};
    const double* frequencies=nullptr;
    std::size_t count=0;
    uint64_t configuration=0; // external immutable setup identity, including geometry/gain
    double peakA=0,peakB=0; // known synthetic stimulus, before EQ
    double uncertaintyDb=0, anchorToleranceDb=0, shapeToleranceDb=0, abaToleranceDb=0;
    double maxThdRatio=0;
};
struct CaptureToken {
    uint64_t run=0,revision=0,id=0,configuration=0;
    GatePhase phase=GatePhase::baseline;
    SpeakerChannel channel=SpeakerChannel::unknown;
    double hz=0,stimulusPeak=0;
};
struct ApplyToken {
    uint64_t run=0,revision=0;
    EqSettings settings{};
};
inline bool sameSettings(const EqSettings& a,const EqSettings& b) {
    return a.sampleRate==b.sampleRate && a.lowHz==b.lowHz && a.midHz==b.midHz
        && a.highHz==b.highHz && a.lowDb==b.lowDb && a.midDb==b.midDb
        && a.highDb==b.highDb && a.midQ==b.midQ && a.bypass==b.bypass;
}
inline bool sameCapture(const CaptureToken& a,const CaptureToken& b) {
    return a.id && a.id==b.id && a.run==b.run && a.revision==b.revision
        && a.configuration==b.configuration && a.phase==b.phase
        && a.channel==b.channel && a.hz==b.hz && a.stimulusPeak==b.stimulusPeak;
}
class SyntheticCalibrationGate {
    static constexpr std::size_t capacity=32;
    GatePlan p_{};
    GateState state_=GateState::idle;
    uint64_t serial_=0,run_=0,revision_=0;
    std::size_t index_=0,channel_=0,ref_=0;
    double f_[capacity]{},abaA_=0,abaB_=0;
    ResponsePoint baseline_[2][capacity]{},post_[2][capacity]{};
    CaptureToken pending_{};
    ApplyToken apply_{};
    StereoEq applied_{};
    FitResult fit_{};
    uint64_t nextId() {
        if(serial_==std::numeric_limits<uint64_t>::max()) { cancel(); return 0; }
        return ++serial_;
    }
    const SpeakerProfile& speaker(std::size_t ch) const { return ch?p_.right:p_.left; }
    ResponsePoint* bank(std::size_t ch) {
        return state_==GateState::measuring_baseline?baseline_[ch]:post_[ch];
    }
    SpeakerProfile withRaw(std::size_t ch,const ResponsePoint* points) const {
        SpeakerProfile s=speaker(ch);
        s.rawResponse.points=points;s.rawResponse.count=p_.count;
        s.rawResponse.source="synthetic capture";s.rawResponse.evidence=ProfileEvidence::synthetic;
        s.rawResponse.maxInterpolationOctaves=1;return s;
    }
    bool measurable() const {
        return state_==GateState::measuring_baseline || state_==GateState::measuring_post;
    }
    void fitBaseline() {
        FitQuality q;q.evidence=ProfileEvidence::synthetic;q.source="synthetic A-B-A and tone gates";
        q.measurementsValid=q.unclipped=q.linearityVerified=true;
        const auto l=withRaw(0,baseline_[0]),r=withRaw(1,baseline_[1]);
        fit_=fitSharedCut(l,p_.lc,q,r,p_.rc,q,p_.fit,ProfileUse::synthetic_test);
        if(fit_.status!=FitStatus::proposed){cancel();return;}
        apply_.run=run_;apply_.revision=nextId();apply_.settings=fit_.settings;
        if(!apply_.revision){cancel();return;}
        state_=GateState::awaiting_apply;
    }
    bool verifyPost() {
        // Compare independent raw transfer levels to the actual acknowledged
        // coefficients. Separately require improvement of normalized shape.
        for(std::size_t ch=0;ch<2;++ch) {
            double before=0,after=0;
            const auto pre=withRaw(ch,baseline_[ch]),post=withRaw(ch,post_[ch]);
            const auto& cal=ch?p_.rc:p_.lc;
            for(std::size_t i=0;i<p_.count;++i) {
                double d=0;
                if(!applied_.magnitudeDb(f_[i],d))return false;
                const double err=std::fabs(post_[ch][i].db-baseline_[ch][i].db-d);
                const double tol=i==ref_?p_.anchorToleranceDb:p_.shapeToleranceDb;
                if(err+2*p_.uncertaintyDb>tol)return false;
                auto a=estimateResponse(f_[i],pre,&cal,ProfileUse::synthetic_test);
                auto b=estimateResponse(f_[i],post,&cal,ProfileUse::synthetic_test);
                if(a.status!=ResponseStatus::ok_for_analysis || b.status!=ResponseStatus::ok_for_analysis
                   ||!a.correctedAvailable||!b.correctedAvailable
                   ||a.uncertaintyDb>p_.fit.maxUncertaintyDb||b.uncertaintyDb>p_.fit.maxUncertaintyDb)
                    return false;
                // Lower bound on old absolute error vs upper bound on new.
                const double lo=std::max(0.,std::fabs(a.errorDb)-a.uncertaintyDb);
                const double hi=std::fabs(b.errorDb)+b.uncertaintyDb;
                before+=lo*lo;after+=hi*hi;
                if(std::fabs(b.errorDb)-std::fabs(a.errorDb)>p_.shapeToleranceDb)return false;
            }
            if(!(before>after))return false;
        }
        return true;
    }
    void advance() {
        if(++index_ < p_.count+3)return;
        index_=0;
        if(++channel_<2)return;
        channel_=0;
        if(state_==GateState::measuring_baseline)fitBaseline();
        else if(verifyPost())state_=GateState::synthetic_eligible;
        else cancel();
    }
public:
    SyntheticCalibrationGate()=default;
    SyntheticCalibrationGate(const SyntheticCalibrationGate&)=delete;
    SyntheticCalibrationGate& operator=(const SyntheticCalibrationGate&)=delete;
    GateState state() const { return state_; }
    // Never authorizes real PLAY. This boolean only models synthetic completion.
    bool syntheticEligible() const {return state_==GateState::synthetic_eligible;}
    void cancel(){state_=GateState::rejected;pending_={};apply_={};}
    void timeout(){cancel();}
    void activeRevisionChanged(uint64_t revision) {
        if(revision!=revision_)cancel();
    }
    void configurationChanged(uint64_t configuration) {
        if(configuration!=p_.configuration)cancel();
    }
    // baseline acknowledgment is a caller-provided synthetic event; actual
    // baseline EQ must be bypass, recorded revision nonzero.
    bool begin(const GatePlan& p,uint64_t baselineRevision,const EqSettings& active,bool muted) {
        cancel();
        using namespace response_detail;
        if(!muted||!baselineRevision||!p.configuration||!active.bypass||
           active.sampleRate!=p.left.acquisition.sampleRateHz||
           active.sampleRate!=p.right.acquisition.sampleRateHz||
           !p.frequencies||p.count<6||p.count>capacity||
           !finiteIn(p.peakA,0.001,0.5)||!finiteIn(p.peakB,0.001,0.5)||
           p.peakB<=p.peakA||!finiteIn(p.uncertaintyDb,0,1)||
           !finiteIn(p.abaToleranceDb,0.01,2)||!finiteIn(p.anchorToleranceDb,0.01,3)||
           !finiteIn(p.shapeToleranceDb,0.01,3)||!finiteIn(p.maxThdRatio,0.001,0.1)||
           !verifiedAcquisition(p.left.acquisition,ProfileUse::synthetic_test)||
           !verifiedAcquisition(p.right.acquisition,ProfileUse::synthetic_test)||
           p.left.referenceHz!=p.right.referenceHz) return false;
        ref_=p.count;
        for(std::size_t i=0;i<p.count;++i){
            const double f=p.frequencies[i];
            if(!inBand(p.left.acquisition,f)||!inBand(p.right.acquisition,f)||
               (i&&f<=f_[i-1]))return false;
            f_[i]=f;if(f==p.left.referenceHz)ref_=i;
        }
        if(ref_==p.count||f_[0]!=p.fit.lowHz||f_[p.count-1]!=p.fit.highHz)return false;
        // Internal IDs do not reuse prior generation/capture IDs. External
        // baseline revisions must be allocated in the same monotonic domain
        // (reserve them above this instance's last issued ID).
        if(baselineRevision<=serial_)return false;
        serial_=baselineRevision;run_=nextId();if(!run_)return false;
        p_=p;p_.frequencies=nullptr;
        revision_=baselineRevision;index_=channel_=0;fit_={};
        state_=GateState::measuring_baseline;return true;
    }
    CaptureToken request() {
        if(!measurable())return {};
        if(pending_.id)return pending_;
        const auto id=nextId();if(!id)return {};
        pending_.run=run_;pending_.revision=revision_;pending_.configuration=p_.configuration;
        pending_.id=id;pending_.phase=state_==GateState::measuring_baseline?GatePhase::baseline:GatePhase::verification;
        pending_.channel=channel_?SpeakerChannel::right:SpeakerChannel::left;
        pending_.hz=index_<p_.count?f_[index_]:f_[ref_];
        pending_.stimulusPeak=index_==p_.count+1?p_.peakB:p_.peakA;
        return pending_;
    }
    // False means stale/unexpected or rejected. Stale callbacks cannot mutate
    // state, whereas bad current evidence fails closed. Samples are borrowed
    // only during this call; acquisition must guarantee settled windows.
    bool complete(const CaptureToken& t,const float* raw,std::size_t n) {
        if(!measurable()||!sameCapture(t,pending_))return false;
        pending_={};
        ToneConfig cfg;cfg.toneHz=t.hz;cfg.sampleRateHz=speaker(channel_).acquisition.sampleRateHz;
        const auto m=measureTone(raw,n,cfg);
        if(m.status!=ToneStatus::ok||!m.thdAvailable||m.thdRatio>p_.maxThdRatio||
           !std::isfinite(m.fundamentalPeak)||m.fundamentalPeak<=0){cancel();return false;}
        const double db=20*std::log10(m.fundamentalPeak/t.stimulusPeak);
        if(!response_detail::finiteIn(db,-180,180)){cancel();return false;}
        if(index_<p_.count)bank(channel_)[index_]={t.hz,db,p_.uncertaintyDb,true};
        else if(index_==p_.count)abaA_=db;
        else if(index_==p_.count+1)abaB_=db;
        else {
            const double a=bank(channel_)[ref_].db;
            if(std::fabs(a-abaA_)+2*p_.uncertaintyDb>p_.abaToleranceDb||
               std::fabs(abaA_-abaB_)+2*p_.uncertaintyDb>p_.abaToleranceDb||
               std::fabs(abaA_-db)+2*p_.uncertaintyDb>p_.abaToleranceDb){cancel();return false;}
        }
        advance();return state_!=GateState::rejected;
    }
    ApplyToken proposal() const {return state_==GateState::awaiting_apply?apply_:ApplyToken{};}
    bool acknowledge(const ApplyToken& ack,const EqSettings& actual,bool mutedBlockBoundary) {
        if(state_!=GateState::awaiting_apply || ack.run!=apply_.run || ack.revision!=apply_.revision)return false;
        if(!mutedBlockBoundary||!sameSettings(ack.settings,apply_.settings)||
           !sameSettings(actual,apply_.settings)||!applied_.configure(actual)){cancel();return false;}
        revision_=ack.revision;apply_={};index_=channel_=0;state_=GateState::measuring_post;return true;
    }
};
} // namespace bomp
#endif
