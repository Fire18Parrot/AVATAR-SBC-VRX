// rx SECONDS tables.bin packets.pkt THREADS [out.bin] : live receiver on the Radxa. chip4 must be running. Reads the bursts from /dev/aicraw, feeds the beacons,
// decodes. Bursts nobody has time for are skipped (newest first). Private test program.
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
#include "album.h"
#include "../shared.h"
#include <sys/mman.h>
using namespace avrx; using Clk = std::chrono::steady_clock;
struct Burst { uint32_t n = 0, sent = 0; int have = 0; Clk::time_point t; std::vector<int8_t> b; };
int main(int c, char **v) {
  if (c < 5) return 2; const double sec = atof(v[1]); Tables T(v[2]); const int nt = atoi(v[4]); constexpr int P = 17813, HB = 32768;
  std::vector<uint8_t> pk; { FILE *f = fopen(v[3], "rb"); if (!f) return 1; fseek(f, 0, SEEK_END); pk.resize(size_t(ftell(f))); rewind(f); if (fread(pk.data(), 1, pk.size(), f) != pk.size()) return 1; fclose(f); }
  FILE *vw = getenv("VIEW") ? popen(getenv("VIEW"), "w") : nullptr; std::mutex vm; std::condition_variable vc; std::deque<std::pair<int64_t, avrx::Bytes>> vq; bool vend = false; std::atomic<long> vdrop{0}; int64_t vborn = 0; Pictures pic; signal(SIGPIPE, SIG_IGN);
  auto msnow = [] { return std::chrono::duration_cast<std::chrono::microseconds>(Clk::now().time_since_epoch()).count(); };
  // pictures to the screen program. Whatever is left out, the next one must be a key picture: a missing reference hangs the video engine.
  Album album; bool needkey = false, liveneed = false; auto push = [&](const avrx::Bytes &a, int64_t born) { std::lock_guard l(vm); if (vq.size() > 30) { vq.clear(); vdrop++; needkey = true; } if (needkey) { if (!Album::key(a)) return; needkey = false; } vq.emplace_back(born, a); vc.notify_one(); };
  pic.fix.out = [&](const avrx::Bytes &a) { album.live(a, msnow() / 1000); if (album.playing) { liveneed = true; return; } if (liveneed) { liveneed = false; std::lock_guard l(vm); vq.clear(); needkey = true; } push(a, vborn); };
  std::thread vt([&] { while (vw) { std::unique_lock l(vm); vc.wait(l, [&] { return vend || !vq.empty(); }); if (vq.empty()) break; auto a = std::move(vq.front()); vq.pop_front(); l.unlock(); const uint32_t h[2] = {uint32_t(a.second.size()), uint32_t(a.first)}; if (fwrite(h, 1, 8, vw) != 8 || fwrite(a.second.data(), 1, a.second.size(), vw) != a.second.size() || fflush(vw)) break; } });
  Shared dummy{}, *sh = &dummy; { const int sf = open("/dev/shm/avrx", O_RDWR | O_CREAT, 0644); if (sf >= 0 && !ftruncate(sf, sizeof(Shared))) { void *a = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, sf, 0); if (a != MAP_FAILED) sh = static_cast<Shared *>(a); } sh->magic = SHARED_MAGIC; sh->tel_n = 0; sh->osd_cols = sh->osd_rows = 0; sh->osd_seq = (sh->osd_seq + 2) & ~1u; }
  album.sh = sh; album.dir = getenv("REC") ? getenv("REC") : "/root/vrx/rec"; bool wasplay = false; album.show = [&](const avrx::Bytes &a) { { std::lock_guard l(vm); if (!wasplay) { vq.clear(); needkey = true; } wasplay = true; } push(a, msnow()); }; if (vw) album.start();
  avrx::Osd osd; int osdv = 0; pic.on_user = [&](const avrx::Bytes &u) { avrx::user_messages(u, [&](const avrx::Bytes &p) {
      if (p.size() > 2 && p[0] == 0x20 && p[1] == 0x42) { osd.feed(&p[2], p.size() - 2, msnow() / 1000); sh->osd_frames = uint32_t(osd.frames()); sh->osd_bad = uint32_t(osd.bad()); if (auto s = osd.screen(osdv); !s.empty()) { osdv = s[0]; sh->osd_seq = sh->osd_seq + 1; __sync_synchronize(); sh->osd_cols = s[1]; sh->osd_rows = s[2]; memcpy(sh->osd, &s[3], 2 * (s.size() - 3)); __sync_synchronize(); sh->osd_seq = sh->osd_seq + 1; } return; }
      const std::string t = avrx::status_line(p); if (t.empty()) return; float a, b, q; int e, g[4], st, ar; unsigned dn, up;
      if (sscanf(t.c_str(), "volt %f temp %f snr %f err %d agc %d,%d,%d,%d standby %d armed %d down_khz %u up_khz %u", &a, &b, &q, &e, g, g + 1, g + 2, g + 3, &st, &ar, &dn, &up) == 12) { sh->vtx_v = a; sh->vtx_t = b; sh->vtx_snr = q; sh->vtx_err = e; memcpy(sh->vtx_agc, g, sizeof g); sh->vtx_standby = st; sh->vtx_armed = ar; sh->vtx_down = dn; sh->vtx_up = up; sh->tel_n++; } }); };
  const int np = int(pk.size() / P), fd = open("/dev/aicraw", O_RDWR); if (fd < 0) { perror("aicraw"); return 1; }
  if (!getenv("RUNNING") && system("python3 /root/start4.py")) return 1;     // the raw channel is open first: otherwise the data would flood the normal driver
  std::atomic<bool> stop{false}; std::mutex m; std::condition_variable cv; struct Job { std::shared_ptr<Burst> b; int g; }; std::deque<Job> q; std::atomic<int> bursts{0}, lost{0}, skipped{0}, tried{0}, synced{0}, good{0}, fed{0}, feederr{0}; std::atomic<float> cfo{0}; std::atomic<int> row[4] = {999, 999, 999, 999}; std::atomic<int> second{0}, alltried{0}; std::atomic<long> us{0}, bytes{0}, lat{0}; std::mutex om; std::atomic<int> redials{0}, shift{999}; std::atomic<int64_t> lastgood{0}; double sk = 0, se = 0; int sn = 0, sw = 0, sb[7] = {}; std::set<int> seqs; uint32_t H1[20] = {}, H0[20] = {}; FILE *out = c > 5 ? fopen(v[5], "wb") : nullptr;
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
  std::thread tx([&] { std::vector<uint8_t> msg(16 + P); int quiet = 0, bad = 0, wr = sh->want_redial; int g0 = good, y0 = synced; uint32_t num = 0; for (int i = 0; !stop;) {
      // Refused: the VTX answers but no block is readable 3 s after the start (video normally comes after 1.2 to 1.6 s). It lets go 2 s after the last searching beacon (number 150): be quiet for 1 s and call again.
      if (sh->want_redial != wr) { wr = sh->want_redial; redials++; i = 0; y0 = synced; quiet = 0; std::this_thread::sleep_for(std::chrono::milliseconds(3000)); }   // asked for in the menu; the air unit lets go after 2 s
      if (good != g0) { g0 = good; y0 = synced; if (i > 200) i = i < np ? i : np + (i - np) % 32; quiet = 0; } else if (i > 0 && ++quiet > 420) { quiet = 0; if (synced - y0 >= 5 && !getenv("NOREDIAL")) { redials++; i = 0; y0 = synced; std::this_thread::sleep_for(std::chrono::milliseconds(1000)); } else y0 = synced; }
      const int k = i < np ? i : np - 32 + (i - np) % 32; const uint32_t h[4] = {0x58545641, uint32_t(gw), P, 0x20001287}; memcpy(msg.data(), h, 16); memcpy(&msg[16], &pk[size_t(k) * P], P); if (write(fd, msg.data(), msg.size()) > 0) { fed++; i++; num++; } else { feederr++; if (++bad > 20) usleep(100000); continue; } bad = 0; } });
  std::vector<std::thread> th; for (int t = 0; t < nt; t++) th.emplace_back([&, t] { cpu_set_t s; CPU_ZERO(&s); CPU_SET((7 - t) & 7, &s); sched_setaffinity(0, sizeof s, &s);   // the two A76 are the last ones
    auto Dp = std::make_unique<Decoder>(T); Decoder &D = *Dp; D.mix20 = 9; D.bits_hint = 2; std::vector<uint64_t> w(32768);
    while (!stop) { Job j; { std::unique_lock l(m); cv.wait_for(l, std::chrono::milliseconds(50), [&] { return stop || !q.empty(); }); if (q.empty()) continue; j = q.front(); q.pop_front(); }
      const auto t0 = Clk::now(); const int8_t *p = &j.b->b[size_t(5200 + j.g * 24686) * 2]; const int left = int(7 * 16384 - (5200 + j.g * 24686)); 
      for (int i = 0; i < 32768; i += 2) { const bool in = i + 1 < left; const int8_t *x = p + i * 2; for (int k = 0; k < 2; k++) { const uint64_t I = uint64_t(in ? x[2 + k] * 8 : 0) & 0xfff, Q = uint64_t(in ? x[k] * 8 : 0) & 0xfff; w[size_t(i + k)] = I | Q << 12 | Q << 32 | I << 44; } }
      const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(t0.time_since_epoch()).count(); if (shift != 999 && now - lastgood > 1500) shift = 999;   // the board's crystal differs by several carrier steps from boot to boot
      D.lock_shift = shift; D.EQ = 0; D.row_hint = shift == 999 ? 999 : int(row[j.g]); auto r = D.shot(w.data(), 32768 - 64); if (r.sync && !r.blocks.empty() && !r.blocks[0].ok && shift != 999) { second++; D.EQ = 2; D.row_hint = 999; r = D.shot(w.data(), 32768 - 64); } for (auto &b : r.blocks) if (b.ok) { shift = r.shift; lastgood = now; cfo = r.cfo; row[j.g] = r.row; } us += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - t0).count(); tried++; alltried++; synced += r.sync; if (r.sync) { std::lock_guard l(om); sk += r.kurt; sn++; if (!r.blocks.empty()) { const auto &b = r.blocks[0]; se += b.evm; sw += b.words; sb[b.bits < 7 ? b.bits : 0]++; } }
      for (auto &b : r.blocks) if (b.ok) { if (sh->want_loss > 0 && rand() % 1000 < sh->want_loss) continue; good++; bytes += b.rec.len; lat += std::chrono::duration_cast<std::chrono::microseconds>(Clk::now() - j.b->t).count(); std::lock_guard l(om); seqs.insert(b.rec.seq); if (vw) { vborn = std::chrono::duration_cast<std::chrono::microseconds>(j.b->t.time_since_epoch()).count(); pic.add(msnow() / 1e3, j.b->sent, int(b.rec.seq), b.rec.data.data(), b.rec.data.size(), b.rec.user); } if (out) { const uint32_t h[4] = {j.b->sent, uint32_t(b.rec.seq), uint32_t(b.rec.data.size()), uint32_t(b.rec.len)}; fwrite(h, 1, 16, out); fwrite(b.rec.data.data(), 1, b.rec.data.size(), out); } } } });
  long pbytes = 0; const auto t0 = Clk::now(); int pg = 0, pb = 0; for (int s = 1; s <= int(sec); s++) { std::this_thread::sleep_until(t0 + std::chrono::seconds(s)); const int g = good, b = bursts; { std::lock_guard l(om); const double n = std::max(1, sn); if (!gs.empty() && s > 6) gw = gs[size_t(s) % gs.size()]; printf("%3d s: gain %02x:%x level %.1f quiet %.1f clipped %.1f | bursts %d, good %d, lost %d, redials %d | synced %d kurt %.2f evm %.1f words %.1f bits2/4/6 %d/%d/%d | %.0f ms per block, delay %.0f ms, cfo %.1f kHz, second tries %d, skipped %d, restarts %u place %x\n", s, H1[16] & 0xff, H1[16] >> 8 & 7, sqrt(lv / std::max(1, ln)), sqrt(lq / std::max(1, ln)), double(lc) / std::max(1, ln), b - pb, g - pg, lost.load(), redials.load(), sn, sk / n, se / n, sw / n, sb[2], sb[4], sb[6], us / 1e3 / std::max(1, tried.load()), lat / 1e3 / std::max(1, g - pg), cfo / 1e3, second.load(), skipped.load(), H1[19], H1[18]); fflush(stdout);
      { sh->bursts = b - pb; sh->good = g - pg; sh->synced = sn; sh->tried = tried; sh->skipped = skipped; sh->second = second; sh->bits = sb[6] > sb[4] && sb[6] > sb[2] ? 6 : sb[4] > sb[2] ? 4 : sb[2] ? 2 : 0; sh->gain = int(H1[16] & 0xff); sh->shift = int(H1[16] >> 8 & 7); sh->resync = int(pic.fix.resync); sh->keys = int(pic.fix.keys); sh->lost_pics = int(pic.fix.lost_pics); sh->missing = int(pic.gaps); sh->restarts = int(H1[19]); sh->redials = redials; sh->usb_lost = lost; sh->cfo = int(cfo);
        sh->level = float(sqrt(lv / std::max(1, ln))); sh->quiet = float(sqrt(lq / std::max(1, ln))); sh->clip = float(double(lc) / std::max(1, ln)); sh->kurt = float(sk / n); sh->evm = float(se / n); sh->ms_block = float(us / 1e3 / std::max(1, tried.load())); sh->delay = float(lat / 1e3 / std::max(1, g - pg)); sh->mbps = float(double(bytes - pbytes) * 8 / 1e6); pbytes = bytes; sh->beat = sh->beat + 1; }
      lv = lq = 0; lc = ln = 0; us = 0; lat = 0; tried = 0; sk = se = 0; sn = sw = sb[2] = sb[4] = sb[6] = 0; } const bool dead = s > 2 && b == pb; pg = g; pb = b; if (dead) { printf("%d s: no more bursts\n", s); break; } }
  printf("first/last t0 %08x %08x (%.2f s), sent %u miss %u late %u drop %u status %x bad %u waiting %u pack %u us, next-t0 %d us, half %u, place %x restarts %u, chip records %u\n", H0[3], H1[3], (H1[3] - H0[3]) / 240e6, H1[6], H1[7], H1[8], H1[9], H1[10], H1[11], H1[12], H1[13] / 240, int(H1[17] - H1[3]) / 240, H1[2] >> 8, H1[18], H1[19], H1[1]);
  stop = true; cv.notify_all(); if (vw) album.finish(); for (auto &t : th) t.join(); rd.join(); tx.join(); printf("gain changes %d\n", gch); printf("total: bursts %d, blocks tried %d, synced %d, good %d, video bytes %ld, beacons fed %d (errors %d)\n", bursts.load(), alltried.load(), synced.load(), good.load(), bytes.load(), fed.load(), feederr.load()); if (out) fclose(out); { std::lock_guard l(vm); vend = true; vc.notify_all(); } vt.join(); if (vw) { pclose(vw); printf("pictures %lu, lost %lu, rows %lu of %lu, key %lu (rows lost %lu), resync %lu, missing blocks %ld, queue drops %ld\n", (unsigned long)pic.fix.pics, (unsigned long)pic.fix.lost_pics, (unsigned long)pic.fix.got_rows, (unsigned long)pic.fix.rows, (unsigned long)pic.fix.keys, (unsigned long)pic.fix.key_rows_lost, (unsigned long)pic.fix.resync, pic.gaps, vdrop.load()); } }
