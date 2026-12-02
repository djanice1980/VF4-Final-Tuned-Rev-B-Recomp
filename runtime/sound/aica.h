/* The AICA sound chip: 64 channels, the effect DSP, timers,
 * the two interrupt controllers, and the ARM7 that runs the game's sound
 * driver (docs/design.md sections 16 and 18). Our own code, from the
 * chip's public descriptions and the decompilation's findings. Nothing
 * here knows about the main CPU's machine: hw_sound.c connects it. The
 * state holds no pointers (snapshots keep it as plain data). */
#ifndef VF4FT_AICA_H
#define VF4FT_AICA_H

#include <stdint.h>
#include <stdio.h>

#define AICA_RATE 44100
#define AICA_RAM_SIZE 0x00800000u

/* sound_ram: the 8 MiB the main CPU also sees; arm_budget: ARM
 * instructions per sample (0 = the default) */
void aica_init(uint8_t *sound_ram, unsigned arm_budget);

/* the register file, 0x0000-0x7fff, as the main CPU sees it (32-bit
 * accesses, 16 bits of data) */
uint32_t aica_read(uint32_t off);
void aica_write(uint32_t off, uint32_t v);

/* n samples: the ARM, the timers, the interrupts, the channels; the output
 * goes to the audio buffer */
void aica_run(unsigned n);

/* the main CPU's interrupt from the chip (MCIPD & MCIEB) is asserted */
int aica_main_irq(void);

/* the audio buffer: up to max stereo frames (left, right) taken from it;
 * returns how many. It holds about 1.5 s; older frames are dropped when no
 * one takes them. */
unsigned aica_audio_take(int16_t *dst, unsigned max);
/* The game's music (docs/design.md section 134). The take with, for each frame taken, how loud the game's
 * music was at it (0: none sounded; else its loudest channel's gain) and which bank it was from (the
 * driver's word for the music bank: the number's low 7 bits, and in bit 7 the word's top bit, which the
 * game flips when it loads the same bank again); level and bank may be NULL. And the mute: the music's
 * channels left out of the mix (any thread; it changes nothing of the chip's state). */
unsigned aica_audio_take_music(int16_t *dst, uint16_t *level, uint8_t *bank, unsigned max);
void aica_music_mute(int on);
void aica_audio_discard(void);

/* rollback's re-run frames were heard the first time: while dropping is on,
 * the samples made are not put in the buffer (the chip runs as ever).
 * Returns how many were dropped since it was last turned on or off. */
unsigned aica_audio_drop(int on);

/* how many frames have been put in the buffer so far (it wraps) */
uint32_t aica_audio_kept(void);

/* the state, for the machine's snapshots: pointer and size */
void *aica_state(unsigned *size);

void aica_stats(FILE *f);

#endif
