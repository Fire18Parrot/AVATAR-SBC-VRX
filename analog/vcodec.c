// vcodec enc [Mbit/s] | dec : the video engine for analog mode, started by ana when something is recorded or played. Built on the board (board libraries).
// enc: finished pictures on standard input ([u32 bytes][u32 time in us] + 720 x 480 or 576 NV12, as view gets them) -> [u32 bytes][u32 time] + H.265 picture, parameter sets before every key picture.
// dec: the other way round. Pictures of another size (Avatar recordings) are made to fit 720 x 480 at 4:3, with black bars.
// Labels as in docs/RESEARCH.md: [M] measured, [G] a guess. Names and structures come from the vendor's headers (libcedarc-dev 2.0.0).
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vdecoder.h>
#include <vencoder.h>
#include <veAdapter.h>
#include <memoryAdapter.h>
void *cdc_malloc(int n, const char *f, int l) { return malloc(n == 64 ? 0x6200 : n); }   // vendor bug, see view/view.c
static uint64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
// a line of the library's text in the stream would look like a damaged picture
static int out = 1;   // the vendor libraries print to standard output: the data goes to a copy of it, their text to standard error
static int rd(void *b, size_t n) { char *p = b; while (n) { const ssize_t k = read(0, p, n); if (k <= 0) return 0; p += k; n -= k; } return 1; }
static int wr(const void *b, size_t n) { const char *p = b; while (n) { const ssize_t k = write(out, p, n); if (k <= 0) return 0; p += k; n -= k; } return 1; }
static struct ScMemOpsS *mem;
// The engine can hang (view.c): end after 2 s, ana starts a new one.
// 2 s [G]: a picture takes 5 ms
static volatile uint64_t busy; static void *dog(void *x) { for (;;) { usleep(100000); const uint64_t b = busy; if (b && us() - b > 2000000) { fputs("vcodec: THE VIDEO ENGINE HANGS, ending\n", stderr); _exit(3); } } return NULL; }
static int enc(int mbit) { uint32_t h[2]; if (!rd(h, 8)) return 0; const uint32_t size = h[0]; const int H = size / 1080; if (H != 480 && H != 576) return 1;
  VideoEncoder *E = VideoEncCreate(VENC_CODEC_H265); if (!E) { fputs("vcodec: no encoder\n", stderr); return 1; } const int fps = H == 480 ? 60 : 50;
  // one key picture a second: jumping in the player lands on them, and a damaged file recovers after one second. Quality limits 10 .. 45, start 28: [G]
  // constant bitrate, as far as this encoder keeps it; 8 Mbit/s from main(): [G], generous for 720 x 480
  VencH265Param p; memset(&p, 0, sizeof p); p.idr_period = p.nIntraPeriod = p.nGopSize = fps; p.sProfileLevel.nProfile = VENC_H265ProfileMain; p.sProfileLevel.nLevel = VENC_H265Level31; p.sQPRange.nMinqp = p.sQPRange.nMinPqp = 10; p.sQPRange.nMaxqp = p.sQPRange.nMaxPqp = 45; p.sQPRange.nQpInit = p.nQPInit = 28; p.nFramerate = p.nSrcFramerate = fps; p.nBitrate = mbit * 1000000; p.sRcParam.eRcMode = AW_CBR; p.sGopParam.eGopMode = AW_NORMALP;
  VideoEncSetParameter(E, VENC_IndexParamH265Param, &p); { int v = 4 << 20; VideoEncSetParameter(E, VENC_IndexParamSetVbvSize, &v); }
  // pixels are not square: 8:9 for NTSC and 16:15 for PAL make 720 wide pictures 4:3
  { VencH264AspectRatio a = {EXTENDED_SAR, H == 480 ? 8 : 16, H == 480 ? 9 : 15}; if (VideoEncSetParameter(E, VENC_IndexParamVUIAspectRatio, &a)) fputs("vcodec: aspect ratio refused\n", stderr); }
  VencBaseConfig b; memset(&b, 0, sizeof b); b.nInputWidth = b.nDstWidth = 720; b.nInputHeight = b.nDstHeight = H; b.nStride = 720; b.eInputFormat = VENC_PIXEL_YUV420SP; b.memops = mem;
  if (VideoEncInit(E, &b)) { fputs("vcodec: encoder does not start\n", stderr); return 1; }
  // 3 buffers: one being filled, one in the engine, one spare [G]
  VencAllocateBufferParam ab; memset(&ab, 0, sizeof ab); ab.nBufferNum = 3; ab.nSizeY = 720 * H; ab.nSizeC = 360 * H; if (AllocInputBuffer(E, &ab)) { fputs("vcodec: no picture memory\n", stderr); return 1; }
  static uint8_t hd[4096]; uint32_t hn = 0; long n = 0, bad = 0; double work = 0; uint64_t bytes = 0;
  do { VencInputBuffer in; memset(&in, 0, sizeof in); if (h[0] != size) break; if (GetOneAllocInputBuffer(E, &in)) { fputs("vcodec: no free picture\n", stderr); return 1; } if (!rd(in.pAddrVirY, 720 * H) || !rd(in.pAddrVirC, 360 * H)) break;
    // 30 failures in a row = half a second
    const uint64_t t0 = us(); FlushCacheAllocInputBuffer(E, &in); in.nPts = h[1]; in.nWidth = 720; in.nHeight = H; AddOneInputBuffer(E, &in); busy = t0; const int r = VideoEncodeOneFrame(E); busy = 0; AlreadyUsedInputBuffer(E, &in); ReturnOneAllocInputBuffer(E, &in); if (r != VENC_RESULT_OK) { if (++bad > 30) { fprintf(stderr, "vcodec: encoding fails (%d)\n", r); return 1; } continue; } bad = 0;
    if (!hn) { VencHeaderData d; memset(&d, 0, sizeof d); if (!VideoEncGetParameter(E, VENC_IndexParamH265Header, &d) && d.nLength <= sizeof hd) memcpy(hd, d.pBuffer, hn = d.nLength); }
    // type 16 .. 21 = key pictures in H.265. A file must be readable from every one of them, so the parameter sets go in front of each
    VencOutputBuffer o; memset(&o, 0, sizeof o); while (ValidBitstreamFrameNum(E) > 0 && !GetOneBitstreamFrame(E, &o)) { const uint8_t *q = o.pData0; int k = 0; while (k < 8 && !q[k]) k++; const int type = q[k + 1] >> 1 & 63, key = type >= 16 && type <= 21; const uint32_t hh[2] = {o.nSize0 + o.nSize1 + (key ? hn : 0), (uint32_t)in.nPts}; bytes += hh[0];
      const int ok = wr(hh, 8) && (!key || wr(hd, hn)) && wr(o.pData0, o.nSize0) && (!o.nSize1 || wr(o.pData1, o.nSize1)); FreeOneBitStreamFrame(E, &o); if (!ok) goto end; } work += us() - t0; n++; } while (rd(h, 8));
end: fprintf(stderr, "vcodec: %ld pictures, %.2f ms each, %.1f Mbit/s\n", n, n ? work / 1e3 / n : 0., n ? bytes * 8. * fps / n / 1e6 : 0.); ReleaseAllocInputBuffer(E); VideoEncUnInit(E); VideoEncDestroy(E); return 0; }
// ---- decoder
static uint8_t pic[720 * 576 * 3 / 2];
static int give(const VideoPicture *p) { const int st = p->nLineStride; int w = p->nRightOffset - p->nLeftOffset, h = p->nBottomOffset - p->nTopOffset; if (w < 16 || h < 16) { w = p->nWidth; h = p->nHeight; } CdcMemFlushCache(mem, p->pData0, st * p->nHeight); CdcMemFlushCache(mem, p->pData1, st * p->nHeight / 2); const uint8_t *y = (uint8_t *)p->pData0, *c = (uint8_t *)p->pData1; int H = 480;
  if (w == 720 && (h == 480 || h == 576)) { H = h; for (int i = 0; i < H; i++) memcpy(pic + i * 720, y + i * st, 720); for (int i = 0; i < H / 2; i++) memcpy(pic + (H + i) * 720, c + i * st, 720); }
  // Avatar recordings are 16:9: they get black bars. Pixels of the target are 4:3 / (720 x 480) in shape, hence the factor 480 x 4 / 3
  else { int nh = 480 * 4 * h / (3 * w); if (nh > 480) nh = 480; nh &= ~3; const int top = (480 - nh) / 2 & ~1; memset(pic, 16, 720 * 480); memset(pic + 720 * 480, 128, 720 * 240); static int xa[720], xc[360]; for (int i = 0; i < 720; i++) xa[i] = i * w / 720; for (int i = 0; i < 360; i++) xc[i] = (i * w / 720) * 2;
    // average of 2 x 2 source values per target value: cheap, and enough for a look at a recording on a small screen
    for (int i = 0; i < nh; i++) { const uint8_t *a = y + i * h / nh * st, *b = i * h / nh + 1 < h ? a + st : a; uint8_t *o = pic + (top + i) * 720; for (int k = 0; k < 720; k++) o[k] = (a[xa[k]] + a[xa[k] + 1] + b[xa[k]] + b[xa[k] + 1] + 2) >> 2; }
    for (int i = 0; i < nh / 2; i++) { const uint8_t *a = c + i * h / nh * st; uint8_t *o = pic + (480 + top / 2 + i) * 720; for (int k = 0; k < 360; k++) { o[2 * k] = a[xc[k]]; o[2 * k + 1] = a[xc[k] + 1]; } } }
  const uint32_t hd[2] = {(uint32_t)H * 1080, (uint32_t)p->nPts}; return wr(hd, 8) && wr(pic, hd[0]); }
static int dec(void) { static uint8_t buf[(2 << 20) + 16]; uint32_t h[2]; { void *l = dlopen("libawh265.so", RTLD_NOW); void (*pi)(void) = l ? (void (*)(void))dlsym(l, "CedarPluginVDInit") : NULL; if (!pi) { fputs("vcodec: no H.265 plug-in\n", stderr); return 1; } pi(); }
  // 1280 x 720 and 100 pictures/s are only the start values: the library reads the real ones from the stream
  VideoDecoder *D = CreateVideoDecoder(); if (!D) return 1; VideoStreamInfo si; memset(&si, 0, sizeof si); si.eCodecFormat = VIDEO_CODEC_FORMAT_H265; si.nWidth = 1280; si.nHeight = 720; si.nFrameRate = 100000; si.bIsFramePackage = 1;
  // see view/view.c for these settings; fewer display buffers, because give() copies the picture at once
  VConfig vc; memset(&vc, 0, sizeof vc); vc.eOutputPixelFormat = PIXEL_FORMAT_NV12; vc.bNoBFrames = 1; vc.bDispErrorFrame = 1; vc.nVbvBufferSize = 4 << 20; vc.memops = mem; vc.nDisplayHoldingFrameBufferNum = 2; vc.nDecodeSmoothFrameBufferNum = 1; vc.nAlignStride = 32; if (InitializeVideoDecoder(D, &si, &vc)) { fputs("vcodec: decoder does not start\n", stderr); return 1; }
  // [M] the engine gives a picture out only when the next one begins: an "access unit delimiter" behind each says so at once (view/view.c)
  long in = 0, n = 0, bad = 0; double work = 0; int ok = 1; while (ok && rd(h, 8) && h[0] <= sizeof buf - 16 && rd(buf, h[0])) { char *b1, *b2; int n1, n2, len = h[0], got = 0; const uint64_t t0 = us(); in++; static const unsigned char AUD[7] = {0, 0, 0, 1, 0x46, 1, 0x50}; memcpy(buf + len, AUD, 7); len += 7;
    if (RequestVideoStreamBuffer(D, len, &b1, &n1, &b2, &n2, 0) || n1 + n2 < len) continue; const int k = len < n1 ? len : n1; memcpy(b1, buf, k); if (len > k) memcpy(b2, buf + k, len - k); VideoStreamDataInfo di; memset(&di, 0, sizeof di); di.pData = b1; di.nLength = len; di.nPts = h[1]; di.bIsFirstPart = di.bIsLastPart = di.bValid = 1; SubmitVideoStreamData(D, &di, 0);
    for (int q = 0; q < 80 && ok; q++) { if (q) usleep(100); busy = us(); const int r = DecodeVideoStream(D, 0, 0, 0, 0); busy = 0; if (r == VDECODE_RESULT_RESOLUTION_CHANGE) ReopenVideoEngine(D, &vc, &si); VideoPicture *p; while ((p = RequestPicture(D, 0))) { got |= (uint32_t)p->nPts == h[1]; n++; bad += p->bFrameErrorFlag != 0; ok = ok && give(p); ReturnPicture(D, p); }
      // 12 ms: view.c waits 9; nobody watches live here
      if (r < 0 || (r == VDECODE_RESULT_NO_BITSTREAM && (got || us() - t0 > 12000))) break; if (r == VDECODE_RESULT_NO_FRAME_BUFFER) usleep(1000); } work += us() - t0; }
  fprintf(stderr, "vcodec: %ld in, %ld pictures out, %ld damaged, %.2f ms each\n", in, n, bad, in ? work / 1e3 / in : 0.); DestroyVideoDecoder(D); return 0; }
// INT and TERM ignored: the end of the input is the only end, so that the memory is given back
int main(int c, char **v) { signal(SIGPIPE, SIG_IGN); signal(SIGINT, SIG_IGN); signal(SIGTERM, SIG_IGN); /* ends when its input ends: the driver keeps the memory of a program that is killed */ out = dup(1); dup2(2, 1); mem = MemAdapterGetOpsS(); if (!mem || CdcMemOpen(mem) < 0) { fputs("vcodec: no video memory\n", stderr); return 1; } pthread_t t; pthread_create(&t, NULL, dog, NULL);
  const int r = c > 1 && !strcmp(v[1], "dec") ? dec() : enc(c > 2 ? atoi(v[2]) : 8); CdcMemClose(mem); return r; }
