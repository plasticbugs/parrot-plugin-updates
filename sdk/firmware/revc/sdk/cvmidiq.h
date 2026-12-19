// cvmidiq.h -- MIDI on time: messages stamped with the time they were meant
// for, kept in order, and sent a fixed lead after that time by something
// that runs on time, such as a 1 ms timer.
//
// A plugin's music often runs from its loop, and the loop is sometimes busy
// for a while (an emulator's long frame, a card read). Notes made then come
// out bunched together, and the tune stumbles. If each message carries the
// time it was meant for, and goes out a lead after that time from a timer,
// the music keeps its timing as long as the busy stretches are shorter than
// the lead. The music then plays that much behind the picture. The SCUMM
// plugin's MT-32 music (0.2.21) is sent this way, with a lead of 150 ms.
//
// cvusb.h does all of this for a plugin's USB MIDI with MIDI_TIMED in
// cvcart_features(): cvusb_midi_send_at() and cvusb_midi_lead(). This file is
// the queue and the clock underneath, plain C with no Pico dependencies, so
// a plugin that drives MIDI some other way can use them too, and the Mac
// tests share them (test/cvmidiq_test.c).
//
// The queue has one producer (the plugin's loop: cvmidiq_push) and one
// consumer (the timer: cvmidiq_send, or cvmidiq_peek and cvmidiq_pop), on
// the same core. Its indexes are free-running byte counts, and each side
// moves only the one it writes, so neither needs interrupts off. Messages
// keep their order: a stamp earlier than the last one pushed is moved up to
// it. A message that doesn't fit is dropped whole and counted.
//
// Stamps and times are microseconds that wrap (time_us_32()). Times are
// compared by their difference, so they work across the wrap, as long as a
// message waits less than about 35 minutes.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CVMIDIQ_HEAD    6           // each message's header in the queue: its stamp (4 bytes) and length (2)
#define CVMIDIQ_LATE_US 2000        // a message that starts going out later than this after stamp + lead is late

typedef struct {
    uint8_t *buf;
    uint32_t mask;                  // the buffer's size less 1 (a power of 2)
    volatile uint32_t head, tail;   // free-running: tail - head bytes queued
    // the producer's
    uint32_t last;                  // the last stamp pushed
    bool any;                       // something was pushed
    uint32_t dropped;               // messages that didn't fit
    uint32_t used_max;              // the most bytes queued at once
    // the consumer's
    uint32_t left;                  // bytes of the message at the head still to send (0: its header is next)
    uint32_t sent;                  // messages begun
    uint32_t late;                  // messages begun more than CVMIDIQ_LATE_US after stamp + lead
    uint32_t late_max;              // the most a message was, in microseconds
} cvmidiq_t;

// buf: size bytes, a power of 2, 64 or more. Also empties a queue, when
// neither side is using it.
void cvmidiq_init(cvmidiq_t *q, uint8_t *buf, uint32_t size);

// A whole message (a SysEx with its F0 and F7), meant for the time stamp.
// False, and counted in dropped, if it doesn't fit. An empty message is
// fine and queues nothing.
bool cvmidiq_push(cvmidiq_t *q, uint32_t stamp, const uint8_t *msg, uint32_t n);
// The same for a SysEx given without its F0 and F7, which are added.
bool cvmidiq_push_sysex(cvmidiq_t *q, uint32_t stamp, const uint8_t *body, uint32_t n);

// Gives write() the bytes of every message due by now (stamp + lead <= now),
// in order. write() returns how many it took, and may take part of a
// message: the rest goes the next time, before anything else. Returns the
// bytes taken. For a stream that packs bytes itself (TinyUSB's device MIDI
// FIFO, tud_midi_stream_write).
typedef uint32_t (*cvmidiq_write_t)(const uint8_t *b, uint32_t n, void *ctx);
uint32_t cvmidiq_send(cvmidiq_t *q, uint32_t now, uint32_t lead, cvmidiq_write_t write, void *ctx);

// For a sender that takes whole messages: the next message, if it's due by
// now, copied to msg. Returns its length, or 0 if none is due. If it's
// longer than max, nothing is copied and the length comes back negative:
// pop it to skip it. The message stays at the head until cvmidiq_pop(),
// which counts how late it went (the same now and lead). Use either
// cvmidiq_send() or these on a queue, not both.
int cvmidiq_peek(cvmidiq_t *q, uint32_t now, uint32_t lead, uint8_t *msg, uint32_t max);
void cvmidiq_pop(cvmidiq_t *q, uint32_t now, uint32_t lead);

// Bytes queued now, headers included.
static inline uint32_t cvmidiq_used(const cvmidiq_t *q) { return q->tail - q->head; }

// ---- the clock: when each step of the music was meant to happen -------------------------
//
// Music usually moves in steps of a fixed period (a sequencer's tick, a
// driver's 10 ms timer). A loop that was busy runs the steps it missed all
// at once when it comes back, so the stamp of each one is the time it was
// due, not the time it ran:
//
//   cvmidi_clock_t clk;
//   cvmidi_clock_start(&clk, time_us_32(), 10000);          // a step every 10 ms
//   ...
//   uint32_t t;
//   while (cvmidi_clock_next(&clk, time_us_32(), &t))       // every step that's due
//       song_step(t);                                       // sends with cvusb_midi_send_at(t, ...)
//
// A message made outside the steps (a key pressed) is stamped with
// cvmidi_clock_stamp(): the time now, or while the steps are behind, the
// first step still to run, so it keeps its place among them.
typedef struct {
    uint32_t due;                   // the next step's time
    uint32_t period;                // microseconds a step
    bool on;
} cvmidi_clock_t;

// The first step is due a period after now.
void cvmidi_clock_start(cvmidi_clock_t *c, uint32_t now, uint32_t period_us);
static inline void cvmidi_clock_stop(cvmidi_clock_t *c) { c->on = false; }

// True if a step is due by now: *stamp is its time, and the clock moves on
// to the next. Call it until it's false.
bool cvmidi_clock_next(cvmidi_clock_t *c, uint32_t now, uint32_t *stamp);

// The stamp for a message made now, outside the steps.
uint32_t cvmidi_clock_stamp(const cvmidi_clock_t *c, uint32_t now);

#ifdef __cplusplus
}
#endif
