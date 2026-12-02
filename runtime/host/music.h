/* The player's own music (docs/design.md section 134).
 *
 * A file in the user folder's music folder takes the place of one of the game's tunes: stage1 to stage24 (the
 * game's stage number plus one; stage05 is read too), playerselect, nameentry, ending, attract, as .wav (what
 * SDL reads), .ogg (Ogg Vorbis, stb_vorbis) or .mp3 (dr_mp3). Where there is none the game's own tune plays.
 *
 * The game's tune is not stopped: the chip model leaves its channels out of the mix (game_machine_music_mute)
 * and says, a sample at a time, how loud the game's music is and which bank it is from. The file runs while
 * the game's music does, from its start when the game's starts, at the game's music's level against its
 * loudest since (so the game's fades fade it), and starts again at its end. It is mixed into the samples on
 * their way to the sound device: the machine never hears of it.
 */
#ifndef VF4FT_MUSIC_H
#define VF4FT_MUSIC_H

/* the folder is user_dir (with its separator) + "music"; without that folder nothing is ever looked for */
void music_init(const char *user_dir, void (*log_line)(const char *fmt, ...));
void music_quit(void);
/* the file's level against its own, 0 to 100 per cent (40 at first) */
void music_volume(int percent);
/* the tune the game has loaded (hle.h's HLE_TUNE_*): 1 when a file of the player's stands for it (the game's
 * own is then to be left out of the mix), 0 when the game's own plays. Cheap when the tune has not changed. */
int music_tune(int tune);
/* n stereo frames of the game's sound on their way out, with the chip's word on the game's music for each
 * (level: 0 none; banks: game_machine_audio_music's): the file's sound is added */
void music_mix(short *out, const unsigned short *level, const unsigned char *banks, unsigned n);

#endif
