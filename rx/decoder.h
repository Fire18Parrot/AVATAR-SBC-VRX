// The Avatar link's receiver: 819 us of samples in, video blocks out. From avrx/decoder2.h, made fast enough for a phone:
// own FFT, 8-bit error correction, and no search for what is already known. Reads the two-antenna layout with a silent second port (what the VTX sends for our own beacons).
// Each row then carries one stream: pilots on every 18th carrier only, the odd row of a pair conjugated. mix20: video centre minus tuning, in MHz.
// Where values come from: [M] measured on one board or on recordings, [C] read from firmware code, [G] a guess (chosen, worked, nothing else compared).
// Same labels as in docs/RESEARCH.md.
// The signal itself (carriers, pilots, scramblers, bit order, codes) was not in any document: it comes from MH1412's work on the AR8030 family and from
// our own recordings [M]. The table is in AVATAR-OPENRF, docs/PORTING.md, section 4.
// Order of the stages in shot(): resample, find the symbol start by its prefix, carrier error, FFT, row and whole carrier shift from the pilots, then
// for each block: channel, soft bits, error correction, record.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include <time.h>
#include "fft4.h"
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "simd8.h"
#include "retime8.h"
namespace avrx {
#ifdef __ARM_NEON
// 13/16 [M]: at 2 dB signal to noise 72 % of the blocks instead of 17 % with the usual 7/8. Made of shifts because there is no 8 bit multiply that
// rounds this way
inline b16 v_1316(b16 a) { return vsubq_s8(vsubq_s8(a, vshrq_n_s8(a, 3)), vshrq_n_s8(a, 4)); }      // 13/16 of a value >= 0
inline b16 v_34(b16 a) { return vsubq_s8(a, vshrq_n_s8(a, 2)); }                                    // 3/4
#else
inline b16 v_1316(b16 a) { return _mm_sub_epi8(_mm_sub_epi8(a, _mm_and_si128(_mm_srli_epi16(a, 3), _mm_set1_epi8(0x1f))), _mm_and_si128(_mm_srli_epi16(a, 4), _mm_set1_epi8(0x0f))); }
inline b16 v_34(b16 a) { return _mm_sub_epi8(a, _mm_and_si128(_mm_srli_epi16(a, 2), _mm_set1_epi8(0x3f))); }
#endif
using cf = std::complex<float>;
// 22.4 MS/s: 2048 points, prefix 256, 1728 carriers (-864 .. 864 without 0); 192 pilots and 1536 data carriers in each; 50 symbols a burst [M]
constexpr int N = 2048, CP = 256, L = 2304, NC = 1728, ND = 1536, NP = 192, ROWS = 50;

inline double bessel0(double x) { double s = 1, t = 1; for (int k = 1; k < 40; k++) { t *= x * x / (4. * k * k); s += t; } return s; }   // (not in the phone's C++ library)

struct Tables {
  std::vector<int> gather, edge, start, target, P, A, seq;
  explicit Tables(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) throw std::runtime_error("cannot open " + path + " (run export_tables.py)");
    // written by the export script of AVATAR-OPENRF from the Python decoder
    for (auto *v : {&gather, &edge, &start, &target, &P, &A, &seq}) {
      int32_t n = 0;
      if (std::fread(&n, 4, 1, f) != 1 || n <= 0 || n > 1 << 20) { std::fclose(f); throw std::runtime_error("bad tables"); }
      v->resize(n);
      if (std::fread(v->data(), 4, n, f) != size_t(n)) { std::fclose(f); throw std::runtime_error("short tables"); }
    }
    std::fclose(f);
  }
};

struct Record { int seq = -1, len = 0; std::vector<uint8_t> data, user; };   // user: bytes in front of the video (messages, telemetry)
struct BlockResult { float snr = 0; int block = 0, nsym = 0, words = 0, bits = 6;   /* bits per carrier: 6 = 64QAM, 4 = 16QAM, 2 = QPSK */ int high = 0;   /* 1: the 2/3 code (64QAM only) */ int step() const { return bits / 2 + 1 + high; }   /* as the VTX counts: 2 .. 5 */ float evm = 0; bool ok = false; Record rec; };
inline thread_local double TMs[8]; inline thread_local long ITs = 0, ITn = 0;
// time per stage and rounds of the error correction, for bench.cpp only; per thread, so no locks
inline double tnow() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
struct ShotResult {
  bool sync = false; int layout = 0, row = 999; float cp = 0, cfo = 0, score = 0; int shift = 0, r0 = 0, r1 = 0;
  double sym0 = 0;                 // position of burst symbol 0 (its prefix start), in 20 MS/s samples from the shot start
  float rms[2] = {0, 0};           // LA level per antenna (12-bit samples)
  float kurt = 0;                  // 1.38 = 64QAM, 1.32 = 16QAM (plus noise)
  std::vector<BlockResult> blocks;
};

// 48 taps: the phone app uses 96; half of them was enough here (one of the savings in docs/RESEARCH.md, section 5)
#ifndef AVTAPS
#define AVTAPS 48
#endif
constexpr int NA = 1;    // receive paths
class Decoder {
public:
  explicit Decoder(const Tables &t) : T(t) {
    for (int i = 0; i < NC; i++) K[i] = i < 864 ? i - 864 : i - 863;
    // Two pilot layouts, l = 0 one antenna, 1 two antennas. Every 9th carrier is a pilot and the comb moves from row to row. All the numbers here (8, 3,
    // 6, 1903, 682, 1364, 231 from row 32 on, 1758) are fitted to recordings until every pilot and every data sign agreed [M]; what the VTX calls them
    // is not known
    for (int l = 0; l < 2; l++) for (int r = 0; r < ROWS; r++) {
      const int pr = r / 2, c = (l ? 8 + 3 * pr : 8 + 6 * r) % 9; int n = 0, d = 0;
      const int ph = (l && (r & 1) ? 1903 + (1364 * (pr - 1) + 3 * 1364) / 3 - 1364 - (pr % 3 == 1) : 1903 + 682 * r / 3) + (r >= 32 ? 231 : 0);
      for (int i = 0; i < NC; i++) {
        if (((K[i] % 9) + 9) % 9 == c) { pos[l][r][n] = i; sg[l][r][n] = T.P[(ph + n) % 2047] ? 1.f : -1.f; n++; }
        else { dat[l][r][d] = i; scr[l][r][d] = T.A[(((1758 + r % 32 - K[i]) % 2047) + 2047) % 2047] ? -1.f : 1.f; d++; }
      }
    }
    // 22.4 / 20 = 28 / 25. Kaiser window with 6.0 [G]
    // 28/25 polyphase resampler: windowed sinc, cut at 10 MHz
    for (int p = 0; p < 28; p++) {
      double s = 0;
      for (int k = 0; k < TAPS; k++) {
        const double x = k - (TAPS / 2 - 1) - p / 28.0, w = x / (TAPS / 2.0);
        const double kb = std::abs(w) < 1 ? bessel0(6.0 * std::sqrt(1 - w * w)) / bessel0(6.0) : 0;
        h[p][k] = float((std::abs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x)) * kb); s += h[p][k];
      }
      for (auto &v : h[p]) v /= float(s);
    }
    // 9 pilots, second order [G]: the channel is smooth over 81 carriers
    // local quadratic fit over 9 pilots (value at the pilot itself), with one-sided windows at the ends
    for (int i = 0; i < NP; i++) {
      const int lo = std::min(std::max(i - 4, 0), NP - 9); double S[5] = {0};
      for (int k = 0; k < 9; k++) { double x = lo + k - i, q = 1; for (double &v : S) { v += q; q *= x; } }
      const double d = S[0] * (S[2] * S[4] - S[3] * S[3]) - S[1] * (S[1] * S[4] - S[3] * S[2]) + S[2] * (S[1] * S[3] - S[2] * S[2]);
      const double a = (S[2] * S[4] - S[3] * S[3]) / d, b = -(S[1] * S[4] - S[2] * S[3]) / d, c = (S[1] * S[3] - S[2] * S[2]) / d;
      sglo[i] = lo;
      for (int k = 0; k < 9; k++) { double x = lo + k - i; sgc[i][k] = float(a + b * x + c * x * x); }
    }
    code[0].start = T.start; code[0].edge = T.edge; code[0].target = T.target; code[0].bytes = 144;
    // [M] WiMAX 2/3A was found by counting open checks: 0.247 with it, 0.50 with the others. 5097 and the turned fifth row too
    // The 2/3 code (step 5): WiMAX 2/3A, 8 x 24 squares of 96, the number says how far the diagonal is turned. Squares, bit order and scrambler are the ones of the 1/2 code; the fifth row of squares has its checks turned round (found in our recordings).
    { static constexpr int8_t H[8][24] = {{3, 0, -1, -1, 2, 0, -1, 3, 7, -1, 1, 1, -1, -1, -1, -1, 1, 0, -1, -1, -1, -1, -1, -1}, {-1, -1, 1, -1, 36, -1, -1, 34, 10, -1, -1, 18, 2, -1, 3, 0, -1, 0, 0, -1, -1, -1, -1, -1},
        {-1, -1, 12, 2, -1, 15, -1, 40, -1, 3, -1, 15, -1, 2, 13, -1, -1, -1, 0, 0, -1, -1, -1, -1}, {-1, -1, 19, 24, -1, 3, 0, -1, 6, -1, 17, -1, -1, -1, 8, 39, -1, -1, -1, 0, 0, -1, -1, -1},
        {20, -1, 6, -1, -1, 10, 29, -1, -1, 28, -1, 14, -1, 38, -1, -1, 0, -1, -1, -1, 0, 0, -1, -1}, {-1, -1, 10, -1, 28, 20, -1, -1, 8, -1, 36, -1, 9, -1, 21, 45, -1, -1, -1, -1, -1, 0, 0, -1},
        {35, 25, -1, 37, -1, 21, -1, -1, 5, -1, -1, 0, -1, 4, 20, -1, -1, -1, -1, -1, -1, -1, 0, 0}, {-1, 6, 6, -1, -1, -1, 4, -1, 14, 30, -1, 3, 36, -1, 14, -1, 1, -1, -1, -1, -1, -1, -1, 0}};
      Code &c = code[1]; c.bytes = 192; c.start.push_back(0); for (int b = 0; b < 8; b++) for (int i = 0; i < 96; i++) { for (int q = 0; q < 24; q++) if (H[b][q] >= 0) c.edge.push_back(q * 96 + (i + H[b][q]) % 96); c.start.push_back(int(c.edge.size())); c.target.push_back(b == 4); } } sq.assign(9216, 0); for (int k = 0; k < 73728; k++) sq[size_t(k >> 3)] |= uint8_t(T.seq[size_t((5097 + k) % 32767)] << (7 - (k & 7)));
    // Bit order of the other two modulations: the same rule that gives the 64QAM table (tone s of the block sits at 5185 s mod 18432; one 768-entry order inside each codeword), taken out of that table.
    // 5185, 768 and the order inside: from the 64QAM table, then tested on QPSK and 16QAM recordings, which came out right [M]. A rule instead of three
    // tables; the loop below stops the program if the rule and the table ever disagree
    std::vector<int> ord(2304); { std::vector<int> at(110592); for (int w = 0; w < 48; w++) for (int j = 0; j < 2304; j++) at[T.gather[size_t(w) * 2304 + j]] = ((w + 20) % 48) * 2304 + j; for (int i = 0; i < 2304; i++) ord[i] = at[place(i, 6)] % 2304; }
    for (int m : {2, 4}) { auto &g = gat[m / 2 - 1]; g.resize(size_t(8 * m) * 2304); for (int w = 0; w < 8 * m; w++) for (int i = 0; i < 2304; i++) g[size_t(w) * 2304 + ord[i]] = place(w * 2304 + i, m); }
    for (int m : {2, 4, 6}) { auto &o = rule[m / 2 - 1]; const std::vector<int> &g = m == 6 ? T.gather : gat[m / 2 - 1]; const int R = 2304 / m, P = 8 * m; auto at = [&](int x) { const int c = x / m; return c / 1536 * 1536 + 1535 - c % 1536; };
      for (int j = 0; j < 2304; j++) { const int n = at(g[size_t(j)]); o[size_t(j)] = {uint16_t(m - 1 - g[size_t(j)] % m), uint16_t(n % R), uint16_t(n / R)}; for (int w = 1; w < P; w++) { const int x = g[size_t(w) * 2304 + j], q = at(x); if (m - 1 - x % m != o[size_t(j)].b || q % R != o[size_t(j)].r || q / R != (o[size_t(j)].k + w) % P) throw std::runtime_error("bit order"); } } }
  }
  Decoder(const Decoder &) = delete;

  // The VTX's power amplifier bends: strong moments come out weaker and turned. This is the measured inverse curve (strength post: 0 none, 1 as measured), for a signal of power 1.
  // 8: far above any real value, so that one spike cannot turn the curve round [G]
  float post = 0; cf bend[2] = {0, 0};
  void unbend() { const cf a = bend[0] * post, b = bend[1] * post; float *p = reinterpret_cast<float *>(x[0].data()); const int m = int(x[0].size()); for (int i = 0; i < m; i++) { const float u = p[2 * i], v = p[2 * i + 1], q = std::min(u * u + v * v, 8.f), g = 1 + q * (a.real() + q * b.real()), h = q * (a.imag() + q * b.imag()); p[2 * i] = u * g - v * h; p[2 * i + 1] = u * h + v * g; } }
  int row_hint = 999;    // row of the first whole symbol, when it is known (one more or less is looked at)
  int bits_hint = 6;     // modulation tried first (bits per carrier); the others follow when it fails
  int need = 8;          // symbols of 12 needed to try a block
  // fold: 20 MS/s make -10 and +10 MHz the same frequency, so the video may lie across that edge
  int mix20 = 0;         // e.g. 9 when tuned to 5830 for 5839 (the capture folds, 18.9 MHz of video fits in 20)
  int layout = -1, two = 0, one = 0;  // 0 one antenna, 1 two antennas, -1 find out; shots seen in each
  double t0_hint = -1;   // where a symbol starts (samples as loaded), when it is known to a few samples
  int lock_shift = 999;  // known integer carrier shift (+-1 is searched); 999: search all

  ShotResult shot(int n) {   // after load() with the same n
    double T0 = tnow(), T1; auto lap = [&](int i) { T1 = tnow(); TMs[i] += T1 - T0; T0 = T1; };
    ShotResult R; resample(n, R.rms); if (post != 0) unbend(); lap(0);
    // fewer than three symbols say nothing about where one starts
    const int m = int(x[0].size()), slots = (m - N - CP + 1) / L * L;
    if (slots < 3 * L) return R;
    // prefix correlation folded over the symbol
    // products folded over the symbol first, then one circular moving sum
    static thread_local float fr[L + 8], fi[L + 8], fe[L + 8]; std::fill(fr, fr + L, 0.f); std::fill(fi, fi + L, 0.f); std::fill(fe, fe + L, 0.f);
    double best = 0; int t0 = 0; std::complex<double> bc;
    bool narrow = t0_hint >= 0;
    // 40 samples (2 us) to either side [G]; the start wanders less than that from burst to burst
    if (narrow) {      // only +-40 samples around the known place
      const int h = int(std::lround(t0_hint * 1.12)) % L; double cr = 0, ci = 0, e = 0; constexpr int V = 40; float gr[CP + 2 * V], gi[CP + 2 * V], ge[CP + 2 * V]; std::memset(gr, 0, sizeof gr); std::memset(gi, 0, sizeof gi); std::memset(ge, 0, sizeof ge);
      for (int j = h - V; j + N + CP + 2 * V <= m; j += L) { if (j < 0) continue; const float *p = reinterpret_cast<const float *>(&x[0][size_t(j)]), *q = p + 2 * N; for (int i = 0; i < CP + 2 * V; i++) { const float pr = p[2 * i], pi = p[2 * i + 1], qr = q[2 * i], qi = q[2 * i + 1]; gr[i] += pr * qr + pi * qi; gi[i] += pi * qr - pr * qi; ge[i] += .5f * (pr * pr + pi * pi + qr * qr + qi * qi); } }
      // below .5 or at the edge: distrust the hint and search everything
      for (int i = 0; i < CP; i++) cr += gr[i], ci += gi[i], e += ge[i]; int at = 0; for (int i = 0; i < 2 * V; i++) { const double s2 = (cr * cr + ci * ci) / std::max(e * e, 1e-30); if (s2 > best) { best = s2; at = i; bc = {cr, ci}; } cr += gr[i + CP] - gr[i]; ci += gi[i + CP] - gi[i]; e += ge[i + CP] - ge[i]; }
      best = std::sqrt(best); t0 = ((h - V + at) % L + L) % L; if (best < .5 || at < 4 || at > 2 * V - 5) { narrow = false; best = 0; } }   // at the edge: it is somewhere else
    if (!narrow) {
    for (int a = 0; a < NA; a++) for (int j = 0; j < slots; j += L) { const float *p = reinterpret_cast<const float *>(&x[a][j]), *q = p + 2 * N; const int n1 = std::min(L, m - N - j);
      for (int i = 0; i < n1; i++) { const float pr = p[2 * i], pi = p[2 * i + 1], qr = q[2 * i], qi = q[2 * i + 1]; fr[i] += pr * qr + pi * qi; fi[i] += pi * qr - pr * qi; fe[i] += .5f * (pr * pr + pi * pi + qr * qr + qi * qi); } }
    { double cr = 0, ci = 0, e = 0; for (int i = 0; i < CP; i++) cr += fr[i], ci += fi[i], e += fe[i];
      for (int i = 0; i < L; i++) { const double s2 = (cr * cr + ci * ci) / std::max(e * e, 1e-30); if (s2 > best) { best = s2; t0 = i; bc = {cr, ci}; } const int o = i + CP < L ? i + CP : i + CP - L; cr += fr[o] - fr[i]; ci += fi[o] - fi[i]; e += fe[o] - fe[i]; } best = std::sqrt(best); }
    }
    // .35: noise gives far less, readable blocks more [G]
    lap(1); R.cp = float(best); if (best < .35) return R;
    const double cfo = -std::arg(bc) * FS / (2 * M_PI * N), st = -2 * M_PI * cfo / FS;
    // carrier error: one table for all symbols (each symbol is equalised by itself, a common phase does not matter)
    alignas(64) float cr_[N], ci_[N]; { cf t[64]; for (int i = 0; i < 64; i++) t[i] = cf(std::polar(1.0, st * i)); for (int o = 0; o < N; o += 64) { const cf b = cf(std::polar(1.0, st * o)); for (int i = 0; i < 64; i++) { cr_[o + i] = b.real() * t[i].real() - b.imag() * t[i].imag(); ci_[o + i] = b.real() * t[i].imag() + b.imag() * t[i].real(); } } }
    lap(2); ny = 0; std::vector<int> sym;
    // 20 symbols: more than fit in the longest window
    for (int j = -1; j <= m / L && ny < 20; j++) {
      // G = 16 samples inside the prefix: room for a start that is a little late, and for echoes [G]
      const int a = t0 + j * L, b = a + L, s = std::max(std::min(a + CP - G, m - N), 0);
      if (s < a + G || s + N > b) continue;
      sym.push_back(j); Spec &y = Y[size_t(ny++)];
      // a start d samples early is a phase ramp over the carriers = the input turned round by d
      const int d = a + CP - s, k = N - d; const float *p = reinterpret_cast<const float *>(&x[0][s]); float *__restrict fr = fft.a, *__restrict fi = fft.b;
      for (int i = 0; i < k; i++) { const float u = p[2 * (i + d)], v = p[2 * (i + d) + 1]; fr[i] = u * cr_[i + d] - v * ci_[i + d]; fi[i] = u * ci_[i + d] + v * cr_[i + d]; }
      for (int i = 0; i < d; i++) { const float u = p[2 * i], v = p[2 * i + 1]; fr[k + i] = u * cr_[i] - v * ci_[i]; fi[k + i] = u * ci_[i] + v * cr_[i]; }
      const auto o = fft.run(); constexpr size_t H = N / 2; std::memcpy(y.r, o.first + H, H * 4); std::memcpy(y.r + H, o.first, H * 4); std::memcpy(y.i, o.second + H, H * 4); std::memcpy(y.i + H, o.second, H * 4);
    }
    lap(3); const int ns = int(sym.size()); if (ns < 4) return R;
    // 8 misses: from then on nothing learned earlier is believed any more [G]. 1.5 carriers: a larger distance means the hint is from another lock
    int known = 999; if (row_hint != 999 && lock_shift != 999 && misses < 8 && std::abs(carrier - lock_shift) < 1.5) {      // row and shift as expected? three rows are enough to see it
      const int b = int(std::lround(carrier - cfo * N / FS)), l = last_l; float nu = 0, de = 0; for (int j = 2; j < std::min(ns, 11); j += 3) { const int r = row_hint + sym[size_t(j)] - sym[0]; if (r < 0 || r >= ROWS) continue; cf acc = 0, pv[2] = {0, 0}; for (int k = 0; k < NP; k++) { const cf v = spec(j, K[pos[l][r][k]] + b) * sg[l][r][k]; acc += v * std::conj(pv[k & 1]); pv[k & 1] = v; de += std::norm(v); } nu += std::abs(acc); }
      // .25 [G]: clean pilots give nearly 1, a wrong row far less
      if (nu > .25f * de && de > 0) known = b; }
    again:;    // once more over all rows when the known one does not fit
    struct Hyp { float s, p; int b, r, l; }; std::vector<Hyp> hy; float top = 0; if (known != 999) { hy.push_back({float(ns), 1, known, row_hint, last_l}); top = float(ns); goto found; } {
    const bool quick = lock_shift != 999 && misses < 8;                        // known shift: look beside it only after misses
    // Between two steps the measured rest jumps from one side to the other. The whole step that goes with it follows from the carrier of the last good capture.
    const int at = quick && std::abs(carrier - lock_shift) < 1.5 ? int(std::lround(carrier - cfo * N / FS)) : lock_shift;
    // 18 carriers = 197 kHz: more than both crystals together should be off [G]
    const int b0 = lock_shift == 999 ? -18 : at - !quick, b1 = lock_shift == 999 ? 18 : at + !quick;
    std::vector<std::array<float, ROWS>> M(ns);
    for (int l = 0; l < 2; l++) for (int b = b0; b <= b1; b++) {
      if ((layout >= 0 && l != layout) || (quick && l != last_l)) continue; l_ = l;
      for (int j = 0; j < ns; j++) for (int r = 0; r < ROWS; r++) {
        if (row_hint != 999 && std::abs(r - (row_hint + sym[j] - sym[0])) > 1) { M[j][r] = 0; continue; }
        float nu = 0, de = 0;
        for (int q = 0; q < NA; q++) {
          cf acc = 0; cf pv[2] = {0, 0};
          for (int k = 0; k < NP; k++) { const cf v = spec(j, K[pos[l_][r][k]] + b) * sg[l_][r][k]; acc += v * std::conj(pv[k & 1]); pv[k & 1] = v; de += std::norm(v); }
          nu += std::abs(acc);
        }
        M[j][r] = nu / std::max(de, 1e-30f);
      }
      float pw = 0;   // band edges only: the VTX leaks carrier at its centre
      for (int j = 0; j < ns; j++) for (int q = 0; q < NA; q++) for (int i = 0; i < NC; i = i == 39 ? NC - 40 : i + 1) pw +=   std::norm(spec(j, K[i] + b));
      // "+ 3", "- 3": at least four rows must overlap with the burst
      for (int r0 = row_hint != 999 ? row_hint - 1 : -sym[ns - 1] + sym[0] + 3; r0 < (row_hint != 999 ? row_hint + 2 : ROWS - 3); r0++) {
        float s = 0; int cnt = 0;
        // .15: a little above what a wrong row gives, so that long wrong overlaps do not win by length [G]
        for (int j = 0; j < ns; j++) { const int r = r0 + sym[j] - sym[0]; if (r >= 0 && r < ROWS) { s += M[j][r] - .15f; cnt++; } }
        if (cnt >= 4) { hy.push_back({s, pw, b, r0, l}); top = std::max(top, s); }
      }
    }
    } found:
    // 1.5 [G]
    if (top < 1.5f) { if (row_hint != 999) { row_hint = 999; goto again; } misses++; return R; }
    // Among nearly equal ones the strongest band edges win: a shift by one pilot distance looks right to the pilots, but then one edge of the band is
    // empty
    const Hyp *h = nullptr; for (auto &q : hy) if (q.s > .9f * top && (!h || q.p > h->p)) h = &q;
    for (auto &q : hy) if (q.p > .98f * h->p && q.s > h->s) h = &q;    // same shift: the better layout
    R.row = h->r; l_ = h->l; (l_ ? two : one)++; R.layout = l_;
    R.sync = true; R.score = h->s / ns; R.shift = h->b; R.cfo = float(cfo + h->b * FS / N);
    R.r0 = std::max(h->r, 0); R.r1 = std::min(h->r + sym[ns - 1] - sym[0], ROWS - 1);
    R.sym0 = (t0 + double(sym[0] - h->r) * L) * 25 / 28;
    lap(4); float kn = 0; int kc = 0;
    // rows 0 and 1 are the header, then four blocks of 12
    for (int g = 0; g < 4; g++) {
      int cnt = 0; for (int j = 0; j < ns; j++) { const int r = h->r + sym[j] - sym[0]; cnt += r >= 2 && r < ROWS && (r - 2) / 12 == g; }
      if (cnt < need) continue;
      whole = false; if (EQ == 9) { int a[12], z[12], n = 0; for (int j = 0; j < ns; j++) { const int r = h->r + sym[j] - sym[0]; if (r >= 2 && r < ROWS && (r - 2) / 12 == g && n < 12) { a[n] = j; z[n++] = r; } } whole = channel(a, z, n, h->b, R.cfo); }
      BlockResult best; best.block = g; best.nsym = cnt; best.bits = bits_hint; bool any = false;
      for (int t = 0; t < 3 && !best.ok; t++) {
        // the usual step first, then the others
        const int m = t == 0 ? bits_hint : t == 1 ? (bits_hint == 6 ? 4 : 6) : (bits_hint == 2 ? 4 : 2); if (any && best.words) break;   // some codewords were right: the modulation is, the block is just damaged
        BlockResult B; B.block = g; B.snr = whole ? bsnr : 0; B.nsym = cnt; B.bits = m; soft = 0; if (cnt < 12) std::fill(F.begin(), F.begin() + m * 18432, int8_t(0)); float ev = 0, kb = 0;
        for (int j = 0; j < ns; j++) {
          const int r = h->r + sym[j] - sym[0]; if (r < 2 || r >= ROWS || (r - 2) / 12 != g) continue;
          float ku; const float nv = m == 6 ? equalise<6>(j, r, h->b, ku) : m == 4 ? equalise<4>(j, r, h->b, ku) : equalise<2>(j, r, h->b, ku); ev += nv; kb += ku;
          int row = (r - 2) % 12;
          if (par >= 0) { const int k = (r - 2) / 2, port = (K[pos[l_][r][par]] & 1), a = k % 3 == 1 ? 1 : -1;   // port = parity of the carrier number
            if (r & 1) { const float sn = float(port ? -a : a); for (auto &v : s) v = std::conj(v) * sn; }
            row = (2 * k + (((5 >> (k % 3)) & 1) ^ port)) % 12; }
          if (sink) std::copy(s, s + ND, sink + size_t(row) * ND);
          m == 6 ? demap8<6>(row, 1) : m == 4 ? demap8<4>(row, 1) : demap8<2>(row, 1);
        }
        // kurtosis only from the first try, the others would count a symbol twice
        if (!any) { kn += kb; kc += cnt; }
        B.evm = 10 * std::log10(ev / cnt); lap(5); ldpc(B); lap(6); if (B.words == 8 * m) record(B); lap(7);
        if (!any || B.words > best.words) best = std::move(B); any = true;
      }
      if (best.ok) bits_hint = best.bits;
      BlockResult &B = best;
      R.blocks.push_back(std::move(B));
    }
    if (kc) R.kurt = kn / kc;
    bool good = false; for (auto &b : R.blocks) good |= b.ok; if (good) { misses = 0; last_l = l_; carrier = double(R.cfo) * N / FS; } else misses++;
    return R;
  }

private:
  // EMAX 10: most edges a check has in either code. VW: words done at once
  static constexpr int TAPS = AVTAPS, G = 16, EMAX = 10, VW = 16;
public:
  cf *sink = nullptr;    // tests: 12 x 1536 equalised points of the last block
  // ITER 25 [G], most blocks need 1 or 2 [M]
  int EQ = 2, ITER = 25; bool whole = false, twice = true;   // EQ: 9 = the whole block at once; 0 = quick, symbol by symbol; 1, 2 = thorough, that many rounds
  // 20 as mean size of a soft bit: other values were no better [M]. 63: two of them still fit into 8 bits
  float QMEAN = 20; int QCAP = 63, MCAP = 63;   // rounds; size of the 8-bit values
private:
  static constexpr double FS = 22.4e6;
  const Tables &T; int K[NC], pos[2][ROWS][NP], dat[2][ROWS][ND]; float sg[2][ROWS][NP], scr[2][ROWS][ND]; int l_ = 0;   // l_: layout in use
  float h[28][TAPS]; int sglo[NP]; float sgc[NP][9]; struct Code { std::vector<int> start, edge, target; int bytes = 0; } code[2];
  std::vector<cf> x[2]; struct Spec { alignas(64) float r[N], i[N]; }; std::vector<Spec> Y = std::vector<Spec>(20); int ny = 0;
  cf spec(int j, int k) const { return {Y[size_t(j)].r[k + N / 2], Y[size_t(j)].i[k + N / 2]}; }
  Fft4 fft;
  double carrier = 1e9;  // of the last good capture, in carrier steps
  int misses = 99, last_l = 1;
  int par = -1;   // active pilot comb of the row just equalised, -1 = both (one-antenna layout)
  float nl[ND]; cf s[ND]; uint8_t hard[48][192]; std::vector<int> gat[2]; struct Rule { uint16_t b, r, k; }; std::array<Rule, 2304> rule[3]; std::vector<uint8_t> sq;   // sq: the scrambling sequence, packed
  std::vector<int8_t> F = std::vector<int8_t>(6 * 18432), Z = std::vector<int8_t>(2304 * 64 + 64); float soft = 0;   // F: soft bits by bit number and carrier; Z: the same with the pieces side by side; soft: their scale for this block

  // 5185: see the constructor
  static int place(int i, int m) { const int n = int(5185L * (i / m) % 18432); return (n / 1536 * 1536 + 1535 - n % 1536) * m + m - 1 - i % m; }
  static int bin(int k) { return k & (N - 1); }

  std::vector<int8_t> b8[2];
public:
  Retime rt; bool retime = true;
  // samples as the chip sends them (Q0 Q1 I0 I1), from sample number a on (even), n of them; what lies behind sample `end` is 0
  void load(const int8_t *q, int a, int n, int end) {
    // TAPS values of silence at both ends, so that the filter never reads outside
    for (auto &v : b8) { v.resize(size_t(n) + TAPS * 2); std::memset(v.data(), 0, TAPS); std::memset(v.data() + TAPS + n, 0, TAPS); } int8_t *re = b8[0].data() + TAPS, *im = b8[1].data() + TAPS; const int m = std::min(n, end - a) & ~1; q += size_t(a) * 2; int i = 0;
#ifdef __ARM_NEON
    for (; i + 16 <= m; i += 16) { const int16x8x2_t v = vld2q_s16(reinterpret_cast<const int16_t *>(q + 2 * i)); vst1q_s8(im + i, vreinterpretq_s8_s16(v.val[0])); vst1q_s8(re + i, vreinterpretq_s8_s16(v.val[1])); }
#endif
    for (; i < m; i += 2) for (int k = 0; k < 2; k++) { im[i + k] = q[2 * i + k]; re[i + k] = q[2 * i + 2 + k]; }
    if (m < n) { std::memset(re + m, 0, size_t(n - m)); std::memset(im + m, 0, size_t(n - m)); }
    if (retime) { rt.find(re, im, m); rt.fix(re, im, m); }
  }
private:
// [M] 5.8 to 1.6 ms a block on an A55. Rounding error at -35 dB, far below the noise of any block that is in doubt
#ifdef __ARM_FEATURE_DOTPROD
  // 8-bit samples, 8-bit taps with the frequency shift inside; the turn left over depends on the first sample's number only.
  int8_t tr[28][TAPS], ti[28][TAPS]; float ts[28][2], tscale = 0; int tmix = 999;
  void taps() {
    tmix = mix20; float top = 0; for (auto &p : h) for (float v : p) top = std::max(top, std::abs(v)); tscale = 127 / top;
    for (int p = 0; p < 28; p++) { int a = 0, b = 0; for (int k = 0; k < TAPS; k++) { const auto z = double(h[p][k]) * tscale * std::polar(1.0, -2 * M_PI * ((mix20 * k) % 20) / 20);   /* polar wants no negative length */ a += tr[p][k] = int8_t(std::lround(z.real())); b += ti[p][k] = int8_t(std::lround(z.imag())); } ts[p][0] = float(a); ts[p][1] = float(b); }
  }
  void resample(int n, float *rms) {
    // 100 = four groups of 25: the last few samples are given up
    static_assert(TAPS % 16 == 0); n = n / 100 * 100; if (tmix != mix20) taps(); constexpr int B = TAPS / 2 - 1;
    const int8_t *re = b8[0].data() + TAPS, *im = b8[1].data() + TAPS; int64_t mr = 0, mi = 0, e = 0;
    // mean first: the chip's own DC lies inside the video when it is tuned beside it
    for (int i = 0; i < n; i++) { mr += re[i]; mi += im[i]; } for (int i = 0; i < n; i++) e += re[i] * re[i] + im[i] * im[i];
    const float ar = float(mr) / float(n), ai = float(mi) / float(n), pw = float(e) / float(n) - ar * ar - ai * ai; rms[0] = 8 * std::sqrt(std::max(pw, 0.f)); const float gn = 1 / (std::sqrt(std::max(pw, 1e-9f)) * tscale);
    float ro[20][2]; for (int i = 0; i < 20; i++) { const auto z = std::polar(double(gn), -2 * M_PI * ((mix20 * i) % 20) / 20); ro[i][0] = float(z.real()); ro[i][1] = float(z.imag()); }
    float dc[28][2]; for (int p = 0; p < 28; p++) { dc[p][0] = ar * ts[p][0] - ai * ts[p][1]; dc[p][1] = ar * ts[p][1] + ai * ts[p][0]; }
    const int m = n / 25 * 28; x[0].resize(size_t(m)); float *o = reinterpret_cast<float *>(x[0].data());
    for (int g = 0; g < n / 25; g += 4, o += 4 * 56) for (int p = 0; p < 28; p++) {     // four groups with the same taps at once
      // 28 output samples from 25 input samples; 56 floats a group
      const int i = g * 25 + p * 25 / 28 - B, q = p * 25 % 28; int32x4_t rr[4], ri[4]; for (int l = 0; l < 4; l++) rr[l] = ri[l] = vdupq_n_s32(0);
      int32x4_t ii[4] = {rr[0], rr[0], rr[0], rr[0]}, ir[4] = {rr[0], rr[0], rr[0], rr[0]};
      for (int k = 0; k < TAPS; k += 16) { const int8x16_t y = vld1q_s8(tr[q] + k), z = vld1q_s8(ti[q] + k);
#pragma clang loop unroll(full)
        for (int l = 0; l < 4; l++) { const int8x16_t u = vld1q_s8(re + i + 25 * l + k), v = vld1q_s8(im + i + 25 * l + k); rr[l] = vdotq_s32(rr[l], u, y); ii[l] = vdotq_s32(ii[l], v, z); ri[l] = vdotq_s32(ri[l], v, y); ir[l] = vdotq_s32(ir[l], u, z); } }
      const float32x2_t d2 = vld1_f32(dc[q]);
#pragma clang loop unroll(full)
      for (int l = 0; l < 4; l++) { const int32x4_t t = vpaddq_s32(vsubq_s32(rr[l], ii[l]), vaddq_s32(ri[l], ir[l])); const float32x2_t f = vsub_f32(vcvt_f32_s32(vpadd_s32(vget_low_s32(t), vget_high_s32(t))), d2);
        // 40: keeps the index positive. The constant is (-1, +1) as two floats: the second half of a complex product
        const float *w2 = ro[(i + 25 * l + 40) % 20]; vst1_f32(o + 56 * l + 2 * p, vadd_f32(vmul_n_f32(f, w2[0]), vmul_f32(vrev64_f32(vmul_n_f32(f, w2[1])), vcreate_f32(0x3f800000bf800000ull)))); } }
  }
#else
  void resample(int n, float *rms) {
    n = n / 25 * 25; std::vector<float> re(n + TAPS * 2), im(n + TAPS * 2);
    for (int a = 0; a < NA; a++) {
      double mr = 0, mi = 0; for (int i = 0; i < n; i++) { re[TAPS + i] = b8[0][size_t(TAPS + i)]; im[TAPS + i] = b8[1][size_t(TAPS + i)]; mr += re[TAPS + i]; mi += im[TAPS + i]; }
      mr /= n; mi /= n; double e = 0; cf rot[20]; for (int i = 0; i < 20; i++) rot[i] = cf(std::polar(1.0, -2 * M_PI * ((mix20 * i) % 20) / 20));
      for (int i = 0; i < n; i++) { re[TAPS + i] -= float(mr); im[TAPS + i] -= float(mi); e += re[TAPS + i] * re[TAPS + i] + im[TAPS + i] * im[TAPS + i]; if (mix20) { const cf t = cf(re[TAPS + i], im[TAPS + i]) * rot[i % 20]; re[TAPS + i] = t.real(); im[TAPS + i] = t.imag(); } }
      rms[a] = float(std::sqrt(e / n)); const float gn = float(1 / std::sqrt(std::max(e / n, 1e-12))); const int m = n / 25 * 28; x[a].resize(m);
      for (int o = 0; o < m; o++) {
        const int num = o * 25, i = num / 28; const float *c = h[num % 28], *r = &re[TAPS + i - (TAPS / 2 - 1)], *q = &im[TAPS + i - (TAPS / 2 - 1)]; float sr = 0, si = 0;
        for (int k = 0; k < TAPS; k++) { sr += c[k] * r[k]; si += c[k] * q[k]; }
        x[a][o] = cf(sr * gn, si * gn);
      }
    }
  }
#endif
// scale of each modulation for power 1: sqrt(42), sqrt(10), sqrt(2)
template <int M> static float slice1(float v) { constexpr float A = M == 6 ? 6.4807407f : M == 4 ? 3.1622777f : 1.4142136f; constexpr int H = (1 << M / 2) - 1; const float q = std::clamp(std::round((v * A + H) * .5f), 0.f, float(H)); return (2 * q - H) / A; }

  // 25 carriers = 273 kHz [G]
  // Moving average of num/den over 25 carriers with repeated ends.
  static void smooth(const cf *num, const float *den, cf *o) {
    constexpr int W = 12; std::complex<double> a = 0; double b = 0; auto at = [](int i) { return std::clamp(i, 0, NC - 1); };
    for (int i = -W; i <= W; i++) { a += std::complex<double>(num[at(i)]); b += den[at(i)]; }
    for (int i = 0; i < NC; i++) { o[i] = cf(a / b); a += std::complex<double>(num[at(i + W + 1)]) - std::complex<double>(num[at(i - W)]); b += den[at(i + W + 1)] - den[at(i - W)]; }
  }
  void chan(const cf *y, const cf *ref, const float *rp, cf *H) {
    cf t[NC], d[NC]; for (int i = 0; i < NC; i++) t[i] = y[i] * std::conj(ref[i]);
    smooth(t, rp, H); for (int i = 0; i < NC; i++) t[i] = (y[i] - H[i] * ref[i]) * std::conj(ref[i]);
    smooth(t, rp, d); for (int i = 0; i < NC; i++) H[i] += d[i];
  }
  // Pilot-aided start, then decision-directed channel + common inter-carrier leakage. Leaves s[]; returns the error power.
  // Without the decision-directed rounds: everything on the full grid of carriers -864..864 (index = carrier + 864), real and imaginary parts apart.
  template <int M> float equalise0(int j, int r, int b, float &ku) {
    constexpr int C = 1729; const float *yr = Y[size_t(j)].r + N / 2 + b - 864, *yi = Y[size_t(j)].i + N / 2 + b - 864; const int *po = pos[l_][r]; const float *sp = sg[l_][r]; int pk[NP]; float vr[NP], vi[NP], fr[NP], fi[NP];
    for (int k = 0; k < NP; k++) { pk[k] = K[po[k]] + 864; vr[k] = yr[pk[k]] * sp[k]; vi[k] = yi[pk[k]] * sp[k]; }
    // 5 times stronger, in 60 % of the pairs [G]: then only one antenna is at work
    int vote[2] = {0, 0}; for (int k = 0; k + 1 < NP; k += 2) { const float p = vr[k] * vr[k] + vi[k] * vi[k], q = vr[k + 1] * vr[k + 1] + vi[k + 1] * vi[k + 1]; vote[0] += p > 5 * q; vote[1] += q > 5 * p; }
    par = l_ && std::max(vote[0], vote[1]) > NP / 2 * .6 ? int(vote[1] > vote[0]) : -1;
    float ar = 0, ai = 0; for (int k = 2; k < NP; k++) { ar += vr[k] * vr[k - 2] + vi[k] * vi[k - 2]; ai += vi[k] * vr[k - 2] - vr[k] * vi[k - 2]; }
    // / 18: pilots of the same comb are 18 carriers apart
    const double sl = std::atan2(double(ai), double(ar)) / 18; alignas(64) float zr[C + 63], zi[C + 63]; float cr[64], ci[64]; for (int i = 0; i < 64; i++) { cr[i] = float(std::cos(-sl * i)); ci[i] = float(std::sin(-sl * i)); }
    for (int o = 0; o < C; o += 64) { const float br = float(std::cos(-sl * (o - 864))), bi = float(std::sin(-sl * (o - 864))); const int e = std::min(64, C - o); for (int i = 0; i < e; i++) { const float pr = br * cr[i] - bi * ci[i], pi = br * ci[i] + bi * cr[i], u = yr[o + i], v = yi[o + i]; zr[o + i] = u * pr - v * pi; zi[o + i] = u * pi + v * pr; } }
    for (int k = 0; k < NP; k++) { vr[k] = zr[pk[k]] * sp[k]; vi[k] = zi[pk[k]] * sp[k]; }
    float nv = 1e-9f; const int st = par < 0 ? 1 : 2, n = NP / st, o = par < 0 ? 0 : par;
    // nv: noise = what the fit leaves over
    for (int k = 0; k < n; k++) { float tr_ = 0, ti_ = 0; const int a = o + st * std::min(std::max(k - 4, 0), n - 9); const float *g = sgc[k < n - 5 ? k : NP - n + k]; for (int c = 0; c < 9; c++) { tr_ += vr[a + st * c] * g[c]; ti_ += vi[a + st * c] * g[c]; } fr[k] = tr_; fi[k] = ti_; const float x_ = vr[o + st * k] - tr_, y_ = vi[o + st * k] - ti_; nv += (x_ * x_ + y_ * y_) / float(n); }
    // channel: straight lines between the pilots, flat outside; then z / channel in place, and 1 / weight
    alignas(64) float id[C + 63]; const int w = 9 * st, k0 = pk[o];
    auto part = [&](int from, int to, float hr, float hi, float dr, float di) { for (int i = from; i < to; i++) { const float t = float(i - from), a = hr + dr * t, c = hi + di * t, q = 1 / (a * a + c * c + 1e-30f), u = zr[i], v = zi[i]; zr[i] = (a * u + c * v) * q; zi[i] = (a * v - c * u) * q; id[i] = nv * q; } };
    part(0, k0, fr[0], fi[0], 0, 0); for (int c = 0; c + 1 < n; c++) part(k0 + c * w, k0 + (c + 1) * w, fr[c], fi[c], (fr[c + 1] - fr[c]) / float(w), (fi[c + 1] - fi[c]) / float(w)); part(k0 + (n - 1) * w, C, fr[n - 1], fi[n - 1], 0, 0);
    float *S = reinterpret_cast<float *>(s), dn[ND], er[ND]; const int *da = dat[l_][r]; const float *sc = scr[l_][r];
    for (int d = 0; d < ND; d++) { const int i = da[d] + (da[d] >= 864); S[2 * d] = zr[i] * sc[d]; S[2 * d + 1] = zi[i] * sc[d]; dn[d] = id[i]; }
    // kurtosis of the points: 1.38 for 64QAM, 1.32 for 16QAM, 1 for QPSK (calculated); noise pulls it towards 2
    float p2 = 0, p4 = 0; for (int d = 0; d < ND; d++) { const float u = S[2 * d], v = S[2 * d + 1], p = u * u + v * v, x_ = u - slice1<M>(u), y_ = v - slice1<M>(v); p2 += p; p4 += p * p; er[d] = std::min(x_ * x_ + y_ * y_, 1.f); } ku = p4 * float(ND) / (p2 * p2);
    float so[ND / 4]; for (int i = 0; i < ND / 4; i++) so[i] = er[4 * i + 1]; std::nth_element(so, so + ND / 8, so + ND / 4);    // median for the display, a quarter is enough
    constexpr int W = 12; float ex[ND + 2 * W + 2]; for (int i = 0; i < W; i++) ex[i] = er[0]; std::memcpy(ex + W, er, sizeof er); for (int i = 0; i < W + 2; i++) ex[W + ND + i] = er[ND - 1];
    // 2e-4 = -37 dB: no carrier is ever believed more than that [G]
    float a = 0; for (int i = 0; i < 2 * W + 1; i++) a += ex[i]; for (int d = 0; d < ND; d++) { nl[d] = a; a += ex[d + 2 * W + 1] - ex[d]; } for (int d = 0; d < ND; d++) nl[d] = std::max(std::max(nl[d] * (1.f / (2 * W + 1)), dn[d]), 2e-4f);
    // .69 = ln 2: the median of an exponential distribution divided by its mean
    return so[ND / 8] / .69f;
  }
  // The whole block at once: the channel stays the same over its 12 symbols (1.2 ms) but for one phase each, so all their pilots together measure it: one on every third carrier, twice.
  // Against one symbol at a time this is about 12 dB less noise in the estimate, and cheaper. Only for one antenna at work in the two-antenna layout. false: use the other equalisers.
  static constexpr int NQ = 576, QW = 12; float wr[1792] = {}, wi[1792] = {}, bn[ND + 0], th[ROWS][2], qc[2 * QW + 1][2 * QW + 1]; int bport = 0; float bsnr = 0; bool qready = false;   // wr, wi: 1 / channel on the grid -864 .. 864; bn: noise by carrier
  float binv[1792];
  // cfo: carrier error in Hz. The VTX's samples run fast or slow by the same share as its carrier: over a block the symbols slide by a fraction of a sample, seen as a slope over the carriers.
  float dr[ROWS] = {}, ig[ROWS] = {};
  bool channel(const int *js, const int *rs, int n, int b, double cfo) {
    // fewer than 8 symbols: the pilots do not cover the grid
    if (!l_ || n < 8) return false;
    // 25 grid points (75 carriers), second order [G]: each point has two pilots from the 12 symbols
    if (!qready) { qready = true; for (int o = 0; o <= 2 * QW; o++) { double S[5] = {}; for (int k = 0; k <= 2 * QW; k++) { double x = k - o, q = 1; for (double &v : S) { v += q; q *= x; } } const double d = S[0] * (S[2] * S[4] - S[3] * S[3]) - S[1] * (S[1] * S[4] - S[3] * S[2]) + S[2] * (S[1] * S[3] - S[2] * S[2]), a0 = (S[2] * S[4] - S[3] * S[3]) / d, a1 = -(S[1] * S[4] - S[2] * S[3]) / d, a2 = (S[1] * S[3] - S[2] * S[2]) / d; for (int k = 0; k <= 2 * QW; k++) { const double x = k - o; qc[o][k] = float(a0 + a1 * x + a2 * x * x); } } }
    static thread_local cf v[12][2][NP / 2]; cf c[12][2]; float P[2] = {0, 0};
    // 14 carriers round the centre are left out: the VTX's own carrier leaks there, -17.6 dB [M]
    for (int i = 0; i < n; i++) for (int o = 0; o < 2; o++) { const int *po = pos[l_][rs[i]]; const float *sp = sg[l_][rs[i]]; cf a = 0, last = 0; for (int k = 0; k < NP / 2; k++) { const int x = K[po[2 * k + o]]; const cf u = spec(js[i], x + b) * sp[2 * k + o]; v[i][o][k] = u; if (std::abs(x) > 14) { a += u * std::conj(last); last = u; } else last = 0; } c[i][o] = a; P[(o ^ rs[i]) & 1] += std::abs(a); }
    // .4 [G]: otherwise both antennas are on, and the other equalisers must do it
    const int port = P[1] > P[0]; if (P[1 - port] > .4f * P[port]) return false; bport = port;
    int cb[12]; cf A = 0; for (int i = 0; i < n; i++) { cb[i] = (port ^ rs[i]) & 1; A += c[i][cb[i]]; }
    const double sl = std::arg(A) / 18; float cs[NQ], sn[NQ]; for (int q = 0; q < NQ; q++) { cs[q] = float(std::cos(-sl * (3 * q - 862))); sn[q] = float(std::sin(-sl * (3 * q - 862))); }
    // 5839e6: carrier and sample clock come from the same crystal in the VTX, so the one error gives the other. [M] measured .0601, calculated .0628
    // samples a block
    const double dq = 2 * M_PI / N * L * cfo / 5839e6; int q0[12]; for (int i = 0; i < n; i++) { dr[rs[i]] = float(-dq * (i - (n - 1) * .5)); const cf d1 = std::polar(1.f, dr[rs[i]] * 18); q0[i] = (K[pos[l_][rs[i]][cb[i]]] + 862) / 3; cf w = std::polar(1.f, dr[rs[i]] * float(3 * q0[i] - 862)); for (int k = 0; k < NP / 2; k++) { cf &u = v[i][cb[i]][k]; const int q = q0[i] + 6 * k; u *= w; w *= d1; u = {u.real() * cs[q] - u.imag() * sn[q], u.real() * sn[q] + u.imag() * cs[q]}; } }
    // turn from symbol to symbol: from symbols with pilots at the same place, six apart
    cf D = 0; for (int i = 0; i + 6 < n; i++) if (q0[i] == q0[i + 6]) for (int k = 0; k < NP / 2; k++) D += v[i + 6][cb[i + 6]][k] * std::conj(v[i][cb[i]][k]);
    // that is only known in steps of 60 degrees: roughly from neighbouring symbols (pilots in between taken from both sides)
    cf Z1 = 0; for (int i = 0; i + 1 < n; i++) { const cf *u = v[i][cb[i]], *w = v[i + 1][cb[i + 1]]; const int d = q0[i + 1] - q0[i], o = d < 0; const float t = float((d + 6) % 6) / 6; for (int k = 1; k < NP / 2 - 1; k++) Z1 += w[k] * std::conj(u[k - o] * (1 - t) + u[k - o + 1] * t); }
    // 1.0472 = 60 degrees
    float de = std::arg(D) / 6; de += 1.04719755f * std::round((std::arg(Z1) - de) / 1.04719755f); cf ph[12]; float gg[12]; for (int i = 0; i < n; i++) ph[i] = std::polar(1.f, -de * float(i)), gg[i] = 1;   // ph: 1 / gain of the symbol (the strength can jump by 4 dB in the middle of a burst), gg: |gain|^2
    cf h[NQ], raw[NQ]; float cnt[NQ];
    for (int round = 0; round < 2; round++) {
      std::fill(raw, raw + NQ, cf(0)); std::fill(cnt, cnt + NQ, 0.f); for (int i = 0; i < n; i++) for (int k = 0; k < NP / 2; k++) { const int q = q0[i] + 6 * k; raw[q] += v[i][cb[i]][k] * ph[i] * gg[i]; cnt[q] += gg[i]; }
      for (int q = 0; q < NQ; q++) { if (cnt[q] == 0) return false; raw[q] *= 1 / cnt[q]; }
      // 281 .. 293: 18 carriers to either side of the centre (3 x 287 - 861 = 0), replaced by a straight line between their neighbours [M: the leak; G:
      // the width]
      { constexpr int a = 281, e = 293; const cf x = (raw[a - 1] + raw[a - 2] + raw[a - 3] + raw[a - 4]) * .25f, y = (raw[e] + raw[e + 1] + raw[e + 2] + raw[e + 3]) * .25f; for (int q = a; q < e; q++) raw[q] = x + (y - x) * (float(q - a + 1) / float(e - a + 1)); }    // the VTX's own carrier leaks at its centre
      for (int q = 0; q < NQ; q++) { const int lo = std::clamp(q - QW, 0, NQ - 1 - 2 * QW); const float *g = qc[q - lo]; float x = 0, y = 0; const float *p = reinterpret_cast<const float *>(raw + lo); for (int k = 0; k <= 2 * QW; k++) { x += p[2 * k] * g[k]; y += p[2 * k + 1] * g[k]; } h[q] = {x, y}; }
      for (int i = 0; i < n; i++) { cf a = 0; float hh = 0, vv = 0; for (int k = 0; k < NP / 2; k++) { const cf u = v[i][cb[i]][k], w = h[q0[i] + 6 * k]; a += u * std::conj(w); hh += std::norm(w); vv += std::norm(u); }
        // 4 and .2 [G]: a strength is only corrected as far as it stands out from the noise. [M] it can jump by 4 dB in the middle of a burst; whether
        // the VTX or our receiver does it is open
        const float g = std::abs(a) / std::max(hh, 1e-20f), s2 = std::max(vv - g * g * hh, 0.f) / (NP / 2) / std::max(hh, 1e-20f), d = g - 1, gs_ = std::max(1 + d * std::max(0.f, 1 - 4 * s2 / std::max(d * d, 1e-12f)), .2f);   // a small difference is only noise
        gg[i] = gs_ * gs_; ph[i] = std::conj(a) / std::max(std::abs(a), 1e-20f) / gs_; }
    }
    // noise by frequency, from what the pilots leave
    float e2[NQ] = {}; for (int i = 0; i < n; i++) for (int k = 0; k < NP / 2; k++) { const int q = q0[i] + 6 * k; e2[q] += std::norm(v[i][cb[i]][k] * ph[i] - h[q]) * gg[i]; } { float c2[NQ] = {}; for (int i = 0; i < n; i++) for (int k = 0; k < NP / 2; k++) c2[q0[i] + 6 * k] += 1; for (int q = 0; q < NQ; q++) e2[q] /= c2[q]; }
    float nq[NQ]; { constexpr int H = 9; float a = 0; for (int k = -H; k <= H; k++) a += e2[std::clamp(k, 0, NQ - 1)]; for (int q = 0; q < NQ; q++) { nq[q] = a / (2 * H + 1); a += e2[std::min(q + H + 1, NQ - 1)] - e2[std::max(q - H, 0)]; } }
    // 275 .. 299: the leaking centre again, with a margin
    { double a = 0, b2 = 0; for (int q = 12; q < NQ - 12; q++) if (q < 275 || q > 299) a += e2[q], b2 += std::norm(h[q]); bsnr = float(10 * std::log10(b2 / std::max(a, 1e-30))); }     // signal / noise at the pilots: the same measure for every modulation
    // 1 / channel for every carrier, with the slope put back
    for (int i = 0; i < 1729; i++) { const float u = float(i - 2) / 3; const int q = std::clamp(int(u), 0, NQ - 2); const float t = std::clamp(u - float(q), 0.f, 1.f); const float x = h[q].real() + (h[q + 1].real() - h[q].real()) * t, y = h[q].imag() + (h[q + 1].imag() - h[q].imag()) * t, z = 1 / (x * x + y * y + 1e-30f); wr[i] = x * z; wi[i] = -y * z; binv[i] = z * nq[q]; }
    float cr[64], ci[64]; for (int i = 0; i < 64; i++) { cr[i] = float(std::cos(-sl * i)); ci[i] = float(std::sin(-sl * i)); }
    for (int o = 0; o < 1729; o += 64) { const float br = float(std::cos(-sl * (o - 864))), bi = float(std::sin(-sl * (o - 864))); for (int i = 0; i < 64 && o + i < 1729; i++) { const float pr = br * cr[i] - bi * ci[i], pi = br * ci[i] + bi * cr[i], x = wr[o + i], y = wi[o + i]; wr[o + i] = x * pr - y * pi; wi[o + i] = x * pi + y * pr; } }
    for (int i = 0; i < n; i++) { th[rs[i]][0] = ph[i].real(); th[rs[i]][1] = ph[i].imag(); ig[rs[i]] = 1 / gg[i]; bcomb[rs[i]] = cb[i]; }
    return true;
  }
  int bcomb[ROWS] = {};
  template <int M> float equalise9(int j, int r, int b, float &ku) {   // one symbol, after channel()
    par = bcomb[r]; constexpr int C = 1729; const float *yr = Y[size_t(j)].r + N / 2 + b - 864, *yi = Y[size_t(j)].i + N / 2 + b - 864; alignas(64) float zr[C + 63], zi[C + 63]; const float c = th[r][0], d_ = th[r][1];
    float cr[64], ci[64]; for (int i = 0; i < 64; i++) { cr[i] = std::cos(dr[r] * float(i)); ci[i] = std::sin(dr[r] * float(i)); }
    for (int o = 0; o < C; o += 64) { const cf z = cf(c, d_) * std::polar(1.f, dr[r] * float(o - 864)); const float zx = z.real(), zy = z.imag(); for (int i = 0; i < 64; i++) { const float p = zx * cr[i] - zy * ci[i], q = zx * ci[i] + zy * cr[i], x = yr[o + i], y = yi[o + i], u = x * wr[o + i] - y * wi[o + i], v = x * wi[o + i] + y * wr[o + i]; zr[o + i] = u * p - v * q; zi[o + i] = u * q + v * p; } }
    float *S = reinterpret_cast<float *>(s), dn[ND], er[ND]; const int *da = dat[l_][r]; const float *sc = scr[l_][r];
    for (int d = 0; d < ND; d++) { const int i = da[d] + (da[d] >= 864); S[2 * d] = zr[i] * sc[d]; S[2 * d + 1] = zi[i] * sc[d]; dn[d] = binv[i] * ig[r]; }
    return noise<M>(dn, er, ku);
  }
  template <int M> float noise(const float *dn, float *er, float &ku) {     // how far the points lie from the nearest allowed one, averaged over 25 carriers, but not below what the pilots say
    const float *S = reinterpret_cast<const float *>(s);
    float p2 = 0, p4 = 0; for (int d = 0; d < ND; d++) { const float u = S[2 * d], v = S[2 * d + 1], p = u * u + v * v, x_ = u - slice1<M>(u), y_ = v - slice1<M>(v); p2 += p; p4 += p * p; er[d] = std::min(x_ * x_ + y_ * y_, 1.f); } ku = p4 * float(ND) / (p2 * p2);
    float so[ND / 4]; for (int i = 0; i < ND / 4; i++) so[i] = er[4 * i + 1]; std::nth_element(so, so + ND / 8, so + ND / 4);
    constexpr int W = 12; float ex[ND + 2 * W + 2]; for (int i = 0; i < W; i++) ex[i] = er[0]; std::memcpy(ex + W, er, ND * sizeof(float)); for (int i = 0; i < W + 2; i++) ex[W + ND + i] = er[ND - 1];
    float a = 0; for (int i = 0; i < 2 * W + 1; i++) a += ex[i]; for (int d = 0; d < ND; d++) { nl[d] = a; a += ex[d + 2 * W + 1] - ex[d]; } for (int d = 0; d < ND; d++) nl[d] = std::max(std::max(nl[d] * (1.f / (2 * W + 1)), dn[d]), 2e-4f);
    return so[ND / 8] / .69f;
  }
  template <int M> float equalise(int j, int r, int b, float &ku) {
    if (whole) return equalise9<M>(j, r, b, ku);
    if (EQ == 0 || EQ == 9) return equalise0<M>(j, r, b, ku);
    // kept for blocks that fail with the quick way: much slower, but it also takes out what leaks from the four neighbouring carriers
    int vote[2] = {0, 0};   // neighbouring pilots: does one comb clearly dominate? (votes: the DC spike of the receiver must not decide)
    for (int k = 0; k + 1 < NP; k += 2) { double p[2] = {0, 0}; for (int q = 0; q < NA; q++) for (int h = 0; h < 2; h++) p[h] += std::norm(spec(j, K[pos[l_][r][k + h]] + b));
      if (p[0] > 5 * p[1]) vote[0]++; if (p[1] > 5 * p[0]) vote[1]++; }
    par = std::max(vote[0], vote[1]) > NP / 2 * .6 ? int(vote[1] > vote[0]) : -1;
    if (!l_) par = -1;
    cf z[2][NC], H[NC]; cf num[NC]; float den[NC]; std::fill(num, num + NC, cf(0)); std::fill(den, den + NC, 0.f);
    for (int q = 0; q < NA; q++) {
      for (int i = 0; i < NC; i++) z[q][i] = spec(j, K[i] + b);
      cf v[NP], f[NP], acc = 0; for (int k = 0; k < NP; k++) { v[k] = z[q][pos[l_][r][k]] * sg[l_][r][k]; if (k > 1) acc += v[k] * std::conj(v[k - 2]); }
      const float sl = std::arg(acc) / 18; for (int i = 0; i < NC; i++) z[q][i] *= std::polar(1.f, -sl * K[i]);
      for (int k = 0; k < NP; k++) v[k] = z[q][pos[l_][r][k]] * sg[l_][r][k];
      float nv = 1e-9f; const int st = par < 0 ? 1 : 2, n = NP / st, o = par < 0 ? 0 : par;    // pilots o, o+st, ...
      for (int k = 0; k < n; k++) { cf t = 0; for (int c = 0; c < 9; c++) t += v[o + st * (std::min(std::max(k - 4, 0), n - 9) + c)] * sgc[k < n - 5 ? k : NP - n + k][c]; f[k] = t; nv += std::norm(v[o + st * k] - t) / n; }
      const int k0 = K[pos[l_][r][o]];
      for (int i = 0; i < NC; i++) { const float u = (K[i] - k0) / (9.f * st); const int c = std::clamp(int(std::floor(u)), 0, n - 2); const float a = std::clamp(u - c, 0.f, 1.f); H[i] = f[c] * (1 - a) + f[c + 1] * a; num[i] += std::conj(H[i]) * z[q][i] / nv; den[i] += std::norm(H[i]) / nv; }
    }
    double p2 = 0, p4 = 0;
    for (int d = 0; d < ND; d++) { const int i = dat[l_][r][d]; s[d] = num[i] / den[i] * scr[l_][r][d]; const double p = std::norm(s[d]); p2 += p; p4 += p * p; }
    ku = float(p4 / ND / (p2 / ND * p2 / ND));
    cf ref[NC], xx[NC], y[NC]; float rp[NC]; for (int k = 0; k < NP; k++) ref[pos[l_][r][k]] = par >= 0 && (k & 1) != par ? 0.f : sg[l_][r][k];
    for (int it = 0; it < EQ; it++) {
      for (int d = 0; d < ND; d++) ref[dat[l_][r][d]] = cf(slice1<M>(s[d].real()), slice1<M>(s[d].imag())) * scr[l_][r][d];
      for (int i = 0; i < NC; i++) { rp[i] = std::norm(ref[i]); num[i] = 0; den[i] = 0; }
      for (int q = 0; q < NA; q++) {
        chan(z[q], ref, rp, H); for (int i = 0; i < NC; i++) xx[i] = H[i] * ref[i];
        static const int D[4] = {-2, -1, 1, 2}; float Ar[4][5] = {}, Ai[4][5] = {}; std::complex<double> A[4][5];
        float ur[5][NC], ui[5][NC];                                            // the four neighbours of each carrier, and the error
        for (int a = 0; a < 4; a++) for (int i = 0; i < NC; i++) { const int k = i - D[a]; const cf v = xx[k < 0 ? k + NC : k >= NC ? k - NC : k]; ur[a][i] = v.real(); ui[a][i] = v.imag(); }
        for (int i = 0; i < NC; i++) { ur[4][i] = z[q][i].real() - xx[i].real(); ui[4][i] = z[q][i].imag() - xx[i].imag(); }
        for (int a = 0; a < 4; a++) for (int c = a; c < 5; c++) { float sr = 0, si = 0; for (int i = 0; i < NC; i++) { sr += ur[a][i] * ur[c][i] + ui[a][i] * ui[c][i]; si += ur[a][i] * ui[c][i] - ui[a][i] * ur[c][i]; } Ar[a][c] = sr; Ai[a][c] = si; if (c < 4) { Ar[c][a] = sr; Ai[c][a] = -si; } }
        for (int a = 0; a < 4; a++) for (int c = 0; c < 5; c++) A[a][c] = {Ar[a][c], Ai[a][c]};
        for (int a = 0; a < 4; a++) { A[a][a] += 1e-9;
        // Gauss elimination without a pivot search: the matrix is positive definite
        const auto pv = A[a][a]; for (auto &v : A[a]) v /= pv; for (int c = 0; c < 4; c++) if (c != a) { const auto f = A[c][a]; for (int k = 0; k < 5; k++) A[c][k] -= f * A[a][k]; } }
        for (int a = 0; a < 4; a++) { const float cr = float(A[a][4].real()), ci = float(A[a][4].imag()); for (int i = 0; i < NC; i++) { ur[4][i] -= cr * ur[a][i] - ci * ui[a][i]; ui[4][i] -= cr * ui[a][i] + ci * ur[a][i]; } }
        for (int i = 0; i < NC; i++) y[i] = xx[i] + cf(ur[4][i], ui[4][i]);
        chan(y, ref, rp, H); float nv = 1e-9f; for (int i = 0; i < NC; i++) nv += std::norm(y[i] - H[i] * ref[i]) / NC;
        for (int i = 0; i < NC; i++) { num[i] += std::conj(H[i]) * y[i] / nv; den[i] += std::norm(H[i]) / nv; }
      }
      for (int d = 0; d < ND; d++) { const int i = dat[l_][r][d]; s[d] = num[i] / den[i] * scr[l_][r][d]; }
    }
    // error power per carrier: local average of the decision error, at least what the channel estimate implies
    float er[ND]; double e = 0; for (int d = 0; d < ND; d++) { er[d] = std::min(std::norm(s[d] - cf(slice1<M>(s[d].real()), slice1<M>(s[d].imag()))), 1.f); }
    std::vector<float> so(er, er + ND); std::nth_element(so.begin(), so.begin() + ND / 2, so.end()); e = so[ND / 2] / .69;    // median, so a few dead carriers do not count
    constexpr int W = 12; double a = 0; for (int d = -W; d <= W; d++) a += er[std::clamp(d, 0, ND - 1)];
    for (int d = 0; d < ND; d++) { nl[d] = std::max({float(a / (2 * W + 1)), 1 / den[dat[l_][r][d]], 2e-4f}); a += er[std::min(d + W + 1, ND - 1)] - er[std::max(d - W, 0)]; }
    return float(e);
  }
  // Soft bits of one row (max-log Gray, the outer steps of the sign bit left out), straight to 8 bits: F[bit][row * 1536 + 1535 - d]. Bit numbers from the last one: 0 = lowest bit of Q.
  template <int M> void demap8(int row, float add) {
    constexpr float A = M == 6 ? 1 / 6.4807407f : M == 4 ? 1 / 3.1622777f : 1 / 1.4142136f; constexpr int H = M / 2; const float *S = reinterpret_cast<const float *>(s); alignas(64) float g[ND], I[ND], Q[ND];
    for (int d = 0; d < ND; d++) { g[d] = 4 * A / nl[d]; I[d] = S[2 * d]; Q[d] = S[2 * d + 1]; }
    // "soft" makes the mean size of all soft bits QMEAN, whatever the signal; 60 keeps a few very sure ones from deciding it [G]
    if (soft == 0) { double t = 0; for (int d = 0; d < ND; d++) { float a = std::abs(I[d]), b = std::abs(Q[d]), u = a + b; if constexpr (M >= 4) u += std::abs(a - (M == 6 ? 4 : 2) * A) + std::abs(b - (M == 6 ? 4 : 2) * A); if constexpr (M == 6) u += std::abs(std::abs(a - 4 * A) - 2 * A) + std::abs(std::abs(b - 4 * A) - 2 * A); t += std::min(u * g[d], 60.f * M); } soft = float(QMEAN * ND * M / std::max(t, 1e-9)); }
    const float k = soft * add; for (int d = 0; d < ND; d++) g[d] *= k;
    auto put = [&](int b, auto &&f) { int8_t *__restrict o = &F[size_t(b) * 18432 + size_t(row) * 1536]; alignas(64) int8_t t[ND]; for (int d = 0; d < ND; d++) { const float v = std::clamp(f(d) * g[d], -63.f, 63.f); t[d] = int8_t(int(v + std::copysign(.5f, v))); } for (int d = 0; d < ND; d++) o[d] = t[ND - 1 - d]; };
    put(M - 1, [&](int d) { return -I[d]; }); put(H - 1, [&](int d) { return Q[d]; });
    if constexpr (M == 4) { put(2, [&](int d) { return 2 * A - std::abs(I[d]); }); put(0, [&](int d) { return 2 * A - std::abs(Q[d]); }); }
    if constexpr (M == 6) { put(4, [&](int d) { return 4 * A - std::abs(I[d]); }); put(3, [&](int d) { return 2 * A - std::abs(std::abs(I[d]) - 4 * A); }); put(1, [&](int d) { return 4 * A - std::abs(Q[d]); }); put(0, [&](int d) { return 2 * A - std::abs(std::abs(Q[d]) - 4 * A); }); }
  }
  static void turn16(const int8_t *a, int step, int8_t *o, int ostep) {   // 16 rows of 16 bytes -> columns
#ifdef __ARM_NEON
    int8x16_t r[16], t[16]; for (int i = 0; i < 16; i++) r[i] = vld1q_s8(a + i * step);
    for (int n = 0; n < 2; n++) { for (int i = 0; i < 8; i++) { t[2 * i] = vzip1q_s8(r[i], r[i + 8]); t[2 * i + 1] = vzip2q_s8(r[i], r[i + 8]); } for (int i = 0; i < 8; i++) { r[2 * i] = vzip1q_s8(t[i], t[i + 8]); r[2 * i + 1] = vzip2q_s8(t[i], t[i + 8]); } }
    for (int i = 0; i < 16; i++) vst1q_s8(o + i * ostep, r[i]);
#else
    for (int i = 0; i < 16; i++) for (int k = 0; k < 16; k++) o[i * ostep + k] = a[k * step + i];
#endif
  }
  // Layered normalised min-sum on 8-bit values, 16 codewords at a time.
  std::vector<b16> tot = std::vector<b16>(2304), msg;
  void ldpc(BlockResult &B) {
    B.words = 0; const Code *Cp = &code[0]; const b16 zero = v_set(0), cap = v_set(MCAP); bool ok[48];
    const int M = B.bits, R_ = 2304 / M, P_ = 8 * M; for (int b = 0; b < M; b++) { int8_t *z = &Z[size_t(b) * size_t(R_) * 64]; const int8_t *f = &F[size_t(b) * 18432]; for (int k = 0; k < P_; k += 16) for (int q = 0; q < R_; q += 16) turn16(f + k * R_ + q, R_, z + q * 64 + k, 64); for (int q = 0; q < R_; q++) std::memcpy(z + q * 64 + P_, z + q * 64, 16); }
    const auto &ru = rule[M / 2 - 1]; for (int g = 0; g < 8 * B.bits; g += VW) {
      alignas(16) int8_t t16[16];
      // [M] a decoder that got stuck with one factor often comes through with the other
      b16 bad = zero; for (int pass = 0; pass < 2; pass++) {      // a second time with a smaller factor when it nearly came right: other mistakes get stuck
      for (int i = 0; i < 2304; i++) { const Rule &u = ru[size_t(i)]; int k = u.k + g; if (k >= P_) k -= P_; tot[i] = v_load(&Z[(size_t(u.b) * size_t(R_) + u.r) * 64 + size_t(k)]); }
      // [M] with this choice still nothing false was accepted in about 86,000 blocks of noise and damaged ones. Counting 96 of the checks is enough
      if (g == 0 && pass == 0 && M == 6) { int open[2] = {}; for (int h = 0; h < 2; h++) { const Code &C = code[h]; const int m = int(C.target.size()); alignas(16) int8_t t8[16]; for (int c = 0; c < m; c += m / 96) { b16 p = C.target[size_t(c)] ? v_set(-1) : zero; for (int e = C.start[size_t(c)]; e < C.start[size_t(c) + 1]; e++) p = v_xor(p, tot[C.edge[size_t(e)]]); v_store(t8, p); for (int w = 0; w < VW; w++) open[h] += t8[w] < 0; } } B.high = open[1] < open[0]; Cp = &code[B.high]; }      // which code? the one with fewer open checks
      const Code &C = *Cp; const int mt = int(C.target.size()); msg.resize(C.edge.size());
      std::fill(msg.begin(), msg.end(), zero); bool lost = false;
      for (int it = 0;; it++) {
        bad = zero;
        for (int c = 0; c < mt; c++) { b16 p = C.target[c] ? v_set(-1) : zero, z = zero; for (int e = C.start[c]; e < C.start[c + 1]; e++) { const b16 t = tot[C.edge[e]]; p = v_xor(p, t); z = v_or(z, v_eq(t, zero)); } bad = v_or(bad, v_or(v_signs(p), z)); if ((c & 31) == 31 && v_all(bad)) break; }
        // 17 and 25 [M]: 2/3 code: 25 gained 0.2 dB. Every fourth check is counted
        if (it == 6 && v_any(bad)) {      // hopeless? What came right in the end never had more than 7 % of its checks open here, noise has 27 %
          int un[VW] = {}, k = 0, lo = 1 << 30; alignas(16) int8_t t8[16]; for (int c = 0; c < mt; c += 4, k++) { b16 p = C.target[c] ? v_set(-1) : zero; for (int e = C.start[c]; e < C.start[c + 1]; e++) p = v_xor(p, tot[C.edge[e]]); v_store(t8, p); for (int w = 0; w < VW; w++) un[w] += t8[w] < 0; }
          lo = 0; for (int w = 0; w < VW; w++) lo = std::max(lo, un[w]); if (lo > k * (Cp == &code[1] ? 25 : 17) / 100) lost = true; }
        if (!v_any(bad) || it == ITER || lost) { ITs += it; ITn++; break; }
        for (int c = 0; c < mt; c++) {
          const int a = C.start[c], n = C.start[c + 1] - a; b16 t[EMAX], ab[EMAX], m1 = v_set(127), m2 = m1, sg_ = C.target[c] ? v_set(-1) : zero;
          for (int e = 0; e < n; e++) { t[e] = v_sub(tot[C.edge[a + e]], msg[a + e]); ab[e] = v_abs(t[e]); sg_ = v_xor(sg_, t[e]); m2 = v_min(m2, v_max(ab[e], m1)); m1 = v_min(m1, ab[e]); }
          m1 = v_min(m1, cap); m2 = v_min(m2, cap); const b16 r1 = pass ? v_34(m1) : v_1316(m1), r2 = pass ? v_34(m2) : v_1316(m2);
          for (int e = 0; e < n; e++) { const b16 nm = v_neg_if(v_xor(sg_, t[e]), v_sel(v_eq(v_min(ab[e], cap), m1), r2, r1)); msg[a + e] = nm; tot[C.edge[a + e]] = v_add(t[e], nm); }
        }
      }
      if (!v_any(bad) || lost || !twice) break; }
      alignas(16) int8_t bd[16]; v_store(bd, bad); for (int w = 0; w < VW; w++) { ok[g + w] = !bd[w]; B.words += !bd[w]; } if (v_any(bad)) return;      // one word missing: the block is lost, the others do not help
      // "turned by one": the encoder starts each square one bit later than the standard's drawing [M]
      for (int i = 0; i < Cp->bytes; i++) {     // the 1152 (1536) data bits, eight at a time; each 96 are turned by one
        alignas(16) uint8_t o[16]; const int a = i / 12 * 96, c = i % 12 * 8;
#ifdef __ARM_NEON
        uint8x16_t v = vdupq_n_u8(0); for (int k = 0; k < 8; k++) v = vsraq_n_u8(vshlq_n_u8(v, 1), vreinterpretq_u8_s8(tot[size_t(a + (c + k + 1) % 96)]), 7); vst1q_u8(o, v);
#else
        std::memset(o, 0, 16); for (int k = 0; k < 8; k++) { v_store(t16, tot[size_t(a + (c + k + 1) % 96)]); for (int w = 0; w < VW; w++) o[w] = uint8_t(o[w] << 1 | (t16[w] < 0)); }
#endif
        for (int w = 0; w < VW; w++) hard[g + w][i] = o[w]; }
    }
  }
  void record(BlockResult &B) {
    // turn 28: the codewords of a 64QAM block begin with number 28 [M]; the other modulations begin with 0 [M]
    const int nw = 8 * B.bits, nr = nw / 2, turn = B.bits == 6 ? 28 : 0; const int W = code[B.high].bytes, V = 2 * W; std::vector<uint8_t> o(size_t(nr * V)); for (int w = 0; w < nw; w++) { const uint8_t *h = hard[(w + turn) % nw], *q = &sq[size_t(w * W)]; uint8_t *z = &o[size_t(w * W)]; for (int i = 0; i < W; i++) z[i] = h[i] ^ q[i]; }
    // The header is repeated in each row, so it can be checked against itself; 5a ends it. There is no checksum we know of. [M] nothing wrong got
    // through in 114,000 blocks of noise
    for (int r = 1; r < nr; r++) if (std::memcmp(&o[0], &o[size_t(r * V)], 8)) return;
    if (o[7] != 0x5a) return;
    // the offset of the video is given in units of 1/32 byte [M]; why is not known
    const int len = o[1] << 8 | o[2]; const size_t off = ((uint32_t(o[3]) << 24 | o[4] << 16 | o[5] << 8 | o[6]) / 32);
    std::vector<uint8_t> d; d.reserve(9024); for (int r = 0; r < nr; r++) d.insert(d.end(), &o[size_t(r * V) + 8], &o[size_t(r * V)] + V);
    if (off + len > d.size()) return;
    // the rest of the block must be zero: another check for free
    for (size_t i = off + len; i < d.size(); i++) if (d[i]) return;
    B.rec.seq = o[0]; B.rec.len = len; B.rec.data.assign(d.begin() + off, d.begin() + off + len); B.rec.user.assign(d.begin(), d.begin() + off); B.ok = true;
  }
};
} // namespace avrx
