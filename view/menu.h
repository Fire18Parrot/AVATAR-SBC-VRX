// On-screen display and menu of the stand-alone receiver. Pure drawing (cairo) and state: the same code runs in the PC preview (menutest.c) and in view.c.
// Two layers: ui_draw = menu, flight information, details (redrawn when something changes); osd_draw = the flight controller's characters (only changed cells).
#pragma once
#include <cairo.h>
#include "../shared.h"
enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK, K_REC };
enum { C_NONE, C_REC, C_PLAY, C_STOPPLAY, C_RESTART, C_REBOOT, C_OFF, C_SAVE, C_REDIAL, C_LINKTEST, C_REPORT, C_FONT, C_BIND, C_CHANNEL };   // what the menu asks the host program to do (arg: album entry)
typedef struct { char name[64]; long bytes; int secs; } Clip;
enum { HIST = 60 };
typedef struct {                                                                        // filled by the host program, once per second
  int link;                 // 0 searching, 1 picture arriving, 2 lost
  int blocks_max; const Shared *x;                                                      // x: values of the radio part
  int noscr;                // no monitor on the board: delay ends at the decoded picture, not at the screen
  float delay, fps, dec_ms; int dec_bad, scr_bad, dropped, hz, sw, sh;                  // video engine and screen
  float cpu, core[8], temp, temp_max; int ncore, slow, mhz[2], mhz_max[2], ram, ram_total; float load; long up;    // system
  float hist_link[HIST], hist_temp[HIST], hist_cpu[HIST]; int nhist;                    // newest last
  int rec, rec_s, play, play_s, play_len; float free_gb; int clips; const Clip *clip; char ver[32];
  int test_left; char test[64], report[64];                                             // link test: seconds left, result; name of the last report
// a plain structure and no functions back into the host: that is what lets the PC preview use made-up values
} Stat;
typedef struct { int bright, scale, aspect, info, fcosd, font, grid, cross, autorec, hud, hudpos, rate, power, vpower, vstandby, mode, band, chan, avchan; int t_osd, t_pat, t_loss, t_gain; } Conf;   // t_*: tests, off after a start
extern Conf conf;                                                                       // mode: 0 Avatar, 1 analog; band 0 .. 4 = A B E F R, chan 0 .. 7; avchan 0 .. 7 = 5735, 5770, 5805, 5839, 5695, 5700, 5745, 5878 (board/vrx.sh reads it)
int ui_mhz(void);                                                                       // frequency of the analog channel that is set
void ui_tuned(int mhz);                                                                 // sets band and channel from a frequency
int ui_init(const char *dir);                                                           // fonts/ and osd/ in there
int ui_key(int key, const Stat *s, int *arg);                                           // returns a command
int ui_open(void);
void ui_draw(cairo_t *c, int W, int H, const Stat *s);
int ui_rate(void); int ui_power(void); int ui_vpower(void);                                                  // step of the video (0 automatic, 2 .. 5), transmit power in dBm
int ui_loss(void); int ui_gain(void);                                                   // settings of the tests: per mille, gain entry (0 automatic)
typedef struct { int n; unsigned key; unsigned short cell[60 * 22]; } OsdBuf;           // what a buffer shows now
int osd_draw(cairo_surface_t *to, OsdBuf *b, int W, int H, const unsigned short *cells, int cols, int rows, int blinkoff);   // returns the number of cells drawn
void osd_test(unsigned short *cells, int *cols, int *rows, int t);                      // made-up picture for the test
