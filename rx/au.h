// Blocks from several decoder threads -> in order -> complete pictures (StreamFixer)
#pragma once
#include <map>
#include "fixer.h"
struct Pictures {   // on_user: messages in front of the video (telemetry, OSD), in order
  avrx::StreamFixer fix; struct Rec { double first; avrx::Bytes second, user; }; std::map<long, Rec> wait; std::function<void(const avrx::Bytes &)> on_user; long next = -1, top = -1, gaps = 0, late = 0; double hold = 22; // ms a missing block is waited for
  void add(double now, uint32_t burst, int seq, const uint8_t *p, size_t n, const avrx::Bytes &user = {}) {
    (void)burst; long u = top < 0 ? seq : top + ((seq - int(top & 255) + 128) & 255) - 128; if (top < 0) next = u; if (u > top) top = u;
    if (u < next) { late++; return; } wait.emplace(u, Rec{now, avrx::Bytes(p, p + n), user}); drain(now);
  }
  static bool full(size_t n) { return n == 2240 || n == 4480 || n == 6720; }   // QPSK, 16QAM, 64QAM, messages in front included
  void drain(double now) {
    while (!wait.empty()) { auto i = wait.begin(); if (i->first != next) { if (now - i->second.first < hold) return; gaps += i->first - next; next = i->first; }
      if (on_user && !i->second.user.empty()) on_user(i->second.user);
      fix.push(uint32_t(next) * 8954u, int(next & 255), i->second.second, full(i->second.second.size() + i->second.user.size())); next++; wait.erase(i); }
  }
};
