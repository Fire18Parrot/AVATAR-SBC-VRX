// Labels as in docs/RESEARCH.md: [M] measured on one board, [C] read from the firmware's code, [G] a guess: chosen, worked, no other value compared.
// Addresses belong to the one firmware file in firmware.sha256 only.
// Why a takeover at all: the firmware's main loop cannot empty the recorder in time or send at an exact cycle, so this program never returns to it.
// runs inside the AIC8800D80 and takes it over: endless gapless reception (20 MS/s, 8+8 bits) over USB + beacons at exact times.
// Started by message 0x402 {60, shift | flags}. Ends only with a chip reset.
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
// [M] both clocks compared with the samples
#define CY R(0x4032011c)              // 240 MHz, in step with the samples (the us clock at 0x40501010 only moves every 15 us)
#define US(x) ((u32)((x) * 240))
// [C] base address, from the firmware's own USB code. It is Synopsys' DWC2; offsets and bits below are named as in Linux' drivers/usb/dwc2/hw.h
#define USB 0x40200000
// three input buffers: one being filled, one on the cable, one spare [G]
#define NIN 3
// [M] burst 5.33 ms, starting about 0.3 ms after our packet: 7 x 0.82 = 5.73 ms cover it, an 8th would run into the next beacon
#define NH 7                          // halves (819.2 us) after each beacon
// 0x1a8000 is the start of the Wi-Fi packet store, which nobody uses while we run. [M] 64 KB from here are free. Buffers and send slots reach further,
// to 0x1ce400: [M] no harm in runs of 48 minutes, but overwriting everything up to 0x1d8000 once killed the chip, and which part did it is open. So do
// not make these bigger.
#define INB(i) (0x1a8000 + (i) * 0x8200)      // 512 bytes of header, 4 x 8 KB of samples
#define NTX 3
// [C] shape of the descriptors, from the firmware's send code. 0x4a00 = 0x100 + 16 + 17813 bytes of packet, rounded up
#define TX(i) (0x1c0600 + (i) * 0x4a00)       // +0 descriptor, +0x60 buffer descriptor, +0x80 rate table, +0x100 message from the host: 16 bytes, packet
// 0x1a0800: first address behind the 4 KB of program (chip.ld checks that). [M] it was free in every run
#define STAT ((v32 *)0x1a0800)
typedef struct { u32 st, buf; } Desc;
#define DI ((volatile Desc *)0x1a0a00)
#define DO ((volatile Desc *)0x1a0a10)
// [M] the goggles' period. The VTX follows whoever sends the beacons, so an error here makes it drift, not fail. The .2 is made up for in beacon()
#define PERIOD 1719133u                       // 7163.055 us = 1719133.2 cycles
// 16384 samples / 20 MS/s = 819.2 us, x 240 MHz
#define HALF 196608u                          // 16384 samples
// 12 bits per value do not fit through USB: 20 MS/s x 2 x 12 = 60 MB/s, the link carries 44.9 [M]. So 8 bits: times 2^S, limited, top 8 kept. S must be
// a constant for ssat16, hence one copy of the loop per S.
// Unrolled, O3, 4 words at a time: [M] 535 us per half of 819 us. There is not much room for anything more.
static void __attribute__((optimize("O3"), always_inline)) inline pack512(const u32 *p, u32 *o, const int S) {
  const u32 *e = p + 512;
  do { u32 a = p[0], b = p[1], c = p[2], d = p[3];
// ssat16 limits I and Q (upper and lower half of the word) in one instruction. Without it a strong signal would wrap round, not clip
#define SAT(x) __asm__("ssat16 %0, %1, %0" : "+r"(x) : "I"(16 - S))
    SAT(a); SAT(b); SAT(c); SAT(d);
    // output byte order Q0 Q1 I0 I1: what the shifts give for free. rx/take.h and analog/dec.h read it that way
    o[0] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[1] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00);
    a = p[4]; b = p[5]; c = p[6]; d = p[7]; SAT(a); SAT(b); SAT(c); SAT(d); o[2] = (a >> (8 - S) & 0xff00ff) | (b << S & 0xff00ff00); o[3] = (c >> (8 - S) & 0xff00ff) | (d << S & 0xff00ff00); p += 8; o += 4; } while (p < e);
}
static void pack(const u32 *p, u32 *o, u32 s) { switch (s) { case 0: pack512(p, o, 0); break; case 1: pack512(p, o, 1); break; case 2: pack512(p, o, 2); break; case 3: pack512(p, o, 3); break; default: pack512(p, o, 4); } }

// all zeroed in live(): the memory still holds what the firmware left there
static struct { u32 inq, ind, inon, inlen[NIN];            // input buffers: filled, sent
  u32 rx, tx, on, rxon, next, frac, armed, kick, sent, miss, bad, drop, late, last, pmax, d0, d1, d2; } g;   // send slots: received, used
// [M] first seen as a stop 15.98 s after every takeover. Feeding only 0x40104000, the one the firmware's pointer names, did not help: [C] the pointer is
// switched when the chip starts
#define WDT 0x40103000                  // the chip's watchdogs (ARM's standard layout, 32768 Hz): this one 16 s, the one at +0x1000 about 20 min after the chip's start: normally fed by the firmware's main loop, which we replace
// Called from every waiting loop, so it must stay short. No interrupts: they are off, an interrupt in the middle would move the beacon
static void usb(void) {
  static u32 fed; if (CY - fed > US(500000)) { fed = CY;
    // writing the load value back starts the count again [C: the firmware does the same]. Every 0.5 s [G], anything well under 16 s will do
    u32 v = R(WDT); R(WDT) = v; v = R(WDT + 0x1000); R(WDT + 0x1000) = v; }     // unfed it resets the chip ~16 s after the takeover
  // DIEPCTL1 bit 31 (endpoint enabled) falls when the transfer is done
  if (g.inon && !(R(USB + 0x920) >> 31)) { g.inon = 0; g.ind++; }
  // status word: bit 27 last descriptor, bit 25 report when done, low bits the length. DIEPINT1 is cleared by writing it back; 0x84000000 = enable +
  // clear NAK. dsb: the descriptor must be in memory before the controller looks
  if (!g.inon && g.ind != g.inq) { const u32 i = g.ind % NIN; DI[0].buf = INB(i); DI[0].st = g.inlen[i] | 0x0a000000; R(USB + 0x928) = R(USB + 0x928); R(USB + 0x934) = (u32)DI; __asm__ volatile("dsb"); R(USB + 0x920) |= 0x84000000; g.inon = 1; }
  // buffer status 2 = done. 18432 = 36 x 512: bulk receive sizes must be a multiple of the packet size. "AVTX" and the length are checked because after
  // a restart of rx half a message may still be on the cable
  if (g.rxon && DO[0].st >> 30 == 2) { const u32 t = TX(g.rx % NTX), n = 18432 - (DO[0].st & 0xffff); g.rxon = 0; if (R(t + 0x100) == 0x58545641 && n >= 16 + R(t + 0x108) && R(t + 0x108) < 18000) g.rx++; else g.bad++; }
  // give the controller a new slot only while one is free: this is what paces rx, its write() waits until then
  if (!g.rxon && g.rx - g.tx < NTX - g.on) { DO[0].buf = TX(g.rx % NTX) + 0x100; DO[0].st = 18432 | 0x0a000000; R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0xb34) = (u32)DO; __asm__ volatile("dsb"); R(USB + 0xb20) |= 0x84000000; g.rxon = 1; }
}
static u32 want, have;                        // from the host with every beacon (second word of its header): gain entry | shift << 8 | power in dBm << 11 | 0x10000
static void beacon(void) {                    // called at least every 20 us
  // Status word bit 31 = sent [C]. If it never comes (3 ms; the packet takes 0.99 ms [M]) go on without it, or one lost packet would end the link
  if (g.on && (R(TX((g.tx - 1) % NTX) + 60) >> 31 || CY - g.kick > US(3000))) { g.last = R(TX((g.tx - 1) % NTX) + 60); g.on = 0; }
  // two packets in stock before the first goes out [G], so that a short delay on the host leaves no hole. The first one 3 ms later
  if (!g.armed) { if (g.rx - g.tx < 2) return; g.armed = 1; g.next = CY + US(3000); g.frac = 0; }
  // 25 us before its time the packet is prepared; hence "called at least every 20 us"
  if ((int)(g.next - CY) > (int)US(25)) return;
  g.d0 = CY - g.next;
  if (g.rx != g.tx && !g.on) {
    const u32 t = TX(g.tx % NTX), n = R(t + 0x108), rate = R(t + 0x10c); want = R(t + 0x104); u32 i; for (i = 0; i < 64; i++) R(t + 4 * i) = 0;
    // [C] magic words and offsets, from the firmware's send code; [M] sent this way, 0 of 9396 points were wrong. +4 on the length is the checksum the
    // chip adds itself
    R(t) = 0xcafebabe; R(t + 12) = t + 0x60; R(t + 24) = n + 4; R(t + 36) = t + 0x80; R(t + 0x60) = 0xcafefade; R(t + 0x68) = t + 0x110; R(t + 0x6c) = t + 0x110 + n - 1;
    // [C] rate table. The rate word comes from the host with each packet (0x20001287 = HT40, MCS 7, short guard)
    R(t + 0x80) = 0xbadcab1e; R(t + 0x84) = 2; R(t + 0x88) = 1; R(t + 0x90) = 0xffff0101; for (i = 0; i < 4; i++) R(t + 0x94 + 4 * i) = rate; { u32 p = want >> 11 & 15; for (i = 0; i < 4; i++) R(t + 0xa4 + 4 * i) = p * 0x101; }   // power in dBm (what the firmware writes there itself), 0 .. 15: 15 is what the chip maker allows for this kind of packet (MCS7, 5 GHz)
    // The address first, then the start bit at the exact cycle. [M] with start7.py's settings 90 % of the starts lie within 10 us
    R(0x403281a8) = t; __asm__ volatile("dsb"); while ((int)(CY - g.next) < 0) ;
    // 0x1000 in this register starts send queue 3 [C]
    g.d1 = CY - g.next; R(0x40328180) = 0x1000; g.kick = CY; g.d2 = g.kick - g.next; g.on = 1; g.tx++; g.sent++;
  // no packet from the host: let the slot pass at its time, so that the rhythm stays. After 100 empty ones (0.7 s) [G] start afresh
  } else { g.miss++; while ((int)(CY - g.next) < 0) ; if (g.rx == g.tx && g.miss > 100) g.armed = g.miss = 0; }
  // 1719133.2 cycles: one more in every fifth period
  g.next += PERIOD; if (++g.frac == 5) { g.frac = 0; g.next++; }
}
static void idle(u32 due) { while ((int)(CY - due) < 0) { usb(); beacon(); } }
static void gain(u32 a);
static void live(u32 s) {
  u32 t0, i, *z = (u32 *)&g, t; const u32 nm = s >> 8; s &= 7; __asm__ volatile("cpsid i"); for (i = 0; i < sizeof g / 4; i++) z[i] = 0;
  // Receive filter off: ordinary Wi-Fi packets would fill the buffers we use [C, M]. 0x8f: scrambler with the fixed seed 71 [M]. Our packet is
  // calculated for exactly that seed; with a random one the beacon inside it would be noise
  R(0x40320060) = 0; R(0x40330854) = 0x8f;
  // DAINTMSK = 0: the firmware must not hear about our transfers
  R(USB + 0x81c) = 0; t = CY;                                                       // take both data endpoints
  // Order as the controller wants it: global OUT NAK (DCTL bit 9), wait until it holds (GINTSTS bit 7), disable the endpoint, clear, NAK off (bit 10).
  // The time limits are guesses [G]
  R(USB + 0x804) |= 1 << 9; while (!(R(USB + 0x14) & 0x80) && CY - t < US(5000)) ;
  R(USB + 0xb20) |= 0x48000000; while ((R(USB + 0xb20) >> 31) && CY - t < US(10000)) ;
  R(USB + 0xb28) = R(USB + 0xb28); R(USB + 0x804) |= 1 << 10; while ((R(USB + 0x920) >> 31) && CY - t < US(20000)) ;
  // The recorder pauses while the chip transmits, so it is started anew after every beacon: NH halves from the end of the beacon on, the VTX's burst
  // lies about 0.3 .. 5.45 ms after it. Without beacons it simply records NH halves again and again.
  // keep the other bits of the source switch; samples straight after the ADC. [M] The receiver's own output looks more convenient but is altered: 0 of
  // 14 blocks readable
  R(0x4034202c) &= ~0x8fu; R(0x40342000) = 0x00f10010; (void)nm;
  u32 n = 0, lrx = 0, tr = CY, h, seq = 0, ph, wrap = 0, lt = 0, re = 0, spk = 0; u32 cnt[3] = {0, 0, 0};
  for (;;) {
    // 1 s [G]: long enough for a busy host, short enough for the driver (its buffers ran out within a minute [M])
    // No beacons from the host for 1 s (or none yet): the host program is gone. Be quiet: no recording, no data, nothing sent, until beacons come again.
    // (Data nobody reads would run into the normal driver and exhaust its buffers.)
    if (g.rx != lrx) { lrx = g.rx; tr = CY; }
    if (!g.rx || CY - tr > US(1000000)) {
      g.armed = 0; g.tx = g.rx; g.ind = g.inq - (g.inon ? 1 : 0); while (g.rx == lrx) usb(); lrx = g.rx; tr = CY; g.miss = 0; }
    // The recorder keeps every 4th value of 80 MS/s. One or two (depends on the chip reset) of the three places of the start against the 240 MHz clock give full-scale spikes (about 1 % of the
    // values); which ones changes with every chip reset. A place that was often bad (spikes +4, clean -1, limit 8) is avoided: start again.
    // The place read from the counter is wrong once in about 500 starts, so look: the burst comes some 300 us after the start, until then it is quiet. Spikes in the first 30 us: start again at once.
    // (The processor only sees the half when it is handed over; what the recorder writes meanwhile is lost, but that is still in the quiet part.)
    u32 look = 0; place:
    for (i = 0;; i++) {
      // 0x361: both halves belong to the recorder, 20 MS/s. t0 is read in the next instruction, so it lies a fixed time behind the first sample. The
      // counter wraps every 17.9 s and 2^32 = 1 mod 3, so the place shifts by one each time: wrap makes up for it
      R(0x40342004) = 0x361; t0 = CY; if (t0 < lt) wrap++; lt = t0; ph = (t0 % 3 + wrap) % 3;                // 2^32 = 1 mod 3
      // 20 tries [G]: better a doubtful recording than none
      if (i > 20) break;
      if (have >> 20 & 3) { if (ph + 1 == (have >> 20 & 3)) break; }               // the host has measured which place is best
      // limits 8, +4, -1 [G]. If all three places look bad, take any: [M] after some resets two of the three are
      else if (cnt[ph] < 8 || (cnt[0] >= 8) + (cnt[1] >= 8) + (cnt[2] >= 8) == 3) break;
      // The nops shift the next start by a length that is not a multiple of 3 cycles; the bounded loop is there because an unbounded one ended in an
      // endless loop and hung the board [M]
      re++; R(0x40342004) = 0x369; R(0x40342004) = 0; if (i % 3 == 1) __asm__ volatile("nop"); else if (i % 3 == 2) __asm__ volatile("nop\n nop\n nop\n nop\n nop"); else __asm__ volatile("nop\n nop\n nop"); { u32 j; for (j = 0; j < 12 && (CY + i) % 3; j++) if (j & 1) __asm__ volatile("nop"); }
    }
    // 2040 >> s: what pack() will clip at. 3 of 600 [G]: a spiky start has 25 in 1000 [M]
    if (look < 3) { const u32 *p = (const u32 *)0x100000; const int lim = 2040 >> s; u32 k = 0; idle(t0 + US(40)); R(0x40342004) = 0x261; for (i = 0; i < 600; i++) { const int v = (int)p[i] >> 20, w = (int)(p[i] << 16) >> 20; k += (u32)(v + lim) >= 2u * lim || (u32)(w + lim) >= 2u * lim; } R(0x40342004) = 0x361;
      if (k >= 3) { look++; spk++; R(0x40342004) |= 8; t = CY; while ((R(0x40342228) >> 31) && CY - t < US(100)) ; R(0x40342004) = 0; goto place; } }
    seq = g.sent + g.miss;      // now, not at the end: after a late start the next beacon goes out before the last half is done, and would be waited for in vain (a burst lost)
    for (h = 1; h <= NH; h++) {
      // 60 us behind [G]: a half was handed over late, rx sees the count
      t0 += HALF; if ((int)(CY - t0) > (int)US(60)) g.late++;
      idle(t0 + US(2));
      // the half just finished to the processor, the other one stays with the recorder. The 2 us are a margin for its last word [G]
      R(0x40342004) = h & 1 ? 0x261 : 0x161; t = CY; n++;
      // no free buffer: leave the half out, never wait. A late beacon would be worse than a hole
      if (g.inq - g.ind < NIN) {
        const u32 b = g.inq % NIN, *p = (const u32 *)(h & 1 ? 0x100000 : 0x110000); u32 *o = (u32 *)INB(b) + 128, *q = (u32 *)INB(b);
        // second half: here lies the burst, a spiky start shows best. Every 16th value is enough and costs little
        if (h == 2) { u32 k = 0; const int lim = 2040 >> s; for (i = 0; i < 16384; i += 16) { const int v = (int)p[i] >> 20; k += (u32)(v + lim) >= 2u * lim; } if (k >= 3) cnt[ph] = cnt[ph] > 8 ? 12 : cnt[ph] + 4; else if (cnt[ph]) cnt[ph]--; }
        // 512 samples a piece take about 17 us: that keeps the promise "beacon() at least every 20 us"
        for (i = 0; i < 16384; i += 512, o += 256) { pack(p + i, o, s); beacon(); usb(); }
        if (h < NH) R(0x40342004) = 0x361;      // done with it: both halves belong to the recorder until the next boundary. (Given back only 2 us after it, 40 samples were lost each time.)
        // "AVQ2". Header, 512 bytes so that the samples stay in whole USB packets: number, half | 15, start time, shift, last send time, sent, missed,
        // late, left out, last status, bad messages, stock ...
        q[0] = 0x32515641; q[1] = n; q[2] = 15 | h << 8; q[3] = t0; q[4] = s; q[5] = g.kick; q[6] = g.sent; q[7] = g.miss; q[8] = g.late; q[9] = g.drop; q[10] = g.last; q[11] = g.bad; q[12] = g.rx - g.tx;
        // ... longest pack, two timing errors of the send, gain in use, next send time, place + scores, restarts, spiky starts. rx.cpp reads 3 and 5 to
        // know where the burst lies; the rest is for looking for faults
        t = CY - t; if (t > g.pmax) g.pmax = t; q[13] = g.pmax; q[14] = g.d0; q[15] = g.d1; q[16] = have; q[17] = g.next; q[18] = ph | cnt[0] << 8 | cnt[1] << 16 | cnt[2] << 24; q[19] = re; q[20] = spk; g.inlen[b] = (u32)o - (u32)q; g.inq++;
      } else g.drop++;
    }
    // Only now stop the recorder: [M] it pauses for about 992 us while the chip sends, and without a new start afterwards 4 of 5 bursts were damaged
    while (g.armed && g.sent + g.miss == seq) { usb(); beacon(); }                  // the next beacon (normally already on its way) ...
    while (g.on) { usb(); beacon(); }                                               // ... and its end
    // +8 = stop, wait for "busy" to fall (100 us limit [G]), 0 = off: the firmware's own order [C]
    R(0x40342004) |= 8; t = CY; while ((R(0x40342228) >> 31) && CY - t < US(100)) ; R(0x40342004) = 0;
    // new gain: only here, with the recorder stopped (a message from outside in the middle of all this hung the chip)
    if (want != have && (want >> 16 & 15) == 1) { if ((want ^ have) & 0xff) gain(want & 0xff); s = want >> 8 & 7; R(0x40342000) = 0x00f10010 + (want >> 24 & 7) * 0x11000000; have = want; }
  }
}
// [M] the automatic gain jumps within a burst and spoils it. With the same entry everywhere it has nothing to choose.
// the same receive gain in all 48 places of the 5 GHz table (3 x 16 entries of 5 words, biggest table first in the firmware's list)
static void gain(u32 a) {
  // [C] 0x12491c is the firmware's own function for loading the table, 0x175ce4 its list of tables (+1: Thumb code). Entry = table in bits 4-5, place in
  // bits 0-3
  void (*const load)(int, int, int, const u32 *) = (void *)(0x12491c | 1); static u32 e[80]; u32 i; const u32 *p = (const u32 *)R(0x175ce4 + 4 * (a >> 4 & 3)) + 5 * (a & 15);
  for (i = 0; i < 80; i++) e[i] = p[i % 5]; load(0, 32, 16, e); load(0, 48, 16, e); load(0, 64, 16, e); for (i = 0; i < 5; i++) STAT[i] = e[i];
}
// must be the first thing in the file: chip.py points message 0x402 at 0x19f800. id, dest and src are what the firmware hands to every message handler;
// 60 and 61 are our own numbers
__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int dest, int src) { if (p[0] == 60) live(p[1]); if (p[0] == 61) gain(p[1]); return 0; }
