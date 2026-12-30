// view [seconds between reports] : complete H.265 pictures on standard input ([u32 bytes][u32 birth time in us, CLOCK_MONOTONIC] + data) -> video engine -> HDMI.
// Always shows the newest picture. Without a monitor it only decodes and counts; a monitor may be connected later. DUMP=file writes the last picture (NV12) at the end.
// A program of its own and not a part of rx: the vendor's libraries are shared ones and rx is static, and [M] a hang of the video engine can only be
// cured with the program that uses it gone.
// Labels as in docs/RESEARCH.md: [M] measured on one board, [C] read from code (here the vendor's libraries), [G] a guess.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/ioctl.h>
#include <vdecoder.h>
#include <memoryAdapter.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
// VENDOR BUG (libcedarc-dev 2.0.0): libfbm allocates 64 bytes for a picture's pMetaData, libawh265 clears 0x6118 bytes there. This cdc_malloc is found before the library's own.
// [M] without this: random wrong slices and crashes. 64 is the request to be recognised by, 0x6200 is 0x6118 rounded up; other requests of 64 bytes only
// get more than they need
void *cdc_malloc(int n, const char *f, int l) { return malloc(n == 64 ? 0x6200 : n); }
static uint64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000ull + t.tv_nsec / 1000; }
static VideoDecoder *D; static struct ScMemOpsS *mem;
// ---- screen
// 16667 us = 60 Hz until the real mode is known; 40 frame buffers: far more than the decoder ever has pictures [G]
static int kfd = -1; static uint32_t conn, conn_type, crtc, plane, W, Hh; static int hz; static double period = 16667;   /* us between two pictures of the screen */ static struct { int id; uint32_t fb; } fbs[40]; static int nfb;
// By hand with DRM and not through a desktop or GStreamer: one plane that scales by itself, and nothing that queues pictures
static int screen(void) { // finds a connected monitor and switches it on
  // card0: [M] the display driver on this board. Universal planes: or the driver hides the plane we need
  if (kfd < 0) { kfd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC); if (kfd < 0) return 0; drmSetClientCap(kfd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1); drmSetMaster(kfd); }
  drmModeRes *r = drmModeGetResources(kfd); if (!r) return 0; int ok = 0;
  for (int i = 0; i < r->count_connectors && !ok; i++) { drmModeConnector *c = drmModeGetConnector(kfd, r->connectors[i]); if (!c) continue;
    if (c->connection == DRM_MODE_CONNECTED && c->count_modes && c->connector_type != DRM_MODE_CONNECTOR_WRITEBACK) {
      // pictures per second first: each refresh is a chance to show a newer picture, and the video has only 720 lines. Not over 1920 x 1080: the menu
      // has to be drawn in that size by the processor
      int b = 0; for (int k = 0; k < c->count_modes; k++) { drmModeModeInfo *m = &c->modes[k], *o = &c->modes[b]; // most pictures per second up to 1920x1080, then the biggest
        if (m->flags & DRM_MODE_FLAG_INTERLACE || m->hdisplay > 1920) continue; const int bad = o->hdisplay > 1920; if (bad || (m->hdisplay >= 1280 && (m->vrefresh > o->vrefresh + 1 || (m->vrefresh >= o->vrefresh - 1 && m->hdisplay > o->hdisplay)))) b = k; }
      drmModeModeInfo m = c->modes[b]; uint32_t mask = 0; for (int k = 0; k < c->count_encoders; k++) { drmModeEncoder *e = drmModeGetEncoder(kfd, c->encoders[k]); if (e) { mask |= e->possible_crtcs; drmModeFreeEncoder(e); } }
      // a plane needs a running output, and that needs a picture: a black one, never touched again
      for (int k = 0; k < r->count_crtcs && !ok; k++) if (mask & 1u << k) { struct drm_mode_create_dumb d = {.width = m.hdisplay, .height = m.vdisplay, .bpp = 32}; uint32_t fb = 0, id = c->connector_id; // black background
        if (drmIoctl(kfd, DRM_IOCTL_MODE_CREATE_DUMB, &d)) { printf("view: no background: %s\n", strerror(errno)); break; }
        if (drmModeAddFB(kfd, m.hdisplay, m.vdisplay, 24, 32, d.pitch, d.handle, &fb) || drmModeSetCrtc(kfd, r->crtcs[k], fb, 0, 0, &id, 1, &m)) { printf("view: output does not switch on: %s\n", strerror(errno)); continue; }
        // from the mode's own numbers and not from "60": 59.94 against 60 would walk through the whole refresh every 17 s, and painter() counts on it
        crtc = r->crtcs[k]; conn = id; conn_type = c->connector_type; W = m.hdisplay; Hh = m.vdisplay; hz = m.vrefresh; if (m.clock) period = 1e3 * m.htotal * m.vtotal / m.clock;
        drmModeRes *q = r; drmModePlaneRes *p = drmModeGetPlaneResources(kfd); for (uint32_t j = 0; p && j < p->count_planes && !ok; j++) { drmModePlane *a = drmModeGetPlane(kfd, p->planes[j]); if (!a) continue;
          // the lowest free plane that takes NV12: the menu needs planes above it
          if (a->possible_crtcs & 1u << k && !a->fb_id) for (uint32_t f = 0; f < a->count_formats; f++) if (a->formats[f] == DRM_FORMAT_NV12) { plane = a->plane_id; ok = 1; break; } drmModeFreePlane(a); }
        (void)q; if (p) drmModeFreePlaneResources(p); printf("view: screen %dx%d, %d Hz, crtc %u plane %u%s\n", W, Hh, hz, crtc, plane, ok ? "" : ": NO PLANE FOR NV12"); fflush(stdout); } }
    drmModeFreeConnector(c); }
  drmModeFreeResources(r); return ok; }
#include "ui.h"
// [M] playing a 720 x 480 recording in Avatar mode and going back works with this
static int show(VideoPicture *p) { uint32_t fb = 0; static int lw, lh; if (p->nWidth != lw || p->nHeight != lh) { for (int i = 0; i < nfb; i++) drmModeRmFB(kfd, fbs[i].fb); nfb = 0; lw = p->nWidth; lh = p->nHeight; }   /* new size: new picture memory */
  for (int i = 0; i < nfb; i++) if (fbs[i].id == p->nBufFd) fb = fbs[i].fb;
  if (!fb) { uint32_t h = 0; if (drmPrimeFDToHandle(kfd, p->nBufFd, &h)) { printf("view: picture memory not accepted: %s\n", strerror(errno)); return -1; }
    const uint32_t hs[4] = {h, h}, st[4] = {p->nLineStride, p->nLineStride}, of[4] = {0, (uint32_t)(p->pData1 - p->pData0)}; if (drmModeAddFB2(kfd, p->nWidth, p->nHeight, DRM_FORMAT_NV12, hs, st, of, &fb, 0)) { printf("view: no frame buffer: %s\n", strerror(errno)); return -1; }
    // a frame buffer is made once per picture memory, not once per picture
    if (nfb < 40) { fbs[nfb].id = p->nBufFd; fbs[nfb++].fb = fb; } }
  // 1280 x 720 of 1280 x 736: the last 16 lines are padding of the video engine [M]. In 4:3 the camera's picture is the middle 960
  // & ~1: NV12 has one colour value for 2 x 2 pixels
  const int sd = p->nWidth < 1000, vh = sd ? p->nHeight < 540 ? 480 : 576 : 720; const uint32_t vw = sd ? 720 : 1280, sw = sd || !conf.aspect ? vw : 960; uint32_t h = Hh * conf.scale / 100, w = sd ? h * 4 / 3 : h * sw / 720;   /* sd: a recording of analog video */ if (w > W) { h = h * W / w; w = W; } w &= ~1u; h &= ~1u; // 4:3: the middle of the picture
  if (drmModeSetPlane(kfd, plane, crtc, fb, 0, (W - w) / 2, (Hh - h) / 2, w, h, (vw - sw) / 2 << 16, 0, sw << 16, vh << 16)) { printf("view: plane: %s\n", strerror(errno)); return -1; } return 0; }
// ---- newest picture to the screen, in its own thread
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static VideoPicture *newest; static int done; static long shown, over, sdel, sbad;
// drmModeSetPlane returns when the screen has taken the picture over, at the start of a refresh. Taking the next one at once would let it lie for a whole refresh: sleep, and take the newest one just before the next refresh.
// 4.5 ms: [M] later and refreshes are missed, earlier and the pictures get older. Of the 51 ms from burst to screen, this and the delimiter in main()
// took away half
static long late_n; static double margin = 4500;   /* us before the refresh; a missed one is seen by its double time */
static void *painter(void *x) { VideoPicture *cur = NULL, *old = NULL; int on = 0; uint64_t tick = 0; if (getenv("MARGIN")) margin = atof(getenv("MARGIN"));
  // 50000: a tick from before a pause says nothing, do not sleep for it
  for (;;) { if (on && tick) { const double go = tick + period - margin, now = us(); if (go > now && go - now < 50000) usleep((useconds_t)(go - now)); }
    pthread_mutex_lock(&mu); while (!newest && !done) pthread_cond_wait(&cv, &mu); VideoPicture *p = newest; newest = NULL; const int e = done; pthread_mutex_unlock(&mu); if (!p) { if (e) break; continue; }
    on = ui_ready; // the menu thread switches the screen on
    // .6 of a refresh late = one was missed
    if (on) { const uint64_t a = us(); const int sb = show(p); tick = us(); if (tick - a > margin + period * .6) late_n++; if (sb) { sbad++; c_scr++; } else { const long e = (uint32_t)((uint32_t)tick - (uint32_t)p->nPts); shown++; sdel += e; c_shown++; c_del += e; } }
    // the picture before the last goes back to the decoder: the last one is still on the screen while drmModeSetPlane changes over
    pthread_mutex_lock(&mu); if (old) ReturnPicture(D, old); pthread_mutex_unlock(&mu); old = cur; cur = p; }
  // DUMP: to compare the engine's picture with FFmpeg's
  const char *f = getenv("DUMP"); if (f && cur) { FILE *o = fopen(f, "wb"); if (o) { CdcMemFlushCache(mem, cur->pData0, cur->nLineStride * cur->nHeight * 3 / 2); fwrite(cur->pData0, 1, cur->nLineStride * cur->nHeight, o); fwrite(cur->pData1, 1, cur->nLineStride * cur->nHeight / 2, o); fclose(o); } }
  if (on) drmModeSetPlane(kfd, plane, crtc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); for (int i = 0; i < nfb; i++) drmModeRmFB(kfd, fbs[i].fb); if (old) ReturnPicture(D, old); if (cur) ReturnPicture(D, cur);
  return NULL; }
// The video engine can hang on damaged video: every slice then takes 2 s and nothing helps but reloading its driver, with this program gone. rx does that when the pipe breaks.
static volatile uint64_t busy;
// The last pictures as they came in, to find out what the engine did not like: written to /dev/shm (memory, gone after a restart), at most 6 files.
// 3 MB [G]: about a second of video, several key pictures. This buffer is how the cause of the hangs was found: [M] the same bytes hung the engine again
// every time
#define PAST (3 << 20)
static unsigned char past[PAST]; static volatile size_t pastn; static void past_add(const unsigned char *b, int n) { size_t p = pastn; if (n > PAST) return; for (int k = 0; k < n;) { size_t at = (p + k) % PAST, m = PAST - at; if (m > (size_t)(n - k)) m = n - k; memcpy(past + at, b + k, m); k += m; } pastn = p + n; }
static void past_save(const char *why) { char p[64]; for (int i = 0; i < 6; i++) { snprintf(p, sizeof p, "/dev/shm/bad_%d_%s.h265", i, why); char q[64]; snprintf(q, sizeof q, "/dev/shm/bad_%d", i); const int f = open(q, O_WRONLY | O_CREAT | O_EXCL, 0600); if (f < 0) continue; close(f); FILE *o = fopen(p, "wb"); if (!o) return; const size_t e = pastn, n = e < PAST ? e : PAST, s = (e - n) % PAST; fwrite(past + s, 1, n < PAST - s ? n : PAST - s, o); if (n > PAST - s) fwrite(past, 1, n - (PAST - s), o); fclose(o); printf("view: last %zu bytes of video in %s\n", n, p); return; } }
// 1.2 s: a slice that hangs takes 2 s until the driver gives up, a normal picture 2 ms [M]
static void *dog(void *x) { for (;;) { usleep(100000); const uint64_t b = busy; if (b && us() - b > 1200000) { printf("view: THE VIDEO ENGINE HANGS, ending\n"); past_save("hang"); fflush(stdout); _exit(3); } } return NULL; }
static volatile sig_atomic_t quit; static void term(int x) { quit = 1; }
static int rd(void *b, size_t n) { char *p = b; while (n) { ssize_t k = quit ? 0 : read(0, p, n); if (k <= 0) return 0; p += k; n -= k; } return 1; }
// ---- analog mode (ANALOG=1): finished pictures on standard input, [u32 bytes][u32 time in us] + 720 x 480 or 576 NV12, always shown 4:3. The newest one, just before the refresh, as above.
// Three buffers: one being written, one waiting, one on its way to the screen, so nobody ever waits
static uint8_t *rawb[3]; static int rawn[3], raw_new = -1, raw_busy = -1; static uint32_t raw_t[3];
static void *raw_painter(void *x) { struct { uint32_t fb, st; uint8_t *p; } b[3]; memset(b, 0, sizeof b); int k = 0; uint64_t tick = 0;
  for (;;) { if (tick) { const double go = tick + period - margin, now = us(); if (go > now && go - now < 50000) usleep((useconds_t)(go - now)); }
    pthread_mutex_lock(&mu); while (raw_new < 0 && !done) pthread_cond_wait(&cv, &mu); const int i = raw_new; raw_new = -1; raw_busy = i; pthread_mutex_unlock(&mu); if (i < 0) break; if (!ui_ready) { tick = 0; continue; }
    // 8 bits per pixel and 1.5 times the height: that is how NV12 looks to a driver that only knows plain pictures. 768: 720 rounded up to what the
    // display hardware likes [G]
    if (!b[0].fb) for (int j = 0; j < 3; j++) { struct drm_mode_create_dumb d = {.width = 768, .height = 576 * 3 / 2, .bpp = 8}; struct drm_mode_map_dumb m = {0}; if (drmIoctl(kfd, DRM_IOCTL_MODE_CREATE_DUMB, &d)) { puts("view: no picture memory"); return NULL; } m.handle = d.handle; drmIoctl(kfd, DRM_IOCTL_MODE_MAP_DUMB, &m); b[j].p = mmap(0, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, kfd, m.offset); b[j].st = d.pitch;
        const uint32_t h[4] = {d.handle, d.handle}, s[4] = {d.pitch, d.pitch}, o[4] = {0, d.pitch * 576}; if (b[j].p == MAP_FAILED || drmModeAddFB2(kfd, 720, 576, DRM_FORMAT_NV12, h, s, o, &b[j].fb, 0)) { printf("view: no analog frame buffer: %s\n", strerror(errno)); return NULL; } }
    // 1080 = 720 x 1.5, so this is the number of lines
    const int n = rawn[i] / 1080; for (int y = 0; y < n; y++) memcpy(b[k].p + (size_t)y * b[k].st, rawb[i] + y * 720, 720); for (int y = 0; y < n / 2; y++) memcpy(b[k].p + (size_t)(576 + y) * b[k].st, rawb[i] + (n + y) * 720, 720);
    uint32_t h = Hh * conf.scale / 100, w = h * 4 / 3; if (w > W) { h = h * W / w; w = W; } w &= ~1u; h &= ~1u; if (drmModeSetPlane(kfd, plane, crtc, b[k].fb, 0, (W - w) / 2, (Hh - h) / 2, w, h, 0, 0, 720 << 16, (uint32_t)n << 16)) { sbad++; c_scr++; } else { c_shown++; shown++; tick = us(); const long e = (uint32_t)((uint32_t)tick - raw_t[i]); c_del += e; sdel += e; } k = (k + 1) % 3; }
  if (ui_ready) drmModeSetPlane(kfd, plane, crtc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); return NULL; }
static int raw_main(int rep) { pthread_t t, ut; uint32_t h[2]; long in = 0; uint64_t next = us() + rep * 1000000ull; if (getenv("MARGIN")) margin = atof(getenv("MARGIN")); for (int i = 0; i < 3; i++) rawb[i] = malloc(720 * 576 * 3 / 2); pthread_create(&ut, NULL, ui_thread, NULL); pthread_create(&t, NULL, raw_painter, NULL);
  // 518400 and 622080 = 720 x 480 and 720 x 576 in NV12; anything else means that the two programs do not fit together
  while (rd(h, 8) && (h[0] == 518400 || h[0] == 622080)) { int i; pthread_mutex_lock(&mu); for (i = 0; i < 2 && (i == raw_new || i == raw_busy); i++) ; pthread_mutex_unlock(&mu); if (!rd(rawb[i], h[0])) break; in++; c_in++; c_pics++; { const int32_t e_ = (int32_t)((uint32_t)us() - h[1]); c_ddel += e_ > 0 ? e_ : 0; }
    pthread_mutex_lock(&mu); if (raw_new >= 0) { c_over++; over++; } rawn[i] = (int)h[0]; raw_t[i] = h[1]; raw_new = i; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu);
    if (us() > next) { printf("view: analog, %ld pictures/%ds, shown %ld, skipped %ld, screen errors %ld, %.1f ms to the screen\n", in, rep, shown, over, sbad, shown ? sdel / 1e3 / shown : 0.); in = shown = over = sbad = sdel = 0; next += rep * 1000000ull; } }
  pthread_mutex_lock(&mu); done = 1; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu); pthread_join(t, NULL); ui_end = 1; pthread_join(ut, NULL); return 0; }
int main(int c, char **v) { setvbuf(stdout, NULL, _IOLBF, 0); if (getenv("ANALOG")) { analog = 1; struct sigaction a; memset(&a, 0, sizeof a); a.sa_handler = term; sigaction(SIGTERM, &a, 0); sigaction(SIGINT, &a, 0); ui_map(); return raw_main(c > 1 ? atoi(v[1]) : 5); } const int rep = c > 1 ? atoi(v[1]) : 5; static unsigned char buf[(2 << 20) + 16];
  // only the H.265 decoder, by hand: tested this way [M]
  { void *h = dlopen("libawh265.so", RTLD_NOW); void (*pi)(void) = h ? (void (*)(void))dlsym(h, "CedarPluginVDInit") : NULL; if (!pi) { printf("view: no H.265 plug-in: %s\n", dlerror()); return 1; } pi(); } // not AddVDPlugin
  mem = MemAdapterGetOpsS(); if (!mem || CdcMemOpen(mem) < 0 || !(D = CreateVideoDecoder())) { puts("view: no decoder"); return 1; }
  // start values, the stream brings its own. nFrameRate counts in thousandths
  VideoStreamInfo si; memset(&si, 0, sizeof si); si.eCodecFormat = VIDEO_CODEC_FORMAT_H265; si.nWidth = 1280; si.nHeight = 720; si.nFrameRate = 100000; si.bIsFramePackage = 1;
  // [M] this set works. bDispErrorFrame: a damaged picture is better than a frozen one while flying. 4 pictures may lie with the display: newest,
  // current, the one before, one spare. 1 "smooth" picture: more would be delay
  VConfig vc; memset(&vc, 0, sizeof vc); vc.eOutputPixelFormat = PIXEL_FORMAT_NV12; vc.bNoBFrames = 1; vc.bDispErrorFrame = 1; vc.nVbvBufferSize = 4 << 20; vc.memops = mem; vc.nDisplayHoldingFrameBufferNum = 4; vc.nDecodeSmoothFrameBufferNum = 1; vc.nAlignStride = 32;
  if (InitializeVideoDecoder(D, &si, &vc)) { puts("view: decoder does not start"); return 1; }
  // without SA_RESTART read() ends at a signal, and the program can give the video memory back: [M] 17 MB stay lost otherwise
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = term; sigaction(SIGTERM, &sa, 0); sigaction(SIGINT, &sa, 0); // no SA_RESTART: read() returns
  ui_map(); pthread_t t, ut, wd; pthread_create(&wd, NULL, dog, NULL); pthread_create(&ut, NULL, ui_thread, NULL); pthread_create(&t, NULL, painter, NULL); uint32_t h[2]; long in = 0, pics = 0, bad = 0, full = 0, ddel = 0, dec = 0, tin = 0, tpics = 0; uint64_t next = us() + rep * 1000000ull;
  while (rd(h, 8) && h[0] <= sizeof buf - 16 && rd(buf, h[0])) { char *b1, *b2; int n1, n2; int len = h[0]; const uint64_t t0 = us(); in++; c_in++; past_add(buf, len);
    // The engine takes a picture for complete when the next one begins. An access unit delimiter says so at once: without it every picture comes one later.
    // [M] 18.4 -> 3.0 ms together with asking again below. 46 01 = NAL type 35 (access unit delimiter), 50 = any kind of picture. Every 16th picture at
    // most: saving 3 MB takes time
    static const unsigned char AUD[7] = {0, 0, 0, 1, 0x46, 1, 0x50}; memcpy(buf + len, AUD, 7); len += 7; int got = 0; static long badwas; if (c_bad != badwas && !(in & 15)) { badwas = c_bad; past_save("damaged"); }
    if (RequestVideoStreamBuffer(D, len, &b1, &n1, &b2, &n2, 0) || n1 + n2 < len) full++;
    else { const int k = len < n1 ? len : n1; memcpy(b1, buf, k); if (len > k) memcpy(b2, buf + k, len - k); VideoStreamDataInfo di; memset(&di, 0, sizeof di); di.pData = b1; di.nLength = len; di.nPts = h[1]; di.bIsFirstPart = di.bIsLastPart = di.bValid = 1; SubmitVideoStreamData(D, &di, 0); }
    // 50 tries, 0.1 ms apart, up to 9 ms [G]: a picture takes 2 ms, but [M] the library cuts the stream up in a thread of its own and is not ready at
    // the first call
    for (int q = 0; q < 50; q++) { if (q) usleep(100); busy = us(); const int r = DecodeVideoStream(D, 0, 0, 0, 0); busy = 0; if (r == VDECODE_RESULT_RESOLUTION_CHANGE) ReopenVideoEngine(D, &vc, &si);
      pthread_mutex_lock(&mu); VideoPicture *p; while ((p = RequestPicture(D, 0))) { got |= (uint32_t)p->nPts == h[1]; pics++; c_pics++; bad += p->bFrameErrorFlag != 0; c_bad += p->bFrameErrorFlag != 0; { const int32_t e_ = (int32_t)((uint32_t)us() - (uint32_t)p->nPts); ddel += e_ > 0 ? e_ : 0; c_ddel += e_ > 0 ? e_ : 0; }   // now and then the engine makes up a time slightly ahead of now
        if (newest) { ReturnPicture(D, newest); over++; c_over++; } newest = p; pthread_cond_signal(&cv); } pthread_mutex_unlock(&mu);
      if (r < 0 || (r == VDECODE_RESULT_NO_BITSTREAM && (got || us() - t0 > 9000))) break;      // a thread of the library cuts the stream into pictures: "no data" right after the first call only means it is not ready
      if (r == VDECODE_RESULT_NO_FRAME_BUFFER) usleep(1000); }
    { const long e = us() - t0; dec += e; c_dec += e; }
    if (us() > next) { printf("view: %ld in, %ld decoded/%ds (%ld damaged, %ld refused), %.1f ms work, %.1f ms since the burst | shown %ld, skipped %ld, screen errors %ld, %.1f ms to the screen, %ld late\n", in, pics, rep, bad, full, dec / 1e3 / (in ? in : 1), ddel / 1e3 / (pics ? pics : 1), shown, over, sbad, sdel / 1e3 / (shown ? shown : 1), late_n); late_n = 0; fflush(stdout); tin += in; tpics += pics; in = pics = bad = full = ddel = dec = shown = over = sbad = sdel = 0; next += rep * 1000000ull; } }
  tin += in; tpics += pics; printf("view: total %ld in, %ld decoded\n", tin, tpics); pthread_mutex_lock(&mu); done = 1; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu); pthread_join(t, NULL); ui_end = 1; pthread_join(ut, NULL);
  // the order matters: decoder, then memory
  DestroyVideoDecoder(D); CdcMemClose(mem); fflush(stdout); return 0; } // the driver never frees the picture memory (17 MB) of a program that ends without this
