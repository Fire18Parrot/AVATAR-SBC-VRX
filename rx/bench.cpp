// bench tables b60.bin cpu [n] : one thread, decoder as in rx, time per stage
#include <sched.h>
#include "decoder.h"
using namespace avrx;
#ifdef TWO
#define HINT D->row_hint = rh[g];
#define SAVE if (!r.blocks.empty() && r.blocks[0].ok) { rh[g] = r.row; ev += r.blocks[0].evm; en++; if (k == nb - 1 && g == 3) printf("mean evm %.2f ", ev / en); }
#else
#define HINT
#define SAVE if (!r.blocks.empty() && r.blocks[0].ok) { ev += r.blocks[0].evm; en++; if (k == nb - 1 && g == 3) printf("mean evm %.2f ", ev / en); }
#endif
int main(int c, char **v) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET(atoi(v[3]), &cs); sched_setaffinity(0, sizeof cs, &cs); Tables T(v[1]); auto D = std::make_unique<Decoder>(T); D->mix20 = 9; D->lock_shift = 2; D->bits_hint = 2; if (getenv("EQ")) D->EQ = atoi(getenv("EQ"));
  constexpr int BB = 7 * 32768; FILE *f = fopen(v[2], "rb"); std::vector<int8_t> b(60 * BB); int nb = int(fread(b.data(), BB, 60, f)); if (c > 4) nb = std::min(nb, atoi(v[4])); std::vector<uint64_t> w(32768); int good = 0, n = 0; uint32_t crc = 2166136261u; auto h8 = [&](const std::vector<uint8_t> &d) { for (uint8_t x : d) crc = (crc ^ x) * 16777619u; }; double pre = 0, all = tnow();
  for (int k = 0; k < nb; k++) for (int g = 0; g < 4; g++) { const double t = tnow(); const int8_t *p = &b[size_t(k) * BB + size_t(5200 + g * 24686) * 2]; const int left = 7 * 16384 - (5200 + g * 24686);
    for (int i = 0; i < 32768; i += 2) { const bool in = i + 1 < left; const int8_t *x = p + i * 2; for (int k = 0; k < 2; k++) { const uint64_t I = uint64_t(in ? x[2 + k] * 8 : 0) & 0xfff, Q = uint64_t(in ? x[k] * 8 : 0) & 0xfff; w[size_t(i + k)] = I | Q << 12 | Q << 32 | I << 44; } }
    pre += tnow() - t; static int rh[4] = {999, 999, 999, 999}; HINT auto r = D->shot(w.data(), 32704); static double ev = 0; static int en = 0; SAVE n++; for (auto &q : r.blocks) if (q.ok) { good++; crc = (crc ^ uint32_t(q.rec.seq)) * 16777619u; h8(q.rec.data); h8(q.rec.user); } }
  all = tnow() - all; const char *N[] = {"resample", "prefix corr", "derotate", "fft", "lock search", "equalise+demap", "ldpc", "record"}; printf("cpu %s: sum %08x, %d shots, %d good, %.2f ms per shot; unpack %.2f", v[3], crc, n, good, all / n, pre / n); for (int i = 0; i < 8; i++) printf(" | %s %.2f", N[i], TMs[i] / n); printf(" | ldpc rounds %.1f\n", double(ITs) / std::max(1L, ITn)); }
