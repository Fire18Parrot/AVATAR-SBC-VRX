// bench tables b60.bin cpu [n] : one thread, decoder as in rx, time per stage
// Kept as the record of how the figures in docs/RESEARCH.md, section 5, were measured. It does NOT compile with the present decoder.h: it still calls
// the old interface shot(words, count), today it is load(), then shot(n). Compile it with the decoder.h of version 0.1.1.
#include <sched.h>
#include "decoder.h"
using namespace avrx;
#ifdef TWO
#define HINT D->row_hint = rh[g];
#define SAVE if (!r.blocks.empty() && r.blocks[0].ok) { if (!aim) rh[g] = r.row; ev += r.blocks[0].evm; en++; if (k == nb - 1 && g == 3) printf("mean evm %.2f ", ev / en); }
#else
#define HINT
#define SAVE if (!r.blocks.empty() && r.blocks[0].ok) { ev += r.blocks[0].evm; en++; if (k == nb - 1 && g == 3) printf("mean evm %.2f ", ev / en); }
#endif
// xorshift with a fixed start: the same noise in every run, or two versions could not be compared. The checksum (FNV-1a) over all data shows at once
// whether a faster version still reads the same bytes
int main(int c, char **v) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(atoi(v[3]), &cs); sched_setaffinity(0, sizeof cs, &cs); Tables T(v[1]); auto D = std::make_unique<Decoder>(T); D->mix20 = 9; D->lock_shift = 2; D->bits_hint = 2; if (getenv("EQ")) D->EQ = atoi(getenv("EQ"));
  constexpr int BB = 7 * 32768; FILE *f = fopen(v[2], "rb"); std::vector<int8_t> b(60 * BB); int nb = int(fread(b.data(), BB, 60, f)); if (c > 4) nb = std::min(nb, atoi(v[4])); std::vector<uint64_t> w(32768); int good = 0, n = 0; uint32_t crc = 2166136261u; auto h8 = [&](const std::vector<uint8_t> &d) { for (uint8_t x : d) crc = (crc ^ x) * 16777619u; }; if (getenv("NOISE")) { const double sd = atof(getenv("NOISE")); uint64_t u = 88172645463325252ull; auto rn = [&] { u ^= u << 13; u ^= u >> 7; u ^= u << 17; return double(u >> 11) / 9007199254740992.0; }; for (size_t i = 0; i + 1 < size_t(nb) * BB; i += 2) { const double m = sd * std::sqrt(-2 * std::log(rn() + 1e-300)), t = 2 * M_PI * rn(); b[i] = int8_t(std::clamp(std::lround(b[i] + m * std::cos(t)), -127l, 127l)); b[i + 1] = int8_t(std::clamp(std::lround(b[i + 1] + m * std::sin(t)), -127l, 127l)); } }   // same noise for every version
  double pre = 0, all = tnow();
  for (int k = 0; k < nb; k++) for (int g = 0; g < 4; g++) { const double t = tnow(); static double base = -1; static int early = getenv("EARLY") ? atoi(getenv("EARLY")) : 1200, len = getenv("LEN") ? atoi(getenv("LEN")) : 26800; const bool aim = getenv("AIM") && base >= 0; const int from = aim ? std::max(0, int(base + (2 + 12 * g) * 2057.142857 - early) & ~1) : 5200 + g * 24686, cnt_ = aim ? len : 32704; const int8_t *p = &b[size_t(k) * BB + size_t(from) * 2]; const int left = 7 * 16384 - from;
    for (int i = 0; i < 32768; i += 2) { const bool in = i + 1 < left; const int8_t *x = p + i * 2; for (int k = 0; k < 2; k++) { const uint64_t I = uint64_t(in ? x[2 + k] * 8 : 0) & 0xfff, Q = uint64_t(in ? x[k] * 8 : 0) & 0xfff; w[size_t(i + k)] = I | Q << 12 | Q << 32 | I << 44; } }
    pre += tnow() - t; static int rh[4] = {999, 999, 999, 999}; HINT if (aim) D->row_hint = 2 + 12 * g; auto r = D->shot(w.data(), cnt_); if (!r.blocks.empty() && r.blocks[0].ok) base = from + r.sym0; static int full = 0; full += !r.blocks.empty() && r.blocks[0].nsym == 12; if (k == nb - 1 && g == 3) printf("all 12 symbols %d ", full); static double ev = 0; static int en = 0; SAVE n++; if (getenv("ROWS_") && k < 12) printf("%d:row %d sym0 %.0f n%zu bl %d cnt %d | ", g, r.row, r.sym0, r.blocks.size(), r.blocks.empty() ? -1 : r.blocks[0].block, r.blocks.empty() ? 0 : r.blocks[0].nsym); for (auto &q : r.blocks) if (q.ok) { good++; crc = (crc ^ uint32_t(q.rec.seq)) * 16777619u; h8(q.rec.data); h8(q.rec.user); } }
  all = tnow() - all; const char *N[] = {"resample", "prefix corr", "derotate", "fft", "lock search", "equalise+demap", "ldpc", "record"}; printf("cpu %s: sum %08x, %d shots, %d good, %.2f ms per shot; unpack %.2f", v[3], crc, n, good, all / n, pre / n); for (int i = 0; i < 8; i++) printf(" | %s %.2f", N[i], TMs[i] / n); printf(" | ldpc rounds %.1f\n", double(ITs) / std::max(1L, ITn)); }
