#ifndef BOMP_TONE_MEASUREMENT_HPP
#define BOMP_TONE_MEASUREMENT_HPP

#include <cmath>
#include <cstddef>
#include <limits>

namespace bomp {

// Offline/block measurement reference. Not an IRQ or real-time processing path.
// Input: raw normalized mono samples from one settled measurement window.
// Bipolar PCM: [-1,1]; unipolar ADC: [0,1] with calibrated clip thresholds.
// Do NOT remove DC or apply the window before passing samples here.
enum class ToneStatus {
    ok, invalid_config, invalid_sample, too_short, too_long, clipped,
    ill_conditioned, too_quiet, low_snr
};

struct ToneConfig {
    double sampleRateHz = 96000;
    double toneHz = 1000;
    unsigned harmonics = 5;           // fundamental + up to four harmonics
    unsigned minCycles = 8;           // minimum settled fundamental periods
    double lowClip = -0.995;          // inclusive raw-sample rejection thresholds
    double highClip = 0.995;
    double minFundamentalPeak = 1e-4; // normalized units, not an SPL
    double minResidualSnrDb = 20;
};

struct ToneMeasurement {
    ToneStatus status = ToneStatus::invalid_config;
    std::size_t sampleCount = 0, clippedSamples = 0;
    unsigned harmonicsUsed = 0;
    double rawMin = 0, rawMax = 0;
    double dc = 0, fundamentalPeak = 0;
    double harmonicPeak[5] = {};
    double thdRatio = 0;              // sum of fitted harmonics / fundamental
    bool thdAvailable = false;        // true only for valid measurement, >=2 harmonics
    double residualRms = 0, residualSnrDb = 0; // noise + unfitted energy
};

namespace tone_detail {
constexpr double twoPi = 6.283185307179586476925286766559;
constexpr unsigned maxHarmonics = 5;
constexpr unsigned maxTerms = 1 + 2 * maxHarmonics;
constexpr std::size_t maxSamples = 262144;

inline bool validConfig(const ToneConfig& c) {
    return std::isfinite(c.sampleRateHz) && c.sampleRateHz >= 8000 &&
        c.sampleRateHz <= 192000 && std::isfinite(c.toneHz) && c.toneHz > 0 &&
        c.toneHz < 0.45 * c.sampleRateHz &&
        c.harmonics >= 1 && c.harmonics <= maxHarmonics &&
        c.minCycles >= 8 && c.minCycles <= 64 &&
        std::isfinite(c.lowClip) && std::isfinite(c.highClip) &&
        c.lowClip >= -1 && c.highClip <= 1 && c.lowClip < c.highClip &&
        std::isfinite(c.minFundamentalPeak) && c.minFundamentalPeak > 0 &&
        c.minFundamentalPeak <= 1 &&
        std::isfinite(c.minResidualSnrDb) && c.minResidualSnrDb >= 0 &&
        c.minResidualSnrDb <= 120;
}

// Frequencies at which all requested harmonics do not fit below Nyquist use a
// smaller explicitly reported harmonic count. Never alias them into THD.
inline unsigned usableHarmonics(const ToneConfig& c) {
    unsigned used = 1;
    while (used < c.harmonics &&
           double(used + 1) * c.toneHz < 0.45 * c.sampleRateHz) ++used;
    return used;
}

inline double hann(std::size_t i, std::size_t n) {
    return 0.5 - 0.5 * std::cos(twoPi * double(i) / double(n - 1));
}

inline void basis(double phase, unsigned used, double (&b)[maxTerms]) {
    b[0] = 1;
    for (unsigned h=1; h<=used; ++h) {
        b[2*h-1] = std::sin(h * phase);
        b[2*h] = std::cos(h * phase);
    }
}

// Solve the small Hann-weighted least-squares normal equations via partial
// pivoting. Pivots are checked against the total weight, not an absolute scale.
inline bool solve(double (&a)[maxTerms][maxTerms + 1], unsigned n,
                  double weightSum, double (&coef)[maxTerms]) {
    const double pivotMin = weightSum * 1e-10;
    for (unsigned k=0; k<n; ++k) {
        unsigned pivot=k;
        for (unsigned r=k+1; r<n; ++r)
            if (std::abs(a[r][k]) > std::abs(a[pivot][k])) pivot=r;
        if (!std::isfinite(a[pivot][k]) || std::abs(a[pivot][k]) < pivotMin)
            return false;
        if (pivot != k) {
            for (unsigned j=k; j<=n; ++j) {
                const double val=a[k][j];
                a[k][j]=a[pivot][j];
                a[pivot][j]=val;
            }
        }
        for (unsigned r=k+1; r<n; ++r) {
            const double factor=a[r][k]/a[k][k];
            for (unsigned j=k+1; j<=n; ++j) a[r][j]-=factor*a[k][j];
            a[r][k]=0;
        }
    }
    for (unsigned k=n; k>0; --k) {
        const unsigned r=k-1;
        double rhs=a[r][n];
        for (unsigned j=r+1; j<n; ++j) rhs-=a[r][j]*coef[j];
        coef[r]=rhs/a[r][r];
        if (!std::isfinite(coef[r])) return false;
    }
    return true;
}
} // namespace tone_detail

// 0 means invalid or exceeds the reference implementation's finite budget.
// The acquisition layer must capture this many *settled* samples, not count
// driver latency or transients as part of the window.
inline std::size_t requiredToneSamples(const ToneConfig& cfg) {
    using namespace tone_detail;
    if (!validConfig(cfg)) return 0;
    const double count = std::ceil(double(cfg.minCycles)*cfg.sampleRateHz/cfg.toneHz);
    if (!std::isfinite(count) || count > double(maxSamples)) return 0;
    return count < 64 ? std::size_t(64) : std::size_t(count);
}

inline ToneMeasurement measureTone(const float* raw, std::size_t count,
                                    const ToneConfig& cfg) {
    using namespace tone_detail;
    ToneMeasurement m;
    m.sampleCount=count;
    const std::size_t required=requiredToneSamples(cfg);
    if (!required) return m;
    if (!raw) { m.status=ToneStatus::invalid_sample; return m; }
    if (count < required) { m.status=ToneStatus::too_short; return m; }
    if (count > maxSamples) { m.status=ToneStatus::too_long; return m; }

    // Reject raw clipping, including the endpoints where Hann is zero.
    m.rawMin=std::numeric_limits<double>::infinity();
    m.rawMax=-m.rawMin;
    for (std::size_t i=0; i<count; ++i) {
        const double x=raw[i];
        if (!std::isfinite(x)) { m.status=ToneStatus::invalid_sample; return m; }
        if (x<m.rawMin) m.rawMin=x;
        if (x>m.rawMax) m.rawMax=x;
        if (x<=cfg.lowClip || x>=cfg.highClip) ++m.clippedSamples;
    }
    if (m.clippedSamples) { m.status=ToneStatus::clipped; return m; }

    m.harmonicsUsed=usableHarmonics(cfg);
    const unsigned terms=1+2*m.harmonicsUsed;
    const double phaseStep=twoPi*cfg.toneHz/cfg.sampleRateHz;
    double normal[maxTerms][maxTerms+1] = {};
    double weightSum=0;
    for (std::size_t i=0; i<count; ++i) {
        const double w=hann(i,count);
        const double x=raw[i];
        double b[maxTerms] = {};
        basis(phaseStep*double(i),m.harmonicsUsed,b);
        weightSum+=w;
        for (unsigned r=0; r<terms; ++r) {
            const double wb=w*b[r];
            for (unsigned c=r; c<terms; ++c) normal[r][c]+=wb*b[c];
            normal[r][terms]+=wb*x;
        }
    }
    for (unsigned r=0; r<terms; ++r)
        for (unsigned c=0; c<r; ++c) normal[r][c]=normal[c][r];
    double coef[maxTerms] = {};
    if (!solve(normal,terms,weightSum,coef)) {
        m.status=ToneStatus::ill_conditioned;
        return m;
    }
    // Joint fit of DC and sin/cos amplitudes at exact known frequencies;
    // Hann is a weight in both sides of the fit, so no bin/gain bias.
    m.dc=coef[0];
    double harmonicPower=0;
    for (unsigned h=1; h<=m.harmonicsUsed; ++h) {
        const double peak=std::hypot(coef[2*h-1],coef[2*h]);
        m.harmonicPeak[h-1]=peak;
        if (h>1) harmonicPower+=peak*peak;
    }
    m.fundamentalPeak=m.harmonicPeak[0];
    if (m.fundamentalPeak < cfg.minFundamentalPeak) {
        m.status=ToneStatus::too_quiet;
        return m;
    }

    // Weighted residual removes DC and fitted harmonics. This is a quality
    // estimate including all unfitted interference, not a pure microphone SNR.
    double err=0;
    for (std::size_t i=0; i<count; ++i) {
        double b[maxTerms]={};
        basis(phaseStep*double(i),m.harmonicsUsed,b);
        double y=0;
        for (unsigned k=0; k<terms; ++k) y+=coef[k]*b[k];
        const double e=double(raw[i])-y;
        err+=hann(i,count)*e*e;
    }
    m.residualRms=std::sqrt(err/weightSum);
    const double fundamentalRms=m.fundamentalPeak/std::sqrt(2.0);
    // Finite ceiling for near-perfect synthetic fixtures.
    const double floor=fundamentalRms*1e-8;
    m.residualSnrDb=20*std::log10(fundamentalRms /
                                 (m.residualRms>floor ? m.residualRms : floor));
    if (m.residualSnrDb < cfg.minResidualSnrDb) {
        m.status=ToneStatus::low_snr;
        return m;
    }
    if (m.harmonicsUsed>=2) {
        m.thdRatio=std::sqrt(harmonicPower)/m.fundamentalPeak;
        m.thdAvailable=true;
    }
    m.status=ToneStatus::ok;
    return m;
}
} // namespace bomp
#endif
