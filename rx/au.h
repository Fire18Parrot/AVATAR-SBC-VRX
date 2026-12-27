// Blocks from several decoder threads -> in order -> complete pictures (StreamFixer)
#pragma once
#include <map>
#include <set>
#include "fixer.h"
struct Pictures {   // on_user: messages in front of the video (telemetry, OSD), in order
  avrx::StreamFixer fix; struct Rec { double first; avrx::Bytes second, user; long id = 0; int64_t born = 0; }; std::set<long> open; int64_t born = 0; long early = 0; std::map<long, Rec> wait; std::function<void(const avrx::Bytes &)> on_user; long next = -1, top = -1, gaps = 0, late = 0, breaks = 0; uint32_t topb = 0; double lastnow = 0; double hold = 22; // ms a missing block is waited for
  // open: blocks (burst * 4 + number) that a decoder still has. A gap is certain as soon as nothing older than the block behind it is open: then nobody waits for the time limit.
  // id -1: not known, always wait (tests)
  void begin(long id) { open.insert(id); }
  void done(double now, long id) { if (open.erase(id)) drain(now); }
  void add(long id, int64_t born_, double now, uint32_t burst, int seq, const uint8_t *p, size_t n, const avrx::Bytes &user = {}) {
    // The block number has only 8 bits and goes round in about 75 bursts. Up to 30 bursts (at most 120 blocks) after the last block it is clear which one is meant. After a longer silence it is not: once, new blocks were
    // taken for old ones until the number fitted again, and the first half of a slice was joined to a block one round later. That crashed the video engine. So: finish what is there and begin anew.
    if (top >= 0 && (int32_t(burst - topb) > 30 || now - lastnow > 400)) {   // the clock too: the bursts are counted by our calls, and those pause when the VTX is called again
      for (auto &[n, r] : wait) give(n, r); wait.clear(); fix.lost(); breaks++; next = top = (top & ~255L) + 1024 + seq; topb = burst; }
    lastnow = now; long u = top < 0 ? seq : top + ((seq - int(top & 255) + 128) & 255) - 128; if (top < 0) next = u; if (u > top || top < 0) top = u; if (int32_t(burst - topb) > 0) topb = burst;
    if (u < next) { late++; return; } wait.emplace(u, Rec{now, avrx::Bytes(p, p + n), user, id, born_}); drain(now);
  }
  static bool full(size_t n) { return n == 2240 || n == 4480 || n == 6720 || n == 9024; }   // steps 2 .. 5, messages in front included
  void drain(double now) {
    while (!wait.empty()) { auto i = wait.begin(); if (i->first != next) { if (now - i->second.first < hold) { if (i->second.id < 0 || (!open.empty() && *open.begin() < i->second.id)) return; early++; } gaps += i->first - next; next = i->first; }
      give(next, i->second); next++; wait.erase(i); }
  }
  void give(long n, const Rec &r) { born = r.born; if (on_user && !r.user.empty()) on_user(r.user); fix.push(uint32_t(n) * 8954u, int(n & 255), r.second, full(r.second.size() + r.user.size())); }
};
