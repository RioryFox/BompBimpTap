#ifndef BOMP_EQ_HPP
#define BOMP_EQ_HPP
#include <cmath>
#include <cstdint>

namespace bomp {
struct EqSettings {
    float sampleRate = 96000.0f;
    float lowHz = 150.0f, midHz = 1000.0f, highHz = 5000.0f;
    float lowDb = 0.0f, midDb = 0.0f, highDb = 0.0f;
    float midQ = 0.70710678f;
    bool bypass = true;
};

// Portable stereo EQ, no allocation, no peripheral or HAL dependencies.
// configure/reset only from audio owner at a muted block boundary.
class StereoEq {
    struct Coeff {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    };
    struct State {
        float z1 = 0, z2 = 0;
        float run(float x, const Coeff& c) {
            const float y = c.b0*x + z1;
            z1 = c.b1*x - c.a1*y + z2;
            z2 = c.b2*x - c.a2*y;
            return y;
        }
    };
    EqSettings cfg_{};
    Coeff c_[3]{};
    State s_[2][3]{};
    float preamp_ = 1;

    static bool in(float x, float lo, float hi) {
        return std::isfinite(x) && x >= lo && x <= hi;
    }
    static bool make(int band, double fs, double f, double db, double q, Coeff& out) {
        if (db == 0) { out = Coeff{}; return true; }
        // RBJ / W3C Audio EQ Cookbook: shelf slope S=1, peaking Q.
        const double w = 6.2831853071795864769*f/fs;
        const double C = std::cos(w), S = std::sin(w);
        const double A = std::pow(10.0, db/40);
        double b0,b1,b2,a0,a1,a2;
        if (band == 1) {
            const double alpha = S/(2*q);
            b0=1+alpha*A; b1=-2*C; b2=1-alpha*A;
            a0=1+alpha/A; a1=-2*C; a2=1-alpha/A;
        } else {
            const double t = std::sqrt(2*A)*S;
            if (band == 0) {
                b0=A*((A+1)-(A-1)*C+t);
                b1=2*A*((A-1)-(A+1)*C);
                b2=A*((A+1)-(A-1)*C-t);
                a0=(A+1)+(A-1)*C+t;
                a1=-2*((A-1)+(A+1)*C);
                a2=(A+1)+(A-1)*C-t;
            } else {
                b0=A*((A+1)+(A-1)*C+t);
                b1=-2*A*((A-1)+(A+1)*C);
                b2=A*((A+1)+(A-1)*C-t);
                a0=(A+1)-(A-1)*C+t;
                a1=2*((A-1)-(A+1)*C);
                a2=(A+1)-(A-1)*C-t;
            }
        }
        out.b0=float(b0/a0); out.b1=float(b1/a0); out.b2=float(b2/a0);
        out.a1=float(a1/a0); out.a2=float(a2/a0);
        // Stability of normalized, float-quantized second-order denominator.
        return std::isfinite(out.b0) && std::isfinite(out.b1) && std::isfinite(out.b2)
            && std::fabs(out.a2)<1 && 1.0+double(out.a1)+out.a2>0
            && 1.0-double(out.a1)+out.a2>0;
    }
    static float positive(float x) { return x>0?x:0; }
    float filtered(int ch, float x) {
        x *= preamp_;
        for (int i=0;i<3;++i) x=s_[ch][i].run(x,c_[i]);
        if (!std::isfinite(x)) { reset(); return 0; }
        return x;
    }
public:
    const EqSettings& settings() const { return cfg_; }
    float preamp() const { return preamp_; }
    // Read-only steady-state linear magnitude of the actual float coefficients.
    // Does not process PCM, predict transients, or authorize output.
    bool magnitudeDb(double hz, double& db) const {
        if (!std::isfinite(hz) || hz <= 0 || hz >= 0.5*cfg_.sampleRate) return false;
        if (cfg_.bypass) { db=0; return true; }
        const double w=6.2831853071795864769*hz/cfg_.sampleRate;
        const double c=std::cos(w), s=std::sin(w);
        const double c2=std::cos(2*w), s2=std::sin(2*w);
        double value=20*std::log10(double(preamp_));
        for (const auto& k:c_) {
            const double bR=k.b0+k.b1*c+k.b2*c2, bI=-k.b1*s-k.b2*s2;
            const double aR=1+k.a1*c+k.a2*c2, aI=-k.a1*s-k.a2*s2;
            const double b=bR*bR+bI*bI, a=aR*aR+aI*aI;
            if (!(a>0 && b>0)) return false;
            value+=10*std::log10(b/a);
        }
        if (!std::isfinite(value)) return false;
        db=value; return true;
    }
    void reset() { for (auto& channel:s_) for (auto& state:channel) state=State{}; }
    // Invalid settings leave old config AND state untouched.
    bool configure(const EqSettings& v) {
        if (!in(v.sampleRate, 32000, 192000) ||
            !in(v.lowHz, 40, 1000) || !in(v.midHz, 100, 8000) ||
            !in(v.highHz, 1000, 0.45f*v.sampleRate) ||
            !(v.lowHz<v.midHz && v.midHz<v.highHz) ||
            !in(v.midQ, 0.4f, 4) || !in(v.lowDb,-12,12) ||
            !in(v.midDb,-12,12) || !in(v.highDb,-12,12)) return false;
        Coeff next[3]{};
        if (!make(0,v.sampleRate,v.lowHz,v.lowDb,v.midQ,next[0]) ||
            !make(1,v.sampleRate,v.midHz,v.midDb,v.midQ,next[1]) ||
            !make(2,v.sampleRate,v.highHz,v.highDb,v.midQ,next[2])) return false;
        const float boost=positive(v.lowDb)+positive(v.midDb)+positive(v.highDb);
        preamp_=float(std::pow(10.0,-double(boost)/20));
        cfg_=v;
        for (int i=0;i<3;++i) c_[i]=next[i];
        reset();
        return true;
    }
    // Signed 24-bit PCM in int32_t (not raw I2S words); correct range
    // [-8388608, 8388607]. Saturation is the last safety net, not a limiter.
    static int32_t sat24(float x) {
        if (!std::isfinite(x)) return 0;
        if (x>=8388607.0f) return 8388607;
        if (x<=-8388608.0f) return -8388608;
        return static_cast<int32_t>(std::lround(x));
    }
    void processFrame(int32_t& left, int32_t& right) {
        if (cfg_.bypass) return; // leaves valid PCM bit-exact
        left = sat24(filtered(0,float(left)));
        right = sat24(filtered(1,float(right)));
    }
};
} // namespace bomp
#endif
