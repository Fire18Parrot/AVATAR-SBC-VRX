// rx SECONDS tables.bin IDS THREADS [out.bin] : live receiver on the Radxa. chip7 must be running. Reads the bursts from /dev/aicraw, feeds the beacons,
// decodes. Bursts nobody has time for are skipped (newest first).
// Where values come from: [M] measured on one board, [C] read from firmware code, [G] a guess (chosen, worked, nothing else compared). Same labels as in
// docs/RESEARCH.md; the longer story of each is there.
// Threads: rd takes samples from USB, tx hands the calls to the chip, th decode (one per core), vt feeds the screen program, setter sends settings to
// the VTX, main prints one line a second.
// Environment, all optional: VIEW command of the screen program, CHIPSTART / START / RUNNING how the chip is started, NET stream without a screen, REC
// folder. Only for tests: GAIN, POWER, MCS, MANY, BIND, NOPRIO, NORETIME, NOREDIAL, POST, RAW*, FAILRAW, SKIPLOG, TEL.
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
#include "take.h"
#include "rate.h"
#include "stream.h"
#include "au.h"
#include "osd.h"
#include "telemetry.h"
#include "beacongen.h"
#include "bindflow.h"
#include "chanplan.h"
#include "reply.h"
#include <random>
#include "album.h"
#include "../shared.h"
#include "command.h"
#include <sys/mman.h>
// t0: chip's 240 MHz counter when the recording began; rel: that minus the start of our call; off: how many samples earlier than usual the burst lies;
// n: number of the first record, sent: number of the call
using namespace avrx; using Clk = std::chrono::steady_clock;
struct Burst { uint32_t t0 = 0; int rel = 0, off = 0; uint32_t n = 0, sent = 0; int have = 0; Clk::time_point t; std::vector<int8_t> b; };
// IDS: a text file with the goggles ID we use and the VTX ID (hex, 0 = none yet). Without it a goggles ID is made up; binding fills in the rest.
// Channel of this run (AVMHZ, from board/vrx.sh). Set once before any thread starts. The radio chip has to be tuned to its wifi_centre_mhz by CHIPSTART
static ChanPlan chan = *find_channel(5839);
struct Ids { uint32_t me = 0, vtx = 0; std::string file;
  // 19 as first byte: every pair of goggles and every VTX we have seen has it [M]. Written at once, so that the ID survives a loss of power before the
  // first binding
  void load(const char *p) { file = p; if (FILE *f = fopen(p, "r")) { if (fscanf(f, "%x %x", &me, &vtx) < 1) me = 0; fclose(f); } if (!me) { me = 0x19000000u | (std::random_device{}() & 0xffffff); vtx = 0; save(); } if (vtx == 0xffffffffu) vtx = 0; }
  // a new file, fsync, then rename: a card that loses power in the middle keeps the old IDs
  bool save() const { const std::string t = file + ".new"; FILE *f = fopen(t.c_str(), "w"); if (!f) return false; bool ok = fprintf(f, "%08x %08x\n", me, vtx) > 0 && !fflush(f) && !fsync(fileno(f)); ok = !fclose(f) && ok; return ok && !rename(t.c_str(), file.c_str()); }
  // mcs 2 = QPSK for the first beacons: it needs the least signal. Rate control goes up from there
  BeaconPlan plan(uint32_t to) const { BeaconPlan p; p.goggles = me; p.vtx = to; p.mcs = 2; p.channel_mhz = chan.channel_mhz; p.beacon_off_hz = chan.beacon_off_hz; return p; } };
// The board's green LED (on or off only): what the receiver is doing. The kernel plays the pattern, so this costs nothing and goes on blinking if we hang.
struct Led { const char *was = nullptr; static bool put(const char *n, const char *t) { FILE *f = fopen((std::string("/sys/class/leds/radxa:green:user/") + n).c_str(), "w"); if (!f) return false; const bool ok = fputs(t, f) >= 0; return !fclose(f) && ok; }
  // Pairs of (brightness, ms) as the kernel's "pattern" trigger reads them; a pair with 0 ms makes the change hard instead of a fade
  static constexpr const char *START = "1 60 1 0 0 60 0 0", *SEARCH = "1 80 1 0 0 1920 0 0", *UNBOUND = "1 80 1 0 0 220 0 0 1 80 1 0 0 1620 0 0", *HOT = "1 80 1 0 0 220 0 0 1 80 1 0 0 220 0 0 1 80 1 0 0 1320 0 0", *BIND = "1 300 1 0 0 300 0 0", *WEAK = "1 900 1 0 0 100 0 0", *ON = "";
  void set(const char *p) { if (p == was) return; was = p; if (*p) { put("trigger", "pattern"); put("pattern", p); } else { put("trigger", "none"); put("brightness", "1"); } } };
int main(int c, char **v) {
  // P: length of the packet that carries a beacon, without its checksum (beacongen.h). HB: half a recording, 16384 samples x 2 bytes (chip7.c)
  if (c < 5) return 2; if (const char *s = getenv("AVMHZ")) { const ChanPlan *p = find_channel(atoi(s)); if (!p || !tuning_allowed(p->wifi_centre_mhz)) return printf("channel %s is not allowed\n", s), 2; chan = *p; }
  const double sec = atof(v[1]); Tables T(v[2]); const int nt = atoi(v[4]); constexpr int P = 17813, HB = 32768;
  // pk: 288 packets: 150 searching beacons, then connected ones; the last 32 repeat for ever, because the beacon's frame counter has 5 bits. 150 (1.07
  // s) is how every link of this project began [M]; whether fewer do is not known
  Ids ids; ids.load(v[3]); std::vector<std::vector<uint8_t>> pk, pkr[6];   // pkr: the 32 that repeat, asking for step 3, 4 or 5
  // Made ahead, because one takes 2 to 7 ms and is due every 7.16 ms. Only the 32 that repeat exist for steps 3 to 5: automatic never starts there. i -
  // 150: beacons since the first connected one
  auto linkset = [&] { pk.clear(); bool ok = true; for (auto &q : pkr) q.clear(); if (ids.vtx) { pk = make_link_beacons(ids.plan(ids.vtx), 8); ok = pk.size() == 288; for (int m = 3; m < 6; m++) { auto p = ids.plan(ids.vtx); p.mcs = m; std::vector<BeaconMessage> q; for (int i = 256; i < 288; i++) q.push_back(beacon_message(p, BeaconKind::Connected, i, i - 150)); pkr[m] = make_packets(p, q, 8); ok = ok && pkr[m].size() == 32; } } return ok; }; if (!linkset()) return 1;
  std::mutex bm; BindFlow flow; std::atomic<bool> binding{false}, idle{pk.empty()};   // bm: flow. idle: no VTX known, nothing is sent
  auto now_ms = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(Clk::now().time_since_epoch()).count(); };
  auto msnow1 = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(Clk::now().time_since_epoch()).count(); };
  const bool screen = getenv("VIEW"); FILE *vw = screen ? popen(getenv("VIEW"), "w") : nullptr;   /* vw belongs to the thread vt */
  std::mutex vm; std::condition_variable vc; std::deque<std::pair<int64_t, avrx::Bytes>> vq; bool vend = false; std::atomic<long> vdrop{0}; std::atomic<int> revive{0}; Pictures pic; signal(SIGPIPE, SIG_IGN);
  auto msnow = [] { return std::chrono::duration_cast<std::chrono::microseconds>(Clk::now().time_since_epoch()).count(); };
  // pictures to the screen program. Whatever is left out, the next one must be a key picture: a missing reference hangs the video engine.
  // 30 pictures = 0.3 s behind: then all of them go, late pictures are worse than missing ones [G]
  Album album; bool needkey = false, liveneed = false; auto push = [&](const avrx::Bytes &a, int64_t born) { std::lock_guard l(vm); if (vq.size() > 30) { vq.clear(); vdrop++; needkey = true; } if (needkey) { if (!Album::key(a)) return; needkey = false; } vq.emplace_back(born, a); vc.notify_one(); };
  // 8080: also in the menu's text and in the phone app, change all of them together
  avrx::Streamer net; if (screen || getenv("NET")) if (!net.start(8080)) printf("no network stream: port 8080 is taken\n");
  // the network gets what the screen gets: during a playback the recording. A change of source starts at a key picture.
  // 0 = live, 1 = a recording
  std::mutex nm; int nsrc = 0; bool nkey = false; auto tonet = [&](const avrx::Bytes &a, int64_t born, int src) { std::lock_guard l(nm); if (src != nsrc) { nsrc = src; nkey = true; } const bool k = Album::key(a); if (nkey && !k) return; nkey = false; net.push(a, k, born); };
  pic.fix.out = [&](const avrx::Bytes &a) { if (!album.playing) tonet(a, pic.born, 0); album.live(a, msnow() / 1000); if (album.playing) { liveneed = true; return; } if (liveneed) { liveneed = false; std::lock_guard l(vm); vq.clear(); needkey = true; } push(a, pic.born); };
  // message to view: length, time of the burst in us, picture
  std::thread vt([&] { while (vw) { std::unique_lock l(vm); vc.wait(l, [&] { return vend || !vq.empty(); }); if (vq.empty()) break; auto a = std::move(vq.front()); vq.pop_front(); l.unlock(); const uint32_t h[2] = {uint32_t(a.second.size()), uint32_t(a.first)}; if (fwrite(h, 1, 8, vw) == 8 && fwrite(a.second.data(), 1, a.second.size(), vw) == a.second.size() && !fflush(vw)) continue;
      // the screen program has ended: reload the video engine and start it again, with a key picture first
      // 5 s / 3 s: a screen program that dies at once would otherwise reload the engine's driver without a pause [G]
      const int st = pclose(vw); vw = nullptr; if (vend) break; revive++; { static auto last = Clk::now() - std::chrono::hours(1); if (Clk::now() - last < std::chrono::seconds(5)) sleep(3); last = Clk::now(); }   // for ever, but not in a hurry
      // rmmod + modprobe is the only thing that brings a hung video engine back [M]
      printf("screen program ended (%d), start %d\n", WEXITSTATUS(st), revive.load() + 1); fflush(stdout); if (system("rmmod sunxi_ve; modprobe sunxi-ve")) {} l.lock(); vq.clear(); needkey = true; l.unlock(); vw = popen(getenv("VIEW"), "w"); } });
  // osd_seq is even when the screen is complete, odd while it is being written (view reads it again then); the VTX's screen may have changed, so it goes
  // up by a whole step
  Shared dummy{}, *sh = &dummy; { const int sf = open("/dev/shm/avrx", O_RDWR | O_CREAT, 0644); if (sf >= 0 && !ftruncate(sf, sizeof(Shared))) { void *a = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, sf, 0); if (a != MAP_FAILED) sh = static_cast<Shared *>(a); } if (sh->magic != SHARED_MAGIC) memset(static_cast<void *>(sh), 0, sizeof *sh); /* left by another version: its values would be read as something else */ sh->magic = SHARED_MAGIC; sh->tel_n = 0; sh->osd_cols = sh->osd_rows = 0; sh->osd_seq = (sh->osd_seq + 2) & ~1u; }
  if (const char *e = getenv("POWER")) sh->want_power = atoi(e);
  std::mutex cmdm; std::shared_ptr<VtxCommand> cmd; sh->vtx_set = 0;   // cmdm: cmd, the setting that is on its way to the VTX
  album.sh = sh; album.dir = getenv("REC") ? getenv("REC") : "/root/vrx/rec"; bool wasplay = false; album.show = [&](const avrx::Bytes &a) { { std::lock_guard l(vm); if (!wasplay) { vq.clear(); needkey = true; } wasplay = true; } tonet(a, msnow(), 1); push(a, msnow()); }; if (screen) album.start();
  avrx::Osd osd; int osdv = 0; pic.on_user = [&](const avrx::Bytes &u) { avrx::user_messages(u, [&](const avrx::Bytes &p) {
      { std::lock_guard l(cmdm); if (cmd && cmd->tries && !cmd->done && avrx::hexs(p).find(cmd->reply) != std::string::npos) cmd->done = true; }
      // 20 42 = message with a piece of the flight controller's OSD [C]
      if (p.size() > 2 && p[0] == 0x20 && p[1] == 0x42) { osd.feed(&p[2], p.size() - 2, msnow() / 1000); sh->osd_frames = uint32_t(osd.frames()); sh->osd_bad = uint32_t(osd.bad()); if (auto s = osd.screen(osdv); !s.empty()) { osdv = s[0]; sh->osd_seq = sh->osd_seq + 1; __sync_synchronize(); sh->osd_cols = s[1]; sh->osd_rows = s[2]; memcpy(sh->osd, &s[3], 2 * (s.size() - 3)); __sync_synchronize(); sh->osd_seq = sh->osd_seq + 1; } return; }
      const std::string t = avrx::status_line(p); if (t.empty()) return; float a, b, q; int e, g[4], st, ar; unsigned dn, up;
      // the text is made and read again so that telemetry.h stays the only place that knows the layout
      if (sscanf(t.c_str(), "volt %f temp %f snr %f err %d agc %d,%d,%d,%d standby %d armed %d down_khz %u up_khz %u", &a, &b, &q, &e, g, g + 1, g + 2, g + 3, &st, &ar, &dn, &up) == 12) { sh->vtx_v = a; sh->vtx_t = b; sh->vtx_snr = q; sh->vtx_err = e; memcpy(sh->vtx_agc, g, sizeof g); sh->vtx_standby = st; sh->vtx_armed = ar; sh->vtx_down = dn; sh->vtx_up = up; sh->tel_n++; } }); };
  sh->good = sh->bursts = sh->tried = 0; sh->mbps = 0;   /* values of the run before */
  Led led; led.set(Led::START);
  // 16 s: the slow chip start of board/stepstart.sh. Two of the fast ones killed the board [M]
  if (const char *s = getenv("CHIPSTART")) { if (system(s)) { puts("the radio chip did not start on this channel"); fflush(stdout); _exit(1); } }   // takes 16 s; the menu is on the screen already. Never go on after a failure: we would send on a wrong frequency
  sh->bind = 0; sh->bind_step = 0; sh->bind_note[0] = 0; sh->vtx_id = ids.vtx; sh->ana_mhz = chan.channel_mhz; sh->vtx_armed = 0;   // armed: an old report must not lock the channel for ever
  // Order matters: open /dev/aicraw before the chip's program starts. Without a reader the samples flood the normal driver and the board hangs [M]
  const int fd = open("/dev/aicraw", O_RDWR | O_CLOEXEC); if (fd < 0) { perror("aicraw"); _exit(1); }   // threads are running already
  if (!getenv("RUNNING") && system(getenv("START") ? getenv("START") : "python3 /root/start7.py")) _exit(1);     // the raw channel is open first: otherwise the data would flood the normal driver
  // many = 3: from this many waiting blocks on the slow cores help; [M] 16.1 -> 10.2 ms from the radio to the engine
  std::atomic<bool> stop{false}; std::mutex m; std::condition_variable cv; std::condition_variable cs; const size_t many = getenv("MANY") ? size_t(atoi(getenv("MANY"))) : 3; std::atomic<int> byslow{0}; std::atomic<uint32_t> spikes{0}; std::atomic<int> skips{0}; struct Job { std::shared_ptr<Burst> b; int g; int64_t in; long id() const { return long(b->n) * 4 + g; } }; std::deque<Job> q; std::atomic<int> bursts{0}, lost{0}, skipped{0}, tried{0}, synced{0}, good{0}, fed{0}, feederr{0}; std::atomic<float> cfo{0}; std::atomic<int> start{-99999}; std::atomic<int> moved{0}, second{0}, alltried{0}; std::atomic<long> us{0}, bytes{0}, lat{0}; std::mutex om; std::atomic<int> redials{0}, shift{999}; std::atomic<int64_t> lastgood{0}; RateControl rc; const int fixed = getenv("MCS") ? std::clamp(atoi(getenv("MCS")), 2, 5) : 0; if (fixed) rc.lo = rc.hi = rc.mcs = fixed; std::atomic<int> rate{rc.mcs}; double sk = 0, se = 0, sr = 0; int srn = 0, sn = 0, sw = 0, sb[7] = {}; std::set<int> seqs; uint32_t H1[20] = {}, H0[20] = {}; FILE *out = c > 5 ? fopen(v[5], "wb") : nullptr;
  // gain: entry | shift << 8 | 0x10000, goes to the chip with every beacon.
  std::atomic<int> gw{0};
  // entry 10 of the 5 GHz gain table to begin with, in the middle of what was needed so far [G]. shift 1: one bit is dropped at the top of the 12
  // (chip7.c)
  const bool agc = !getenv("GAIN"); std::vector<float> gl, gq; long gc = 0; int gch = 0; if (agc) gw = 0x1010a;
  double lv = 0, lq = 0; long lc = 0; int ln = 0;
  // Reading the samples and handing over the calls come before decoding: at 64QAM the workers fill the fast cores, and a call that is late costs a whole burst.
  // [M] no difference was measured with or without this priority. Kept, because a late call costs a whole burst
  const auto first = [] { sched_param q{}; q.sched_priority = 10; if (!getenv("NOPRIO")) pthread_setschedparam(pthread_self(), SCHED_FIFO, &q); };
  // 2 MB buffer and 64 KB reads: about 50 ms of samples [G]
  std::thread rd([&] { first(); std::vector<uint8_t> buf(1 << 21); size_t n = 0; std::shared_ptr<Burst> cur; uint32_t last = 0;
    while (!stop) { const ssize_t r = read(fd, buf.data() + n, 65536); if (r <= 0) { usleep(200); continue; } n += size_t(r); size_t o = 0;
      // 32515641 = "AVQ2", start of a record (chip7.c). Records are multiples of 512, so after a loss it is enough to look every 512 bytes
      while (o + 512 + HB <= n) { uint32_t h[21]; memcpy(h, &buf[o], sizeof h); if (h[0] != 0x32515641) { o += 512; continue; }
        // h[1] number of the record, h[2] >> 8 its place 1 .. 7 after the call, h[3] / h[5] time of the recording and of the call, h[6] .. h[20]
        // counters (order: STAT in chip7.c)
        if (last && h[1] != last + 1) lost += int(h[1] - last - 1); last = h[1]; const int k = int(h[2] >> 8); if (!H0[0]) memcpy(H0, h, sizeof H0); memcpy(H1, h, sizeof H1); spikes = h[20];
        // odd start: before the call or more than 2.2 ms after it [G]. More than 2240 us was enough to miss the next call with an older chip7 [M]
        if (k == 1) { cur = std::make_shared<Burst>(); cur->n = h[1]; cur->t0 = h[3]; cur->rel = int(h[3] - h[5]); { static uint32_t ps = 0; static uint32_t pr = 0, pk_ = 0, pl = 0; static const bool sl = getenv("SKIPLOG"); if (ps && h[6] != ps + 1) { skips += int(h[6] - ps - 1); if (sl) printf("skip %u: before it start %.0f us after the call, looks %u, status %08x; now %.0f, looks %u, status %08x, gain %x\n", h[6], pr / 240., pl, pk_, cur->rel / 240., h[20], h[10], h[16]); } ps = h[6]; pr = uint32_t(cur->rel); pl = h[20]; pk_ = h[10]; if (sl && (cur->rel < 0 || cur->rel > 240 * 2200)) printf("odd start %u: %.0f us, status %08x\n", h[6], cur->rel / 240., h[10]); }
          // 240 ticks a us and 20 samples a us: 12 ticks a sample. Starts up to 10 us (2400 ticks) after the usual one move the average (1/16 a time
          // [G]), later ones are the exception this is for. 20000 samples: beyond that the number cannot be right [G]
          { static int usual = cur->rel; const int d = cur->rel - usual; if (d < 0) usual = cur->rel; else if (d < 2400) usual += d / 16; const int o = (cur->rel - usual) / 12; cur->off = o < 20000 ? -o : 0; }   // recorder started later than usual after our call (spiky starts): the burst lies earlier in it, 12 ticks a sample
          cur->sent = h[6]; cur->t = Clk::now(); cur->b.resize(7 * HB); }
        // [M] the chip looks at 800 .. 1400, the gap reaches to 1900; 780 and 1980 leave a little room. The earliest burst seen begins at 3800, so
        // nothing of the video is lost
        if (cur && k >= 1 && k <= 7 && h[1] == cur->n + uint32_t(k - 1)) { memcpy(&cur->b[size_t(k - 1) * HB], &buf[o + 512], HB); cur->have = k; if (k == 1) memset(&cur->b[1560], 0, 2400);      // samples 780 .. 1980: the chip was looking for spikes there and the recorder could not write (chip7.c)
          // window: 5200 = fixed start, 24686 = 12 symbols (take.h). The block goes to the decoders the moment its last half is there, not when the
          // burst is complete
          // block g is complete with half: its window ends at 5200 + g * 24686 + 32768 samples of 16384
          // nt + 8 waiting blocks = 4 bursts: the oldest is given up, it would come too late for its picture anyway [G]
          for (int g = 0; g < 4; g++) if ((5200 + g * 24686 + 32768 + 16383) / 16384 == k || (k == 7 && (5200 + g * 24686 + 32768 + 16383) / 16384 > 7)) { long gone = -1; bool help = false; { std::lock_guard l(om); pic.begin(long(cur->n) * 4 + g); } { std::lock_guard l(m); q.push_back({cur, g, msnow()}); if (q.size() > size_t(nt + 8)) { gone = q.front().id(); q.pop_front(); skipped++; } help = q.size() >= many; } cv.notify_one(); if (help) cs.notify_one(); if (gone >= 0) { std::lock_guard l(om); pic.done(msnow() / 1e3, gone); rc.block(now_ms(), 0, false, 0); rate = rc.mcs; } }
          if (k == 7) { static FILE *raw = getenv("RAW") ? fopen(getenv("RAW"), "wb") : nullptr; static int rn = 0, rs = getenv("RAWSKIP") ? atoi(getenv("RAWSKIP")) : 1000, rc = getenv("RAWN") ? atoi(getenv("RAWN")) : 200; static const int re = getenv("RAWEACH") ? atoi(getenv("RAWEACH")) : 1; if (raw && bursts % re == 0 && ++rn > rs) { fwrite(cur->b.data(), 1, cur->b.size(), raw);  if (rn == rs + rc) { fclose(raw); raw = nullptr; } }   // tests: raw bursts to a file
            // every third burst is enough for the level and saves the time [G]
            if (bursts % 3 == 0) { // level: in the burst (half 4), before it (half 1, samples 2000..3700), values at the end of the scale
              // y: samples 2000 .. 3700, after the chip's look and before the earliest burst [M]: only noise there. m0, m1 take the DC out
              const int8_t *x = &cur->b[3 * HB], *y = &cur->b[4000]; double a = 0, b = 0, m0 = 0, m1 = 0; int cl = 0; for (int i = 0; i < HB; i++) { a += x[i] * x[i]; cl += x[i] > 120 || x[i] < -120; } for (int i = 0; i < 3400; i += 2) { m0 += y[i]; m1 += y[i + 1]; b += y[i] * y[i] + y[i + 1] * y[i + 1]; }
              std::lock_guard l(om); lv += a / (HB / 2); lq += b / 1700 - (m0 * m0 + m1 * m1) / 1700 / 1700; lc += cl; ln++;
              // Labels for the next line: 16 .. 42 [M: runs well at 64QAM; an earlier version had 9 .. 28; the exact numbers G]. 33 of 32768 values (0.1
              // %) at the end of the scale, "1.6 x noise = no signal", 90 and 5 for double steps, limits 3 .. 14 and the order 10, 8, 13 are [G]
              // Gain control (off with GAIN=): median of 12 bursts (0.26 s); wanted 16 .. 42 of 127 with shift 1. Below that the 8 bits are too coarse for 64QAM, above it the peaks are cut off. An entry more is 1.6 to 2 times as strong.
              if (agc && sh->want_gain) { gw = uint32_t(sh->want_gain) | 1 << 8 | 0x10000; gl.clear(); gq.clear(); gc = 0; } else if (agc) { gl.push_back(float(sqrt(a / (HB / 2)))); gq.push_back(float(sqrt(std::max(0., b / 1700 - (m0 * m0 + m1 * m1) / 1700 / 1700)))); gc += cl; if (gl.size() == 12) { std::sort(gl.begin(), gl.end()); std::sort(gq.begin(), gq.end()); const float L = gl[6], Q = gq[6]; int e = gw & 0xff; const int e0 = e;
                  static int idle_n = 0; if (L > 42 || gc > 12 * 33) e -= L > 90 ? 2 : 1; else if (L < 1.6f * Q && now_ms() - lastgood > 1000) { static const int look[3] = {10, 8, 13}; if (++idle_n % 3 == 0) e = look[idle_n / 3 % 3]; }      // no signal: look with little, middle and much gain in turn
                  else if (L < 16) e += L < 5 ? 2 : 1;
                  e = std::clamp(e, 3, 14); if (e != e0) { gw = e | 1 << 8 | 0x10000; gch++; } gl.clear(); gq.clear(); gc = 0; } } }
            bursts++; cur.reset(); } } else cur.reset();
        o += 512 + HB; }
      memmove(buf.data(), &buf[o], n - o); n -= o; } });
  // i: place in the sequence of beacons. Starting again means i = 0. num counts all of them
  std::thread tx([&] { first(); std::vector<uint8_t> msg(16 + P); int quiet = 0, bad = 0, wr = sh->want_redial, wb = sh->want_bind; bool force = getenv("BIND"); struct Ahead { BindFlow::Want w; std::vector<uint8_t> p; }; std::deque<Ahead> sq; std::mutex qm; std::thread feed; std::atomic<bool> fend{false}; const char until = getenv("BIND") ? *getenv("BIND") : 'e'; int g0 = good, y0 = synced; uint32_t num = 0; for (int i = 0; !stop;) {
      // Binding (bindflow.h). A second thread makes the beacons of the present step a little ahead; at the end be quiet until the VTX has let go, then the usual start.
      // 3 s of silence: the VTX lets go 2 s after the last call it heard [M]
      auto finish = [&] { fend = true; feed.join(); fend = false; sq.clear(); binding = false; if (sh->bind == 2) { if (!ids.save()) snprintf(sh->bind_note, sizeof sh->bind_note, "not_saved"); sh->vtx_id = ids.vtx; linkset(); } i = 0; quiet = 0; g0 = good; y0 = synced; idle = pk.empty(); std::this_thread::sleep_for(std::chrono::milliseconds(3000)); };
      if (sh->want_bind != wb || force) { wb = sh->want_bind; force = false; if (binding) { { std::lock_guard l(bm); flow.cancel(); } } else {
          // 2.5 s of silence for the same reason; nothing to wait for if no VTX was linked
          idle = false; std::this_thread::sleep_for(std::chrono::milliseconds(pk.empty() ? 100 : 2500)); { std::lock_guard l(bm); flow.start(msnow1(), ids.me, until); } sh->bind_note[0] = 0; sh->bind_step = 'a'; sh->bind = 1; shift = 999; binding = true; printf("binding\n");
          // CPUs 6 and 7 are the fast ones: a beacon takes 2 ms there and 6.7 on the others, one is needed every 7.16 ms [M]
          feed = std::thread([&] { { sched_param q{}; pthread_setschedparam(pthread_self(), SCHED_OTHER, &q); } cpu_set_t s; CPU_ZERO(&s); CPU_SET(6, &s); CPU_SET(7, &s); sched_setaffinity(0, sizeof s, &s); const BeaconMaker mk(chan.beacon_off_hz); BindFlow::Want w{}; bool any = false; int at = 0, from = 0;
            // 8 beacons ahead = 57 ms: covers a hiccup of the scheduler, and a change of step is not delayed much [G]
            while (!fend && !stop) { BindFlow::Want n; { std::lock_guard l(bm); n = flow.want(); } size_t have; { std::lock_guard l(qm); if (!any || !(n == w)) { sq.clear(); any = true; w = n; from = at; } have = sq.size(); } if (have >= 8) { usleep(2000); continue; }
              BeaconPlan b = ids.plan(w.vtx); b.pair = w.pair; b.binding = true; b.search_known = w.vtx != BindFlow::kAny; auto p = mk.packet(w.connected ? beacon_message(b, BeaconKind::Connected, at, at - from) : beacon_message(b, BeaconKind::Search, at)); if (p.size() != size_t(P)) { std::lock_guard l(bm); flow.cancel(); return; } at++; std::lock_guard l(qm); sq.push_back({w, std::move(p)}); } }); } }
      const uint8_t *now = nullptr; std::vector<uint8_t> own;
      if (binding) { bool over; { std::lock_guard l(bm); flow.tick(msnow1()); over = !flow.running(); if (sh->bind_step != flow.letter()) printf("binding step %c\n", flow.letter()); sh->bind_step = flow.letter(); if (over) { snprintf(sh->bind_note, sizeof sh->bind_note, "%s", flow.note.c_str()); if (flow.step == BindFlow::Done) ids.vtx = flow.id; printf("binding %s in step %c after %.1f s%s%s, VTXs seen %zu\n", flow.step == BindFlow::Done ? "done" : flow.step == BindFlow::Partial ? "stopped" : "failed", flow.letter(), double(msnow1() - flow.t0) / 1e3, flow.note.empty() ? "" : ": ", flow.note.c_str(), flow.seen.size()); sh->bind = flow.step == BindFlow::Done ? 2 : 3; } }
        // A VTX that knew us already does not restart after step c. Called again without a pause it was never readable in step d (21 s tried); after 3 s of silence it answers at once.
        { static int was = 0; const int st = sh->bind_step; bool hush = false; if (st == 'd' && was == 'c') { std::lock_guard l(bm); hush = flow.note == "no_restart"; } was = st; if (hush && !over) { std::this_thread::sleep_for(std::chrono::milliseconds(3000)); std::lock_guard l(qm); sq.clear(); } }
        if (over) { finish(); continue; } { std::lock_guard l(qm); if (!sq.empty()) { own = std::move(sq.front().p); sq.pop_front(); now = own.data(); } } if (!now) { usleep(1000); continue; } }
      if (idle) { usleep(20000); continue; } const int np = int(pk.size());
      // 420 calls = 3.0 s without a new block. i > 200: after success the start sequence is not repeated, the loop goes on
      // Refused: the VTX answers but no block is readable 3 s after the start (video normally comes after 1.2 to 1.6 s). It lets go 2 s after the last searching beacon (number 150): be quiet for 1 s and call again.
      if (sh->want_redial != wr) { wr = sh->want_redial; redials++; i = 0; y0 = synced; quiet = 0; std::this_thread::sleep_for(std::chrono::milliseconds(3000)); }   // asked for in the menu; the air unit lets go after 2 s
      if (now) ; else if (good != g0) { g0 = good; y0 = synced; if (i > 200) i = i < np ? i : np + (i - np) % 32; quiet = 0; } else if (i > 0 && ++quiet > 420) { quiet = 0; if (!getenv("NOREDIAL")) { redials++; i = 0; y0 = synced; std::this_thread::sleep_for(std::chrono::milliseconds(1000)); } }   // also when nothing at all is heard: a VTX that was off or has restarted only listens to the searching beacons at the front
      // k: place in the loop of 32. A setting's pieces go out at their places, once a round, until the VTX's answer comes
      if (!now && i >= np) { const size_t k = size_t(i - np) % 32; std::lock_guard l(cmdm); if (cmd && !cmd->done) { if (!k) cmd->tries++; if (cmd->tries && k < cmd->packets.size()) { own = cmd->packets[k]; now = own.data(); } } }
      // first word "AVTX". 0x20001287 is the rate word for 40 MHz, MCS 7, short guard: the only kind of packet beacongen.cpp calculates [C]. The power
      // in dBm sits in bits 11 .. 14 (chip7.c)
      // 20 failed writes in a row: the chip is gone, main ends the program after 5 s without samples. Until then do not spin
      if (!now) { const int k = i < np ? i : np - 32 + (i - np) % 32, w = rate; now = k >= np - 32 && w > 2 ? pkr[w][size_t(k - np + 32)].data() : pk[size_t(k)].data(); } const uint32_t pw = uint32_t(std::clamp(int(sh->want_power), 0, 15)) << 11, h[4] = {0x58545641, uint32_t(gw) ? uint32_t(gw) | pw : 0, P, 0x20001287}; memcpy(msg.data(), h, 16); memcpy(&msg[16], now, P); if (write(fd, msg.data(), msg.size()) > 0) { fed++; i++; num++; } else { feederr++; if (++bad > 20) usleep(100000); continue; } bad = 0; } if (feed.joinable()) { fend = true; feed.join(); } });
  // Settings of the VTX: once per start of the receiver and after a change, when the picture has been steady for 2 s. Standby first: in standby the VTX ignores the power.
  // 20 x 0.1 s of picture first: a setting sent while the link still settles is only lost [G]
  std::thread setter([&] { const BeaconMaker mk(chan.beacon_off_hz); int sent[2] = {0, 0}, steady = 0; uint32_t who = 0; while (!stop) { usleep(100000); if (binding || idle || now_ms() - lastgood > 300) { steady = 0; continue; } if (++steady < 20) continue; if (who != ids.vtx) { who = ids.vtx; sent[0] = sent[1] = 0; }
      // 0x35 power, 0x61 standby (command.h). mcs at least 2, or the piece would ask for another step than the ordinary beacons
      for (int n = 0; n < 2 && !stop; n++) { const int w = n ? sh->want_vtx_power : sh->want_vtx_standby; if (!w || w == sent[n]) continue; auto k = VtxCommand::make(n ? 0x35 : 0x61, n ? w : w - 1); auto p = ids.plan(who); p.mcs = std::max(2, int(rate)); if (!k || !k->build(mk, p)) { sent[n] = w; continue; }
        // 6 s or 12 rounds of 0.23 s: [M] the answer usually comes after 1 to 7. Then 10 s pause (steady counts from -80 to 20) before the next attempt
        // [G]
        sh->vtx_set = 1; { std::lock_guard l(cmdm); cmd = k; } bool ok = false, over = false; for (int t = 0; t < 60 && !ok && !over && !stop && !binding; t++) { usleep(100000); std::lock_guard l(cmdm); ok = k->done; over = k->tries > 12; } { std::lock_guard l(cmdm); cmd.reset(); }
        printf("VTX %s %d: %s after %d tries\n", n ? "power" : "standby", n ? w + 4 : w - 1, ok ? "confirmed" : "no answer", k->tries); fflush(stdout); sh->vtx_set = ok ? 2 : 3; if (ok) sent[n] = w; else { steady = -80; break; } } } });
  // mix20: 9 on 5839 (the chip is tuned to 5830), 10 on the other channels. .8 of the measured inverse was better than all of it; bend: that inverse [M: fitted on
  // one VTX, others may differ]
  std::vector<std::thread> th; for (int t = 0; t < nt; t++) th.emplace_back([&, t] { cpu_set_t s; CPU_ZERO(&s); CPU_SET((7 - t) & 7, &s); sched_setaffinity(0, sizeof s, &s);   // the two A76 are the last ones
    std::unique_ptr<ReplyDecoder> rd; auto Dp = std::make_unique<Decoder>(T); Decoder &D = *Dp; D.mix20 = int(std::lround(chan.video_off_hz / 1e6)); D.bits_hint = 2; D.retime = !getenv("NORETIME"); D.post = getenv("POST") ? float(atof(getenv("POST"))) : .8f; D.bend[0] = {.0779f, -.0667f}; D.bend[1] = {-.0056f, .003f};
    // [M] times at 1.2 GHz. 4 ms and 2 ms: found by trying, 6 ms less delay than "whoever wakes up first"
    // An A76 needs 2.8 ms for a block, an A55 8.9: the two fast cores take the oldest block, a slow one helps only when `many` wait (it takes the newest) or one has waited for 4 ms (worker 2 looks every 2 ms)
    const bool slow = t >= 2 && nt > 2; while (!stop) { Job j; { std::unique_lock l(m); if (!slow) { cv.wait_for(l, std::chrono::milliseconds(50), [&] { return stop || !q.empty(); }); if (q.empty()) continue; j = q.front(); q.pop_front(); }
        else { cs.wait_for(l, std::chrono::milliseconds(t == 2 ? 2 : 50), [&] { return stop || q.size() >= many; }); if (q.empty()) continue; if (q.size() >= many) { j = q.back(); q.pop_back(); } else if (msnow() - q.front().in > 4000) { j = q.front(); q.pop_front(); } else continue; byslow++; } }
      const auto t0 = Clk::now(); const int8_t *p = &j.b->b[size_t(5200 + j.g * 24686) * 2]; const int left = int(7 * 16384 - (5200 + j.g * 24686)); 
      // 1.5 s without a block: search the whole width again. [M] the carrier was off by 20.8 kHz after one power-up, 47.5 after the next; one step is
      // 10.9
      const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(t0.time_since_epoch()).count(); if (shift != 999 && now - lastgood > 1500) { shift = 999; std::lock_guard l(om); rc.reset(now); rate = rc.mcs; }   // the board's crystal differs by several carrier steps from boot to boot
      // 24 [G]: one block in 24 of 558 a second
      if (shift == 999 && now - lastgood > 4000 && !binding) { static std::atomic<unsigned> turn{0}; if (turn++ % 24) { std::lock_guard l(om); pic.done(msnow() / 1e3, j.id()); continue; } }   // nobody there: the wide search costs 80 ms a time, some 20 a second find a VTX just as well and keep the board cool
      // take.h: cuts the block out where the last one was, and tries again elsewhere when that fails, as long as nobody waits and it is not too late for the picture.
      // 400 / 32 ms: how old a burst may be for another try: while searching nobody waits for a picture; else three to four pictures late is the most
      // that still helps [G]
      auto tk = take(D, j.b->b.data(), j.g, shift, start == -99999 ? -99999 : start + j.b->off, 7 * 16384, [&] { if (std::chrono::duration_cast<std::chrono::milliseconds>(Clk::now() - j.b->t).count() > (shift == 999 ? 400 : 32)) return false; std::lock_guard l(m); return q.size() < size_t(nt) / 2; }); auto &r = tk.r; if (D.rt.done) moved++; second += tk.tries - 1;
      if (tk.ok) { shift = r.shift; lastgood = now; cfo = r.cfo; start = tk.start - j.b->off; }
      if (static FILE *ff = getenv("FAILRAW") ? fopen(getenv("FAILRAW"), "wb") : nullptr; ff && j.g == 3 && !tk.ok && shift != 999) { static std::mutex fm; static int fn_ = 0; std::lock_guard l(fm); if (fn_++ < 60) { fwrite(j.b->b.data(), 1, j.b->b.size(), ff); fflush(ff); printf("failed burst %u sync %d start %d after %.1f us\n", j.b->n, r.sync, int(start), j.b->rel / 240.); } }   // tests: the bursts whose last block failed
      // while nothing is known failures say nothing about the rate, so they do not count
      if (shift != 999 || tk.ok) { std::lock_guard l(om); const float q_ = r.blocks.empty() ? 0 : r.blocks[0].snr; rc.block(now, tk.ok ? r.blocks[0].step() : 0, tk.ok, q_); rate = rc.mcs; if (tk.ok && q_ != 0) sr += q_, srn++; }
      if (binding) { bool ok = false; for (auto &b : r.blocks) ok |= b.ok; std::optional<Reply> a;    // what it sends while it only hears searching beacons is read by another decoder
        // .35: weakest repetition that is still a signal of this kind (decoder.h). x: the chip packs Q0 Q1 I0 I1. video_off_hz = mix20. The reply decoder works
        // in Hz, the video decoder in steps of 22.4 MHz / 2048
        if (!ok && r.cp >= .35f) { if (!rd) rd = std::make_unique<ReplyDecoder>(); std::vector<std::complex<float>> x(size_t(std::min(left, 32768))); for (size_t i = 0; i < x.size(); i++) { const int8_t *y = p + (i & ~size_t(1)) * 2 + (i & 1); x[i] = {float(y[2]), float(y[0])}; } a = rd->decode(x.data(), nullptr, x.size(), chan.video_off_hz); if (a) { shift = int(std::lround(rd->info.cfo_hz * 2048 / 22.4e6)); lastgood = now; } }
        const int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(j.b->t.time_since_epoch()).count(); std::lock_guard l(bm); if (flow.running() && t >= flow.ts) { if (r.sync || a) flow.signal(t); if (ok) flow.video(t); if (a) { const bool neu = !flow.seen.count(a->vtx); flow.reply(t, a->goggles, a->vtx); if (neu && flow.seen.count(a->vtx)) printf("a VTX answers, it %s\n", a->goggles == ids.me ? "knows us" : a->goggles == BindFlow::kAny ? "is in bind mode" : "belongs to others"); } } }
      us += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - t0).count(); tried++; alltried++; synced += r.sync; if (r.sync) { std::lock_guard l(om); sk += r.kurt; sn++; if (!r.blocks.empty()) { const auto &b = r.blocks[0]; se += b.evm; sw += b.words; sb[b.step()]++; } }
      for (auto &b : r.blocks) if (b.ok) { if (sh->want_loss > 0 && rand() % 1000 < sh->want_loss) continue; good++; bytes += b.rec.len; lat += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - j.b->t).count(); std::lock_guard l(om); seqs.insert(b.rec.seq); if (screen || getenv("NET")) { pic.add(j.id(), std::chrono::duration_cast<std::chrono::microseconds>(j.b->t.time_since_epoch()).count(), msnow() / 1e3, j.b->sent, int(b.rec.seq), b.rec.data.data(), b.rec.data.size(), b.rec.user); } if (out) { const uint32_t h[4] = {j.b->sent, uint32_t(b.rec.seq), uint32_t(b.rec.data.size()), uint32_t(b.rec.len)}; fwrite(h, 1, 16, out); fwrite(b.rec.data.data(), 1, b.rec.data.size(), out); } }
      { std::lock_guard l(om); pic.done(msnow() / 1e3, j.id()); } } });
  long pbytes = 0; const auto t0 = Clk::now(); int pg = 0, pb = 0; for (int s = 1; s <= int(sec); s++) { std::this_thread::sleep_until(t0 + std::chrono::seconds(s)); const int g = good, b = bursts; { std::lock_guard l(om); const double n = std::max(1, sn);
  // the VTX's own report
  if (getenv("TEL")) printf("    VTX: snr %.1f err %d agc %d %d %d %d, %.1f C, reports %u, our power %d dBm\n", sh->vtx_snr, sh->vtx_err, sh->vtx_agc[0], sh->vtx_agc[1], sh->vtx_agc[2], sh->vtx_agc[3], sh->vtx_t, sh->tel_n, sh->want_power);
      printf("%3d s: gain %02x:%x level %.1f quiet %.1f clipped %.1f | bursts %d, good %d, lost %d, redials %d | synced %d kurt %.2f evm %.1f snr %.1f step %d words %.1f steps2/3/4/5 %d/%d/%d/%d | %.0f ms per block, delay %.0f ms, cfo %.1f kHz, second tries %d, timing corrected %d, skipped %d, calls %u missed %u late %u unrecorded %d, restarts %u spiky starts avoided %u place %x\n", s, H1[16] & 0xff, H1[16] >> 8 & 7, sqrt(lv / std::max(1, ln)), sqrt(lq / std::max(1, ln)), double(lc) / std::max(1, ln), b - pb, g - pg, lost.load(), redials.load(), sn, sk / n, se / n, sr / std::max(1, srn), rate.load(), sw / n, sb[2], sb[3], sb[4], sb[5], us / 1e3 / std::max(1, tried.load()), lat / 1e3 / std::max(1, g - pg), cfo / 1e3, second.load(), moved.load(), skipped.load(), H1[6], H1[7], H1[8], skips.load(), H1[19], uint32_t(spikes), H1[18]); fflush(stdout);
      { sh->bursts = b - pb; sh->good = g - pg; sh->synced = sn; sh->tried = tried; sh->skipped = skipped; sh->second = second; { int k = 0; for (int i = 2; i < 6; i++) if (sb[i] > (k ? sb[k] : 0)) k = i; sh->bits = k ? std::min(2 * (k - 1), 6) : 0; } sh->gain = int(H1[16] & 0xff); sh->shift = int(H1[16] >> 8 & 7); sh->resync = int(pic.fix.resync); sh->keys = int(pic.fix.keys); sh->lost_pics = int(pic.fix.lost_pics); sh->missing = int(pic.gaps); sh->restarts = int(H1[19]); sh->redials = redials; sh->usb_lost = lost; sh->cfo = int(cfo);
        sh->level = float(sqrt(lv / std::max(1, ln))); sh->quiet = float(sqrt(lq / std::max(1, ln))); sh->clip = float(double(lc) / std::max(1, ln)); sh->kurt = float(sk / n); sh->evm = float(se / n); sh->ms_block = float(us / 1e3 / std::max(1, tried.load())); sh->delay = float(lat / 1e3 / std::max(1, g - pg)); sh->mbps = float(double(bytes - pbytes) * 8 / 1e6); pbytes = bytes; sh->beat = sh->beat + 1; }
      // 80 / 75 C [G]: the kernel already slows the processor from 60 on [M], this is only for the LED. 474 = 85 % of the 558 blocks a second (4 every
      // 7163.055 us)
      { static int weak = 0; static bool hot = false; long t = 0; if (FILE *f = fopen("/sys/class/thermal/thermal_zone0/temp", "r")) { if (fscanf(f, "%ld", &t) != 1) t = 0; fclose(f); } hot = t > (hot ? 75000 : 80000); const int n = g - pg; weak = n < 474 ? weak + 1 : 0;   // 85 % of 558, as in the menu
        led.set(binding ? Led::BIND : hot ? Led::HOT : idle ? Led::UNBOUND : n <= 20 ? Led::SEARCH : weak > 1 ? Led::WEAK : Led::ON); }
      // automatic goes up to step 4, not 5: the VTX's own table gives the encoder less video in step 5 [C][M]
      if (!fixed) { const int w = sh->want_rate; const int lo = w >= 2 && w <= 5 ? w : 2, hi = w >= 2 && w <= 5 ? w : 4; if (lo != rc.lo || hi != rc.hi) { rc.lo = lo; rc.hi = hi; rc.go(rc.mcs, now_ms()); rate = rc.mcs; } } sh->rate = rate; sh->snr = float(sr / std::max(1, srn)); sh->viewers = net.clients;
      // 5 s without a single burst: the chip has stopped or fallen off the bus. Ending is the repair, vrx.sh starts everything again
      lv = lq = 0; lc = ln = 0; us = 0; lat = 0; tried = 0; sk = se = sr = 0; srn = 0; sn = sw = sb[2] = sb[3] = sb[4] = sb[5] = 0; } static int none = 0; none = b == pb && !idle ? none + 1 : 0; const bool dead = s > 2 && none > 4; pg = g; pb = b; if (dead) { printf("%d s: no more bursts\n", s); break; } }
  printf("first/last t0 %08x %08x (%.2f s), sent %u miss %u late %u drop %u status %x bad %u waiting %u pack %u us, next-t0 %d us, half %u, place %x restarts %u, chip records %u\n", H0[3], H1[3], (H1[3] - H0[3]) / 240e6, H1[6], H1[7], H1[8], H1[9], H1[10], H1[11], H1[12], H1[13] / 240, int(H1[17] - H1[3]) / 240, H1[2] >> 8, H1[18], H1[19], H1[1]);
  // Order: decoders first, they still use pic; then the threads that feed the chip; the screen program last, so that it can give the video engine's
  // memory back [M: killed with -9 it loses 17 MB each time]
  stop = true; cv.notify_all(); cs.notify_all(); if (screen) album.finish(); for (auto &t : th) t.join(); rd.join(); tx.join(); setter.join(); printf("gain changes %d, step up %d, down %d, gaps closed early %ld\n", gch, rc.ups, rc.downs, pic.early); printf("total: bursts %d, blocks tried %d, synced %d, good %d, video bytes %ld, beacons fed %d (errors %d)\n", bursts.load(), alltried.load(), synced.load(), good.load(), bytes.load(), fed.load(), feederr.load()); if (out) fclose(out); { std::lock_guard l(vm); vend = true; vc.notify_all(); } vt.join(); if (vw) { pclose(vw); printf("pictures %lu, lost %lu, rows %lu of %lu, key %lu (rows lost %lu), resync %lu, missing blocks %ld, queue drops %ld\n", (unsigned long)pic.fix.pics, (unsigned long)pic.fix.lost_pics, (unsigned long)pic.fix.got_rows, (unsigned long)pic.fix.rows, (unsigned long)pic.fix.keys, (unsigned long)pic.fix.key_rows_lost, (unsigned long)pic.fix.resync, pic.gaps, vdrop.load()); } }
