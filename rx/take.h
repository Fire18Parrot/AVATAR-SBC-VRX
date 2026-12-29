// One block out of a raw burst: where to cut, and what to try next when it does not decode.
// Labels [M] [C] [G]: see docs/RESEARCH.md.
// Order of the tries: the cheap one that nearly always works first, the slow ones only while nobody waits. Measured before that: 28 of 240 blocks had
// all 12 symbols in their window, aimed at the last start 225 [M].
#pragma once
#include "decoder.h"
namespace avrx {
struct Taken { ShotResult r; int start = -99999, tries = 0; bool ok = false; };   // start: where the burst's symbol 0 lies in the raw samples (20 MHz)
// shift, start: from the last good block (999, -99999: not known yet). end: raw samples in the buffer. more: another try allowed?
template <class More> Taken take(Decoder &D, const int8_t *raw, int g, int shift, int start, int end, More more) {
  // One symbol is 2304 samples at 22.4 MS/s = 2057.142857 at 20. Block g starts at symbol 2 + 12 g; the two symbols before it are a header the video
  // does not need.
  // LEAD: 60 us before the block, room for a start that wanders [G]. SHORT = LEAD + 12 symbols (24686) + what the resampling filter needs, rounded up
  // [G]. LONG: four halves of 8 KB, minus a filter length [G].
  // "& ~1": the chip packs samples in pairs, a cut may not split one. end - 20000: fewer than 10 of 12 symbols left are not worth a try [G]
  Taken t; constexpr int LEAD = 1200, SHORT = 26800, LONG = 32704; const auto cut = [&](int s0) { return (int(s0 + (2 + 12 * g) * 2057.142857) - LEAD) & ~1; }; const auto fits = [&](int a) { return a >= 0 && a < end - 20000; };
  int last = -99999;      // the start the last try was aimed at
  // EQ 9 = one channel for the whole block, 2 = each symbol by itself, twice (decoder.h)
  const auto shot = [&](int from, int n, bool aim, int eq) { D.load(raw, from, n, end); D.t0_hint = aim ? LEAD : -1; D.lock_shift = shift; D.row_hint = aim && shift != 999 ? 2 + 12 * g : 999; D.EQ = eq; t.r = D.shot(n); t.tries++; t.ok = !t.r.blocks.empty() && t.r.blocks[0].ok && t.r.blocks[0].block == g; if (t.r.sync) t.start = int(std::lround(from + t.r.sym0)); return t.ok; };
  const auto aimed = [&](int s0, int eq) { last = s0; return shot(cut(s0), SHORT, true, eq); };
  // 250 samples: more than the start wanders, less than LEAD can hide [G]. 40000 [G]: a jump further than that is another transmitter or a false sync;
  // [M] real bursts came up to 6500 samples early
  const auto moved = [&] { return t.r.sync && std::abs(t.start - last) > 250 && std::abs(t.start - start) < 40000 && fits(cut(t.start)); };     // the burst began somewhere else than thought: the window missed a part
  // 1. where the last one was
  const bool known = shift != 999 && start != -99999 && fits(cut(start));
  if (known) { if (aimed(start, 9)) return t; if (!more()) return t; if (moved()) { if (aimed(t.start, 9)) return t; if (!more()) return t; } }
  // 2. a longer piece at the usual place, everything open
  // 5200 + g * 24686: the fixed window for when nothing is known. 24686 = 12 symbols; 5200 lies before every start seen (the earliest burst began at
  // 3800, its block 0 two symbols later) [M]
  const int s1 = last; last = -99999; if (shot(5200 + g * 24686, LONG, false, 9)) return t; if (!more()) return t;
  if (t.r.sync && std::abs(t.start - s1) > 250 && fits(cut(t.start))) { if (aimed(t.start, 9)) return t; if (!more()) return t; }
  // 3. each symbol by itself, thoroughly
  shot(last != -99999 ? cut(last) : 5200 + g * 24686, last != -99999 ? SHORT : LONG, last != -99999, 2); return t;
}
} // namespace avrx
