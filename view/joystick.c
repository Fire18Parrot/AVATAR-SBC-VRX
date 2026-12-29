// joystick : a camera's OSD joystick (two wires, one resistance per direction, e.g. from a Caddx Ratel 2) as the receiver's buttons.
// Wiring: joystick wire "OSD" -- 1 kOhm -- header pin 7 (PB0); a 100 nF capacitor from the OSD wire to ground; joystick GND to pin 9.
// The header has no analogue input, so this charges the capacitor and measures how long the joystick takes to empty it.
//   joystick learn    asks for each direction once and writes /root/vrx/joystick
//   joystick          sends keys to the menu (/dev/shm/avkeys): directions, press = OK, held for 0.6 s = back
// No real joystick has been connected yet: [M] only with the chip's own pull resistors (BIAS). Everything else here is calculated or a guess [G].
//   joystick show     prints the times;  joystick selftest  checks the logic without any hardware
#include <errno.h>
#include <fcntl.h>
// the kernel's own interface (GPIO v2): needs no library
#include <linux/gpio.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#define FILE_T "/root/vrx/joystick"
#define LINE 32                                     // PB0
// 12 ms: 100 nF into the largest resistance of such a joystick (45 kOhm in the self-test) is empty after about 5 ms; the self-test covers 80 to 120 nF
#define OPEN_US 12000                               // still charged after this: nothing pressed
enum { UP, DOWN, LEFT, RIGHT, OK, NKEY, NONE = -1 };
// the letters are those of the menu's pipe, see ui.h
static const char *name[NKEY] = {"UP", "DOWN", "LEFT", "RIGHT", "PRESS (straight down)"}; static const char letter[] = "udlro";
static int fd = -1; static uint64_t flags_in = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_DISABLED;
static int64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
static void set(uint64_t flags) {
  struct gpio_v2_line_config c; memset(&c, 0, sizeof c); c.flags = flags;
  if (flags & GPIO_V2_LINE_FLAG_OUTPUT) { c.num_attrs = 1; c.attrs[0].mask = 1; c.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES; c.attrs[0].attr.values = 1; }
  if (ioctl(fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &c) < 0) { perror("joystick: line"); exit(1); }
}
static int high(void) { struct gpio_v2_line_values v = {0, 1}; if (ioctl(fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0) { perror("joystick: read"); exit(1); } return (int)(v.bits & 1); }
// 1 ms: 100 nF through 1 kOhm is charged after 0.5 ms (five times R x C)
static void charge(void) { set(GPIO_V2_LINE_FLAG_OUTPUT); usleep(1000); }
static int once(void) {                             // microseconds until empty; OPEN_US: nothing pressed
  // measured twice on purpose: first only "is it still charged after 12 ms", sleeping; the exact time needs a busy loop and is only worth it while
  // something is pressed
  charge(); int64_t t = now_us(); set(flags_in); usleep(OPEN_US); if (high()) return OPEN_US;       // the usual case costs almost no work
  charge(); set(flags_in); t = now_us(); while (high()) if (now_us() - t > OPEN_US) return OPEN_US; return (int)(now_us() - t);
}
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
// the middle one of three: one reading spoiled by another program costs nothing then
static int measure(void) { int v[3]; v[0] = once(); if (v[0] == OPEN_US) return OPEN_US; v[1] = once(); v[2] = once(); qsort(v, 3, sizeof *v, cmp); return v[1]; }
// nearest learned time on a logarithmic scale (150 us added, so that jitter does not matter at "no resistance"); too far from all: nothing
static int which(int us, const int *learned) {
  // .25 on a logarithmic scale = 28 % off: ceramic capacitors drift with temperature
  int best = NONE; double d = 0.25;
  if (us >= OPEN_US) return NONE;
  for (int i = 0; i < NKEY; i++) { const double e = fabs(log((us + 150.) / (learned[i] + 150.))); if (e < d) d = e, best = i; }
  return best;
}
// .3 [G]: which() takes the nearest one, so two directions need not lie twice .25 apart
static int learned_ok(const int *t) { for (int i = 0; i < NKEY; i++) for (int j = 0; j < i; j++) if (fabs(log((t[i] + 150.) / (t[j] + 150.))) < 0.3) return printf("%s and %s look the same (%d and %d us)\n", name[j], name[i], t[j], t[i]), 0; return 1; }
typedef struct { int last, key; int64_t since, rep; int back; } Hold;
static char step(Hold *h, int k, int64_t t) {       // one reading in, a letter or 0 out; two equal readings count
  if (k != h->last) { h->last = k; return 0; }
  // .4 s until a held direction repeats, then every .13 s [G]; OK acts when it is let go, because it may still become "back"
  if (k != h->key) { const int was = h->key, back = h->back; h->key = k; h->since = t; h->rep = t + 400000; h->back = 0; if (was == OK && !back && k == NONE) return 'o'; return k == NONE || k == OK ? 0 : letter[k]; }
  if (k == OK && !h->back && t - h->since > 600000) { h->back = 1; return 'b'; }
  if (k != NONE && k != OK && t >= h->rep) { h->rep = t + 130000; return letter[k]; }
  return 0;
}
static int selftest(void) {
  // [G] made-up but typical resistances; nobody has measured the Ratel's. th: the pin switches somewhere between 0.36 and 1.2 time constants
  const double R[NKEY] = {15e3, 0, 27e3, 6.8e3, 45e3}; int bad = 0, n = 0; srand(1);
  for (double c = 80e-9; c < 125e-9; c += 10e-9) for (double th = 0.36; th < 1.21; th += 0.21) {     // capacitor and switching level vary
    int t[NKEY]; for (int i = 0; i < NKEY; i++) t[i] = (int)(R[i] * c * th * 1e6) + 8; if (!learned_ok(t)) bad++;
    // +-5 % and up to 30 us: what a busy processor adds
    for (int i = 0; i < NKEY; i++) for (int k = 0; k < 200; k++, n++) { const int us = (int)(t[i] * (1 + 0.1 * (rand() / (double)RAND_MAX - .5))) + rand() % 30; if (which(us, t) != i) bad++; }
    if (which(OPEN_US, t) != NONE) bad++;
  }
  struct { int key, ms; const char *want; } run[] = {{UP, 100, "u"}, {OK, 200, "o"}, {OK, 900, "b"}, {LEFT, 700, "lll"}, {DOWN, 20, ""}};
  for (unsigned r = 0; r < sizeof run / sizeof *run; r++) {
    Hold h = {NONE, NONE, 0, 0, 0}; char out[32] = ""; int l = 0; int64_t t = 0; for (; t < 1500000; t += 30000) { const char c = step(&h, t >= 90000 && t < 90000 + run[r].ms * 1000 ? run[r].key : NONE, t); if (c && l < 31) out[l++] = c; }
    if (strcmp(out, run[r].want)) { printf("run %u: '%s' instead of '%s'\n", r, out, run[r].want); bad++; }
  }
  printf("selftest: %d readings, %d errors\n", n, bad); return bad != 0;
}
int main(int c, char **v) {
  const char *m = c > 1 ? v[1] : ""; int t[NKEY]; setbuf(stdout, NULL); if (!strcmp(m, "selftest")) return selftest();
  if (getenv("BIAS")) flags_in = GPIO_V2_LINE_FLAG_INPUT | (*getenv("BIAS") == 'd' ? GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN : GPIO_V2_LINE_FLAG_BIAS_PULL_UP);   // test without a joystick
  const int chip = open("/dev/gpiochip0", O_RDWR | O_CLOEXEC); struct gpio_v2_line_request q; memset(&q, 0, sizeof q); q.offsets[0] = LINE; q.num_lines = 1; strcpy(q.consumer, "avatar joystick"); q.config.flags = flags_in;
  if (chip < 0 || ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &q) < 0) { perror("joystick: pin 7"); return 1; } fd = q.fd;
  if (!strcmp(m, "show")) { for (int i = 0; i < 40; i++) { const int us = measure(); if (us == OPEN_US) puts("nothing pressed"); else printf("%d us\n", us); usleep(250000); } return 0; }
  if (!strcmp(m, "learn")) {
    for (int i = 0; i < NKEY; i++) {
      printf("Let go."); while (measure() != OPEN_US) usleep(20000);
      // two readings that agree within 40 us and 5 %: the finger has settled
      printf(" Now hold %s ...", name[i]); int a = OPEN_US, b; for (;;) { b = a; usleep(60000); a = measure(); if (a != OPEN_US && b != OPEN_US && abs(a - b) < 40 + a / 20) break; }
      t[i] = (a + b) / 2; printf(" %d us\n", t[i]);
    }
    if (!learned_ok(t)) { puts("Not saved. Check the wiring and try again."); return 1; }
    FILE *f = fopen(FILE_T, "w"); if (!f) { perror(FILE_T); return 1; } for (int i = 0; i < NKEY; i++) fprintf(f, "%d ", t[i]); fclose(f); puts("Saved."); return 0;
  }
  FILE *f = fopen(FILE_T, "r"); if (!f) { puts("joystick: run 'joystick learn' first"); return 1; } for (int i = 0; i < NKEY; i++) if (fscanf(f, "%d", t + i) != 1) { puts("joystick: bad file, learn again"); return 1; } fclose(f);
  int out = -1; Hold h = {NONE, NONE, 0, 0, 0};
  // 50 readings a second, two equal ones count: 40 ms from finger to menu, plus the 12 ms of a reading
  for (;; usleep(20000)) { const char k = step(&h, which(measure(), t), now_us()); if (!k) continue; if (out < 0) out = open("/dev/shm/avkeys", O_WRONLY | O_NONBLOCK | O_CLOEXEC); if (out >= 0 && write(out, &k, 1) < 0 && errno == EPIPE) { close(out); out = -1; } }
}
