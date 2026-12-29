// Step 4 as first tried: one endless recording. [M] It cannot work: the recorder pauses about 1 ms while the chip sends, so from the first beacon on the
// samples are not where the clock says, and 4 of 5 bursts were wrong. chip4.c starts the recorder anew after every beacon instead. (Analog mode sends
// nothing, so analog/achip.c records like this again.)
// runs inside the AIC8800D80 and takes it over: endless gapless reception (20 MS/s, 8+8 bits) over USB + beacons at exact times.
// Started by message 0x402 {60, shift | flags}. Ends only with a chip reset.
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c)              // 240 MHz, in step with the samples (the us clock at 0x40501010 only moves every 15 us)
#define US(x) ((u32)((x) * 240))
#define USB 0x40200000
#define NIN 3
#define INB(i) (0x1a8000 + (i) * 0x8200)      // 512 bytes of header, 4 x 8 KB of samples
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
static void usb(void) {
  if (g.inon && !(R(USB + 0x920) >> 31)) { g.inon = 0; g.ind++; }
  if (!g.inon && g.ind != g.inq) { const u32 i = g.ind % NIN; DI[0].buf = INB(i); DI[0].st = g.inlen[i] | 0x0a000000; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x934) = (u32)DI; __asm__ volatile("dsb"); R(USB + 0x920) |= 0x84000000; g.inon = 1; }
  if (g.rxon && DO[0].st >> 30 == 2) { const u32 t = TX(g.rx % NTX), n = 18432 - (DO[0].st & 0xffff); g.rxon = 0; if (R(t + 0x100) == 0x58545641 && n >= 16 + R(t + 0x108) && R(t + 0x108) < 18000) g.rx++; else g.bad++; }
  if (!g.rxon && g.rx - g.tx < NTX - g.on) { DO[0].buf = TX(g.rx % NTX) + 0x100; DO[0].st = 18432 | 0x0a000000; R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0xb34) = (u32)DO; __asm__ volatile("dsb"); R(USB + 0xb20) |= 0x84000000; g.rxon = 1; }
}
static void beacon(void) {                    // called at least every 20 us
  if (g.on && (R(TX((g.tx - 1) % NTX) + 60) >> 31 || CY - g.kick > US(3000))) { g.last = R(TX((g.tx - 1) % NTX) + 60); g.on = 0; }
  if (!g.armed) { if (g.rx - g.tx < 2) return; g.armed = 1; g.next = CY + US(3000); g.frac = 0; }
  if ((int)(g.next - CY) > (int)US(25)) return;
  g.d0 = CY - g.next;
  if (g.rx != g.tx && !g.on) {
    const u32 t = TX(g.tx % NTX), n = R(t + 0x108), rate = R(t + 0x10c); u32 i; for (i = 0; i < 64; i++) R(t + 4 * i) = 0;
    R(t) = 0xcafebabe; R(t + 12) = t + 0x60; R(t + 24) = n + 4; R(t + 36) = t + 0x80; R(t + 0x60) = 0xcafefade; R(t + 0x68) = t + 0x110; R(t + 0x6c) = t + 0x110 + n - 1;
    R(t + 0x80) = 0xbadcab1e; R(t + 0x84) = 2; R(t + 0x88) = 1; R(t + 0x90) = 0xffff0101; for (i = 0; i < 4; i++) R(t + 0x94 + 4 * i) = rate;   // power words stay 0: lowest
    R(0x403281a8) = t; __asm__ volatile("dsb"); while ((int)(CY - g.next) < 0) ;
    g.d1 = CY - g.next; R(0x40328180) = 0x1000; g.kick = CY; g.d2 = g.kick - g.next; g.on = 1; g.tx++; g.sent++;
  } else { g.miss++; while ((int)(CY - g.next) < 0) ; if (g.rx == g.tx && g.miss > 100) g.armed = g.miss = 0; }
  g.next += PERIOD; if (++g.frac == 5) { g.frac = 0; g.next++; }
}
static void idle(u32 due) { while ((int)(CY - due) < 0) { usb(); beacon(); } }
static void live(u32 s) {
  u32 k, t0, i, *z = (u32 *)&g, t; const u32 nm = s >> 8; s &= 7; __asm__ volatile("cpsid i"); for (i = 0; i < sizeof g / 4; i++) z[i] = 0;
  R(0x40320060) = 0; R(0x40330854) = 0x8f;
  R(USB + 0x81c) = 0; t = CY;                                                       // take both data endpoints
  R(USB + 0x804) |= 1 << 9; while (!(R(USB + 0x14) & 0x80) && CY - t < US(5000)) ;
  R(USB + 0xb20) |= 0x48000000; while ((R(USB + 0xb20) >> 31) && CY - t < US(10000)) ;
  R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0x804) |= 1 << 10; while ((R(USB + 0x920) >> 31) && CY - t < US(20000)) ;
  R(0x4034202c) &= ~0x8fu; R(0x40342000) = 0x00f10010; t0 = CY; R(0x40342004) = 0x361; (void)nm;
  for (k = 1;; k++) {
    t0 += HALF;
    if ((int)(CY - t0) > (int)US(60)) g.late++;
    idle(t0 + US(10)); R(0x40342004) = k & 1 ? 0x261 : 0x161; t = CY;
    if (g.inq - g.ind < NIN) {
      const u32 b = g.inq % NIN, *p = (const u32 *)(k & 1 ? 0x100000 : 0x110000); u32 *h = (u32 *)INB(b), *o = h + 128, m = 0, q;
      for (q = 0; q < 4; q++, p += 4096) {
        const u32 a = t0 - HALF + q * (HALF / 4), d = a - g.kick;                             // this quarter: a .. a + 205 us
        // parts with only our own packet in them are not sent, to save USB
        if (g.sent && d > US(10) && d < US(1000 - 205)) continue;                              // only our own beacon in it
        for (i = 0; i < 4096; i += 512, o += 256) { pack(p + i, o, s); beacon(); usb(); }
        m |= 1u << q;
      }
      R(0x40342004) = 0x361;                                                        // both halves belong to the recorder again, long before it gets there
      h[0] = 0x32515641; h[1] = k; h[2] = m; h[3] = t0; h[4] = s; h[5] = g.kick; h[6] = g.sent; h[7] = g.miss; h[8] = g.late; h[9] = g.drop; h[10] = g.last; h[11] = g.bad; h[12] = g.rx - g.tx; t = CY - t; if (t > g.pmax) g.pmax = t; h[13] = g.pmax; h[14] = g.d0; h[15] = g.d1; h[16] = g.d2; h[17] = g.next;
      g.inlen[b] = (u32)o - (u32)h; g.inq++;
    } else { R(0x40342004) = 0x361; g.drop++; }
  }
}
// the same receive gain in all 48 places of the 5 GHz table (3 x 16 entries of 5 words, biggest table first in the firmware's list)
static void gain(u32 a) {
  void (*const load)(int, int, int, const u32 *) = (void *)(0x12491c | 1); static u32 e[80]; u32 i; const u32 *p = (const u32 *)R(0x175ce4 + 4 * (a >> 4 & 3)) + 5 * (a & 15);
  for (i = 0; i < 80; i++) e[i] = p[i % 5]; load(0, 32, 16, e); load(0, 48, 16, e); load(0, 64, 16, e); for (i = 0; i < 5; i++) STAT[i] = e[i];
}
__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int dest, int src) { if (p[0] == 60) live(p[1]); if (p[0] == 61) gain(p[1]); return 0; }
