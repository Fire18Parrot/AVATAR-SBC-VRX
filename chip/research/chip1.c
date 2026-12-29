// Step 1 of the way to chip7.c, kept as a record: small experiments, each with a number. What came out is in docs/RESEARCH.md. Registers are explained
// in chip7.c, only what differs is here.
// runs inside the AIC8800D80, started by message 0x402 {command, argument}; receive only
typedef unsigned int u32; typedef unsigned short u16; typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define US R(0x40501010)          // free-running clock
// [C] addresses of the firmware's own functions: get a message, send it, wait
static u32 *(*const msg_alloc)(int, int, int, int) = (void *)(0x1563a8 | 1);
static void (*const msg_send)(void *) = (void *)(0x156434 | 1);
static void (*const delay_us)(u32) = (void *)(0x120a4c | 1);
#define OUT ((v32 *)0x1a0800)          // results, 64 words
static u32 run(u32 c, u32 a) {
  // 1: is the clock at 0x40501010 really in us? (Yes on average, but it moves in steps of 15 [M], found out later)
  if (c == 1) { u32 t = US; delay_us(a); return US - t; }
  // 2: how fast does the recorder's index run, and may the processor read meanwhile
  if (c == 2) {                         // a: bit 0 read the ring while it records
    u32 clk = R(0x40330800), mux = R(0x4034202c), t, i;
    R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40330800) = 0x10000002;
    R(0x40342004) = 0x361; t = US;
    for (i = 0; i < 16; i++) { while (US - t < i * 100) ; OUT[2 * i] = US - t; OUT[2 * i + 1] = R(0x40342228); if (a & 1) OUT[32 + i] = R(0x100000 + 4 * (i * 1500)); }
    // 100000 turns: only a way out if the recorder never stops
    R(0x40342004) = 0x369; for (i = 0; i < 100000 && R(0x40342228) >> 31; i++) ;
    a = R(0x40342228); R(0x40342004) = 0; R(0x40330800) = clk; R(0x40342000) = 0x10199; R(0x4034202c) = mux; return a;
  }
  if (c == 3) return US;
  // 4, 5: how fast is the processor, how fast is reading the ring? Decided whether packing on the chip is possible at all
  if (c == 4) { u32 t = US, i; for (i = 0; i < 100000; i++) __asm__ volatile("nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop"); return US - t; }
  if (c == 5) { u32 t = US, i, s = 0; for (i = 0; i < 32768; i += 8) { v32 *p = (v32 *)0x100000 + i; s += p[0] + p[1] + p[2] + p[3] + p[4] + p[5] + p[6] + p[7]; } OUT[0] = s; return US - t; }
  if (c == 6) {                         // a: value for the memory switch; who can use which half?
    u32 clk = R(0x40330800), mux = R(0x4034202c), t, i, n0 = 0, n1 = 0;
    // 0xa5a50000 + i: any pattern noise will hardly produce
    for (i = 0; i < 32768; i += 64) R(0x100000 + 4 * i) = 0xa5a50000 + i;
    R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40330800) = a;
    R(0x40342004) = 0x361; t = US; while (US - t < 2000) ;
    for (i = 0; i < 4; i++) { OUT[i] = R(0x100000 + 1024 * i); OUT[4 + i] = R(0x110000 + 1024 * i); }
    R(0x40342004) = 0x369; t = US; while (R(0x40342228) >> 31 && US - t < 3000) ;
    OUT[8] = R(0x40342228); R(0x40342004) = 0; R(0x40330800) = clk; R(0x40342000) = 0x10199; R(0x4034202c) = mux;
    for (i = 0; i < 16384; i += 64) { n0 += R(0x100000 + 4 * i) != 0xa5a50000 + i; n1 += R(0x110000 + 4 * i) != 0xa5a50000 + 16384 + i; }
    return n0 | n1 << 16;                // changed places, of 256 each
  }
  if (c == 7) {                         // a: start command; which half is recorded, which can be read meanwhile (different addresses)
    u32 mux = R(0x4034202c), clk = R(0x40330800), t, i, n0 = 0, n1 = 0;
    for (i = 0; i < 32768; i += 64) R(0x100000 + 4 * i) = 0xa5a50000 + i;
    R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40330800) = 0x10000002;
    R(0x40342004) = a; t = US; while (US - t < 2000) ;
    for (i = 0; i < 4; i++) { OUT[i] = R(0x100000 + 1024 * i); OUT[4 + i] = R(0x110000 + 1024 * i); }
    R(0x40342004) = a | 8; t = US; while (R(0x40342228) >> 31 && US - t < 3000) ;
    OUT[8] = R(0x40342228); R(0x40342004) = 0; R(0x40330800) = clk; R(0x40342000) = 0x10199; R(0x4034202c) = mux;
    for (i = 0; i < 16384; i += 64) { n0 += R(0x100000 + 4 * i) != 0xa5a50000 + i; n1 += R(0x110000 + 4 * i) != 0xa5a50000 + 16384 + i; }
    return n0 | n1 << 16;
  }
  if (c == 8) {                         // double buffer: swap the halves every 819.2 us, count new words in the free half
    u32 mux = R(0x4034202c), clk = R(0x40330800), t, i, k, n, q;
    R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40330800) = 0x10000002;
    R(0x40342004) = 0x361; t = US;
    // (US - t) * 5 against k * 4096: 16384 samples at 20 MS/s are 819.2 us = 4096 / 5. + 25 = 5 us of margin [G]. This showed that 0x261/0x161 hand over
    // half a ring each [M]
    for (k = 1; k <= 12; k++) {
      while ((US - t) * 5 < k * 4096 + 25) ;
      R(0x40342004) = k & 1 ? 0x261 : 0x161;          // k odd: lower half just filled -> free it
      q = k & 1 ? 0x100000 : 0x110000; n = 0;
      for (i = 64; i < 16384; i += 256) { n += R(q + 4 * i) != 0x5a5a5a5a; R(q + 4 * i) = 0x5a5a5a5a; }
      OUT[2 * k] = n; OUT[2 * k + 1] = R(0x40342228);
      while ((US - t) * 5 < k * 4096 + 3900) ;
    }
    R(0x40342004) = 0x369; t = US; while (R(0x40342228) >> 31 && US - t < 3000) ;
    OUT[0] = R(0x40342228); R(0x40342004) = 0; R(0x40330800) = clk; R(0x40342000) = 0x10199; R(0x4034202c) = mux; return 0;
  }
  // first gapless recording: [M] 427 us of 819 for packing, so there is time left for USB
  if (c == 10) {                        // copy a gapless recording of 8 halves, every 2nd... all words packed 32 -> 16 bits, to 0x1a8000 (4 halves = 128 KB)
    u32 mux = R(0x4034202c), t, k, w = 0; u32 *o = (u32 *)0x1a8000;
    R(0x4034202c) = mux & ~0x8fu; R(0x40342000) = 0x00f10010; R(0x40342004) = 0x361; t = US;
    for (k = 1; k <= 6; k++) {
      while ((US - t) * 5 < k * 4096 + 25) ;
      R(0x40342004) = k & 1 ? 0x261 : 0x161; const u32 b = US;
      const u32 *p = (u32 *)(k & 1 ? 0x100000 : 0x110000), *e = p + 16384;
      // the first two halves are left out: the gain control may still be moving [G]
      if (k > 2) for (; p < e; p += 8, o += 4) {
        u32 x0, x1, x2, x3, x4, x5, x6, x7;   // top 8 of 12 bits after times a (shift) : I in the high, Q in the low byte
        x0 = p[0]; x1 = p[1]; x2 = p[2]; x3 = p[3]; x4 = p[4]; x5 = p[5]; x6 = p[6]; x7 = p[7];
        #define PK(x, y) ((((x) >> 24) | ((x) & 0xff00)) | (((y) >> 24) << 16 | ((y) & 0xff00) << 16))
        o[0] = PK(x0, x1); o[1] = PK(x2, x3); o[2] = PK(x4, x5); o[3] = PK(x6, x7);
      }
      OUT[2 * k] = US - b; OUT[2 * k + 1] = b - t; w = US - t;
    }
    R(0x40342004) = 0x369; t = US; while (R(0x40342228) >> 31 && US - t < 3000) ;
    OUT[0] = R(0x40342228); R(0x40342004) = 0; R(0x40342000) = 0x10199; R(0x4034202c) = mux; return w;
  }
  return 0xdeadbeef;
}
__attribute__((section(".entry"))) int entry(int id, u32 *p, int dest, int src) {
  u32 *r = msg_alloc(0x403, src, dest, 8); r[0] = p[0]; r[1] = run(p[0], p[1]); msg_send(r); return 0;
}
