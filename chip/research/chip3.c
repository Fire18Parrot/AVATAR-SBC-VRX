// Step 3 of the way to chip7.c: chip2.c + sending a packet of our own and measuring the clocks. Kept as a record.
// runs inside the AIC8800D80: raw receive mode + fast USB. Started by message 0x402 {command, argument}
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define US R(0x40501010)
static u32 *(*const msg_alloc)(int, int, int, int) = (void *)(0x1563a8 | 1);
static void (*const msg_send)(void *) = (void *)(0x156434 | 1);
#define OUT ((v32 *)0x1a0800)
#define POOL 0x1a8000                  // the Wi-Fi packet store, free in raw mode
#define PEND 0x1b8000
#define USB 0x40200000
#define REC 16384
static void wait(u32 us) { u32 t = US; while (US - t < us) ; }
static int until(u32 a, u32 m, u32 v, u32 us) { u32 t = US; while ((R(a) & m) != v) if (US - t > us) return 0; return 1; }
typedef struct { u32 st, buf; } Desc;  // DWC2 descriptor
#define D ((volatile Desc *)0x1a0a00)
static int usb_free(void) { return !(R(USB + 0x920) >> 31); }
static void usb_start(void) {          // D[] is ready
  R(USB + 0x928) = R(USB + 0x928); R(USB + 0x934) = (u32)D; __asm__ volatile("dsb"); R(USB + 0x920) |= 0x84000000;
}
static u32 rec_run(u32 us) {           // plain recording, for the level
  u32 mux = R(0x4034202c), e; R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40342004) = 0x361; wait(us);
  R(0x40342004) = 0x369; until(0x40342228, 1u << 31, 0, 3000); e = R(0x40342228); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux; return e;
}
// 32 -> 16 bits: I and Q times 2^S, limited, top 8 bits. Two samples per word: bytes Q0 Q1 I0 I1
static void __attribute__((optimize("O3"))) pack(const u32 *p, u32 *o, u32 s) {
  const u32 *e = p + 16384;
#define LOOP(S) do { u32 a = p[0], b = p[1], c = p[2], d = p[3]; \
    __asm__("ssat16 %0, %1, %0" : "+r"(a) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(b) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(c) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(d) : "I"(16 - S)); \
    o[0] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[1] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00); \
    a = p[4]; b = p[5]; c = p[6]; d = p[7]; \
    __asm__("ssat16 %0, %1, %0" : "+r"(a) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(b) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(c) : "I"(16 - S)); __asm__("ssat16 %0, %1, %0" : "+r"(d) : "I"(16 - S)); \
    o[2] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[3] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00); p += 8; o += 4; } while (p < e)
  if (s == 0) LOOP(0); else if (s == 1) LOOP(1); else if (s == 2) LOOP(2); else if (s == 3) LOOP(3); else LOOP(4);
}
static u32 stream(u32 n, u32 s) {      // n halves (819.2 us each), gapless: record, pack, send
  u32 mux = R(0x4034202c), im = R(USB + 0x81c), t0, k, late = 0, pmax = 0, busy = 0;
  if (!usb_free()) return 0xffff0001;
  R(USB + 0x81c) = im & ~2u; R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40342004) = 0x361; t0 = US;
  for (k = 1; k <= n; k++) {
    const u32 due = (u32)((k * 4096ull + 8) / 5) ; u32 *o = (u32 *)(POOL + (k & 1) * 32768), t;
    if (US - t0 > due + 60) late++;
    while ((int)(US - t0 - due) < 0) ;
    R(0x40342004) = k & 1 ? 0x261 : 0x161; t = US;
    pack((const u32 *)(k & 1 ? 0x100000 : 0x110000), o, s);
    t = US - t; if (t > pmax) pmax = t;
    o[0] = 0x31515641; o[1] = k; o[2] = t0 + due; o[3] = s | late << 8;
    if (!usb_free()) { u32 w = US; busy++; while (!usb_free()) if (US - w > 20000) { k = 0xfffff; break; } if (k == 0xfffff) break; }
    D[0].buf = (u32)o; D[0].st = 32768 | 0x0a000000; usb_start();
  }
  OUT[0] = late; OUT[1] = pmax; OUT[2] = busy; OUT[3] = k;
  { u32 w = US; while (!usb_free() && US - w < 20000) ; }
  R(0x40342004) = 0x369; until(0x40342228, 1u << 31, 0, 3000); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x81c) = im;
  return US - t0;
}
// ---- sending: descriptor as the firmware builds it (read from the chip), everything in the packet store
// [C] layout of the descriptors read out of the chip after an ordinary Wi-Fi packet. The magic words cafebabe, cafefade, badcab1e are the firmware's
#define TX 0x1a8000                    // +0 descriptor, +0x60 buffer descriptor, +0x80 rate table, +0x100 packet
#define ARG ((v32 *)0x1a0900)          // rate word, tap, mux, record mode, us before the stop, power word
// + 4 = the checksum the chip adds itself; 0xffff0101 = tries and masks as the firmware had them, not understood
static void tx_build(u32 len, u32 rate, u32 pwr) {
  u32 i; for (i = 0; i < 64; i++) R(TX + 4 * i) = 0;
  R(TX) = 0xcafebabe; R(TX + 12) = TX + 0x60; R(TX + 24) = len + 4; R(TX + 36) = TX + 0x80;
  R(TX + 0x60) = 0xcafefade; R(TX + 0x68) = TX + 0x100; R(TX + 0x6c) = TX + 0x100 + len - 1;
  R(TX + 0x80) = 0xbadcab1e; R(TX + 0x84) = 2; R(TX + 0x88) = 1; R(TX + 0x90) = 0xffff0101;
  R(TX + 0x94) = rate; for (i = 1; i < 4; i++) R(TX + 0x94 + 4 * i) = rate; for (i = 0; i < 4; i++) R(TX + 0xa4 + 4 * i) = pwr;
}
// interrupts off: the firmware must not send in between. The recorder runs along, so the packet can be compared bit by bit [M: 0 of 9396 points wrong]
static u32 tx_test(u32 len) {
  u32 mux = R(0x4034202c), t, e; __asm__ volatile("cpsid i");
  tx_build(len, ARG[0], ARG[5]); if (ARG[6]) R(ARG[6]) = ARG[7]; R(0x4034202c) = (mux & ~0x8fu) | ARG[2]; R(0x40342000) = ARG[1]; R(0x40342004) = ARG[3] | 1; wait(20);
  // [C] 0x1000 = queue 3, the one the firmware uses for this kind of packet
  __asm__ volatile("dsb"); t = US; R(0x403281a8) = TX; R(0x40328180) = 0x1000; wait(ARG[4]);
  R(0x40342004) = ARG[3] | 9; until(0x40342228, 1u << 31, 0, 3000); e = R(0x40342228); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux;
  while (!(R(TX + 60) >> 31) && US - t < 20000) ;
  OUT[0] = US - t; OUT[1] = R(TX + 60); OUT[2] = R(0x40328188); OUT[3] = R(0x40320038); __asm__ volatile("cpsie i"); return e;
}
static u32 run(u32 c, u32 a) {
  u32 t, i, n;
  switch (c) {
    case 19: R(0x40330800) = 0x10000002; R(0x40320060) = 0; wait(200); return R(0x40320038) << 16 | R(0x40320060);   // packet block awake, accepts nothing: gain control runs
    case 20:                           // raw mode: packet block asleep, receiver held on
      R(0x40330800) = 0x10000002; R(0x40320060) = 0; R(0x40320038) = 0; wait(200); n = R(0x40320038);
      R(0x40344084) |= 1; n |= !until(0x403440a8, 16, 16, 2000) << 16; R(0x40344088) |= 0x80000; R(0x40344088) |= 0x100000; n |= !until(0x403440a8, 8, 8, 2000) << 17;
      R(0x4034202c) |= 0x20000; R(0x40340010) |= 0x1000000; R(0x40340010) |= 0x8000000; R(0x40342030) |= 0x524; return n;
    case 21: for (i = POOL; i < PEND; i += 4) R(i) = i * 0x9e3779b1u; return 0;
    case 22: for (i = POOL, n = 0; i < PEND; i += 4) n += R(i) != i * 0x9e3779b1u; return n;
    case 25: for (i = a; i < a + 8192; i += 4) R(i) = i * 0x9e3779b1u; return 0;
    case 26: for (i = a, n = 0; i < a + 8192; i += 4) n += R(i) != i * 0x9e3779b1u; return n;
    case 23: {                         // level^2 of the first 4096 samples
      rec_run(a); int si = 0, sq = 0; u32 e = 0; const int *p = (const int *)0x100000;
      for (i = 0; i < 4096; i++) { int x = p[i] >> 20, y = p[i] << 16 >> 20; si += x; sq += y; e += (x * x + y * y) >> 2; }
      si /= 4096; sq /= 4096; return e / 1024 - si * si - sq * sq; }
    case 24: t = US; wait(a); return US - t;
    case 30: {                         // USB speed: a records of 16 KB, up to 8 per transfer
      u32 im = R(USB + 0x81c); if (!usb_free()) return 0xffff0001;
      R(USB + 0x81c) = im & ~2u; t = US;
      for (n = 0; n < a;) {
        u32 k = a - n > 4 ? 4 : a - n;
        for (i = 0; i < k; i++) { D[i].buf = POOL + (n + i) % 4 * REC; R(D[i].buf) = n + i; D[i].st = REC | (i == k - 1 ? 0x0a000000 : 0); }
        n += k; usb_start(); { u32 w = US; while (!usb_free() && !(R(USB + 0x928) & 1)) if (US - w > 300000) { OUT[0] = n; OUT[1] = R(USB + 0x920); OUT[2] = R(USB + 0x928); OUT[3] = D[0].st; OUT[4] = R(USB + 0x934); return 0xffff0002; } }
      }
      t = US - t; OUT[0] = R(USB + 0x920); OUT[1] = R(USB + 0x928); OUT[2] = D[0].st; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x81c) = im; return t;
    }
  }
  // [M] the test that found the 240 MHz counter 0x4032011c and showed that the us clock moves in steps of 15
  if (c == 54) {                       // clocks against each other for a us: SysTick, MAC counters
    u32 sv = R(0xe000e014), sc = R(0xe000e010), t, l, v, n = 0, big = 0, m0, m1, mn = 0, ml, mb = 0; __asm__ volatile("cpsid i"); OUT[4] = sv; OUT[5] = sc;
    R(0xe000e014) = 0xffffff; R(0xe000e018) = 0; R(0xe000e010) = 5; t = US; while (US == t) ; t = US; l = R(0xe000e018); m0 = ml = R(0x4032011c); u32 tot = 0, u = t;
    while (US - t < a) { v = R(0xe000e018); tot += (l - v) & 0xffffff; l = v; m1 = R(0x4032011c); if (m1 != ml) { mn++; if (m1 - ml > mb) mb = m1 - ml; ml = m1; } if (US != u) { n++; if (US - u > big) big = US - u; u = US; } }
    v = R(0xe000e018); tot += (l - v) & 0xffffff; OUT[0] = tot; OUT[1] = n; OUT[2] = big; OUT[3] = R(0x4032011c) - m0; OUT[6] = mn; OUT[7] = mb; R(0xe000e014) = sv; R(0xe000e018) = 0; R(0xe000e010) = sc; __asm__ volatile("cpsie i"); return US - t; }
  // 53, 52: does the recorder lose samples? [M] It stands still for about 992 us while the chip sends
  if (c == 53) {                       // samples recorded in a us (mod 32768)
    u32 mux = R(0x4034202c), t, e; __asm__ volatile("cpsid i"); R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; t = US; while (US == t) ; t = US; R(0x40342004) = 0x361; while (US - t < a) ;
    R(0x40342004) = 0x369; until(0x40342228, 1u << 31, 0, 3000); e = R(0x40342228); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux; __asm__ volatile("cpsie i"); return e; }
  if (c == 52) {                       // recorder index against the clock
    u32 mux = R(0x4034202c), t, n = 0, w = 0, last = 0, i, ch = 0, z; R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40342004) = 0x361; t = US; 
    while (US == t) ; t = US; last = R(0x40342228) & 0x7fff; OUT[0] = R(0x40342228);
    while (US - t < a) { i = R(0x40342228) & 0x7fff; if (i != last) ch++; if (i < last) w++; last = i; n++; }
    z = US - t; OUT[1] = w * 32768 + last; OUT[2] = n; OUT[3] = ch; R(0x40342004) = 0x369; until(0x40342228, 1u << 31, 0, 3000); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux; return z; }
  // the recording made while sending, to look at our own packet
  if (c == 51) {                       // the 128 KB recording over the raw USB path, 4 x 32 KB
    u32 im = R(USB + 0x81c), k; R(USB + 0x81c) = im & ~2u;
    for (k = 0; k < 4; k++) { u32 w = US; while (!usb_free()) if (US - w > 50000) return 0xffff0002; D[0].buf = 0x100000 + k * 32768; D[0].st = 32768 | 0x0a000000; usb_start(); }
    { u32 w = US; while (!usb_free() && US - w < 50000) ; } R(USB + 0x928) = R(USB + 0x928); R(USB + 0x81c) = im; return 0; }
  if (c == 50) return tx_test(a);
  if (c == 40) return stream(a & 0xffff, a >> 16);
  return 0xdeadbeef;
}
__attribute__((section(".entry"))) int entry(int id, u32 *p, int dest, int src) {
  u32 *r = msg_alloc(0x403, src, dest, 8); r[0] = p[0]; r[1] = run(p[0], p[1]); msg_send(r); return 0;
}
