// For testing dec.h on a PC with a recording of the chip's stream (what /dev/aicraw gives). WANT picks the halves with one gain, for recordings in which
// the gain was varied.
// dfile IN WANT(hex, 0 = all) OUT.yuv : decode a recording
#include "dec.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
int main(int c, char **v) { (void)c; std::vector<uint8_t> b; FILE *f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); b.resize(size_t(ftell(f))); rewind(f); if (fread(b.data(), 1, b.size(), f) != b.size()) return 1; const uint32_t want = uint32_t(strtoul(v[2], 0, 16));
  Analog A; if (getenv("NODE")) A.deemph = false; FILE *o = fopen(v[3], "wb"); int n = 0; A.out = [&](const Analog::Pic &p) { fwrite(p.y.data(), 1, p.y.size(), o); fwrite(p.u.data(), 1, p.u.size(), o); fwrite(p.v.data(), 1, p.v.size(), o); n++; };
  // 33280 = 512 bytes of header + 16384 samples of 2 bytes; the magic number and the header words are those of chip/chip7.c. Pieces of another kind are
  // stepped over by 512, the size of a USB packet: every half begins on such a border
  auto t0 = std::chrono::steady_clock::now(); size_t hs = 0; for (size_t i = 0; i + 33280 <= b.size();) { uint32_t h[20]; memcpy(h, &b[i], 80); if (h[0] != 0x32515641) { i += 512; continue; } if (!want || h[16] == want) { A.feed(reinterpret_cast<int8_t *>(&b[i + 512]), 8192); hs++; } i += 33280; }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  printf("%zu halves = %.0f ms in %.0f ms: %d pictures, %s, line %.3f, tip %.2f blank %.2f burst %.2f jitter %.3f lost %d good %d\n", hs, hs * .8192, ms, n, A.pal ? "PAL" : "NTSC", A.line, A.tip, A.blank, A.burst, A.hj, int(A.lost), A.good); }
