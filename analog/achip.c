// Analog mode's own copy of chip/chip7.c without everything that sends. The numbers and their sources are explained there; here only what differs.
// Labels as in docs/RESEARCH.md: [M] measured, [C] read from the firmware, [G] a guess.
// A copy and not a switch in chip7.c, so that work on analog video can never change the Avatar program.
// runs inside the AIC8800D80 and takes it over: endless gapless reception (20 MS/s, 8+8 bits) over USB (analog: receive only, nothing is ever sent).
// Started by message 0x402 {60, shift | flags}. Ends only with a chip reset.
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c)              // 240 MHz, in step with the samples (the us clock at 0x40501010 only moves every 15 us)
#define US(x) ((u32)((x) * 240))
#define USB 0x40200000
#define NIN 3
// not used here, left from chip7.c; so are PERIOD and some fields of g
#define NH 7                          // halves (819.2 us) after each beacon
#define INB(i) (0x1a8000 + (i) * 0x8200)      // 512 bytes of header, 4 x 8 KB of samples
// the "beacons" of this program are messages of 16 bytes that only carry the gain (ana sends ten a second)
#define NTX 3
#define TX(i) (0x1c0600 + (i) * 0x4a00)       // +0 descriptor, +0x60 buffer descriptor, +0x80 rate table, +0x100 message from the host: 16 bytes, packet
#define STAT ((v32 *)0x1a0800)
typedef struct { u32 st, buf; } Desc;
#define DI ((volatile Desc *)0x1a0a00)
#define DO ((volatile Desc *)0x1a0a10)
#define PERIOD 1719133u                       // 7163.055 us = 1719133.2 cycles
#define HALF 196608u                          // 16384 samples
static void __attribute__((optimize("O3"), always_inline)) inline pack512(const u32 *p, u32 *o, const int S) {
  const u32 *e = p + 512;
  do { u32 a = p[0], b = p[1], c = p[2], d = p[3];
#define SAT(x) __asm__("ssat16 %0, %1, %0" : "+r"(x) : "I"(16 - S))
    SAT(a); SAT(b); SAT(c); SAT(d); o[0] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[1] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00);
    a = p[4]; b = p[5]; c = p[6]; d = p[7]; SAT(a); SAT(b); SAT(c); SAT(d); o[2] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[3] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00); p += 8; o += 4; } while (p < e);
}
static void pack(const u32 *p, u32 *o, u32 s) { switch (s) { case 0: pack512(p, o, 0); break; case 1: pack512(p, o, 1); break; case 2: pack512(p, o, 2); break; case 3: pack512(p, o, 3); break; default: pack512(p, o, 4); } }

static struct { u32 inq, ind, inon, inlen[NIN];            // input buffers: filled, sent
  u32 rx, tx, on, rxon, next, frac, armed, kick, sent, miss, bad, drop, late, last, pmax, d0, d1, d2; } g;   // send slots: received, used
#define WDT 0x40103000                  // the chip's watchdogs (ARM's standard layout, 32768 Hz): this one 16 s, the one at +0x1000 about 20 min after the chip's start: normally fed by the firmware's main loop, which we replace
static void usb(void) {
  static u32 fed; if (CY - fed > US(500000)) { fed = CY; u32 v = R(WDT); R(WDT) = v; v = R(WDT + 0x1000); R(WDT + 0x1000) = v; }     // unfed it resets the chip ~16 s after the takeover
  if (g.inon && !(R(USB + 0x920) >> 31)) { g.inon = 0; g.ind++; }
  if (!g.inon && g.ind != g.inq) { const u32 i = g.ind % NIN; DI[0].buf = INB(i); DI[0].st = g.inlen[i] | 0x0a000000; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x934) = (u32)DI; __asm__ volatile("dsb"); R(USB + 0x920) |= 0x84000000; g.inon = 1; }
  if (g.rxon && DO[0].st >> 30 == 2) { const u32 t = TX(g.rx % NTX), n = 18432 - (DO[0].st & 0xffff); g.rxon = 0; if (R(t + 0x100) == 0x58545641 && n >= 16 + R(t + 0x108) && R(t + 0x108) < 18000) g.rx++; else g.bad++; }
  if (!g.rxon && g.rx - g.tx < NTX - g.on) { DO[0].buf = TX(g.rx % NTX) + 0x100; DO[0].st = 18432 | 0x0a000000; R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0xb34) = (u32)DO; __asm__ volatile("dsb"); R(USB + 0xb20) |= 0x84000000; g.rxon = 1; }
}

// 0x10000 marks the word as valid; source << 24 selects a later tap of the receiver, for tests
static u32 want, have;                        // from the host (second word of each message): gain entry | shift << 8 | 0x10000 | source << 24
static void host(void) { usb(); while (g.tx != g.rx) { want = R(TX(g.tx % NTX) + 0x104); g.tx++; } }
static void gain(u32 a);
// +8 = stop, wait for "busy" to fall, 0 = off: the firmware's own order [C]
static void stop(void) { u32 t = CY; R(0x40342004) |= 8; while ((R(0x40342228) >> 31) && CY - t < US(100)) ; R(0x40342004) = 0; }
// analog video never pauses, so one recording runs on for ever instead of 7 halves per beacon. The two halves of the ring simply take turns
static void live(u32 s) {
  u32 t0, i, *z = (u32 *)&g, t; s &= 7; __asm__ volatile("cpsid i"); for (i = 0; i < sizeof g / 4; i++) z[i] = 0;
  want = have = 0; R(0x40320060) = 0;
  R(USB + 0x81c) = 0; t = CY;
  R(USB + 0x804) |= 1 << 9; while (!(R(USB + 0x14) & 0x80) && CY - t < US(5000)) ;
  R(USB + 0xb20) |= 0x48000000; while ((R(USB + 0xb20) >> 31) && CY - t < US(10000)) ;
  R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0x804) |= 1 << 10; while ((R(USB + 0x920) >> 31) && CY - t < US(20000)) ;
  R(0x4034202c) &= ~0x8fu; R(0x40342000) = 0x00f10010;
  u32 n = 0, lrx = 0, tr = CY, h, re = 0, k;
  for (;;) {
    // nobody sends messages: the host program is gone, be quiet until it is back
    if (!g.rx || CY - tr > US(1000000)) { g.ind = g.inq - (g.inon ? 1 : 0); lrx = g.rx; while (g.rx == lrx) host(); lrx = g.rx; tr = CY; }   // nobody listens: quiet
    // a new gain needs the recorder stopped: [M] a change in the middle hung the chip
    if (want != have && (want >> 16 & 15) == 1) { if ((want ^ have) & 0xff) gain(want & 0xff); s = want >> 8 & 7; R(0x40342000) = 0x00f10010 + (want >> 24 & 7) * 0x11000000; have = want; }
    // No memory of bad places as in chip7.c: here a start happens once, not 140 times a second, so just look and try again, at most 12 times [G]
    for (i = 0; i < 12; i++) {               // a start place without spikes
      // 40 us [G] so that the first values are not looked at
      R(0x40342004) = 0x361; t0 = CY; while (CY - t0 < US(40)) ; R(0x40342004) = 0x261; k = 0;
      { const u32 *p = (const u32 *)0x100000; const int lim = 2040 >> s; u32 j; for (j = 0; j < 600; j++) { const int v = (int)p[j] >> 20, w = (int)(p[j] << 16) >> 20; k += (u32)(v + lim) >= 2u * lim || (u32)(w + lim) >= 2u * lim; } }
      R(0x40342004) = 0x361; if (k < 3) break;
      // a pause of changing length, or every try would start at the same place of the clock
      re++; stop(); for (k = 0; k < i % 5 + CY % 3; k++) __asm__ volatile("nop");
    }
    for (h = 1;; h++) {
      if (g.rx != lrx) { lrx = g.rx; tr = CY; }
      t0 += HALF; if ((int)(CY - t0) > (int)US(60)) g.late++;
      // 2 us after the boundary: a margin for the last word of the half [G]
      while ((int)(CY - (t0 + US(2))) < 0) host();
      R(0x40342004) = h & 1 ? 0x261 : 0x161; t = CY; n++;
      if (g.inq - g.ind < NIN) {
        const u32 b = g.inq % NIN, *p = (const u32 *)(h & 1 ? 0x100000 : 0x110000); u32 *o = (u32 *)INB(b) + 128, *q = (u32 *)INB(b);
        for (i = 0; i < 16384; i += 512, o += 256) { pack(p + i, o, s); host(); }
        R(0x40342004) = 0x361;
        // same header as chip7.c, so that rx, ana and the test tools read both; the words about sending stay as they were
        q[0] = 0x32515641; q[1] = n; q[2] = h; q[3] = t0; q[4] = s; q[8] = g.late; q[9] = g.drop; q[11] = g.bad; t = CY - t; if (t > g.pmax) g.pmax = t; q[13] = g.pmax; q[16] = have; q[19] = re; g.inlen[b] = (u32)o - (u32)q; g.inq++;
      // no free buffer: drop this half. ana sees it in the numbers and starts its search for the line sync again
      } else { g.drop++; R(0x40342004) = 0x361; }
      // the only two ways out: host gone, or a new gain
      if (CY - tr > US(1000000) || (want != have && (want >> 16 & 15) == 1)) break;
    }
    stop();
  }
}
// the same receive gain in all 48 places of the 5 GHz table (3 x 16 entries of 5 words, biggest table first in the firmware's list)
static void gain(u32 a) {
  void (*const load)(int, int, int, const u32 *) = (void *)(0x12491c | 1); static u32 e[80]; u32 i; const u32 *p = (const u32 *)R(0x175ce4 + 4 * (a >> 4 & 3)) + 5 * (a & 15);
  for (i = 0; i < 80; i++) e[i] = p[i % 5]; load(0, 32, 16, e); load(0, 48, 16, e); load(0, 64, 16, e); for (i = 0; i < 5; i++) STAT[i] = e[i];
}
__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int dest, int src) { if (p[0] == 60) live(p[1]); if (p[0] == 61) gain(p[1]); return 0; }
