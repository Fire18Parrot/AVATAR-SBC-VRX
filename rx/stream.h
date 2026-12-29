// The video as it came from the VTX, over the network (USB cable): http://ADDRESS:8080/live.ts (MPEG-TS: OBS, VLC, mpv, ffplay) and /live.h265 (bare). Nothing is converted.
// Labels [M] [C] [G]: see docs/RESEARCH.md. Table numbers and PIDs are from the MPEG-2 systems standard (ISO/IEC 13818-1).
// HTTP because every player opens it without settings; RTSP would need a second connection and a handshake for the same bytes.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace avrx {
struct Streamer {
  using Buf = std::vector<uint8_t>; struct Pic { std::shared_ptr<Buf> raw, ts; bool key; };
  struct Client { int fd; int kind = 0; bool started = false; std::string req, head; std::deque<std::shared_ptr<Buf>> q; size_t at = 0, waiting = 0; };      // kind: 0 request not read yet, 1 TS, 2 bare, 3 only an answer
  std::atomic<int> clients{0}; std::atomic<long> dropped{0}; std::atomic<bool> stop{false}; std::mutex m; std::deque<Pic> in; std::thread th; int ls = -1, wake[2] = {-1, -1};
  bool start(int port) {
    ls = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); if (ls < 0) return false; const int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(uint16_t(port)); a.sin_addr.s_addr = INADDR_ANY;
    if (bind(ls, reinterpret_cast<sockaddr *>(&a), sizeof a) || listen(ls, 4) || pipe2(wake, O_NONBLOCK | O_CLOEXEC)) { close(ls); ls = -1; return false; }
    th = std::thread([this] { run(); }); return true; }
  ~Streamer() { stop = true; if (th.joinable()) { poke(); th.join(); } }
  // from the receiver: one complete picture (with VPS/SPS/PPS in front of key pictures), us: a clock in microseconds. Costs nothing when nobody watches.
  // 60 pictures = 0.6 s: more than the thread below ever sleeps (0.5 s)
  void push(const Buf &au, bool key, int64_t us) { if (!clients) return; Pic p{std::make_shared<Buf>(au), std::make_shared<Buf>(mux(au, key, us)), key}; { std::lock_guard l(m); in.push_back(std::move(p)); if (in.size() > 60) in.pop_front(); } poke(); }
 private:
  // step: 10000 us = 100 pictures a second, what the VTX sends [M]. The clock finds the true value itself
  uint8_t cc[3] = {}; int psi = 0; double clk = 0, step = 10000;
  void poke() { const char c = 0; if (write(wake[1], &c, 1)) {} }
  // 04c11db7: CRC-32 of the MPEG tables
  static uint32_t crc(const uint8_t *p, size_t n) { uint32_t c = ~0u; while (n--) { c ^= uint32_t(*p++) << 24; for (int i = 0; i < 8; i++) c = c << 1 ^ (c >> 31 ? 0x04c11db7u : 0); } return c; }
  void table(Buf &o, int pid, int n, const Buf &body) { uint8_t p[188]; memset(p, 0xff, 188); p[0] = 0x47; p[1] = uint8_t(0x40 | pid >> 8); p[2] = uint8_t(pid); p[3] = uint8_t(0x10 | (cc[n]++ & 15)); p[4] = 0; memcpy(p + 5, body.data(), body.size()); const uint32_t c = crc(body.data(), body.size()); for (int i = 0; i < 4; i++) p[5 + body.size() + size_t(i)] = uint8_t(c >> (24 - 8 * i)); o.insert(o.end(), p, p + 188); }
  Buf mux(const Buf &au, bool key, int64_t us) { Buf o; o.reserve(au.size() * 188 / 184 + 1000);
    // tables again every 20 pictures, so a player that joins finds them within 0.2 s [G]
    // 0x24 = stream type of H.265
    if (key || ++psi >= 20) { psi = 0; table(o, 0, 0, {0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 1, 0xf0, 0}); table(o, 0x1000, 1, {2, 0xb0, 18, 0, 1, 0xc1, 0, 0, 0xe1, 0, 0xf0, 0, 0x24, 0xe1, 0, 0xf0, 0}); }      // PAT, PMT: H.265 in PID 0x100
    // Two pictures often come in the same burst: an even clock that follows slowly, instead of the time of arrival.
    // .08 and .002: a slow loop [G]; [M] steps between pictures come out as 8.9 to 11.9 ms, none backwards. 0.3 s off: a new start instead of a long
    // chase
    clk += step; const double off = double(us) - clk; if (off > 300000 || off < -300000 || !clk) { clk = double(us); step = 10000; } else { clk += off * .08; step = std::clamp(step + off * .002, 5000., 40000.); }
    // the clock of MPEG runs at 90 kHz: us * 9 / 100
    // 900 = 10 ms [G]: enough for a player to have the picture before it is due, and no visible delay
    const uint64_t t = uint64_t(clk) * 9 / 100, pts = (t + 900) & 0x1ffffffffull, pcr = t & 0x1ffffffffull;      // shown 10 ms after the clock
    // 00 00 01 e0 = video packet, length 0 = open. 00 00 00 01 46 01 50 = access unit delimiter: a player shows the picture before as soon as it sees
    // one
    Buf d{0, 0, 1, 0xe0, 0, 0, 0x84, 0x80, 5, uint8_t(0x21 | (pts >> 29 & 14)), uint8_t(pts >> 22), uint8_t(pts >> 14 | 1), uint8_t(pts >> 7), uint8_t(pts << 1 | 1), 0, 0, 0, 1, 0x46, 1, 0x50}; d.insert(d.end(), au.begin(), au.end());
    // 188 bytes a packet, 4 of them header; the last one is filled up with an adaptation field, never with a second picture
    for (size_t i = 0; i < d.size();) { uint8_t p[188]; const bool first = !i; p[0] = 0x47; p[1] = uint8_t((first ? 0x40 : 0) | 1); p[2] = 0; size_t h = 4, af = first ? 8 : 0; const size_t left = d.size() - i; if (left < 184 - af) af = 184 - left;
      p[3] = uint8_t((af ? 0x30 : 0x10) | (cc[2]++ & 15)); if (af) { p[4] = uint8_t(af - 1); if (af > 1) { p[5] = uint8_t(first ? 0x10 | (key ? 0x40 : 0) : 0); memset(p + 6, 0xff, af - 2); if (first) { p[6] = uint8_t(pcr >> 25); p[7] = uint8_t(pcr >> 17); p[8] = uint8_t(pcr >> 9); p[9] = uint8_t(pcr >> 1); p[10] = uint8_t(pcr << 7 | 0x7e); p[11] = 0; } } h += af; }
      const size_t n = 188 - h; memcpy(p + h, &d[i], n); i += n; o.insert(o.end(), p, p + 188); }
    return o; }
  void answer(Client &c) {
    const auto has = [&](const char *p) { return c.req.compare(0, 4 + strlen(p), std::string("GET ") + p) == 0; };
    if (has("/live.ts")) c.kind = 1, c.head = "HTTP/1.0 200 OK\r\nContent-Type: video/mp2t\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    else if (has("/live.h265")) c.kind = 2, c.head = "HTTP/1.0 200 OK\r\nContent-Type: video/h265\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    else { c.kind = 3; const bool root = has("/ "); const std::string b = root ? "<!DOCTYPE html><meta charset=utf-8><meta name=viewport content='width=device-width'><title>AVATAR-SBC-VRX</title><style>body{font:16px/1.5 sans-serif;max-width:40em;margin:2em auto;padding:0 1em}code{background:#8882;padding:.1em .3em}</style><h1>Live video</h1><p>Browsers cannot play this stream themselves. Open this address in a player:<p><code id=u></code><p><b>OBS:</b> add a Media Source, untick <i>Local File</i>, put the address into <i>Input</i> and set <i>Network Buffering</i> to 0.<p><b>VLC:</b> Media, Open Network Stream.<p><b>Least delay:</b> <code>mpv --profile=low-latency --untimed --no-cache <span id=v></span></code><script>u.textContent=v.textContent=location.origin+'/live.ts'</script>" : "not found";
      c.head = std::string("HTTP/1.0 ") + (root ? "200 OK" : "404 Not Found") + "\r\nContent-Type: text/html\r\nConnection: close\r\nContent-Length: " + std::to_string(b.size()) + "\r\n\r\n" + b; } }
  bool flush(Client &c) {      // false: this client is done
    while (!c.head.empty()) { const ssize_t n = send(c.fd, c.head.data(), c.head.size(), MSG_NOSIGNAL | MSG_DONTWAIT); if (n < 0) return errno == EAGAIN; c.head.erase(0, size_t(n)); }
    if (c.kind == 3) return false;
    while (!c.q.empty()) { const auto &b = *c.q.front(); const ssize_t n = send(c.fd, b.data() + c.at, b.size() - c.at, MSG_NOSIGNAL | MSG_DONTWAIT); if (n < 0) return errno == EAGAIN; c.at += size_t(n); c.waiting -= size_t(n); if (c.at == b.size()) { c.at = 0; c.q.pop_front(); } }
    return true; }
  void run() { std::vector<Client> cs; while (!stop) { std::vector<pollfd> p{{ls, POLLIN, 0}, {wake[0], POLLIN, 0}}; for (auto &c : cs) p.push_back({c.fd, short(POLLIN | (c.head.empty() && c.q.empty() ? 0 : POLLOUT)), 0});
      poll(p.data(), p.size(), 500); char z[256]; while (read(wake[0], z, sizeof z) > 0) {} std::deque<Pic> got; { std::lock_guard l(m); got.swap(in); }
      // 1.5 MB waiting = about half a second at 24 Mbit/s [G]. Leaving out everything up to the next key picture is the only cut that does not damage
      // the picture
      const size_t n0 = cs.size(); for (auto &g : got) for (auto &c : cs) { if (c.kind != 1 && c.kind != 2) continue; if (!c.started) { if (!g.key) continue; c.started = true; }
          if (c.waiting > 1500000) { while (c.q.size() > 1) { c.waiting -= c.q.back()->size(); c.q.pop_back(); dropped++; } c.started = false; continue; }      // too slow: go on at the next key picture
          auto b = c.kind == 1 ? g.ts : g.raw; c.waiting += b->size(); c.q.push_back(b); }
      // 8 KB: no player's request is that long
      for (size_t i = 0; i < n0; i++) { auto &c = cs[i]; const short e = p[i + 2].revents; bool ok = !(e & (POLLERR | POLLNVAL)); if (ok && e & (POLLIN | POLLHUP)) { char r[2048]; const ssize_t n = recv(c.fd, r, sizeof r, MSG_DONTWAIT); if (n == 0 || (n < 0 && errno != EAGAIN)) ok = false; else if (n > 0 && !c.kind) { c.req.append(r, size_t(n)); if (c.req.find("\r\n\r\n") != std::string::npos) answer(c); else if (c.req.size() > 8192) ok = false; } }
        if (ok && c.kind) ok = flush(c); if (!ok) { close(c.fd); c.fd = -1; } }
      for (size_t i = cs.size(); i--;) if (cs[i].fd < 0) cs.erase(cs.begin() + long(i));
      // 6 players: more is a mistake or an attack, and the board has 1 GB [G]. 256 KB send buffer = 0.1 s [G]
      if (p[0].revents & POLLIN) for (;;) { const int f = accept4(ls, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC); if (f < 0) break; if (cs.size() >= 6) { close(f); continue; } const int one = 1, sb = 1 << 18; setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); setsockopt(f, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb); Client c; c.fd = f; cs.push_back(std::move(c)); }
      int k = 0; for (auto &c : cs) k += c.kind == 1 || c.kind == 2; clients = k; }
    for (auto &c : cs) close(c.fd); close(ls); }
};
} // namespace avrx
