// Shared memory between the receiver (rx) and the screen program (view): /dev/shm/avrx. Plain values, each written by one side only.
// Where values come from: [M] measured on one board, [C] read from firmware code, [G] a guess (chosen, worked, nothing else compared). Same labels as in
// docs/RESEARCH.md.
// A name in shared memory instead of a socket: view must start before rx has anything to say, and either of the two may be restarted alone.
#pragma once
#include <stdint.h>
// "AVR6". Raise the last digit with every change of the struct: rx clears the memory when the number differs, or it would read old bytes as something
// else
#define SHARED_MAGIC 0x41565236
typedef struct {
  uint32_t magic; volatile uint32_t beat;                      // beat: rx counts up once per second
  // rx -> screen, values of the last second
  int32_t bursts, good, synced, tried, skipped, second, bits, gain, shift, resync, keys, lost_pics, missing, restarts, redials, gainch, usb_lost, late_beacons, sent; int32_t cfo;
  float level, quiet, clip, kurt, evm, ms_block, delay, mbps;
  // the VTX's own report
  uint32_t tel_n; float vtx_v, vtx_t, vtx_snr; int32_t vtx_err, vtx_agc[4], vtx_standby, vtx_armed; uint32_t vtx_down, vtx_up;
  // flight controller OSD: version (even = complete), columns, rows, cells (character | page << 8 | blink << 15)
  // 60 x 22 is the largest grid of MSP DisplayPort. The VTX itself uses 53 x 20 [C]
  volatile uint32_t osd_seq; uint32_t osd_frames, osd_bad; uint16_t osd_cols, osd_rows, osd[60 * 22];
  // screen -> rx: tests
  volatile int32_t want_gain;                                  // 0 automatic, else entry
  volatile int32_t want_loss;                                  // drop this many of 1000 good blocks
  // 15 dBm: the chip maker's own table allows no more for this kind of packet (MCS7, 5 GHz) [C]
  volatile int32_t want_rate, want_power;                      // step of the video: 0 automatic, 2 QPSK, 3 16QAM, 4 64QAM, 5 64QAM with the 2/3 code; our own transmit power in dBm, 0 .. 15
  int32_t rate, viewers; float snr;                            // rx -> screen: step asked for, players on the network stream, signal / noise at the pilots (dB)
  volatile int32_t want_redial;                                // counts up: call the VTX again
  // recordings: rx writes and plays them (/root/vrx/rec)
  volatile int32_t tz;                                         // seconds to add to UTC: rx has no time zone data
  volatile int32_t want_rec;                                   // 1: record
  volatile int32_t want_play; char play_name[64];              // counts up: play this file; empty name: stop
  volatile int32_t rec, rec_s, rec_bad, play, play_s, play_len; // state: running, seconds, disk full or no picture
  // binding: the menu counts want_bind up (start, or stop while it runs); rx reports. bind: 0 nothing yet, 1 running, 2 done, 3 failed; bind_step: a..e (avatar/bindflow.h)
  volatile int32_t want_bind, bind, bind_step; volatile uint32_t vtx_id;
  // 24 bytes: the longest reason in avatar/bindflow.h has 10 letters [G]
  char bind_note[24];
  // The power values are the ones in the goggles' menu. The VTX checks nothing and keeps what it gets, so nothing else may ever be put here
  // settings of the VTX: 0 leave as it is, else power value (+ 4 = dBm: 10, 19, 21, 23, 24); standby 1 = low power until armed, 2 = full power at once. vtx_set: 0 nothing sent, 1 sending, 2 the VTX confirmed, 3 no answer
  volatile int32_t want_vtx_power, want_vtx_standby, vtx_set;
  // analog mode (analog/ana.cpp runs instead of rx). want_mhz: menu -> ana; net_mhz: asked for over the network, ana -> menu
  volatile int32_t analog, want_mhz, net_mhz, ana_mhz /* Avatar mode: the channel rx runs on */, ana_busy, ana_pal; float ana_burst, ana_jitter;
} Shared;
