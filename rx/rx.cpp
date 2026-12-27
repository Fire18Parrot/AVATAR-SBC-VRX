// rx SECONDS tables.bin IDS THREADS [out.bin] : live receiver on the Radxa. chip4 must be running. Reads the bursts from /dev/aicraw, feeds the beacons,
// decodes. Bursts nobody has time for are skipped (newest first).
#include <fcntl.h>
#include <sched.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
#include "decoder.h"
#include "au.h"
#include "osd.h"
#include "telemetry.h"
#include "beacongen.h"
#include "bindflow.h"
#include "reply.h"
#include <random>
#include "album.h"
#include "../shared.h"
#include <sys/mman.h>
using namespace avrx; using Clk = std::chrono::steady_clock;
struct Burst { uint32_t n = 0, sent = 0; int have = 0; Clk::time_point t; std::vector<int8_t> b; };
// IDS: a text file with the goggles ID we use and the VTX ID (hex, 0 = none yet). Without it a goggles ID is made up; binding fills in the rest.
struct Ids { uint32_t me = 0, vtx = 0; std::string file;
  void load(const char *p) { file = p; if (FILE *f = fopen(p, "r")) { if (fscanf(f, "%x %x", &me, &vtx) < 1) me = 0; fclose(f); } if (!me) { me = 0x19000000u | (std::random_device{}() & 0xffffff); vtx = 0; save(); } if (vtx == 0xffffffffu) vtx = 0; }
  bool save() const { const std::string t = file + ".new"; FILE *f = fopen(t.c_str(), "w"); if (!f) return false; bool ok = fprintf(f, "%08x %08x\n", me, vtx) > 0 && !fflush(f) && !fsync(fileno(f)); ok = !fclose(f) && ok; return ok && !rename(t.c_str(), file.c_str()); }
  BeaconPlan plan(uint32_t to) const { BeaconPlan p; p.goggles = me; p.vtx = to; p.mcs = 2; return p; } };
// The board's green LED (on or off only): what the receiver is doing. The kernel plays the pattern, so this costs nothing and goes on blinking if we hang.
struct Led { const char *was = nullptr; static bool put(const char *n, const char *t) { FILE *f = fopen((std::string("/sys/class/leds/radxa:green:user/") + n).c_str(), "w"); if (!f) return false; const bool ok = fputs(t, f) >= 0; return !fclose(f) && ok; }
  static constexpr const char *START = "1 60 1 0 0 60 0 0", *SEARCH = "1 80 1 0 0 1920 0 0", *UNBOUND = "1 80 1 0 0 220 0 0 1 80 1 0 0 1620 0 0", *HOT = "1 80 1 0 0 220 0 0 1 80 1 0 0 220 0 0 1 80 1 0 0 1320 0 0", *BIND = "1 300 1 0 0 300 0 0", *WEAK = "1 900 1 0 0 100 0 0", *ON = "";
  void set(const char *p) { if (p == was) return; was = p; if (*p) { put("trigger", "pattern"); put("pattern", p); } else { put("trigger", "none"); put("brightness", "1"); } } };
int main(int c, char **v) {
  if (c < 5) return 2; const double sec = atof(v[1]); Tables T(v[2]); const int nt = atoi(v[4]); constexpr int P = 17813, HB = 32768;
  Ids ids; ids.load(v[3]); std::vector<std::vector<uint8_t>> pk; auto linkset = [&] { pk.clear(); if (ids.vtx) pk = make_link_beacons(ids.plan(ids.vtx), 8); return !ids.vtx || pk.size() == 288; }; if (!linkset()) return 1;
  std::mutex bm; BindFlow flow; std::atomic<bool> binding{false}, idle{pk.empty()};   // bm: flow. idle: no VTX known, nothing is sent
  auto msnow1 = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(Clk::now().time_since_epoch()).count(); };
  const bool screen = getenv("VIEW"); FILE *vw = screen ? popen(getenv("VIEW"), "w") : nullptr;   /* vw belongs to the thread vt */
  std::mutex vm; std::condition_variable vc; std::deque<std::pair<int64_t, avrx::Bytes>> vq; bool vend = false; std::atomic<long> vdrop{0}; std::atomic<int> revive{0}; int64_t vborn = 0; Pictures pic; signal(SIGPIPE, SIG_IGN);
  auto msnow = [] { return std::chrono::duration_cast<std::chrono::microseconds>(Clk::now().time_since_epoch()).count(); };
  // pictures to the screen program. Whatever is left out, the next one must be a key picture: a missing reference hangs the video engine.
  Album album; bool needkey = false, liveneed = false; auto push = [&](const avrx::Bytes &a, int64_t born) { std::lock_guard l(vm); if (vq.size() > 30) { vq.clear(); vdrop++; needkey = true; } if (needkey) { if (!Album::key(a)) return; needkey = false; } vq.emplace_back(born, a); vc.notify_one(); };
  pic.fix.out = [&](const avrx::Bytes &a) { album.live(a, msnow() / 1000); if (album.playing) { liveneed = true; return; } if (liveneed) { liveneed = false; std::lock_guard l(vm); vq.clear(); needkey = true; } push(a, vborn); };
  std::thread vt([&] { while (vw) { std::unique_lock l(vm); vc.wait(l, [&] { return vend || !vq.empty(); }); if (vq.empty()) break; auto a = std::move(vq.front()); vq.pop_front(); l.unlock(); const uint32_t h[2] = {uint32_t(a.second.size()), uint32_t(a.first)}; if (fwrite(h, 1, 8, vw) == 8 && fwrite(a.second.data(), 1, a.second.size(), vw) == a.second.size() && !fflush(vw)) continue;
      // the screen program has ended: reload the video engine and start it again, with a key picture first
      const int st = pclose(vw); vw = nullptr; if (vend) break; revive++; { static auto last = Clk::now() - std::chrono::hours(1); if (Clk::now() - last < std::chrono::seconds(5)) sleep(3); last = Clk::now(); }   // for ever, but not in a hurry
      printf("screen program ended (%d), start %d\n", WEXITSTATUS(st), revive.load() + 1); fflush(stdout); if (system("rmmod sunxi_ve; modprobe sunxi-ve")) {} l.lock(); vq.clear(); needkey = true; l.unlock(); vw = popen(getenv("VIEW"), "w"); } });
  Shared dummy{}, *sh = &dummy; { const int sf = open("/dev/shm/avrx", O_RDWR | O_CREAT, 0644); if (sf >= 0 && !ftruncate(sf, sizeof(Shared))) { void *a = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, sf, 0); if (a != MAP_FAILED) sh = static_cast<Shared *>(a); } sh->magic = SHARED_MAGIC; sh->tel_n = 0; sh->osd_cols = sh->osd_rows = 0; sh->osd_seq = (sh->osd_seq + 2) & ~1u; }
  album.sh = sh; album.dir = getenv("REC") ? getenv("REC") : "/root/vrx/rec"; bool wasplay = false; album.show = [&](const avrx::Bytes &a) { { std::lock_guard l(vm); if (!wasplay) { vq.clear(); needkey = true; } wasplay = true; } push(a, msnow()); }; if (screen) album.start();
  avrx::Osd osd; int osdv = 0; pic.on_user = [&](const avrx::Bytes &u) { avrx::user_messages(u, [&](const avrx::Bytes &p) {
      if (p.size() > 2 && p[0] == 0x20 && p[1] == 0x42) { osd.feed(&p[2], p.size() - 2, msnow() / 1000); sh->osd_frames = uint32_t(osd.frames()); sh->osd_bad = uint32_t(osd.bad()); if (auto s = osd.screen(osdv); !s.empty()) { osdv = s[0]; sh->osd_seq = sh->osd_seq + 1; __sync_synchronize(); sh->osd_cols = s[1]; sh->osd_rows = s[2]; memcpy(sh->osd, &s[3], 2 * (s.size() - 3)); __sync_synchronize(); sh->osd_seq = sh->osd_seq + 1; } return; }
      const std::string t = avrx::status_line(p); if (t.empty()) return; float a, b, q; int e, g[4], st, ar; unsigned dn, up;
      if (sscanf(t.c_str(), "volt %f temp %f snr %f err %d agc %d,%d,%d,%d standby %d armed %d down_khz %u up_khz %u", &a, &b, &q, &e, g, g + 1, g + 2, g + 3, &st, &ar, &dn, &up) == 12) { sh->vtx_v = a; sh->vtx_t = b; sh->vtx_snr = q; sh->vtx_err = e; memcpy(sh->vtx_agc, g, sizeof g); sh->vtx_standby = st; sh->vtx_armed = ar; sh->vtx_down = dn; sh->vtx_up = up; sh->tel_n++; } }); };
  sh->good = sh->bursts = sh->tried = 0; sh->mbps = 0;   /* values of the run before */
  Led led; led.set(Led::START);
  if (const char *s = getenv("CHIPSTART")) { if (system(s)) {} }   // takes 16 s; the menu is on the screen already
  sh->bind = 0; sh->bind_step = 0; sh->bind_note[0] = 0; sh->vtx_id = ids.vtx;
  const int fd = open("/dev/aicraw", O_RDWR | O_CLOEXEC); if (fd < 0) { perror("aicraw"); _exit(1); }   // threads are running already
  if (!getenv("RUNNING") && system("python3 /root/start4.py")) _exit(1);     // the raw channel is open first: otherwise the data would flood the normal driver
  std::atomic<bool> stop{false}; std::mutex m; std::condition_variable cv; struct Job { std::shared_ptr<Burst> b; int g; }; std::deque<Job> q; std::atomic<int> bursts{0}, lost{0}, skipped{0}, tried{0}, synced{0}, good{0}, fed{0}, feederr{0}; std::atomic<float> cfo{0}; std::atomic<int> row[4] = {999, 999, 999, 999}, start{-99999}; std::atomic<int> second{0}, alltried{0}; std::atomic<long> us{0}, bytes{0}, lat{0}; std::mutex om; std::atomic<int> redials{0}, shift{999}; std::atomic<int64_t> lastgood{0}; double sk = 0, se = 0; int sn = 0, sw = 0, sb[7] = {}; std::set<int> seqs; uint32_t H1[20] = {}, H0[20] = {}; FILE *out = c > 5 ? fopen(v[5], "wb") : nullptr;
  // gain: entry | shift << 8 | 0x10000, goes to the chip with every beacon. GSTEP=06:3,16:3,... tries one after the other, a second each
  std::atomic<int> gw{0}; std::vector<int> gs; if (const char *e = getenv("GSTEP")) for (int a, b, k; sscanf(e, "%x:%d%n", &a, &b, &k) == 2; e += k + (e[k] == ',')) gs.push_back(a | b << 8 | 0x10000);
  const bool agc = !getenv("GAIN") && !getenv("GSTEP"); std::vector<float> gl, gq; long gc = 0; int gch = 0; if (agc) gw = 0x10308;
  double lv = 0, lq = 0; long lc = 0; int ln = 0;
  std::thread rd([&] { std::vector<uint8_t> buf(1 << 21); size_t n = 0; std::shared_ptr<Burst> cur; uint32_t last = 0;
    while (!stop) { const ssize_t r = read(fd, buf.data() + n, 65536); if (r <= 0) { usleep(200); continue; } n += size_t(r); size_t o = 0;
      while (o + 512 + HB <= n) { uint32_t h[20]; memcpy(h, &buf[o], sizeof h); if (h[0] != 0x32515641) { o += 512; continue; }
        if (last && h[1] != last + 1) lost += int(h[1] - last - 1); last = h[1]; const int k = int(h[2] >> 8); if (!H0[0]) memcpy(H0, h, sizeof h); memcpy(H1, h, sizeof h);
        if (k == 1) { cur = std::make_shared<Burst>(); cur->n = h[1]; cur->sent = h[6]; cur->t = Clk::now(); cur->b.resize(7 * HB); }
        if (cur && k >= 1 && k <= 7 && h[1] == cur->n + uint32_t(k - 1)) { memcpy(&cur->b[size_t(k - 1) * HB], &buf[o + 512], HB); cur->have = k;
          // block g is complete with half: its window ends at 5200 + g * 24686 + 32768 samples of 16384
          for (int g = 0; g < 4; g++) if ((5200 + g * 24686 + 32768 + 16383) / 16384 == k || (k == 7 && (5200 + g * 24686 + 32768 + 16383) / 16384 > 7)) { std::lock_guard l(m); q.push_back({cur, g}); while (q.size() > size_t(nt + 8)) { q.pop_front(); skipped++; } cv.notify_one(); }
          if (k == 7) { if (bursts % 3 == 0) { // level: in the burst (half 4), before it (half 1, samples 200..3000), values at the end of the scale
              const int8_t *x = &cur->b[3 * HB], *y = &cur->b[400]; double a = 0, b = 0, m0 = 0, m1 = 0; int cl = 0; for (int i = 0; i < HB; i++) { a += x[i] * x[i]; cl += x[i] > 120 || x[i] < -120; } for (int i = 0; i < 5600; i += 2) { m0 += y[i]; m1 += y[i + 1]; b += y[i] * y[i] + y[i + 1] * y[i + 1]; }
              std::lock_guard l(om); lv += a / (HB / 2); lq += b / 2800 - (m0 * m0 + m1 * m1) / 2800 / 2800; lc += cl; ln++;
              // Gain control (off with GAIN= or GSTEP=): median of 12 bursts (0.26 s); wanted 9 .. 28 of 127, more than 0.1 % at the end of the scale is too much. The entries 6 .. b differ by about 1.6 times.
              if (agc && sh->want_gain) { gw = uint32_t(sh->want_gain) | 3 << 8 | 0x10000; gl.clear(); gq.clear(); gc = 0; } else if (agc) { gl.push_back(float(sqrt(a / (HB / 2)))); gq.push_back(float(sqrt(std::max(0., b / 2800 - (m0 * m0 + m1 * m1) / 2800 / 2800)))); gc += cl; if (gl.size() == 12) { std::sort(gl.begin(), gl.end()); std::sort(gq.begin(), gq.end()); const float L = gl[6], Q = gq[6]; int e = gw & 0xff; const int e0 = e;
                  if (L > 28 || gc > 12 * 33) e -= L > 70 ? 2 : 1; else if (L < 2 * Q) e += (e < 8) - (e > 8); else if (L < 9) e += L < 4 ? 2 : 1;      // no signal: back to the middle
                  e = std::clamp(e, 3, 11); if (e != e0) { gw = e | 3 << 8 | 0x10000; gch++; } gl.clear(); gq.clear(); gc = 0; } } }
            bursts++; cur.reset(); } } else cur.reset();
        o += 512 + HB; }
      memmove(buf.data(), &buf[o], n - o); n -= o; } });
  std::thread tx([&] { std::vector<uint8_t> msg(16 + P); int quiet = 0, bad = 0, wr = sh->want_redial, wb = sh->want_bind; bool force = getenv("BIND"); struct Ahead { BindFlow::Want w; std::vector<uint8_t> p; }; std::deque<Ahead> sq; std::mutex qm; std::thread feed; std::atomic<bool> fend{false}; const char until = getenv("BIND") ? *getenv("BIND") : 'e'; int g0 = good, y0 = synced; uint32_t num = 0; for (int i = 0; !stop;) {
      // Binding (bindflow.h). A second thread makes the beacons of the present step a little ahead; at the end be quiet until the VTX has let go, then the usual start.
      auto finish = [&] { fend = true; feed.join(); fend = false; sq.clear(); binding = false; if (sh->bind == 2) { if (!ids.save()) snprintf(sh->bind_note, sizeof sh->bind_note, "not_saved"); sh->vtx_id = ids.vtx; linkset(); } i = 0; quiet = 0; g0 = good; y0 = synced; idle = pk.empty(); std::this_thread::sleep_for(std::chrono::milliseconds(3000)); };
      if (sh->want_bind != wb || force) { wb = sh->want_bind; force = false; if (binding) { { std::lock_guard l(bm); flow.cancel(); } } else {
          idle = false; std::this_thread::sleep_for(std::chrono::milliseconds(pk.empty() ? 100 : 2500)); { std::lock_guard l(bm); flow.start(msnow1(), ids.me, until); } sh->bind_note[0] = 0; sh->bind_step = 'a'; sh->bind = 1; shift = 999; binding = true; printf("binding\n");
          feed = std::thread([&] { cpu_set_t s; CPU_ZERO(&s); CPU_SET(6, &s); CPU_SET(7, &s); sched_setaffinity(0, sizeof s, &s); const BeaconMaker mk; BindFlow::Want w{}; bool any = false; int at = 0, from = 0;
            while (!fend && !stop) { BindFlow::Want n; { std::lock_guard l(bm); n = flow.want(); } size_t have; { std::lock_guard l(qm); if (!any || !(n == w)) { sq.clear(); any = true; w = n; from = at; } have = sq.size(); } if (have >= 8) { usleep(2000); continue; }
              BeaconPlan b = ids.plan(w.vtx); b.pair = w.pair; b.binding = true; b.search_known = w.vtx != BindFlow::kAny; auto p = mk.packet(w.connected ? beacon_message(b, BeaconKind::Connected, at, at - from) : beacon_message(b, BeaconKind::Search, at)); if (p.size() != size_t(P)) { std::lock_guard l(bm); flow.cancel(); return; } at++; std::lock_guard l(qm); sq.push_back({w, std::move(p)}); } }); } }
      const uint8_t *now = nullptr; std::vector<uint8_t> own;
      if (binding) { bool over; { std::lock_guard l(bm); flow.tick(msnow1()); over = !flow.running(); if (sh->bind_step != flow.letter()) printf("binding step %c\n", flow.letter()); sh->bind_step = flow.letter(); if (over) { snprintf(sh->bind_note, sizeof sh->bind_note, "%s", flow.note.c_str()); if (flow.step == BindFlow::Done) ids.vtx = flow.id; printf("binding %s in step %c after %.1f s%s%s, VTXs seen %zu\n", flow.step == BindFlow::Done ? "done" : flow.step == BindFlow::Partial ? "stopped" : "failed", flow.letter(), double(msnow1() - flow.t0) / 1e3, flow.note.empty() ? "" : ": ", flow.note.c_str(), flow.seen.size()); sh->bind = flow.step == BindFlow::Done ? 2 : 3; } }
        // A VTX that knew us already does not restart after step c. Called again without a pause it was never readable in step d (21 s tried); after 3 s of silence it answers at once.
        { static int was = 0; const int st = sh->bind_step; bool hush = false; if (st == 'd' && was == 'c') { std::lock_guard l(bm); hush = flow.note == "no_restart"; } was = st; if (hush && !over) { std::this_thread::sleep_for(std::chrono::milliseconds(3000)); std::lock_guard l(qm); sq.clear(); } }
        if (over) { finish(); continue; } { std::lock_guard l(qm); if (!sq.empty()) { own = std::move(sq.front().p); sq.pop_front(); now = own.data(); } } if (!now) { usleep(1000); continue; } }
      if (idle) { usleep(20000); continue; } const int np = int(pk.size());
      // Refused: the VTX answers but no block is readable 3 s after the start (video normally comes after 1.2 to 1.6 s). It lets go 2 s after the last searching beacon (number 150): be quiet for 1 s and call again.
      if (sh->want_redial != wr) { wr = sh->want_redial; redials++; i = 0; y0 = synced; quiet = 0; std::this_thread::sleep_for(std::chrono::milliseconds(3000)); }   // asked for in the menu; the air unit lets go after 2 s
      if (now) ; else if (good != g0) { g0 = good; y0 = synced; if (i > 200) i = i < np ? i : np + (i - np) % 32; quiet = 0; } else if (i > 0 && ++quiet > 420) { quiet = 0; if (!getenv("NOREDIAL")) { redials++; i = 0; y0 = synced; std::this_thread::sleep_for(std::chrono::milliseconds(1000)); } }   // also when nothing at all is heard: a VTX that was off or has restarted only listens to the searching beacons at the front
      if (!now) now = pk[size_t(i < np ? i : np - 32 + (i - np) % 32)].data(); const uint32_t h[4] = {0x58545641, uint32_t(gw), P, 0x20001287}; memcpy(msg.data(), h, 16); memcpy(&msg[16], now, P); if (write(fd, msg.data(), msg.size()) > 0) { fed++; i++; num++; } else { feederr++; if (++bad > 20) usleep(100000); continue; } bad = 0; } if (feed.joinable()) { fend = true; feed.join(); } });
  std::vector<std::thread> th; for (int t = 0; t < nt; t++) th.emplace_back([&, t] { cpu_set_t s; CPU_ZERO(&s); CPU_SET((7 - t) & 7, &s); sched_setaffinity(0, sizeof s, &s);   // the two A76 are the last ones
    std::unique_ptr<ReplyDecoder> rd; auto Dp = std::make_unique<Decoder>(T); Decoder &D = *Dp; D.mix20 = 9; D.bits_hint = 2; std::vector<uint64_t> w(32768);
    while (!stop) { Job j; { std::unique_lock l(m); cv.wait_for(l, std::chrono::milliseconds(50), [&] { return stop || !q.empty(); }); if (q.empty()) continue; j = q.front(); q.pop_front(); }
      const auto t0 = Clk::now(); const int8_t *p = &j.b->b[size_t(5200 + j.g * 24686) * 2]; const int left = int(7 * 16384 - (5200 + j.g * 24686)); 
      const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(t0.time_since_epoch()).count(); if (shift != 999 && now - lastgood > 1500) shift = 999;   // the board's crystal differs by several carrier steps from boot to boot
      if (shift == 999 && now - lastgood > 4000 && !binding) { static std::atomic<unsigned> turn{0}; if (turn++ % 24) continue; }   // nobody there: the wide search costs 80 ms a time, some 20 a second find a VTX just as well and keep the board cool
      auto cut = [&](int from, int n) { const int8_t *p = &j.b->b[size_t(from) * 2]; const int left = 7 * 16384 - from; for (int i = 0; i < n; i += 2) { const bool in = i + 1 < left; const int8_t *x = p + i * 2; for (int k = 0; k < 2; k++) { const uint64_t I = uint64_t(in ? x[2 + k] * 8 : 0) & 0xfff, Q = uint64_t(in ? x[k] * 8 : 0) & 0xfff; w[size_t(i + k)] = I | Q << 12 | Q << 32 | I << 44; } } };
      // Where the burst starts (its symbol 0) hardly moves from one to the next: with a good block known, cut out exactly the 12 symbols of this one and a little more. Otherwise, or when that fails, a longer piece at the usual place.
      const int s0 = start, full = 5200 + j.g * 24686, aimed = (int(s0 + (2 + 12 * j.g) * 2057.142857) - 1200) & ~1; const bool aim = shift != 999 && s0 != -99999 && aimed >= 0 && aimed < 7 * 16384 - 20000;
      int from = aim ? aimed : full; const int n = aim ? 26800 : 32768 - 64; cut(from, n); D.lock_shift = shift; D.EQ = 0; D.row_hint = shift == 999 ? 999 : aim ? 2 + 12 * j.g : int(row[j.g]); auto r = D.shot(w.data(), n);
      if ((aim && !r.sync) || (r.sync && !r.blocks.empty() && !r.blocks[0].ok && shift != 999)) { second++; from = full; cut(from, 32768 - 64); D.EQ = 2; D.row_hint = 999; r = D.shot(w.data(), 32768 - 64); }
      for (auto &b : r.blocks) if (b.ok) { shift = r.shift; lastgood = now; cfo = r.cfo; start = int(std::lround(from + r.sym0)); if (from == full) row[j.g] = r.row; }
      if (binding) { bool ok = false; for (auto &b : r.blocks) ok |= b.ok; std::optional<Reply> a;    // what it sends while it only hears searching beacons is read by another decoder
        if (!ok && r.cp >= .35f) { if (!rd) rd = std::make_unique<ReplyDecoder>(); std::vector<std::complex<float>> x(size_t(std::min(left, 32768))); for (size_t i = 0; i < x.size(); i++) { const int8_t *y = p + (i & ~size_t(1)) * 2 + (i & 1); x[i] = {float(y[2]), float(y[0])}; } a = rd->decode(x.data(), nullptr, x.size(), 9e6); if (a) { shift = int(std::lround(rd->info.cfo_hz * 2048 / 22.4e6)); lastgood = now; } }
        const int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(j.b->t.time_since_epoch()).count(); std::lock_guard l(bm); if (flow.running() && t >= flow.ts) { if (r.sync || a) flow.signal(t); if (ok) flow.video(t); if (a) { const bool neu = !flow.seen.count(a->vtx); flow.reply(t, a->goggles, a->vtx); if (neu && flow.seen.count(a->vtx)) printf("a VTX answers, it %s\n", a->goggles == ids.me ? "knows us" : a->goggles == BindFlow::kAny ? "is in bind mode" : "belongs to others"); } } }
      us += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - t0).count(); tried++; alltried++; synced += r.sync; if (r.sync) { std::lock_guard l(om); sk += r.kurt; sn++; if (!r.blocks.empty()) { const auto &b = r.blocks[0]; se += b.evm; sw += b.words; sb[b.bits < 7 ? b.bits : 0]++; } }
      for (auto &b : r.blocks) if (b.ok) { if (sh->want_loss > 0 && rand() % 1000 < sh->want_loss) continue; good++; bytes += b.rec.len; lat += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - j.b->t).count(); std::lock_guard l(om); seqs.insert(b.rec.seq); if (screen) { vborn = std::chrono::duration_cast<std::chrono::microseconds>(j.b->t.time_since_epoch()).count(); pic.add(msnow() / 1e3, j.b->sent, int(b.rec.seq), b.rec.data.data(), b.rec.data.size(), b.rec.user); } if (out) { const uint32_t h[4] = {j.b->sent, uint32_t(b.rec.seq), uint32_t(b.rec.data.size()), uint32_t(b.rec.len)}; fwrite(h, 1, 16, out); fwrite(b.rec.data.data(), 1, b.rec.data.size(), out); } } } });
  long pbytes = 0; const auto t0 = Clk::now(); int pg = 0, pb = 0; for (int s = 1; s <= int(sec); s++) { std::this_thread::sleep_until(t0 + std::chrono::seconds(s)); const int g = good, b = bursts; { std::lock_guard l(om); const double n = std::max(1, sn); if (!gs.empty() && s > 6) gw = gs[size_t(s) % gs.size()]; printf("%3d s: gain %02x:%x level %.1f quiet %.1f clipped %.1f | bursts %d, good %d, lost %d, redials %d | synced %d kurt %.2f evm %.1f words %.1f bits2/4/6 %d/%d/%d | %.0f ms per block, delay %.0f ms, cfo %.1f kHz, second tries %d, skipped %d, restarts %u place %x\n", s, H1[16] & 0xff, H1[16] >> 8 & 7, sqrt(lv / std::max(1, ln)), sqrt(lq / std::max(1, ln)), double(lc) / std::max(1, ln), b - pb, g - pg, lost.load(), redials.load(), sn, sk / n, se / n, sw / n, sb[2], sb[4], sb[6], us / 1e3 / std::max(1, tried.load()), lat / 1e3 / std::max(1, g - pg), cfo / 1e3, second.load(), skipped.load(), H1[19], H1[18]); fflush(stdout);
      { sh->bursts = b - pb; sh->good = g - pg; sh->synced = sn; sh->tried = tried; sh->skipped = skipped; sh->second = second; sh->bits = sb[6] > sb[4] && sb[6] > sb[2] ? 6 : sb[4] > sb[2] ? 4 : sb[2] ? 2 : 0; sh->gain = int(H1[16] & 0xff); sh->shift = int(H1[16] >> 8 & 7); sh->resync = int(pic.fix.resync); sh->keys = int(pic.fix.keys); sh->lost_pics = int(pic.fix.lost_pics); sh->missing = int(pic.gaps); sh->restarts = int(H1[19]); sh->redials = redials; sh->usb_lost = lost; sh->cfo = int(cfo);
        sh->level = float(sqrt(lv / std::max(1, ln))); sh->quiet = float(sqrt(lq / std::max(1, ln))); sh->clip = float(double(lc) / std::max(1, ln)); sh->kurt = float(sk / n); sh->evm = float(se / n); sh->ms_block = float(us / 1e3 / std::max(1, tried.load())); sh->delay = float(lat / 1e3 / std::max(1, g - pg)); sh->mbps = float(double(bytes - pbytes) * 8 / 1e6); pbytes = bytes; sh->beat = sh->beat + 1; }
      { static int weak = 0; static bool hot = false; long t = 0; if (FILE *f = fopen("/sys/class/thermal/thermal_zone0/temp", "r")) { if (fscanf(f, "%ld", &t) != 1) t = 0; fclose(f); } hot = t > (hot ? 75000 : 80000); const int n = g - pg; weak = n < 474 ? weak + 1 : 0;   // 85 % of 558, as in the menu
        led.set(binding ? Led::BIND : hot ? Led::HOT : idle ? Led::UNBOUND : n <= 20 ? Led::SEARCH : weak > 1 ? Led::WEAK : Led::ON); }
      lv = lq = 0; lc = ln = 0; us = 0; lat = 0; tried = 0; sk = se = 0; sn = sw = sb[2] = sb[4] = sb[6] = 0; } static int none = 0; none = b == pb && !idle ? none + 1 : 0; const bool dead = s > 2 && none > 4; pg = g; pb = b; if (dead) { printf("%d s: no more bursts\n", s); break; } }
  printf("first/last t0 %08x %08x (%.2f s), sent %u miss %u late %u drop %u status %x bad %u waiting %u pack %u us, next-t0 %d us, half %u, place %x restarts %u, chip records %u\n", H0[3], H1[3], (H1[3] - H0[3]) / 240e6, H1[6], H1[7], H1[8], H1[9], H1[10], H1[11], H1[12], H1[13] / 240, int(H1[17] - H1[3]) / 240, H1[2] >> 8, H1[18], H1[19], H1[1]);
  stop = true; cv.notify_all(); if (screen) album.finish(); for (auto &t : th) t.join(); rd.join(); tx.join(); printf("gain changes %d\n", gch); printf("total: bursts %d, blocks tried %d, synced %d, good %d, video bytes %ld, beacons fed %d (errors %d)\n", bursts.load(), alltried.load(), synced.load(), good.load(), bytes.load(), fed.load(), feederr.load()); if (out) fclose(out); { std::lock_guard l(vm); vend = true; vc.notify_all(); } vt.join(); if (vw) { pclose(vw); printf("pictures %lu, lost %lu, rows %lu of %lu, key %lu (rows lost %lu), resync %lu, missing blocks %ld, queue drops %ld\n", (unsigned long)pic.fix.pics, (unsigned long)pic.fix.lost_pics, (unsigned long)pic.fix.got_rows, (unsigned long)pic.fix.rows, (unsigned long)pic.fix.keys, (unsigned long)pic.fix.key_rows_lost, (unsigned long)pic.fix.resync, pic.gaps, vdrop.load()); } }
