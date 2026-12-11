// The machine's sampling input: what reaches its A/D converter, and the converter itself.
//
// The computer delivers the input at its own rate. The machines sample it with their own converters:
//   - ASR-10: Analog Devices AD1879 (U5 on the analog board): an 18-bit stereo sigma-delta converter,
//     64x oversampling, with a single stage linear phase FIR decimator (data sheet REV. 0):
//     passband 0 - 0.4535 FS (ripple < 0.001 dB), stopband from 0.5458 FS (> 115 dB), group delay
//     32 / FS; 103 dB dynamic range (stereo, 0 - 20 kHz, unweighted); midscale offset +-200 LSB (18-bit)
//     typical; interchannel gain mismatch 0.05 dB typical; overdriven, it clips ("a clipped waveform
//     at the output"). The ASR-10's serial ports take the upper 16 bits of each word.
//   - EPS-16 Plus: Burr-Brown PCM78P, a 16-bit successive approximation converter (data sheet
//     PDS-989A) behind a track and hold (74HC4053 switch, C116 3300 pF polystyrene, U50/B TL072),
//     with the input filter of the main board in front (see the machine's code).
//   - EPS: the 13-bit successive approximation converter inside the DOC II (ICS1399 / ES5504 data
//     sheet), behind a sample and hold strobed by CHSTRB.
// A successive approximation converter behind a sample and hold takes the input at one instant:
// whatever passes the analog filter above half the machine's rate folds back (aliases), as on the
// machine. The value at an instant between the computer's samples is the band-limited one
// (windowed sinc), so that the computer's own sampling adds nothing.
// A sigma-delta converter's decimator removes everything above its stopband: the same windowed sinc
// reader, with the AD1879's band edges relative to the machine's rate.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace adc {

inline double bessel_i0(double x) {
    double s = 1, t = 1;
    for (int k = 1; k < 60; k++) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; if (t < 1e-14 * s) break; }
    return s;
}

// small deterministic random numbers (the "chip" and its noise are the same on every run)
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed = 1) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
    uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    double uniform() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
    double normal() {                                   // (Box-Muller)
        double u = uniform(), v = uniform();
        if (u < 1e-300) u = 1e-300;
        return std::sqrt(-2 * std::log(u)) * std::cos(2 * M_PI * v);
    }
};

// Reads the value of a band-limited signal at any instant between its samples (up to 2 channels).
// The signal is pushed one computer sample at a time; read(frac) gives it at frac (0..1) past the
// sample pushed `delay()` samples ago.
class Reader {
public:
    // cutoff and transition as fractions of the computer's rate; atten in dB (the Kaiser window)
    void design(double cutoff, double transition, double atten) {
        if (cutoff == d_cut && transition == d_tr && atten == d_at) return;
        d_cut = cutoff; d_tr = transition; d_at = atten;
        const double beta = atten > 50 ? 0.1102 * (atten - 8.7) : 0.5842 * std::pow(atten - 21, 0.4) + 0.07886 * (atten - 21);
        int n = (int)std::ceil((atten - 8) / (2.285 * 2 * M_PI * transition));
        hw = std::clamp((n + 1) / 2, 4, MAXHW);
        const int nt = 2 * hw + 1;
        tab.assign((size_t)(P + 1) * nt, 0.0f);
        const double i0b = bessel_i0(beta);
        for (int p = 0; p <= P; p++) {
            double sum = 0;
            std::vector<double> h(nt);
            for (int j = 0; j < nt; j++) {
                const double t = hw - (double)p / P - j;               // the tap's distance from the instant
                const double x = 2 * cutoff * t, s = std::fabs(x) < 1e-12 ? 1 : std::sin(M_PI * x) / (M_PI * x);
                const double r = t / (hw + 1);
                const double w = std::fabs(r) >= 1 ? 0 : bessel_i0(beta * std::sqrt(1 - r * r)) / i0b;
                h[j] = s * w; sum += h[j];
            }
            for (int j = 0; j < nt; j++) tab[(size_t)p * nt + j] = (float)(h[j] / sum);   // (DC gain 1)
        }
    }
    int delay() const { return hw; }
    void push(float a, float b = 0) { pos = (pos + 1) & (H - 1); hist[pos][0] = hist[pos + H][0] = a; hist[pos][1] = hist[pos + H][1] = b; }
    void read(double frac, float *out, int nch = 1) const {
        const int nt = 2 * hw + 1;
        double fp = std::clamp(frac, 0.0, 1.0) * P;
        int p = (int)fp; if (p >= P) p = P - 1;
        const float f = (float)(fp - p);
        const float *t0 = &tab[(size_t)p * nt], *t1 = t0 + nt;
        float acc[2] = { 0, 0 };
        const int base = pos + H;                       // newest sample; tap j = sample pos - j
        for (int j = 0; j < nt; j++) {
            const float w = t0[j] + (t1[j] - t0[j]) * f;
            const float *x = hist[base - j];
            acc[0] += w * x[0]; acc[1] += w * x[1];
        }
        for (int c = 0; c < nch; c++) out[c] = acc[c];
    }
    void clear() { for (auto &h : hist) h[0] = h[1] = 0; }
private:
    static const int P = 128, MAXHW = 200, H = 512;     // phases; taps each side; history (power of 2, > 2 MAXHW + 1)
    std::vector<float> tab;
    int hw = 16, pos = 0;
    double d_cut = -1, d_tr = -1, d_at = -1;
    float hist[2 * H][2] = {};
};

// A successive approximation converter's transfer: `bits` bit weights with small errors (a ladder or
// divider), decided from the MSB down against the held input (-1..+1 = the converter's range).
// Returns the code, two's complement.
class Sar {
public:
    // sd(j): the standard deviation of bit j's weight error, in LSB; dnl_lo..dnl_hi: the range the
    // worst error at the major carries must be in (a "chip" is drawn until it is); trim_msb: the MSB
    // is trimmed (an MSB adjust)
    template <class F> void make(int bits_, uint64_t seed, F sd, double dnl_lo, double dnl_hi, bool trim_msb) {
        bits = bits_;
        for (int attempt = 0; attempt < 2000; attempt++) {
            Rng r(seed + attempt * 7919);
            for (int j = 0; j < bits; j++) err[j] = sd(j) * r.normal();
            if (trim_msb) {                              // the MSB's weight trimmed against the others' sum
                double s = 0; for (int j = 0; j < bits - 1; j++) s += err[j];
                err[bits - 1] = s + 0.05 * r.normal();
            }
            double worst = 0, sum = 0;
            for (int k = 1; k < bits; k++) { sum += err[k - 1]; worst = std::max(worst, std::fabs(err[k] - sum)); }
            if (worst >= dnl_lo && worst <= dnl_hi) break;
        }
        for (int j = 0; j < bits; j++) weight[j] = std::ldexp(1.0, j) + err[j];
    }
    int convert(double v) const {
        // v in LSB above the bottom of the range; each code's transition half an LSB under its level
        const double u = (v + 1.0) * std::ldexp(1.0, bits - 1) + 0.5;
        unsigned code = 0; double level = 0;
        for (int j = bits - 1; j >= 0; j--) {
            if (u >= level + weight[j]) { code |= 1u << j; level += weight[j]; }
        }
        return (int)code - (1 << (bits - 1));
    }
private:
    int bits = 16;
    double err[24] = {}, weight[24] = {};
};

// One pole and biquad sections at the computer's rate (bilinear, prewarped)
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double run(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    // H(s) = (n2 s^2 + n1 s + n0) / (d2 s^2 + d1 s + d0), prewarped at f0 (Hz)
    void analog(double n2, double n1, double n0, double d2, double d1, double d0, double fs, double f0) {
        f0 = std::min(f0, fs * 0.45);
        const double w0 = 2 * M_PI * f0, k = w0 / std::tan(w0 / (2 * fs));   // s = k (1 - z^-1) / (1 + z^-1)
        const double A0 = d2 * k * k + d1 * k + d0, A1 = 2 * d0 - 2 * d2 * k * k, A2 = d2 * k * k - d1 * k + d0;
        const double B0 = n2 * k * k + n1 * k + n0, B1 = 2 * n0 - 2 * n2 * k * k, B2 = n2 * k * k - n1 * k + n0;
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
};

} // namespace adc
