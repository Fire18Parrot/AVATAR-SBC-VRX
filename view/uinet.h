// The menu and the flight controller's OSD over the network, for tools/preview.py: port 8081. Included by ui.h.
// The PC sends "AVUI1\n" and then keys (letters u d l r o b R, as in /dev/shm/avkeys). It gets the finished layer each time it changes:
// "AVUI", then as uint32: width, height, size of the picture in %, 4:3 (0/1), bytes; then pairs of uint32 (how often, pixel: premultiplied BGRA).
// Not HTTP on purpose: web pages cannot press keys here. Costs nothing while nobody watches.
// Labels [M] [C] [G]: see docs/RESEARCH.md.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#define UINET_PORT 8081
static pthread_mutex_t un_mu = PTHREAD_MUTEX_INITIALIZER;                                // guards the four below: written by the menu thread
static const uint8_t *un_menu, *un_osd; static uint32_t un_w, un_h;                      // rows of un_w * 4 bytes, NULL: nothing to show
static volatile unsigned un_gen; static volatile int un_watch;                           // counts changes; number of viewers
static uint32_t *un_pack(uint32_t head[6]) { // under un_mu
  // pairs of (count, pixel): the layer is mostly empty, so this is small without a library. The two pictures are mixed here because the PC has only one
  // layer to put them on
  const uint32_t n = un_w * un_h, *m = (const uint32_t *)un_menu, *o = (const uint32_t *)un_osd; size_t cap = 1 << 16, k = 0; uint32_t *b = malloc(cap * 4), run = 0, last = 0; if (!b) return NULL;
  for (uint32_t i = 0; i <= n; i++) { uint32_t p = 0;
    if (i < n) { p = m[i]; const uint32_t q = o[i], a = 255 - (p >> 24); if (q && a) p += (((q & 0xff00ff) * a + 0x800080) >> 8 & 0xff00ff) + (((q >> 8 & 0xff00ff) * a + 0x800080) & 0xff00ff00u); if (run && p == last) { run++; continue; } }
    if (run) { if (k + 2 > cap) { uint32_t *c = realloc(b, (cap *= 2) * 4); if (!c) { free(b); return NULL; } b = c; } b[k++] = run; b[k++] = last; } run = 1; last = p; }
  memcpy(head, "AVUI", 4); head[1] = un_w; head[2] = un_h; head[3] = (uint32_t)conf.scale; head[4] = (uint32_t)(conf.aspect && !analog); head[5] = (uint32_t)(k * 4); return b; }
static int un_send(int f, const void *p, size_t n) { const char *c = p; while (n) { const ssize_t k = send(f, c, n, MSG_NOSIGNAL); if (k <= 0) return -1; c += k; n -= (size_t)k; } return 0; }
static void *un_thread(void *x) { (void)x; const int ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(UINET_PORT)};
  if (ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 2)) { puts("view: no menu over the network"); return NULL; }
  struct { int f, hi; unsigned gen; } c[3]; int n = 0;
  // 30 ms while somebody watches = every second refresh of a 60 Hz display; 1 s otherwise [G]
  for (;;) { struct pollfd p[4] = {{ls, POLLIN, 0}}; for (int i = 0; i < n; i++) p[i + 1] = (struct pollfd){c[i].f, POLLIN, 0}; poll(p, (nfds_t)n + 1, un_watch ? 30 : 1000);
    for (int i = n; i--;) if (p[i + 1].revents) { char b[64]; ssize_t k = recv(c[i].f, b, sizeof b, MSG_DONTWAIT); int bad = k <= 0, s = 0; if (!bad && c[i].hi < 6) { for (; s < k && c[i].hi < 6; s++) if (b[s] != "AVUI1\n"[c[i].hi++]) { bad = 1; break; } }
      if (!bad) for (; s < k; s++) if (b[s] && strchr("udlrobR", b[s]) && nk && write(kf[0], b + s, 1) < 0) break; if (bad) { close(c[i].f); c[i] = c[--n]; } }
    // 0.5 s: a viewer whose cable was pulled must not hold up the menu for longer [G]. Three viewers at most [G]
    if (p[0].revents) { const int f = accept4(ls, NULL, NULL, SOCK_CLOEXEC); if (f >= 0) { if (n == 3) close(f); else { const struct timeval t = {.tv_usec = 500000}; setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t); setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one); c[n].f = f; c[n].hi = 0; c[n++].gen = un_gen - 1; } } }
    int w = 0; for (int i = 0; i < n; i++) w += c[i].hi == 6; un_watch = w; int want = 0; const unsigned g = un_gen; for (int i = 0; i < n; i++) want |= c[i].hi == 6 && c[i].gen != g; if (!want) continue;
    uint32_t h[6], *b = NULL; pthread_mutex_lock(&un_mu); if (un_menu) b = un_pack(h); pthread_mutex_unlock(&un_mu); if (!b) continue;
    for (int i = n; i--;) if (c[i].hi == 6 && c[i].gen != g) { c[i].gen = g; if (un_send(c[i].f, h, sizeof h) || un_send(c[i].f, b, h[5])) { close(c[i].f); c[i] = c[--n]; } }
    free(b); } }
