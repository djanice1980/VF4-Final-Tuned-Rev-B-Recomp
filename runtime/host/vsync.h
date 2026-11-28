/* The machine's pace from the screen's refresh (docs/design.md section 58).
 *
 * The machine draws 60 frames a second and the window presents on the
 * screen's refresh, taking the newest frame each time. Paced by a timer of
 * its own, the machine drifts against the screen: where a frame comes too
 * close to the moment a present takes one, frames are shown twice and
 * others never. So the machine follows the screen when it can: the window's
 * thread says when each present took its frame (vsync_take), a filter keeps
 * the refresh's period and phase from those of them the screen made wait
 * (docs/design.md section 109), and the machine's thread starts
 * each frame so that it is handed over halfway between two of those moments
 * (vsync_next): as far from both as it can be, however long this PC takes
 * over a frame. Where the screen refreshes k times to a frame (120 Hz: 2),
 * only the first present of each k takes a new frame.
 *
 * It follows only a steady refresh within 0.25% of 60 Hz or a multiple of
 * it (59.94 and 120 are; 144 and 75 are not). Otherwise, and while nothing
 * is presented (the window hidden or minimized), the caller's own timer
 * paces the machine as before. Pacing never changes the run.
 *
 * What is measured is the rate of the presents that waited. That is the
 * screen's refresh wherever the screen is what they wait for, and the pace
 * goes by it either way; whether it is the screen's is another question,
 * answered from the system's report (vsync_part; docs/design.md section
 * 110). */
#ifndef VF4FT_VSYNC_H
#define VF4FT_VSYNC_H

#include <SDL3/SDL.h>

/* nothing is known any more (the start; the window on another screen) */
void vsync_reset(void);

/* for tests (--refresh-first): the filter starts, now and after each
 * vsync_reset, holding the period of a screen at hz (0: none), as it does
 * after presents that were not the screen's (a window's first ones under
 * Wine) or after the screen's rate was changed (docs/design.md section 63) */
void vsync_test_first(double hz);

/* window thread: a present takes the newest frame now (ns, SDL_GetTicksNS).
 * held: the moment the swapchain let the window's thread go on, where it had
 * held it for the screen since the take before; 0 where it had not. Only a
 * held take is on a refresh, and the refresh's period and phase are kept
 * from those alone. A present that had nothing to wait for comes when this
 * PC was done with its frame: at a steady rate of this PC's own while a
 * frame takes it longer than a refresh, which is no rate of the screen's
 * (docs/design.md section 109). Such a take is counted into the refreshes
 * gone by, by the period known, and changes nothing else.
 * 0 when this one is to show the frame before again: the machine follows the
 * screen, the screen refreshes several times to a frame, and this is not
 * the first of them */
int vsync_take(Uint64 now, Uint64 held);

/* any thread, for the log: 1 while presents come and the screen holds none
 * of them (none in the last eight refreshes; then until eight are held
 * again). The refresh is not gone by then: where it is cannot be known from
 * such presents, and a PC that takes longer than a refresh over a frame has
 * no frame to put on each */
int vsync_unheld(void);

/* machine thread, once a frame when it is paced. due: when this frame was
 * due (ns); frame_ns: the machine's own period; lead_ns: how long after its
 * start a frame is handed over (the middle of what it has been lately);
 * fresh: the pace starts again from now (after a pause, or far behind).
 * Returns when the next frame is due, following the screen; 0 when the
 * screen cannot be followed (the caller's timer goes on from due, and
 * vsync_take takes every frame) */
Uint64 vsync_next(Uint64 now, Uint64 due, Uint64 frame_ns, Uint64 lead_ns, int fresh);

/* machine thread: this frame is not paced by the screen; why, for the log
 * (a string that stays: "a two-PC game") */
void vsync_free(const char *why);

/* Whose rate a steady rate of presents is (docs/design.md section 110).
 * The filter keeps the period of the presents that waited, and a present
 * waits for the screen as a rule; it can wait for something else just as
 * steadily (a frame limiter; a picture that has to cross from an external
 * graphics card to the screen's own chip, and cannot as fast as the screen
 * refreshes). The pace is taken from the presents either way, since they
 * are the moments a frame is taken. What the log calls it goes by the rate
 * the system reports for the screen (screen_hz): 1 when the presents' rate
 * (hz) is that rate, 2, 3 or 4 when it is every 2nd, 3rd or 4th refresh of
 * it (each within 1.5%), 0 when it is none of them: a rate of the presents'
 * own, and not the screen's */
int vsync_part(double screen_hz, double hz);

/* what paces the machine, for the log: "the screen's refresh (59.94 Hz)",
 * or "the game's own timer (...)" with why. screen_hz: the rate the system
 * reports for the screen where that is held to (0: where it is not, or
 * there is none: the presents' steady rate is called the screen's then) */
void vsync_describe(char *buf, size_t n, double screen_hz);

/* The other way (docs/design.md section 59): the machine keeps its own
 * clock, and the window's thread puts each frame on a refresh. After
 * vsync_take, with the n frames waiting (oldest first: their vertical
 * blanks, and when each is to be shown by the game's clock, ns): returns
 * the vertical blank of the newest one to show at this present (the ones
 * before it are passed over), or 0 for none of them (the picture before
 * stays). Without a steady refresh it is the newest waiting, as it comes.
 * ahead: 1 when the pick comes before its present's vsync_take and not
 * after it (the frame is drawn before the wait for the screen's buffer:
 * docs/design.md section 111): the refresh that take will be on is taken
 * to be as far on from the latest as the latest was from the one before */
unsigned vsync_pick(const unsigned *frame, const Uint64 *pts, int n, int ahead);

/* for the log: 1 when vsync_pick goes by the screen's refresh (hz), and how
 * many frames it has moved one refresh sooner and one later to keep in step */
int vsync_pick_stats(double *hz, unsigned *sooner, unsigned *later);

/* The presents' steady rate in Hz, for the notice about a screen whose rate
 * is not a multiple of 60 (docs/design.md section 61); 0 when the takes
 * gave no steady rate in the last ten seconds. It is the highest steady
 * rate of that time. Presents that are shown do not come faster than the
 * screen refreshes, so the screen's rate is at least a settled one; they
 * can come slower (an overlay drawing its notice shows every other one; a
 * covered window is shown a few times a second), so it may be more.
 * *settled: the rate has stood for five seconds and is the rate now (now:
 * SDL_GetTicksNS). One that is not settled says nothing yet: a window's
 * first presents, before it is shown, can come faster than the screen */
double vsync_screen_hz(Uint64 now, int *settled);

/* window thread: the rate kept is forgotten. The window has just come to the
 * front, and what its presents did behind others says nothing */
void vsync_rate_forget(void);

#endif
