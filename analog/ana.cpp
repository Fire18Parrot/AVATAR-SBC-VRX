// ana SECONDS : live analog video on the Radxa, in place of rx (board/vrx.sh decides by "mode" in /root/vrx/conf). CHIPSTART="command" + MHz starts the radio chip on a frequency (analog/chan.sh),
// VIEW = display program. Channel: sh->want_mhz, set by the menu. Network, port 8080: /live.ts and others = Y4M, whole pictures, 30/s; /live.h265 = single fields, 60/s, for the phone; /clock; /tune/MHZ; anything else = state.
// One program and not a part of rx: the two modes share only the display, the album and the menu, and never run together. Labels as in docs/RESEARCH.md:
// [M] measured, [G] a guess.
// Threads: main reads the chip (must never wait, or data is lost), dec turns samples into pictures, screen / net / recorder each take the newest picture
// from "box". Whoever is slow misses pictures and never holds anybody up.
#include "dec.h"
#include "album.h"
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static std::atomic<double> arrived{0};   // when the radio data now being decoded came in
static std::atomic<bool> stop{false}; static std::atomic<int> code{0}; static std::atomic<int> shown{0};
struct Box { std::mutex m; std::condition_variable c; std::shared_ptr<Analog::Pic> p; uint64_t n = 0; double t = 0;
  void put(const Analog::Pic &x, double born) { auto q = std::make_shared<Analog::Pic>(x); { std::lock_guard l(m); p = q; n++; t = born; } c.notify_all(); }
  // 300 ms: only so that a thread notices the end of the program
  std::shared_ptr<Analog::Pic> get(uint64_t &last, double *born = nullptr) { std::unique_lock l(m); c.wait_for(l, std::chrono::milliseconds(300), [&] { return n > last || stop; }); if (n <= last) return nullptr; last = n; if (born) *born = t; return p; } } box;
// ---- the display program (view, ANALOG=1) gets every picture through a pipe
static void screen() { const char *cmd = getenv("VIEW"); if (!cmd) return; std::vector<uint8_t> o;
  // 1 MB pipe, the largest a user program may ask for by default in Linux: a whole picture (518400 bytes) fits, so write() does not wait for the display
  // program
  while (!stop) { FILE *f = popen(cmd, "we"); if (!f) return; const int fd = fileno(f); fcntl(fd, F_SETPIPE_SZ, 1 << 20); uint64_t last = 0; bool ok = true;
    // the format view expects: bytes, birth time, brightness, then U and V alternating (NV12, what the display hardware takes)
    while (!stop && ok) { double born = 0; auto p = box.get(last, &born); if (!p) continue; const uint32_t h[2] = {uint32_t(720 * p->h * 3 / 2), uint32_t(uint64_t(born * 1e6))}; o.resize(8 + h[0]); memcpy(o.data(), h, 8); memcpy(&o[8], p->y.data(), p->y.size()); uint8_t *c = &o[8 + p->y.size()]; const uint8_t *u = p->u.data(), *v = p->v.data(); for (size_t k = 0; k < p->u.size(); k++) { c[2 * k] = u[k]; c[2 * k + 1] = v[k]; }
      size_t a = 0; while (a < o.size()) { const ssize_t k = write(fd, &o[a], o.size() - a); if (k <= 0) { ok = false; break; } a += size_t(k); } shown++; }
    // half a second: do not start a failing program a thousand times
    pclose(f); if (!stop) { puts("ana: the display program ended, starting it again"); usleep(500000); } } }
static Shared none_, *sh = &none_;
// ---- recording and playing: vcodec (video engine) as a helper program, album.h as in Avatar mode, so both kinds of recordings are in one album
// A helper program because of its libraries: vcodec needs the vendor's shared libraries, ana is static and built without them. And [M] the video engine
// can hang; then only the helper dies
struct Helper { pid_t pid = -1; int in = -1, out = -1;
  bool start(const char *what) { int a[2], b[2]; if (pipe2(a, O_CLOEXEC)) return false; if (pipe2(b, O_CLOEXEC)) { close(a[0]); close(a[1]); return false; } static const std::string prog = getenv("VCODEC") ? getenv("VCODEC") : "/root/analog/vcodec"; pid = fork();
    // cores 0 .. 5: the slow ones; the fast ones belong to the decoder
    if (!pid) { cpu_set_t s; CPU_ZERO(&s); for (int i = 0; i < 6; i++) CPU_SET(i, &s); sched_setaffinity(0, sizeof s, &s); dup2(a[0], 0); dup2(b[1], 1); const int e = open("/dev/shm/vcodec.log", O_WRONLY | O_CREAT | O_TRUNC, 0644); if (e >= 0) dup2(e, 2); execl(prog.c_str(), "vcodec", what, nullptr); _exit(127); }
    close(a[0]); close(b[1]); in = a[1]; out = b[0]; if (pid < 0) { close(in); close(out); return false; } return true; }
  static bool all(int fd, const void *d, size_t n) { auto *p = static_cast<const uint8_t *>(d); while (n) { const ssize_t k = write(fd, p, n); if (k <= 0) return false; p += k; n -= size_t(k); } return true; }
  static bool get(int fd, void *d, size_t n) { auto *p = static_cast<uint8_t *>(d); while (n) { const ssize_t k = read(fd, p, n); if (k <= 0) return false; p += k; n -= size_t(k); } return true; }
  // same frame format as view: bytes, time, data
  bool send(const uint8_t *d, size_t n, uint32_t t) { const uint32_t h[2] = {uint32_t(n), t}; return all(in, h, 8) && all(in, d, n); }
  void eof() { if (in >= 0) close(in); in = -1; }
  void end() { eof(); if (out >= 0) close(out); out = -1; if (pid > 0) waitpid(pid, nullptr, 0); pid = -1; } };
static Album album;
// 480 or 576 lines, whatever the encoder was started with: another height is stretched
static void nv12(const Analog::Pic &p, int H, std::vector<uint8_t> &o) { o.resize(size_t(H) * 1080); for (int y = 0; y < H; y++) memcpy(&o[size_t(y) * 720], &p.y[size_t(y * p.h / H) * 720], 720); for (int y = 0; y < H / 2; y++) { const size_t a = size_t(y * p.h / H) * 360; uint8_t *c = &o[size_t(H + y) * 720]; for (size_t k = 0; k < 360; k++) { c[2 * k] = p.u[a + k]; c[2 * k + 1] = p.v[a + k]; } } }
// 4 MB: more than any picture; protects against a broken length
static void recorder() { std::vector<uint8_t> o; while (!stop) { if (!sh->want_rec) { usleep(50000); continue; } Helper e; if (!e.start("enc")) { sh->rec_bad = 1; sh->want_rec = 0; continue; } std::atomic<bool> dead{false};
    std::thread r([&] { uint32_t h[2]; avrx::Bytes a; while (Helper::get(e.out, h, 8) && h[0] < 4u << 20) { a.resize(h[0]); if (!Helper::get(e.out, a.data(), h[0])) break; album.live(a, h[1]); } dead = true; });
    const double t0 = now(); uint64_t last = 0; int H = 0; while (!stop && sh->want_rec && !dead) { double born = 0; auto p = box.get(last, &born); if (!p) continue; if (!H) H = p->h; nv12(*p, H, o); if (!e.send(o.data(), o.size(), uint32_t(std::max(0., born - t0) * 1000))) break; }   // the size stays the same in one file, also when noise is taken for the other standard
    const bool failed = !stop && sh->want_rec; e.eof(); r.join(); e.end(); if (failed) { puts("ana: the encoder ended by itself, see /dev/shm/vcodec.log"); sh->rec_bad = 1; sh->want_rec = 0; } } }
// 518400 and 622080 = 720 x 480 and 720 x 576 at 1.5 bytes
static void player_out(int fd) { uint32_t h[2]; std::vector<uint8_t> o; Analog::Pic p; while (Helper::get(fd, h, 8) && (h[0] == 518400 || h[0] == 622080)) { o.resize(h[0]); if (!Helper::get(fd, o.data(), h[0])) break; p.h = int(h[0] / 1080); const size_t n = size_t(p.h) * 720; p.y.assign(o.begin(), o.begin() + long(n)); p.u.resize(n / 4); p.v.resize(n / 4); for (size_t k = 0; k < n / 4; k++) { p.u[k] = o[n + 2 * k]; p.v[k] = o[n + 2 * k + 1]; } if (album.playing) box.put(p, now()); } }
static struct Player { Helper d; std::thread r; bool bad = false; int file = -1; std::mutex m; void idle() { std::lock_guard l(m); if (!album.playing) close(); }   // frees the video memory when nothing is played
  void close() { if (d.pid > 0) { d.eof(); r.join(); d.end(); } }
  void show(const avrx::Bytes &a) { std::lock_guard l(m); if (sh->want_play != file) { close(); file = sh->want_play; bad = false; } if (bad) return; if (d.pid < 0) { if (!d.start("dec")) { bad = true; return; } r = std::thread(player_out, d.out); } if (!d.send(a.data(), a.size(), uint32_t(now() * 1000))) { puts("ana: the player ended by itself, see /dev/shm/vcodec.log"); bad = true; close(); } } } player;
// ---- network
static std::string status; static std::mutex sm;
// for the phone: every field by itself as soon as it is there (720 x 240/288, 4:2:0), only the newest, with the time its data came in (us, see /clock).
// The phone sends one byte for every picture it has got; never more than two are on the way. Otherwise they queue up in the network buffers and the delay grows and stays.
// 100000 bytes of send buffer: about one field; more would only hold old pictures. 3 s without progress: the viewer is gone
static void fields(int s) { const int one = 1, sz = 100000; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(s, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz); timeval tv{3, 0}; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); std::string hd = "HTTP/1.0 200 OK\r\nContent-Type: video/x-yuv4mpeg\r\n\r\n"; uint64_t last = 0; int h = 0, credit = 2; std::vector<uint8_t> o;
  // 2 on the way [G]: with 1 the connection would stand still for a whole round trip, with more the delay grows by a field each. [M] 110 to 140 ms
  // before this rule, 17 to 45 after
  while (!stop) { { char x[64]; pollfd pf{s, POLLIN, 0}; const int k = poll(&pf, 1, credit > 0 ? 0 : 500); if (k > 0) { const ssize_t m = recv(s, x, sizeof x, MSG_DONTWAIT); if (m <= 0) return; credit = std::min(credit + int(m), 2); } if (credit <= 0) continue; } double born = 0; auto p = box.get(last, &born); if (!p) continue; if (!h) { h = p->h; hd += "YUV4MPEG2 W720 H" + std::to_string(h / 2) + (h == 480 ? " F60000:1001 Ip C420jpeg\n" : " F50:1 Ip C420jpeg\n"); } if (p->h != h) return;
    // our own word XT in the frame line; readers that do not know it skip it, as the Y4M format asks for
    // only every second line is sent: the others were calculated, the phone can do that itself
    hd += "FRAME XT=" + std::to_string(int64_t(born * 1e6)) + "\n"; o.assign(hd.begin(), hd.end()); hd.clear(); for (int y = 0; y < h; y += 2) o.insert(o.end(), &p->y[size_t(y) * 720], &p->y[size_t(y) * 720] + 720); for (auto *c : {&p->u, &p->v}) for (int y = 0; y < h / 2; y += 2) o.insert(o.end(), c->begin() + y * 360, c->begin() + y * 360 + 360);
    size_t a = 0; while (a < o.size()) { const ssize_t k = send(s, &o[a], o.size() - a, MSG_NOSIGNAL); if (k <= 0) return; a += size_t(k); } credit--; } }
static void client(int s) { char b[600]; const ssize_t n = recv(s, b, sizeof b - 1, 0); b[n > 0 ? n : 0] = 0; auto say = [&](const std::string &x) { return send(s, x.data(), x.size(), MSG_NOSIGNAL) == ssize_t(x.size()); }; int m = 0;
  // 5640 .. 5950: the menu's own channels and a little more. The menu's program takes the channel over (net_mhz) so that both always show the same
  if (sscanf(b, "GET /tune/%d", &m) == 1 && m >= 5640 && m <= 5950) { sh->net_mhz = m; if (!getenv("VIEW")) sh->want_mhz = m; say("HTTP/1.0 200 OK\r\n\r\ntuning\n"); close(s); return; }
  if (!strncmp(b, "GET /clock", 10)) { say("HTTP/1.0 200 OK\r\n\r\n"); char x; const int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); while (recv(s, &x, 1, 0) == 1) if (!say(std::to_string(int64_t(now() * 1e6)) + "\n")) break; close(s); return; }   // one byte in, the clock out
  if (!strncmp(b, "GET /live.h265", 14)) { fields(s); close(s); return; }
  if (strncmp(b, "GET /live", 9)) { std::string t; { std::lock_guard l(sm); t = status; } say("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n" + t + "\n"); close(s); return; }
  // 600000 bytes: one whole picture. For ordinary players (VLC, mpv), which want 30 whole pictures and do not answer
  const int one = 1, sz = 600000; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(s, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz); timeval tv{3, 0}; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  say("HTTP/1.0 200 OK\r\nContent-Type: video/x-yuv4mpeg\r\n\r\n"); uint64_t last = 0; int h = 0; std::vector<uint8_t> o; while (!stop) { auto p = box.get(last); if (!p) continue; last++; if (!h) { h = p->h; if (!say("YUV4MPEG2 W720 H" + std::to_string(h) + (h == 480 ? " F30000:1001 Ip A8:9 C420jpeg\n" : " F25:1 Ip A16:15 C420jpeg\n"))) break; } if (p->h != h) break;    // every second field
    // 'last++' above: every second field is skipped, 60 -> 30
    o.assign({'F', 'R', 'A', 'M', 'E', '\n'}); o.insert(o.end(), p->y.begin(), p->y.end()); o.insert(o.end(), p->u.begin(), p->u.end()); o.insert(o.end(), p->v.begin(), p->v.end()); size_t a = 0; while (a < o.size()) { const ssize_t k = send(s, &o[a], o.size() - a, MSG_NOSIGNAL); if (k <= 0) { close(s); return; } a += size_t(k); } }
  close(s); }
// 8080 and the paths are those of rx/stream.h, so that viewers need not know the mode
static void net() { const int l = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1; setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(8080); if (bind(l, reinterpret_cast<sockaddr *>(&a), sizeof a) || listen(l, 4)) { perror("ana: port 8080"); return; } while (!stop) { pollfd p{l, POLLIN, 0}; if (poll(&p, 1, 200) > 0) { const int s = accept4(l, nullptr, nullptr, SOCK_CLOEXEC); if (s >= 0) std::thread(client, s).detach(); } } close(l); }
// ---- radio
static constexpr size_t HB = 32768; struct Half { bool gap = false; double t = 0; alignas(16) int8_t d[HB]; };
int main(int c, char **v) { setvbuf(stdout, nullptr, _IOLBF, 0); signal(SIGPIPE, SIG_IGN); for (int s : {SIGTERM, SIGINT}) signal(s, [](int) { stop = true; }); const int secs = c > 1 ? atoi(v[1]) : 0; std::atomic<int> mhz{0};
  // same memory as rx uses (shared.h). Cleared, because values of an earlier Avatar run may be in it
  { const int sf = open("/dev/shm/avrx", O_RDWR | O_CREAT | O_CLOEXEC, 0644); if (sf >= 0 && !ftruncate(sf, sizeof(Shared))) { void *a = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, sf, 0); if (a != MAP_FAILED) sh = static_cast<Shared *>(a); } memset(static_cast<void *>(sh), 0, sizeof *sh); sh->magic = SHARED_MAGIC; sh->analog = 1; sh->want_mhz = getenv("MHZ") ? atoi(getenv("MHZ")) : 0; }
  int fd = -1; const char *cs = getenv("CHIPSTART"); if (!cs) { puts("ana: CHIPSTART is not set"); return 1; }
  album.sh = sh; album.dir = getenv("REC") ? getenv("REC") : "/root/vrx/rec"; album.show = [](const avrx::Bytes &a) { player.show(a); }; album.start();
  // 3: a low entry of the gain table to begin with [G]; the control below then goes up
  std::thread ts(screen), tn(net), tr(recorder), ti([] { while (!stop) { usleep(300000); player.idle(); } }); std::mutex qm; std::condition_variable qc; std::vector<std::unique_ptr<Half>> q, spare; std::atomic<int> gaps{0}, over{0}, halves{0}, gainch{0}; std::atomic<int> gain{getenv("GAIN") ? int(strtol(getenv("GAIN"), 0, 16)) : 3}; std::atomic<float> level{0}, clip{0}; uint32_t chiplate = 0, chipdrop = 0;
  // .25 s without a picture: show grey, or the last one would stay and look like a frozen camera
  std::thread dec([&] { Analog A; int pics = 0; double lastp = now(), t = now(), work = 0; A.out = [&](const Analog::Pic &p) { if (!album.playing) box.put(p, arrived); lastp = now(); pics++; };
    while (!stop) { std::vector<std::unique_ptr<Half>> in; { std::unique_lock l(qm); qc.wait_for(l, std::chrono::milliseconds(100), [&] { return !q.empty() || stop; }); in.swap(q); } const double w = now();
      for (auto &h : in) { arrived = h->t; if (h->gap) A.gap(); A.feed(h->d, HB / 4); } if (now() - lastp > .25) { A.blankpic(); pics--; } work += now() - w; { std::lock_guard l(qm); for (auto &h : in) spare.push_back(std::move(h)); }
      // the menu knows Avatar's "good blocks of 558"; here it is the share of lines with a sync edge, brought to the same scale. More than 5 pictures a
      // second, or noise that looks like lines would count
      if (now() - t >= 1) { const double dt = now() - t; sh->good = int(558 * std::min(1.f, float(A.oklines) / float(std::max(1, A.lines)))) * (pics > 5); A.oklines = A.lines = 0; sh->bursts = 139; sh->gain = gain; sh->level = level; sh->clip = clip; sh->ana_pal = A.pal; sh->ana_burst = A.burst; sh->ana_jitter = A.hj; sh->beat = sh->beat + 1; sh->delay = 0;
        char b[400]; snprintf(b, sizeof b, "%d MHz: %s %.1f pictures/s, line %.2f, burst %.2f, jitter %.3f, lost %d | level %.0f, clipped %.3f, gain %02x (%d changes) | %.0f halves/s, gaps %d, overrun %d, chip late %u drop %u | decoder %.0f %%, screen %d/s", mhz.load(), A.locked && pics > 5 ? (A.pal ? "PAL" : "NTSC") : "no picture", pics / dt, A.line, A.burst, A.hj, int(A.lost), level.load(), clip.load(), gain.load(), gainch.load(), halves.exchange(0) / dt, gaps.load(), over.load(), chiplate, chipdrop, work / dt * 100, shown.exchange(0)); puts(b); { std::lock_guard l(sm); status = b; } pics = 0; work = 0; t = now(); } } });
  std::vector<uint8_t> b(1 << 20); size_t n = 0; uint32_t last = 0; double kick = 0, gt = now(), start = now(), seen = now(); double sl = 0; long sc = 0, sn = 0; bool jump = true; int ask = 0; double askt = 0;
  while (!stop) { double t = now(); { const int w = sh->want_mhz; if (w != ask) { ask = w; askt = t; }        // a new channel, when nobody has pressed for .6 s
      // .6 s: turning through the channels with the buttons must not start the chip at each step: a start takes 8 s [M]. 3 s without data: the chip has
      // died or was reset
      if ((ask && ask != mhz && t - askt > (mhz ? .6 : .2)) || (mhz && t - seen > 3)) { if (ask == mhz) puts("ana: no data from the radio chip, starting it again"); sh->ana_busy = 1; if (fd >= 0) close(fd); fd = -1; const int m = ask; if (system((std::string(cs) + " " + std::to_string(m)).c_str())) puts("ana: the radio chip did not start"); fd = open("/dev/aicraw", O_RDWR | O_CLOEXEC); mhz = m; sh->ana_mhz = m; sh->ana_busy = 0; n = 0; jump = true; if (!getenv("GAIN")) gain = 3; sl = 0; sc = sn = 0; t = seen = gt = now(); }
      // ten messages a second, 16 bytes: the chip goes quiet when it hears nothing for 1 s (achip.c). The word layout is that of chip7.c: magic, gain |
      // shift << 8 | valid, length 0 = nothing to send
      if (fd < 0) { usleep(50000); if (!mhz) seen = t; continue; } } if (t - kick > .1) { kick = t; const uint32_t m[4] = {0x58545641, uint32_t(gain) | 3 << 8 | 0x10000, 0, 0}; if (write(fd, m, 16) != 16) {} } if (secs && t - start > secs) stop = true;
    // 65536: size of the driver's pieces
    const ssize_t r = read(fd, &b[n], 65536); if (r <= 0) { usleep(200); continue; } n += size_t(r); size_t o = 0;
    // USB has no borders between halves: look for the magic number in steps of 512
    while (o + 512 + HB <= n) { uint32_t h[20]; memcpy(h, &b[o], 80); if (h[0] != 0x32515641) { o += 512; continue; } seen = t; std::unique_ptr<Half> x; { std::lock_guard l(qm); if (!spare.empty()) { x = std::move(spare.back()); spare.pop_back(); } } if (!x) x = std::make_unique<Half>(); x->t = t; memcpy(x->d, &b[o + 512], HB); o += 512 + HB; halves++; chiplate = h[8]; chipdrop = h[9];
      // every 64th byte is enough for level and clipping; 125 of 127 counts as clipped
      x->gap = jump || h[1] != last + 1 || h[2] == 1; if (x->gap && !jump && h[2] != 1) gaps++; last = h[1]; jump = false; for (int k = 0; k < int(HB); k += 64) { const int i = x->d[k + 2], q0 = x->d[k]; sl += std::sqrt(float(i * i + q0 * q0)); sc += std::abs(i) > 125 || std::abs(q0) > 125; sn++; }
      // 60 halves = 50 ms behind: throw away and start afresh rather than show old pictures
      { std::lock_guard l(qm); if (q.size() > 60) { over++; jump = true; } else q.push_back(std::move(x)); } qc.notify_one(); }
    memmove(b.data(), &b[o], n - o); n -= o;
    // level 16 .. 92 of 127, clipping under 2 % [G]: FM does not mind a strong signal, only clipped I/Q; a wide range means few changes. 0.3 s between
    // steps so that the new setting shows in the level first. Entries 0 .. 12: [G]
    if (sn > 40000) { level = float(sl / double(sn)); clip = float(sc) / float(sn); sl = 0; sc = sn = 0; if (!getenv("GAIN") && t - gt > .3) { int g = gain; if ((clip > .02f || level > 92) && g > 0) g--; else if (level < 16 && g < 12) g++; if (g != gain) { gain = g; gainch++; gt = t; } } } }
  dec.join(); tr.join(); ti.join(); album.finish(); player.close(); ts.join(); tn.join(); if (fd >= 0) close(fd); return code; }
