// Step 4: the first version that kept a link (26 December 2026), one recording per beacon. chip7.c is the successor and explains the registers. Known
// faults here, all [M]:
// it gives the half back 2 us late (line "idle(t0 + US(2))"), which costs 40 of 16384 samples; it notes the beacon's number at the end of a recording
// and so loses a burst after a late start; it does not look at the samples of a bad start place.
// runs inside the AIC8800D80 and takes it over: endless gapless reception (20 MS/s, 8+8 bits) over USB + beacons at exact times.
// Started by message 0x402 {60, shift | flags}. Ends only with a chip reset.
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c)              // 240 MHz, in step with the samples (the us clock at 0x40501010 only moves every 15 us)
#define US(x) ((u32)((x) * 240))
// The history of these numbers is in chip7.c
#define USB 0x40200000
#define NIN 3
#define NH 7                          // halves (819.2 us) after each beacon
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
#define WDT 0x40103000                  // the chip's watchdogs (ARM's standard layout, 32768 Hz): this one 16 s, the one at +0x1000 about 20 min after the chip's start: normally fed by the firmware's main loop, which we replace
static void usb(void) {
  static u32 fed; if (CY - fed > US(500000)) { fed = CY; u32 v = R(WDT); R(WDT) = v; v = R(WDT + 0x1000); R(WDT + 0x1000) = v; }     // unfed it resets the chip ~16 s after the takeover
  if (g.inon && !(R(USB + 0x920) >> 31)) { g.inon = 0; g.ind++; }
  if (!g.inon && g.ind != g.inq) { const u32 i = g.ind % NIN; DI[0].buf = INB(i); DI[0].st = g.inlen[i] | 0x0a000000; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x934) = (u32)DI; __asm__ volatile("dsb"); R(USB + 0x920) |= 0x84000000; g.inon = 1; }
  if (g.rxon && DO[0].st >> 30 == 2) { const u32 t = TX(g.rx % NTX), n = 18432 - (DO[0].st & 0xffff); g.rxon = 0; if (R(t + 0x100) == 0x58545641 && n >= 16 + R(t + 0x108) && R(t + 0x108) < 18000) g.rx++; else g.bad++; }
  if (!g.rxon && g.rx - g.tx < NTX - g.on) { DO[0].buf = TX(g.rx % NTX) + 0x100; DO[0].st = 18432 | 0x0a000000; R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0xb34) = (u32)DO; __asm__ volatile("dsb"); R(USB + 0xb20) |= 0x84000000; g.rxon = 1; }
}
static u32 want, have;                        // gain from the host with every beacon (second word of its header): entry | shift << 8 | 0x10000
static void beacon(void) {                    // called at least every 20 us
  if (g.on && (R(TX((g.tx - 1) % NTX) + 60) >> 31 || CY - g.kick > US(3000))) { g.last = R(TX((g.tx - 1) % NTX) + 60); g.on = 0; }
  if (!g.armed) { if (g.rx - g.tx < 2) return; g.armed = 1; g.next = CY + US(3000); g.frac = 0; }
  if ((int)(g.next - CY) > (int)US(25)) return;
  g.d0 = CY - g.next;
  if (g.rx != g.tx && !g.on) {
    const u32 t = TX(g.tx % NTX), n = R(t + 0x108), rate = R(t + 0x10c); want = R(t + 0x104); u32 i; for (i = 0; i < 64; i++) R(t + 4 * i) = 0;
    R(t) = 0xcafebabe; R(t + 12) = t + 0x60; R(t + 24) = n + 4; R(t + 36) = t + 0x80; R(t + 0x60) = 0xcafefade; R(t + 0x68) = t + 0x110; R(t + 0x6c) = t + 0x110 + n - 1;
    R(t + 0x80) = 0xbadcab1e; R(t + 0x84) = 2; R(t + 0x88) = 1; R(t + 0x90) = 0xffff0101; for (i = 0; i < 4; i++) R(t + 0x94 + 4 * i) = rate;   // power words stay 0: lowest
    R(0x403281a8) = t; __asm__ volatile("dsb"); while ((int)(CY - g.next) < 0) ;
    g.d1 = CY - g.next; R(0x40328180) = 0x1000; g.kick = CY; g.d2 = g.kick - g.next; g.on = 1; g.tx++; g.sent++;
  } else { g.miss++; while ((int)(CY - g.next) < 0) ; if (g.rx == g.tx && g.miss > 100) g.armed = g.miss = 0; }
  g.next += PERIOD; if (++g.frac == 5) { g.frac = 0; g.next++; }
}
static void idle(u32 due) { while ((int)(CY - due) < 0) { usb(); beacon(); } }
static void gain(u32 a);
static void live(u32 s) {
  u32 t0, i, *z = (u32 *)&g, t; const u32 nm = s >> 8; s &= 7; __asm__ volatile("cpsid i"); for (i = 0; i < sizeof g / 4; i++) z[i] = 0;
  R(0x40320060) = 0; R(0x40330854) = 0x8f;
  R(USB + 0x81c) = 0; t = CY;                                                       // take both data endpoints
  R(USB + 0x804) |= 1 << 9; while (!(R(USB + 0x14) & 0x80) && CY - t < US(5000)) ;
  R(USB + 0xb20) |= 0x48000000; while ((R(USB + 0xb20) >> 31) && CY - t < US(10000)) ;
  R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0x804) |= 1 << 10; while ((R(USB + 0x920) >> 31) && CY - t < US(20000)) ;
  // The recorder pauses while the chip transmits, so it is started anew after every beacon: NH halves from the end of the beacon on, the VTX's burst
  // lies about 0.3 .. 5.45 ms after it. Without beacons it simply records NH halves again and again.
  R(0x4034202c) &= ~0x8fu; R(0x40342000) = 0x00f10010; (void)nm;
  u32 n = 0, lrx = 0, tr = CY, h, seq = 0, ph, wrap = 0, lt = 0, re = 0; u32 cnt[3] = {0, 0, 0};
  for (;;) {
    // No beacons from the host for 1 s (or none yet): the host program is gone. Be quiet: no recording, no data, nothing sent, until beacons come again.
    // (Data nobody reads would run into the normal driver and exhaust its buffers.)
    if (g.rx != lrx) { lrx = g.rx; tr = CY; }
    if (!g.rx || CY - tr > US(1000000)) {
      g.armed = 0; g.tx = g.rx; g.ind = g.inq - (g.inon ? 1 : 0); while (g.rx == lrx) usb(); lrx = g.rx; tr = CY; g.miss = 0; }
    // [M] the first version of this rule; scores and limits are guesses
    // The recorder keeps every 4th value of 80 MS/s. One or two (depends on the chip reset) of the three places of the start against the 240 MHz clock give full-scale spikes (about 1 % of the
    // values); which ones changes with every chip reset. A place that was often bad (spikes +4, clean -1, limit 8) is avoided: start again.
    for (i = 0;; i++) {
      R(0x40342004) = 0x361; t0 = CY; if (t0 < lt) wrap++; lt = t0; ph = (t0 % 3 + wrap) % 3;                // 2^32 = 1 mod 3
      if (i > 20 || cnt[ph] < 8 || (cnt[0] >= 8) + (cnt[1] >= 8) + (cnt[2] >= 8) == 3) break;
      re++; R(0x40342004) = 0x369; R(0x40342004) = 0; if (i % 3 == 1) __asm__ volatile("nop"); else if (i % 3 == 2) __asm__ volatile("nop\n nop\n nop\n nop\n nop"); else __asm__ volatile("nop\n nop\n nop"); { u32 j; for (j = 0; j < 12 && (CY + i) % 3; j++) if (j & 1) __asm__ volatile("nop"); }
    }
    for (h = 1; h <= NH; h++) {
      t0 += HALF; if ((int)(CY - t0) > (int)US(60)) g.late++;
      idle(t0 + US(2)); if (h == NH) seq = g.sent + g.miss;
      R(0x40342004) = h & 1 ? 0x261 : 0x161; t = CY; n++;
      if (g.inq - g.ind < NIN) {
        const u32 b = g.inq % NIN, *p = (const u32 *)(h & 1 ? 0x100000 : 0x110000); u32 *o = (u32 *)INB(b) + 128, *q = (u32 *)INB(b);
        if (h == 2) { u32 k = 0; const int lim = 2040 >> s; for (i = 0; i < 16384; i += 16) { const int v = (int)p[i] >> 20; k += v >= lim || v < -lim; } if (k >= 3) cnt[ph] = cnt[ph] > 8 ? 12 : cnt[ph] + 4; else if (cnt[ph]) cnt[ph]--; }
        for (i = 0; i < 16384; i += 512, o += 256) { pack(p + i, o, s); beacon(); usb(); }
        q[0] = 0x32515641; q[1] = n; q[2] = 15 | h << 8; q[3] = t0; q[4] = s; q[5] = g.kick; q[6] = g.sent; q[7] = g.miss; q[8] = g.late; q[9] = g.drop; q[10] = g.last; q[11] = g.bad; q[12] = g.rx - g.tx;
        t = CY - t; if (t > g.pmax) g.pmax = t; q[13] = g.pmax; q[14] = g.d0; q[15] = g.d1; q[16] = have; q[17] = g.next; q[18] = ph | cnt[0] << 8 | cnt[1] << 16 | cnt[2] << 24; q[19] = re; g.inlen[b] = (u32)o - (u32)q; g.inq++;
      } else g.drop++;
    }
    while (g.armed && g.sent + g.miss == seq) { usb(); beacon(); }                  // the next beacon (normally already on its way) ...
    while (g.on) { usb(); beacon(); }                                               // ... and its end
    R(0x40342004) |= 8; t = CY; while ((R(0x40342228) >> 31) && CY - t < US(100)) ; R(0x40342004) = 0;
    // new gain: only here, with the recorder stopped (a message from outside in the middle of all this hung the chip)
    if (want != have && want >> 16 == 1) { if ((want ^ have) & 0xff) gain(want & 0xff); s = want >> 8 & 7; have = want; }
  }
}
// the same receive gain in all 48 places of the 5 GHz table (3 x 16 entries of 5 words, biggest table first in the firmware's list)
static void gain(u32 a) {
  void (*const load)(int, int, int, const u32 *) = (void *)(0x12491c | 1); static u32 e[80]; u32 i; const u32 *p = (const u32 *)R(0x175ce4 + 4 * (a >> 4 & 3)) + 5 * (a & 15);
  for (i = 0; i < 80; i++) e[i] = p[i % 5]; load(0, 32, 16, e); load(0, 48, 16, e); load(0, 64, 16, e); for (i = 0; i < 5; i++) STAT[i] = e[i];
}
__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int dest, int src) { if (p[0] == 60) live(p[1]); if (p[0] == 61) gain(p[1]); return 0; }
