#ifndef BOMP_AUTO_EQ_HPP
#define BOMP_AUTO_EQ_HPP
#include "response_profiles.hpp"
#include "stereo_eq.hpp"
#include <algorithm>
#include <cmath>

namespace bomp {
// Offline/host proposal only. The caller must establish these acquisition facts;
// the labels do not certify hardware. PLAY requires independent verification.
struct FitQuality {
    ProfileEvidence evidence = ProfileEvidence::none;
    const char* source = nullptr;
    bool measurementsValid=false; // valid tone fit, residual/SNR gates from acquisition
    bool unclipped=false;         // raw clipping gate, before windowing
    bool linearityVerified=false; // independently qualified levels/repeatability, A-B-A
};
struct FitOptions {
    double lowHz=0, highHz=0; // explicitly qualified complete fit band
    int maxCutDb=6;           // integer grid, hard maximum 6 dB per band
    double maxUncertaintyDb=1; // bound on conservative summed input uncertainties
};
enum class FitStatus { invalid_input, invalid_evidence, incompatible,
    insufficient_coverage, no_shared_improvement, proposed };
struct FitResult {
    FitStatus status=FitStatus::invalid_input;
    EqSettings settings{}; // bypass true on all failures; candidate only on proposed
    double leftGuaranteedMseImprovement=0,rightGuaranteedMseImprovement=0;
    std::size_t evaluatedPoints=0;
    ProfileUse use=ProfileUse::field_analysis;
};
namespace fit_detail {
constexpr std::size_t maxGrid=512;
struct Grid {
    double hz[maxGrid]{};
    std::size_t n=0;
    bool add(double f) {
        auto pos=std::lower_bound(hz,hz+n,f);
        if (pos!=hz+n && *pos==f) return true;
        if (n==maxGrid) return false;
        std::move_backward(pos,hz+n,hz+n+1);
        *pos=f;++n;return true;
    }
};
inline bool qualityOk(const FitQuality& q,ProfileUse use) {
    return response_detail::trusted(q.evidence,use) && response_detail::nonempty(q.source)
        && q.measurementsValid && q.unclipped && q.linearityVerified;
}
inline bool rawCoverage(const ResponseCurve& c,double low,double high,double ref) {
    if (!response_detail::validCurve(c)) return false;
    bool lo=false,hi=false,anchor=false;
    std::size_t count=0; double previous=0;
    for(std::size_t i=0;i<c.count;++i) {
        const auto& p=c.points[i];
        if(p.hz<low || p.hz>high) continue;
        if(!p.valid || (previous>0 && response_detail::spanOctaves(previous,p.hz)>1.000000001))
            return false;
        lo|=p.hz==low;hi|=p.hz==high;anchor|=p.hz==ref;
        previous=p.hz;++count;
    }
    return count>=6 && lo && hi && anchor;
}
inline bool addKnots(Grid& g, const ResponseCurve& c,double lo,double hi) {
    if(!response_detail::validCurve(c)) return false;
    for(std::size_t i=0;i<c.count;++i)
        if(c.points[i].hz>=lo && c.points[i].hz<=hi && !g.add(c.points[i].hz)) return false;
    return true;
}
struct Point {
    double f=0, weight=0, le=0, lu=0, re=0, ru=0;
};
// Worst-case difference in squared error over e in [e-u,e+u].
// The same true error is used before and after the hypothetical filter.
inline double worstDelta(double e,double u,double d) {
    return d*d+2*e*d+2*u*std::fabs(d);
}
inline bool candidate(const StereoEq& eq, const Point* p, std::size_t n,
                      double ref,double fs,double& l,double& r) {
    double a=0;
    if(!eq.magnitudeDb(ref,a))return false;
    // Absolute response: no digital boost on the evaluated grid, including
    // out-of-fit-band sentinel frequencies. Numerical tolerance only.
    for(int i=0;i<=120;++i){
        double f=std::exp(std::log(1.)+(std::log(.499*fs)-std::log(1.))*i/120.);
        double db=0;
        if(!eq.magnitudeDb(f,db) || db>0.01)return false;
    }
    l=r=0;
    for(std::size_t i=0;i<n;++i){
        double m=0;
        if(!eq.magnitudeDb(p[i].f,m)||m>0.01)return false;
        const double d=m-a; // anchor changes too: never compare absolute m to relative error
        const double dl=worstDelta(p[i].le,p[i].lu,d);
        const double dr=worstDelta(p[i].re,p[i].ru,d);
        // Negligible numerical/point tolerance (dB^2), not a permission to
        // degrade a channel in exchange for an improvement on the other.
        if(dl>0.01 || dr>0.01)return false;
        l-=p[i].weight*dl;r-=p[i].weight*dr;
    }
    // Require independently positive conservative improvement on BOTH channels.
    return l>0.05 && r>0.05;
}
} // namespace fit_detail

// Bounded shared 3-band fit against the actual StereoEq response. No amplitude
// sweep, no runtime apply, no playback authorization; field_analysis rejects
// synthetic, absent, interrupted or nonlinearity/clip-flagged acquisitions.
inline FitResult fitSharedCut(const SpeakerProfile& left,const CalibrationProfile& lc,
      const FitQuality& lq,const SpeakerProfile& right,const CalibrationProfile& rc,
      const FitQuality& rq,const FitOptions& opt,ProfileUse use=ProfileUse::field_analysis) {
    using namespace fit_detail;
    FitResult out;out.use=use;
    if(!response_detail::validHz(opt.lowHz)||!response_detail::validHz(opt.highHz)
       ||opt.lowHz>=opt.highHz ||response_detail::spanOctaves(opt.lowHz,opt.highHz)<2
       ||opt.maxCutDb<1||opt.maxCutDb>6||!response_detail::finiteIn(opt.maxUncertaintyDb,0,3))
        return out;
    out.status=FitStatus::invalid_evidence;
    if(!qualityOk(lq,use)||!qualityOk(rq,use))return out;
    out.status=FitStatus::incompatible;
    if(left.channel!=SpeakerChannel::left||right.channel!=SpeakerChannel::right
       ||!response_detail::nonempty(left.id)||!response_detail::nonempty(right.id)
       ||response_detail::same(left.id,right.id)||left.referenceHz!=right.referenceHz
       ||left.acquisition.sampleRateHz!=right.acquisition.sampleRateHz
       ||left.referenceHz<opt.lowHz||left.referenceHz>opt.highHz)return out;
    EqSettings cfg;cfg.sampleRate=float(left.acquisition.sampleRateHz);cfg.bypass=false;
    StereoEq eq;
    if(double(cfg.sampleRate)!=left.acquisition.sampleRateHz||!eq.configure(cfg))return out;
    out.status=FitStatus::insufficient_coverage;
    if(!rawCoverage(left.rawResponse,opt.lowHz,opt.highHz,left.referenceHz)||
       !rawCoverage(right.rawResponse,opt.lowHz,opt.highHz,right.referenceHz))return out;
    Grid grid;
    if(!grid.add(opt.lowHz)||!grid.add(opt.highHz)||!grid.add(left.referenceHz))return out;
    const ResponseCurve* curves[]={&left.rawResponse,&right.rawResponse,&lc.response,
                                  &rc.response,&left.targetResponse,&right.targetResponse};
    for(const auto* curve:curves)if(!addKnots(grid,*curve,opt.lowHz,opt.highHz))return out;
    // Logarithmic mesh <= 1/12 octave plus every source knot in the chosen band.
    const double lo=std::log(opt.lowHz), hi=std::log(opt.highHz);
    const int steps=static_cast<int>(std::ceil(12*(hi-lo)/std::log(2.)));
    for(int i=1;i<steps;++i){double f=std::exp(lo+(hi-lo)*i/steps);if(f>opt.lowHz&&f<opt.highHz&&!grid.add(f))return out;}
    Point points[maxGrid];
    for(std::size_t i=0;i<grid.n;++i){
        const auto l=estimateResponse(grid.hz[i],left,&lc,use);
        const auto r=estimateResponse(grid.hz[i],right,&rc,use);
        if(!l.correctedAvailable||!r.correctedAvailable
          ||l.status!=ResponseStatus::ok_for_analysis||r.status!=ResponseStatus::ok_for_analysis
          ||!response_detail::finiteIn(l.uncertaintyDb,0,opt.maxUncertaintyDb)
          ||!response_detail::finiteIn(r.uncertaintyDb,0,opt.maxUncertaintyDb)
          ||!std::isfinite(l.errorDb)||!std::isfinite(r.errorDb))return out;
        auto& p=points[i];p.f=grid.hz[i];p.le=l.errorDb;p.lu=l.uncertaintyDb;
        p.re=r.errorDb;p.ru=r.uncertaintyDb;
        // Trapezoidal log-frequency integration, normalized per band; no
        // advantage merely from adding dense measurements in one region.
        double prev=i?std::log(grid.hz[i-1]):lo;
        double next=i+1<grid.n?std::log(grid.hz[i+1]):hi;
        p.weight=(next-prev)/(2*(hi-lo));
    }
    out.evaluatedPoints=grid.n;
    out.status=FitStatus::no_shared_improvement;
    double best=0;int bestCut=0;
    for(int a=0;a<=opt.maxCutDb;++a)
        for(int b=0;b<=opt.maxCutDb;++b)
            for(int c=0;c<=opt.maxCutDb;++c){
                if(a+b+c==0)continue;
                cfg.lowDb=float(-a);cfg.midDb=float(-b);cfg.highDb=float(-c);
                if(!eq.configure(cfg))continue;
                double l=0,r=0;
                if(!candidate(eq,points,grid.n,left.referenceHz,cfg.sampleRate,l,r))continue;
                const double score=std::min(l,r);
                if(score>best+1e-10||(std::fabs(score-best)<=1e-10&&a+b+c<bestCut)){
                    best=score;bestCut=a+b+c;out.status=FitStatus::proposed;
                    out.settings=cfg;out.leftGuaranteedMseImprovement=l;out.rightGuaranteedMseImprovement=r;
                }
            }
    return out;
}
} // namespace bomp
#endif
