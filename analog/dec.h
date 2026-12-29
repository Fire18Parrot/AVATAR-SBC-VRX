// dec.h : analog FPV video: 20 MS/s I/Q -> pictures (NTSC and PAL, colour). One field in, one 720 x 480/576 YUV 4:2:0 picture out (the missing lines are interpolated).
// Labels as in docs/RESEARCH.md: [M] measured on one board and one or two transmitters, [G] a guess. Line, sync and colour numbers without a label come
// from the NTSC-M and PAL-B/G standards, written in samples of 0.1 us.
// Why frequency demodulation in software and at only 10 MS/s: the picture has about 5 MHz of bandwidth, and one A76 core has to manage it: [M] 67 % of
// it at 1.2 GHz.
// Why every field becomes a whole picture: waiting for the second field would cost 17 ms, and FPV wants the newest one.
// All levels are in MHz, as the FM demodulator gives them, and are measured on the signal itself. Transmitters differ.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>
struct Analog {
  // 720: usual width of digitised analog video, and what the video encoder and the Avatar display path take
  static constexpr int W = 720; static constexpr float FS = 10;            // composite signal at 10 MS/s
  struct Pic { int w = W, h = 480; std::vector<uint8_t> y, u, v; } pic;
  std::function<void(const Pic &)> out;
  // state
  // start values only: search() measures tip and blank. 635.556 = 63.5556 us of an NTSC line. [M] our transmitter: tip -3.0, blanking -1.2
  bool pal = false; float line = 635.556f; float tip = -3, blank = -1.5f; bool locked = false; int good = 0;
  uint64_t fields = 0, lost = 0; float burst = 0, white = 0, hj = 0;
  bool deemph = false, colour = true;
  float li = 1, lq = 0, hist[16] = {}, dz = 0, dy = 0; std::vector<float> f20, buf; size_t pos = 0;         // buf: composite, pos: next line's sync edge (integer part)
  double edge = 0; int row = 0, field = 0, bad = 0, sameV = 0; float vph = 0; int vsw = 1; std::vector<float> Y, U, V, lu, lv; int wide = 0, lines = 0, oklines = 0; float lastb = 0;
  float wl[48][8] = {};
  Analog() { reset(); }
  void reset() { setstd(false); }
  // fields begin with 16/128/128 = black
  void setstd(bool p) { pal = p; line = p ? 640.f : 635.556f; pic.h = p ? 576 : 480; pic.y.assign(size_t(W) * pic.h, 16); pic.u.assign(size_t(W) / 2 * pic.h / 2, 128); pic.v = pic.u; Y.assign(size_t(W) * pic.h / 2, 0); U = V = Y; lu.assign(W, 0); lv = lu; row = 0; locked = false; good = 0; }
  // polynomial for atan on 0 .. 1; std::atan2 cannot be done for many values at once by the compiler, this can. The error is far below the noise
  static inline float at2(float y, float x) {                                  // angle, error < 0.001 rad
    const float ax = std::fabs(x), ay = std::fabs(y), mx = std::max(ax, ay) + 1e-9f, mn = std::min(ax, ay), a = mn / mx, s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a; r = ay > ax ? 1.57079637f - r : r; r = x < 0 ? 3.14159274f - r : r; return y < 0 ? -r : r; }
  void feed(const int8_t *p, size_t words) {                                    // Q0 Q1 I0 I1
    const size_t n = words * 2; static thread_local std::vector<float> I, Q; I.resize(n + 1); Q.resize(n + 1); I[0] = li; Q[0] = lq;
    // byte order Q0 Q1 I0 I1, as chip7.c packs it
    for (size_t k = 0; k < words; k++) { I[1 + 2 * k] = p[4 * k + 2]; I[2 + 2 * k] = p[4 * k + 3]; Q[1 + 2 * k] = p[4 * k]; Q[2 + 2 * k] = p[4 * k + 1]; }
    li = I[n]; lq = Q[n]; f20.resize(n + 16); memcpy(f20.data(), hist, sizeof hist); float *o = f20.data() + 16; const float *i = I.data(), *q = Q.data();
#pragma GCC ivdep
    // angle between neighbouring samples x 20 MS/s / 2 pi = 3.1831 -> frequency in MHz
    for (size_t k = 0; k < n; k++) o[k] = at2(q[k + 1] * i[k] - i[k + 1] * q[k], i[k + 1] * i[k] + q[k + 1] * q[k]) * 3.18309886f;   // MHz
    memcpy(hist, f20.data() + n, sizeof hist);
    // low pass before every second value is dropped: a half-band filter, so every second tap is 0 and costs nothing. [G] the second factors shape it
    // further; how they were chosen was not written down, and other filters were not compared
    static const float c[8] = {.5f * .632f, .3125f * .955f, 0, -.0915f * .86f, 0, .0395f * .7f, 0, -.0125f * .7f};      // half band, to 10 MS/s
    const size_t m = n / 2, b = buf.size(); buf.resize(b + m); float *d = buf.data() + b; const float *s = f20.data();
    static const float g = 1 / (c[0] + 2 * (c[1] + c[3] + c[5] + c[7]));
#pragma GCC ivdep
    for (size_t k = 0; k < m; k++) { const float *z = s + 2 * k + 8; d[k] = g * (c[0] * z[0] + c[1] * (z[1] + z[-1]) + c[3] * (z[3] + z[-3]) + c[5] * (z[5] + z[-5]) + c[7] * (z[7] + z[-7])); }
    // de-emphasis as in the CCIR standard for FM video (time constants from its formula, 525 and 625 lines). Off: [M] our transmitter does not need it,
    // the picture is right without
    if (deemph) { const float tz = std::sqrt(pal ? 10.21f : 28.58f) / 6.2831853f, tp = std::sqrt(pal ? .4083f : 1.306f) / 6.2831853f, K = 2 * FS, a0 = 1 + K * tz, b0 = (1 + K * tp) / a0, b1 = (1 - K * tp) / a0, a1 = (1 - K * tz) / a0;
      for (size_t k = 0; k < m; k++) { const float x = d[k]; dy = b0 * x + b1 * dz - a1 * dy; dz = x; d[k] = dy; } }
    run(); }
  // -1000: no picture until a vertical sync has been seen
  void gap() { locked = false; good = 0; row = -1000; buf.clear(); edge = 0; }   // samples were lost
  // grey instead of black, so that "no signal" looks different from a switched-off screen
  void blankpic() { std::fill(pic.y.begin(), pic.y.end(), 40); std::fill(pic.u.begin(), pic.u.end(), 128); std::fill(pic.v.begin(), pic.v.end(), 128); if (out) out(pic); }
  float avg(size_t a, int n) const { float s = 0; for (int k = 0; k < n; k++) s += buf[a + size_t(k)]; return s / float(n); }
  void run() {
    // 3 lines + 64: what the longest look ahead in here needs
    while (edge + 3 * line + 64 < double(buf.size())) {
      if (!locked) { if (!search()) { drop(size_t(line) * 2); continue; } }
      // 40000 samples = 4 ms: move the buffer rarely, moving costs time
      oneline(); edge += line; if (edge > 40000) drop(size_t(edge) - 2000); } }
  void drop(size_t n) { n = std::min(n, buf.size()); buf.erase(buf.begin(), buf.begin() + long(n)); edge = std::max(0., edge - double(n)); }
  bool search() {                                                             // levels and one sync edge from two lines
    // averages of 0.8 us (8 values), every 0.4 us: noise on single samples must not look like a sync edge
    const size_t a = size_t(edge), n = size_t(2 * line); if (a < 8) edge = 8; std::vector<float> t; for (size_t k = 0; k + 8 <= n; k += 4) t.push_back(avg(size_t(edge) + k, 8)); std::vector<float> s = t; std::sort(s.begin(), s.end());
    // the sync tip fills 7 % of a line, blanking about 15 %: so the 2.5 % point lies in the tip and the 20 % point near blanking. .05 MHz between them:
    // less is noise [G]
    const float lo = s[s.size() / 40], me = s[s.size() / 5]; if (me - lo < .05f) return false; const float th = lo + (me - lo) * .5f;
    // 9 .. 14 steps of 0.4 us around 4.7 us: a line sync (vertical sync is longer). + 80: 8 us after the edge lies the back porch, behind the sync and
    // the colour burst's start
    for (size_t k = 1; k + 14 < t.size(); k++) if (t[k - 1] > th && t[k] <= th) { int w = 0; while (k + size_t(w) < t.size() && t[k + size_t(w)] <= th) w++; if (w >= 9 && w <= 14) { edge = double(size_t(edge) + k * 4); tip = lo; blank = avg(size_t(edge) + 80, 12); if (blank - tip < .04f) continue; locked = true; bad = 0; row = -1000; return true; } }
    return false; }
  void oneline() {
    const size_t e0 = size_t(edge); const float th = (tip + blank) * .5f;
    // vertical sync: the line is low for most of its length
    // 90 looks between 6 and 60 us; a normal line is low only in its first 4.7 us. More than half of them low = a wide pulse of the vertical sync
    int low = 0; for (int k = 60; k < 600; k += 6) low += buf[e0 + size_t(k)] < th; const bool vs = low > 45;
    // 2 .. 5 wide lines: 3 in NTSC, 2.5 in PAL, one more or less because of noise
    if (vs) wide++; else { if (wide >= 2 && wide <= 5) endfield(); wide = 0; }
    if (!vs) { lines++;                                                                // the sync edge, to a fraction of a sample
      // +-1.4 us around the place where it should be; averages of 3 samples; and it must stay low for 3 us, or it is a spike
      float best = -1; for (int k = -14; k <= 14 && e0 >= 20; k++) { const size_t q = size_t(long(e0) + k); const float a = (buf[q - 2] + buf[q - 1] + buf[q]) / 3, b = (buf[q - 1] + buf[q] + buf[q + 1]) / 3; if (a > th && b <= th && avg(q + 6, 30) < th) { best = float(k) - .5f + (a - th) / (a - b + 1e-9f); break; } }
      // a loop with two parts: the edge follows quickly at first (.5, 50 lines) and slower then (.2), the length of a line very slowly (.0008) and never
      // more than 0.15 us from the standard. All [G]
      if (best > -100 && best != -1) { const float er = best - float(edge - double(e0)); hj += (std::fabs(er) - hj) * .01f; edge += er * (good < 50 ? .5f : .2f); line += er * .0008f; const float nom = pal ? 640.f : 635.556f; line = std::clamp(line, nom - 1.5f, nom + 1.5f); bad = 0; good++; oklines++;
        // levels follow at 5 % per line [G]: transmitters drift while they warm up
        const size_t e = size_t(edge); tip += (avg(e + 12, 28) - tip) * .05f; blank += (avg(e + 82, 12) - blank) * .05f; }
      // 40 lines (2.5 ms) without an edge: a fade can last that long [G]
      else if (++bad > 40) { locked = false; good = 0; lost++; return; } }
    if (row >= 0 && row < pic.h / 2) active(row);
    // 400 is more than any field has
    row++; if (row > 400) row = -1000; }
  void endfield() {                                                           // at the first line after the wide pulses
    // which field: is there a sync edge in the middle of the wide pulses' last line? The half-line shift shows in the number of lines since the last one.
    // The standard is recognised by lines per field: 262.5 or 312.5. 7 fields in a row before it changes: noise must not switch it. [M] NTSC works, PAL
    // has never been tested with a real signal
    if (row > 200) { const int n = row; (void)n; emit(); fields++; if (!pal) { if (row + skip() > 300) sameV++; else sameV = 0; } else { if (row + skip() < 280) sameV++; else sameV = 0; } if (sameV > 6) { sameV = 0; setstd(!pal); locked = true; } }
    const size_t e = size_t(edge); (void)e; row = -skip(); }
  // lines between the vertical sync and the picture that are left out: [G] a line more or less only moves the picture up or down
  int skip() const { return pal ? 17 : 13; }
  void active(int r) {
    // 9.2 / 10.5 us from the sync edge to the picture, 52.8 / 52 us of picture: about the standards' values
    const float gain = 1 / (blank - tip + 1e-6f), us0 = pal ? 10.5f : 9.2f, len = pal ? 52.f : 52.8f; const double s0 = edge + us0 * FS, st = len * FS / W; const float fsc = pal ? 4.43361875f : 3.579545f;
    const float w = 6.2831853f * fsc / FS; const size_t e = size_t(edge); const float bl = blank;
    // colour burst: phase against the line's own oscillator
    // 5.4 .. 7.6 us: inside the colour burst of both standards. 22 samples, / 11 = 2 / 22
    float bi = 0, bq = 0; for (int k = 54; k < 76; k++) { const float t = float(double(e + size_t(k)) - edge), x = buf[e + size_t(k)] - bl; bi += x * std::cos(w * t); bq += x * std::sin(w * t); } bi /= 11; bq /= 11; const float amp = std::sqrt(bi * bi + bq * bq) * gain; burst += (amp - burst) * .01f;
    float *py = &Y[size_t(r) * W], *pu = &U[size_t(r) * W], *pv = &V[size_t(r) * W];
    // sync depth is the only ruler in the signal: transmitters differ in deviation, but tip to blanking is always 40 IRE (NTSC) or 43 (PAL)
    const size_t a = size_t(s0) - 16; const int N = int(len * FS) + 34; static thread_local float x[600], ci[600], cq[600], fi[600], fq[600]; for (int k = 0; k < N; k++) x[k] = (buf[a + size_t(k)] - bl) * gain;   // sync depth = 1 = 40 IRE (43 PAL)
    // .12: [G] below that there is no burst but noise, and grey is better than false colours
    const bool col = colour && burst > .12f; float cu = 1, cv = 0; const float ph = std::atan2(bq, bi); int sw = 1;
    if (col) { float ref = ph;                                                // burst = x cos(wt - ph)
      // PAL's burst swings by +-45 degrees from line to line (.785 rad) and says which way V points in this line. Untested
      if (pal) { float d = ph - vph; const float exp = std::fmod(w * line, 6.2831853f); (void)exp; d = std::remainder(d + w * line, 6.2831853f); vsw = d > 0 ? 1 : -1; vph = ph; sw = vsw; ref = ph - float(sw) * .78539816f; }
      const float t0 = float(double(a) - edge); float c = std::cos(w * t0 - ref), s = std::sin(w * t0 - ref); const float cw = std::cos(w), sw1 = std::sin(w);
      // colour carrier made by turning a pointer, not with sin and cos per sample: much cheaper, and over 60 us it does not drift
      for (int k = 0; k < N; k++) { ci[k] = 2 * x[k] * c; cq[k] = 2 * x[k] * s; const float c2 = c * cw - s * sw1; s = s * cw + c * sw1; c = c2; }
      // low pass about 1 MHz: two moving averages, together with a zero at 2 fsc
      // 7 and 5 values at 10 MS/s: together a zero close to twice the carrier; the averages lag by 5 samples in all, taken back in the next line
      auto box = [&](float *v) { float sum = 0; static thread_local float t[600]; for (int k = 0; k < N; k++) { sum += v[k]; if (k >= 7) sum -= v[k - 7]; t[k] = sum / 7; } sum = 0; for (int k = 0; k < N; k++) { sum += t[k]; if (k >= 5) sum -= t[k - 5]; v[k] = sum / 5; } };
      box(ci); box(cq);
      for (int k = 0; k < N - 5; k++) { fi[k] = ci[k + 5]; fq[k] = cq[k + 5]; } for (int k = N - 5; k < N; k++) fi[k] = fq[k] = 0;
      // only as good as the colour's low pass: fine stripes keep a little colour noise. A comb filter over two lines would be better and costs a line of
      // buffer
      c = std::cos(w * t0 - ref); s = std::sin(w * t0 - ref); for (int k = 0; k < N; k++) { x[k] -= fi[k] * c + fq[k] * s; const float c2 = c * cw - s * sw1; s = s * cw + c * sw1; c = c2; }   // take the colour out of the brightness
      // the burst lies at 180 degrees (-U): U = -in phase; V = 90 degrees ahead of U
      cu = -1; cv = pal ? float(sw) : 1; }
    // "automatic colour control": weak transmission of high frequencies must not wash the picture out. The limits .2 and 2.5 are [G]
    const float k0 = .4f / std::max(burst * 2 * .5f, .2f) * .5f; const float cg = col ? std::min(k0 / .2f, 2.5f) * 1.f : 0;   // colour strength follows the burst (nominal .5 of the sync depth)
    // NTSC sets black 7.5 IRE above blanking, PAL does not; .43243 = 40 / 92.5
    const float yo = pal ? 0.f : .1875f, yg = pal ? .43f : .43243f;          // black level: 7.5 IRE for NTSC
    for (int k = 0; k < W; k++) { const double p = s0 - double(a) + k * st; const int i = int(p); const float f = float(p - i); py[k] = (x[i] + (x[i + 1] - x[i]) * f - yo) * yg; if (col) { pu[k] = cu * (fi[i] + (fi[i + 1] - fi[i]) * f) * yg * cg; pv[k] = cv * (fq[i] + (fq[i + 1] - fq[i]) * f) * yg * cg; } else pu[k] = pv[k] = 0; } }
  void emit() {
    const int h2 = pic.h / 2; auto cl = [](float v, float lo, float hi) { return uint8_t(std::clamp(v, lo, hi) + .5f); };
    for (int r = 0; r < h2; r++) { const float *a = &Y[size_t(r) * W], *b = &Y[size_t(std::min(r + 1, h2 - 1)) * W]; uint8_t *o = &pic.y[size_t(2 * r) * W], *q = o + W;
      // 16 + 219: limited range of BT.601, what the video encoder and the display expect. Missing lines = average of their neighbours
      for (int k = 0; k < W; k++) { o[k] = cl(16 + 219 * a[k], 16, 235); q[k] = cl(16 + 109.5f * (a[k] + b[k]), 16, 235); }
      const float *u = &U[size_t(r) * W], *v = &V[size_t(r) * W], *u2 = r ? u - W : u, *v2 = r ? v - W : v; uint8_t *ou = &pic.u[size_t(r) * W / 2], *ov = &pic.v[size_t(r) * W / 2];
      // .872 and 1.23: largest U and V of BT.601; 2 x 2 values and the line above are averaged against colour noise
      for (int k = 0; k < W / 2; k++) { const float U4 = u[2 * k] + u[2 * k + 1] + u2[2 * k] + u2[2 * k + 1], V4 = v[2 * k] + v[2 * k + 1] + v2[2 * k] + v2[2 * k + 1]; ou[k] = cl(128 + 224 / .872f * .25f * U4, 16, 240); ov[k] = cl(128 + 224 / 1.23f * .25f * V4, 16, 240); } }
    if (out) out(pic); }
};
