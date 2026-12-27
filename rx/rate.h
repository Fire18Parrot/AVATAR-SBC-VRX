// Which step (MCS) the VTX is asked for: 2 QPSK, 3 16QAM, 4 64QAM, 5 64QAM with the 2/3 code (up to 8, 16, 24 and 20 Mbit/s of video). It follows the signal at the pilots (Decoder: snr, the same measure for every step) and the lost blocks.
#pragma once
#include <algorithm>
#include <cstdint>
namespace avrx {
struct RateControl {
  int lo = 2, hi = 4, mcs = 2; double q = 0; int n = 0, seen = 0, bad = 0, downs = 0, ups = 0; int64_t since = 0, good_since = 0, first = 0, until[6] = {}; int wait[6] = {1000, 1000, 1000, 1000, 1000, 1000};
  // measured with recordings and added noise: whole blocks from a reading of 3 (QPSK), 9 (16QAM), 14 (64QAM)
  // On the air 64QAM at a reading of 14.7 still lost 1.5 % of the blocks (47 minutes), enough to damage pictures all the time: so the limits lie higher, and small steady losses count too.
  int slow_n = 0, slow_bad = 0; int64_t rest[6] = {60000, 60000, 60000, 60000, 60000, 60000};
  // Step 5 is readable (from a reading of 18.5 to 19.5), but automatic leaves it alone: the VTX's own table gives the encoder 20 Mbit/s there and 24 in step 4.
  static constexpr double UP[6] = {0, 0, 0, 11.5, 15.6, 20.5}, DOWN[6] = {0, 0, 0, 9.2, 14.6, 19.2};
  void go(int m, int64_t now) { m = std::clamp(m, lo, hi); if (m < mcs) downs++; if (m > mcs) ups++; mcs = m; since = now; good_since = 0; seen = bad = slow_n = slow_bad = 0; }
  void reset(int64_t now) { mcs = lo; n = 0; since = now; good_since = 0; seen = bad = slow_n = slow_bad = 0; }
  // one block: the step it was sent with (0: not known), readable?, signal. The VTX needs a few bursts to follow: blocks of another step do not count for the loss.
  void block(int64_t now, int step, bool ok, double snr) {
    if (lo == hi) { mcs = lo; return; }
    if (ok && snr != 0) { q = n ? q + (snr - q) * .04 : snr; n = std::min(n + 1, 1000); }
    if (now - since > 60 && (!ok || step == mcs)) { if (!ok && !bad) first = now; seen++; bad += !ok; slow_n++; slow_bad += !ok; }
    // One or two lost bursts happen about twice a minute at any signal. When it is far above the limit, blocks must still be missing 60 ms later, or automatic would leave a good step all the time.
    if (mcs > lo && ((bad >= 5 && bad * 10 > seen && (q < UP[mcs] + 1.5 || (!ok && now - first >= 60))) || (n > 20 && q < DOWN[mcs] && now - since > 200))) {      // down at once; this step is left alone for a while, longer each time
      const int m = mcs; until[m] = now + wait[m]; wait[m] = std::min(wait[m] * 2, 15000); go(m - 1, now); return; }
    if (slow_n >= 2800) {      // 5 s: more than 0.6 % lost, and the signal is not far above the limit: a minute or more on the step below
      if (mcs > lo && slow_bad * 1000 > slow_n * 6 && q < UP[mcs] + 1.5) { const int m = mcs; until[m] = now + rest[m]; rest[m] = std::min<int64_t>(rest[m] * 2, 300000); go(m - 1, now); return; }
      slow_n = slow_bad = 0; }
    if (seen >= 56) { if (now - since > 10000) wait[mcs] = 1000; seen = bad = 0; }
    if (mcs < hi && n > 50 && q > UP[mcs + 1] && now > until[mcs + 1] && bad <= 1) { if (!good_since) good_since = now; else if (now - good_since > 300) go(mcs + 1, now); } else good_since = 0;
  }
};
} // namespace avrx
