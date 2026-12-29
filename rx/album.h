// Recordings: Matroska files with the original H.265 pictures, written and played without converting anything.
// Labels [M] [C] [G]: see docs/RESEARCH.md. Numbers in Matroska elements are from its standard (RFC 9559).
// Two threads of its own: a card that hangs for a second must never hold up a decoder.
#pragma once
#include <atomic>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include "mkv.h"
namespace avrx { using Bytes = std::vector<uint8_t>; }
#include "../shared.h"
struct Album {
  using B = avrx::Bytes; Shared *sh; std::string dir; std::function<void(const B &)> show; std::atomic<bool> playing{false};
  // H.265 unit types: 32, 33, 34 = VPS, SPS, PPS; 19, 20 = IDR, 21 = CRA: a player can start there
  static bool key(const B &a, B *sets = nullptr) { bool k = false; size_t from = 0; int t = -1; auto end = [&](size_t e) { if (sets && t >= 32 && t <= 34) sets->insert(sets->end(), a.begin() + long(from), a.begin() + long(e)); };
    for (size_t i = 0; i + 4 < a.size(); i++) if (!a[i] && !a[i + 1] && a[i + 2] == 1) { end(i); from = i; t = a[i + 3] >> 1 & 63; if (t == 19 || t == 20 || t == 21) k = true; i += 2; } end(a.size()); return k; }
  void live(const B &a, int64_t ms) { if (!sh->want_rec && !busy) return; std::lock_guard l(m); if (q.size() < 400) q.emplace_back(ms, a); else skip = true; cv.notify_one(); }   // 400: 4 s, for a card that hangs
  void start() { std::error_code e; std::filesystem::create_directories(dir, e); sh->want_rec = 0; sh->rec = sh->rec_s = sh->rec_bad = sh->play = 0; seen = sh->want_play; w = std::thread([this] { writer(); }); p = std::thread([this] { player(); }); }
  void finish() { { std::lock_guard l(m); stop = true; } cv.notify_all(); if (w.joinable()) w.join(); if (p.joinable()) p.join(); }
private:
  std::thread w, p; std::mutex m; std::condition_variable cv; std::deque<std::pair<int64_t, B>> q; std::atomic<bool> stop{false}, busy{false}, skip{false}; int seen = 0;
  // a recording begins at a key picture and goes on at one after a gap: anything else could not be played
  void writer() { avrx::MkvWriter f; int64_t t0 = 0; bool need = false; for (;;) { std::pair<int64_t, B> a; { std::unique_lock l(m); cv.wait_for(l, std::chrono::milliseconds(200), [&] { return stop || !q.empty(); }); if (q.empty()) { if (stop || !sh->want_rec) { l.unlock(); f.close(); busy = false; sh->rec = 0; if (stop) return; } continue; } a = std::move(q.front()); q.pop_front(); }
      if (!sh->want_rec) { f.close(); busy = false; sh->rec = 0; continue; } B sets; const bool k = key(a.second, &sets); if (skip.exchange(false)) need = true; if (need && !k) continue; need = false;
      // 1280 x 720 if the size cannot be read: it is only what the file claims, players take it from the video
      // wbx in mkv.h: never write over a file. The board's clock can be wrong after a start without network, so two recordings can get the same name
      if (!f.active()) { if (!k || sets.empty()) continue; int ww = 0, hh = 0; avrx::sets_size(sets, ww, hh); if (ww < 16) { ww = 1280; hh = 720; } char n[64]; const time_t t = time(nullptr) + sh->tz; tm z{}; gmtime_r(&t, &z); strftime(n, sizeof n, "/%Y-%m-%d %H.%M.%S.mkv", &z); if (!f.open(dir + n, sets, ww, hh)) { sh->rec_bad = 1; sh->want_rec = 0; continue; } t0 = a.first; busy = true; sh->rec_bad = 0; sh->rec_s = 0; sh->rec = 1; }
      if (!f.add(a.second.data(), a.second.size(), k, a.first)) { sh->rec_bad = 1; sh->want_rec = 0; } sh->rec_s = int((a.first - t0) / 1000); } }
  // reads only what MkvWriter writes: every size has 8 bytes
  static uint64_t be(const uint8_t *d, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | d[i]; return v; }
  static bool next(FILE *f, uint32_t &id, uint64_t &n) { int c = fgetc(f); if (c == EOF) return false; int k = c & 0x80 ? 0 : c & 0x40 ? 1 : c & 0x20 ? 2 : c & 0x10 ? 3 : -1; if (k < 0) return false; id = uint32_t(c); while (k--) { c = fgetc(f); if (c == EOF) return false; id = id << 8 | uint32_t(c); } uint8_t s[8]; if (fread(s, 1, 8, f) != 8 || s[0] != 1) return false; n = be(s + 1, 7); return true; }
  // 18538067 segment, 1F43B675 cluster: go into them. E7 time, A3 block: read them. 4 MB: longer than any picture, so a larger number is a damaged file
  // [G]
  template <class F> static void scan(const std::string &name, F f) { FILE *i = fopen(name.c_str(), "rb"); if (!i) return; uint32_t id; uint64_t n; int64_t ct = 0; B d; while (next(i, id, n)) { if (id == 0x18538067 || id == 0x1F43B675) continue; if (n > 4u << 20) break; if (id != 0xE7 && id != 0xA3) { fseek(i, long(n), SEEK_CUR); continue; } d.resize(n); if (fread(d.data(), 1, n, i) != n) break; if (id == 0xE7) ct = int64_t(be(d.data(), int(std::min<uint64_t>(n, 8)))); else if (n > 4 && !f(ct + int16_t(d[1] << 8 | d[2]), d)) break; } fclose(i); }
  // start of the last cluster, in ms: found in the last 4 MB, reading a long file completely takes many seconds
  // [M] reading all of a 240 MB file took more than 8 s. 4 MB: a cluster is at most 5 s = 15 MB at the highest rate but normally ends at a key picture,
  // about 0.2 s
  static int64_t length(const std::string &name) { FILE *f = fopen(name.c_str(), "rb"); if (!f) return 0; B b(4 << 20); fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, std::max(0l, n - long(b.size())), SEEK_SET); b.resize(fread(b.data(), 1, b.size(), f)); fclose(f); for (long i = long(b.size()) - 29; i >= 0; i--) { const uint8_t *q = &b[size_t(i)]; if (q[0] == 0x1f && q[1] == 0x43 && q[2] == 0xb6 && q[3] == 0x75 && q[4] == 1 && q[12] == 0xe7 && q[13] == 1 && q[20] <= 8) return int64_t(be(q + 21, q[20])); } return 0; }
  void player() { using C = std::chrono::steady_clock; while (!stop) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); if (sh->want_play == seen) continue; seen = sh->want_play; char nm[64]; memcpy(nm, sh->play_name, 64); nm[63] = 0; if (!nm[0] || strchr(nm, '/')) continue; const std::string f = dir + "/" + nm + ".mkv";
      const int64_t len = length(f); sh->play_len = int(len / 1000); sh->play_s = 0; playing = true; sh->play = 1; const auto t0 = C::now(); B a;
      scan(f, [&](int64_t t, const B &d) { if (stop || sh->want_play != seen) return false; a.clear(); for (size_t i = 4; i + 4 <= d.size();) { const size_t n = size_t(be(&d[i], 4)); i += 4; if (n > d.size() - i) break; const uint8_t sc[4] = {0, 0, 0, 1}; a.insert(a.end(), sc, sc + 4); a.insert(a.end(), d.begin() + long(i), d.begin() + long(i + n)); i += n; } std::this_thread::sleep_until(t0 + std::chrono::milliseconds(t)); show(a); sh->play_s = int(t / 1000); return true; });
      sh->play = 0; playing = false; } }
};
