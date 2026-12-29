// Forward FFT of 2048 points, radix 4 (five times) and radix 2 (once), Stockham, real and imaginary parts apart.
// Own FFT instead of a library: static program, two compilers, and the parts apart are what the equaliser wants. Radix 4 was part of the second
// speed-up in docs/RESEARCH.md; it was not measured by itself. No bit reversal: Stockham sorts as it goes.
#pragma once
#include <cmath>
#include <utility>
namespace avrx {
class Fft4 {
  static constexpr int N = 2048; float w[6][N / 2];   // cos/sin of 1x, 2x, 3x the angle
public:
  alignas(64) float a[N], b[N], c[N], d[N];           // input in a, b
  // twiddles only for a quarter: radix 4 needs no more
  Fft4() { for (int i = 0; i < N / 4; i++) for (int k = 0; k < 3; k++) { w[2 * k][i] = float(std::cos(-2 * M_PI * i * (k + 1) / N)); w[2 * k + 1][i] = float(std::sin(-2 * M_PI * i * (k + 1) / N)); } }
  std::pair<const float *, const float *> run() {
    float *__restrict xr = a, *__restrict xi = b, *__restrict yr = c, *__restrict yi = d;
    { constexpr int l = N / 4; for (int j = 0; j < l; j++) {     // first step: groups of one
        const float ar = xr[j], ai = xi[j], br = xr[j + l], bi = xi[j + l], cr = xr[j + 2 * l], ci = xi[j + 2 * l], dr = xr[j + 3 * l], di = xi[j + 3 * l];
        const float sr = ar + cr, si = ai + ci, tr = ar - cr, ti = ai - ci, ur = br + dr, ui = bi + di, vr = br - dr, vi = bi - di;
        const float p1 = tr + vi, q1 = ti - vr, p2 = sr - ur, q2 = si - ui, p3 = tr - vi, q3 = ti + vr;
        yr[4 * j] = sr + ur; yr[4 * j + 1] = p1 * w[0][j] - q1 * w[1][j]; yr[4 * j + 2] = p2 * w[2][j] - q2 * w[3][j]; yr[4 * j + 3] = p3 * w[4][j] - q3 * w[5][j];
        yi[4 * j] = si + ui; yi[4 * j + 1] = p1 * w[1][j] + q1 * w[0][j]; yi[4 * j + 2] = p2 * w[3][j] + q2 * w[2][j]; yi[4 * j + 3] = p3 * w[5][j] + q3 * w[4][j]; } }
    float *pr = c, *pi = d, *qr = a, *qi = b;
    for (int m = 4, l = N / 16; l >= 2; m *= 4, l /= 4) { for (int j = 0; j < l; j++) step(pr + j * m, pi + j * m, qr + 4 * j * m, qi + 4 * j * m, l * m, m, j * m); std::swap(pr, qr); std::swap(pi, qi); }
    { float *__restrict ur = qr, *__restrict ui = qi; const float *__restrict vr = pr, *__restrict vi = pi; constexpr int h = N / 2; for (int k = 0; k < h; k++) { ur[k] = vr[k] + vr[k + h]; ui[k] = vi[k] + vi[k + h]; ur[k + h] = vr[k] - vr[k + h]; ui[k + h] = vi[k] - vi[k + h]; } }
    return {qr, qi};
  }
private:
  void step(const float *__restrict xr, const float *__restrict xi, float *__restrict yr, float *__restrict yi, int s, int m, int t) {
    const float c1 = w[0][t], s1 = w[1][t], c2 = w[2][t], s2 = w[3][t], c3 = w[4][t], s3 = w[5][t];
// interleaving is switched off for the A55, which has little use for it [G]
#pragma clang loop vectorize(enable) interleave(disable)
    for (int k = 0; k < m; k++) {
      const float ar = xr[k], ai = xi[k], br = xr[k + s], bi = xi[k + s], cr = xr[k + 2 * s], ci = xi[k + 2 * s], dr = xr[k + 3 * s], di = xi[k + 3 * s];
      const float sr = ar + cr, si = ai + ci, tr = ar - cr, ti = ai - ci, ur = br + dr, ui = bi + di, vr = br - dr, vi = bi - di;
      const float p1 = tr + vi, q1 = ti - vr, p2 = sr - ur, q2 = si - ui, p3 = tr - vi, q3 = ti + vr;
      yr[k] = sr + ur; yi[k] = si + ui; yr[k + m] = p1 * c1 - q1 * s1; yi[k + m] = p1 * s1 + q1 * c1;
      yr[k + 2 * m] = p2 * c2 - q2 * s2; yi[k + 2 * m] = p2 * s2 + q2 * c2; yr[k + 3 * m] = p3 * c3 - q3 * s3; yi[k + 3 * m] = p3 * s3 + q3 * c3; }
  }
};
} // namespace avrx
