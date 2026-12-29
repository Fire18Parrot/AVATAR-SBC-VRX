// The recorder in the AIC8800D80 takes each sample at one of two moments 6.25 ns apart: late when frac(84 n / 125 + p) < w. p and w change with every start of the recorder (w = 0: no fault), w can
// also begin to grow in the middle of a burst. Left alone this costs up to 7 dB of signal quality. It can be read off the signal without knowing the data: the video leaves about 1 MHz of the 20 MHz
// empty, and the fault moves copies of the video by multiples of 84/125 of the sample rate into it.
// Labels [M] [C] [G]: see docs/RESEARCH.md. Everything about the pattern is [M]; why the chip does it is not known.
// Read off by least squares: in the empty gap there should be nothing. What is there is explained as a sum of the shifted copies' derivatives (a sample
// taken late by J differs by J times the derivative).
#pragma once
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
namespace avrx {
class Retime {
  // LEN: Hann window of 160 samples: 0.25 MHz to either side, narrow enough for the 1 MHz gap. STEP 48: the windows overlap [G]. GAP: middle
  // of 18.45 .. 19.55 MHz [M]. TAP 16: the shift is small, a short filter does [G]
  static constexpr int LEN = 160, STEP = 48, TAP = 16; static constexpr double S1 = 84. / 125, J = .125, GAP = 18.98 / 20, C0 = 9. / 20;   // J: 6.25 ns in samples; the video's centre is at 9 of 20 MHz
  int8_t hr[5][LEN], hi[5][LEN]; float freq[5], st[5][2], gr[2][TAP], gi[2][TAP]; int8_t cr[2][TAP], ci[2][TAP]; float cs = 0;
  static int32_t dot(const int8_t *a, const int8_t *b, int n) {
#ifdef __ARM_FEATURE_DOTPROD
    int32x4_t s = vdupq_n_s32(0); for (int i = 0; i < n; i += 16) s = vdotq_s32(s, vld1q_s8(a + i), vld1q_s8(b + i)); return vaddvq_s32(s);
#else
    int32_t s = 0; for (int i = 0; i < n; i++) s += a[i] * b[i]; return s;
#endif
  }
 public:
  float w = 0, p = 0, t1 = 0, sure = 0; long done = 0;      // of the last call. t1: strength of the fault (0.04 is the most there can be), sure: its uncertainty
  Retime() {
    const int K[5] = {0, 1, -1, 2, -2};
    for (int k = 0; k < 5; k++) { double f = std::fmod(GAP - K[k] * S1 - C0 + 10.5, 1.) - .5 + C0; freq[k] = float(f); st[k][0] = float(std::cos(2 * M_PI * f * STEP)); st[k][1] = float(-std::sin(2 * M_PI * f * STEP));
      for (int i = 0; i < LEN; i++) { const double h = 126 * (.5 - .5 * std::cos(2 * M_PI * (i + .5) / LEN)); hr[k][i] = int8_t(std::lround(h * std::cos(2 * M_PI * f * i))); hi[k][i] = int8_t(std::lround(-h * std::sin(2 * M_PI * f * i))); } }
    // value of the signal J later (0) or earlier (1) than an even sample, from samples -7 .. 8 or -8 .. 7 around it
    // 9 in the window: a little more than the half length of 8, so that the outermost tap is not zero
    float top = 0; for (int q = 0; q < 2; q++) { double t[TAP], s = 0; for (int k = 0; k < TAP; k++) { const double x = (q ? -J : J) - (k - 7 - (q ? 1 : 0)), z = .5 + .5 * std::cos(M_PI * x / 9); s += t[k] = std::sin(M_PI * x) / (M_PI * x) * z; }
      for (int k = 0; k < TAP; k++) { const double x = (q ? -J : J) - (k - 7 - (q ? 1 : 0)); gr[q][k] = float(t[k] / s * std::cos(2 * M_PI * C0 * x)); gi[q][k] = float(t[k] / s * std::sin(2 * M_PI * C0 * x)); top = std::max({top, std::abs(gr[q][k]), std::abs(gi[q][k])}); } }
    cs = top / 127; for (int q = 0; q < 2; q++) for (int k = 0; k < TAP; k++) { cr[q][k] = int8_t(std::lround(gr[q][k] / cs)); ci[q][k] = int8_t(std::lround(gi[q][k] / cs)); }
  }
  void find(const int8_t *re, const int8_t *im, int n) {
    // unknown: the first two Fourier parts T1, T2 of the lateness; it is real, so T-k = conj Tk
    // 1/65536 only keeps the sums in a comfortable range
    double A[4][5] = {}, before = 0; int m = 0; float r[5][2]; for (auto &v : r) v[0] = 1, v[1] = 0; const float U = 1.f / 65536;
    for (int a = 0; a + LEN <= n; a += STEP, m++) { float x[5], y[5]; for (int k = 0; k < 5; k++) { const float s = U * float(dot(re + a, hr[k], LEN) - dot(im + a, hi[k], LEN)), t = U * float(dot(re + a, hi[k], LEN) + dot(im + a, hr[k], LEN)); const float c = r[k][0], d = r[k][1]; x[k] = s * c - t * d; y[k] = s * d + t * c; r[k][0] = c * st[k][0] - d * st[k][1]; r[k][1] = c * st[k][1] + d * st[k][0]; }
      for (int k = 1; k < 5; k++) { const float q = 6.2831853f * freq[k], s = -q * y[k]; y[k] = q * x[k]; x[k] = s; }      // derivative
      const float c[4][2] = {{x[1] + x[2], y[1] + y[2]}, {-(y[1] - y[2]), x[1] - x[2]}, {x[3] + x[4], y[3] + y[4]}, {-(y[3] - y[4]), x[3] - x[4]}};
      for (int i = 0; i < 4; i++) { for (int j = i; j < 4; j++) A[i][j] += c[i][0] * c[j][0] + c[i][1] * c[j][1]; A[i][4] += c[i][0] * x[0] + c[i][1] * y[0]; } before += x[0] * x[0] + y[0] * y[0]; }
    double B[4], g0 = A[0][0]; for (int i = 0; i < 4; i++) { B[i] = A[i][4]; for (int j = 0; j < i; j++) A[i][j] = A[j][i]; A[i][i] += 1e-9; }
    for (int a = 0; a < 4; a++) { const double q = 1 / A[a][a]; for (double &v : A[a]) v *= q; for (int b = 0; b < 4; b++) if (b != a) { const double q2 = A[b][a]; for (int k = 0; k < 5; k++) A[b][k] -= q2 * A[a][k]; } }
    // .0 and 1e-9, 1e-12: against division by zero
    double left = before; for (int i = 0; i < 4; i++) left -= A[i][4] * B[i]; const double a = A[0][4], b = A[1][4], c = A[2][4], d = A[3][4], t = std::sqrt(a * a + b * b) + 1e-12;
    // two levels: T1 = J sin(pi w) / pi * e^(i(2 pi p - pi w)), T2 = T1's angle twice, J sin(2 pi w) / (2 pi)
    // 1.5 [G]: safety on the estimated uncertainty
    const double c2 = (a * a - b * b) / (t * t), s2 = 2 * a * b / (t * t), z = std::atan2(t * M_PI / J, (c * c2 + d * s2) / t); w = float(z / M_PI); double u = std::atan2(b, a) / (2 * M_PI) + w / 2; p = float(u - std::floor(u)); t1 = float(t); sure = float(std::sqrt(std::max(left, 0.) / std::max(1, m) / (g0 + 1e-9)) * 1.5);
  }
  // Moves the rarer kind of samples to the moment of the others. out may be the same arrays; 8 samples before and after must be readable.
  void fix(int8_t *re, int8_t *im, int n) {
    // .004 = a tenth of the strongest fault; below it, or below three times the uncertainty, a correction would do more harm than the fault [G]
    // w < .5: always the rarer kind is moved, because each move adds a little noise ([M] corrected blocks read 0.7 dB worse than clean ones)
    done = 0; if (t1 < .004f || t1 < 3 * sure) return; const bool late = w < .5f;    // late: the late ones are the few
    // A late sample shows x(t + J). What it should be: 2 y - (y at + J, computed from its neighbours as if they were even)
    // the pattern repeats after 125 samples, so 125 entries hold all of it
    const int q = late ? 0 : 1, lo = late ? -7 : -8; const int8_t *hr_ = cr[q], *hi_ = ci[q]; uint8_t idx[125]; int m = 0; for (int i = 0; i < 125; i++) { const double u = std::fmod(S1 * i + p, 1.); if ((u < w) == late) idx[m++] = uint8_t(i); }
    // 40000: longer than the longest piece (32704). A copy, because the filter must see the samples as they were
    static thread_local int8_t sr[40000], si[40000]; std::memcpy(sr, re - 16, size_t(n) + 32); std::memcpy(si, im - 16, size_t(n) + 32); const int8_t *a = sr + 16, *b = si + 16;
    // the filter tables are written for sample number i + lo + k
    for (int o = 0; o < n; o += 125) for (int k = 0; k < m; k++) { const int i = o + idx[k]; if (i >= n) break;
#ifdef __ARM_FEATURE_DOTPROD
        const int8x16_t x = vld1q_s8(a + i + lo), y = vld1q_s8(b + i + lo), u = vld1q_s8(hr_), v = vld1q_s8(hi_); const int32x4_t z = vdupq_n_s32(0);
        const int32x4_t t = vpaddq_s32(vsubq_s32(vdotq_s32(z, x, u), vdotq_s32(z, y, v)), vdotq_s32(vdotq_s32(z, x, v), y, u)); const float32x2_t f = vcvt_f32_s32(vpadd_s32(vget_low_s32(t), vget_high_s32(t))); const int32x2_t e = vcvtn_s32_f32(vmul_n_f32(f, cs));
        const int g = 2 * a[i] - vget_lane_s32(e, 0), h = 2 * b[i] - vget_lane_s32(e, 1);
#else
        const int g = 2 * a[i] - int(std::lround(cs * float(dot(a + i + lo, hr_, TAP) - dot(b + i + lo, hi_, TAP)))), h = 2 * b[i] - int(std::lround(cs * float(dot(a + i + lo, hi_, TAP) + dot(b + i + lo, hr_, TAP))));
#endif
        re[i] = int8_t(g > 127 ? 127 : g < -127 ? -127 : g); im[i] = int8_t(h > 127 ? 127 : h < -127 ? -127 : h); done++; }
  }
};
}
