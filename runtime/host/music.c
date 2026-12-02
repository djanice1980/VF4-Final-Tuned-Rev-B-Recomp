/* The player's own music (docs/design.md section 134): see music.h. */
#include "music.h"
#include "hle.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

enum { K_NONE, K_WAV, K_OGG, K_MP3 };

static char dir[4096];              /* user/music/ with its separator; "" before music_init */
static void (*say)(const char *fmt, ...);
static int tune_now = -1;           /* the tune the file was looked up for */
static int kind;                    /* K_*: the open file's */
static void *file;                  /* the whole file (SDL_LoadFile), or a WAV's samples */
static size_t file_n;
static stb_vorbis *ogg;
static drmp3 mp3;
static Uint32 wav_at;               /* a WAV: the next byte of file */
static SDL_AudioSpec src;           /* what the decoder gives */
static SDL_AudioStream *conv;       /* to 44,100 Hz, 16 bits, stereo */
static int volume = 40;             /* per cent of the file's own level */

/* the game's music as the chip reports it, a sample at a time */
static unsigned ref;                /* the loudest level since the tune started (1: none yet) */
static unsigned quiet;              /* samples in a row with no music of the game's */
static int bank = -1;               /* the bank the playing tune started with */
static int playing;                 /* the file runs */
static float gain;                  /* the level last applied, slewed */
static unsigned long long mixed;    /* frames of the file put into the mix (the log's) */

static void file_close(void)
{
    if (ogg)
        stb_vorbis_close(ogg);
    if (kind == K_MP3)
        drmp3_uninit(&mp3);
    if (conv)
        SDL_DestroyAudioStream(conv);
    SDL_free(file);
    ogg = NULL;
    conv = NULL;
    file = NULL;
    file_n = 0;
    kind = K_NONE;
    playing = 0;
}

void music_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
}

/* the tune's file names without their ending: "stage5" and "stage05", "playerselect"... */
static int names_of(int tune, char name[2][32])
{
    name[1][0] = 0;
    if (tune >= HLE_TUNE_STAGE) {
        SDL_snprintf(name[0], 32, "stage%d", tune - HLE_TUNE_STAGE + 1);
        SDL_snprintf(name[1], 32, "stage%02d", tune - HLE_TUNE_STAGE + 1);
    } else if (tune == HLE_TUNE_ATTRACT)
        SDL_strlcpy(name[0], "attract", 32);
    else if (tune == HLE_TUNE_SELECT)
        SDL_strlcpy(name[0], "playerselect", 32);
    else if (tune == HLE_TUNE_NAME_ENTRY)
        SDL_strlcpy(name[0], "nameentry", 32);
    else if (tune == HLE_TUNE_ENDING)
        SDL_strlcpy(name[0], "ending", 32);
    else
        return 0;
    return 1;
}

static int file_open(const char *path, int k)
{
    file = SDL_LoadFile(path, &file_n);
    if (!file)
        return 0;
    kind = k;
    SDL_zero(src);
    src.format = SDL_AUDIO_S16;
    if (k == K_WAV) {
        SDL_IOStream *io = SDL_IOFromConstMem(file, file_n);
        Uint8 *pcm = NULL;
        Uint32 len = 0;
        if (!io || !SDL_LoadWAV_IO(io, true, &src, &pcm, &len) || !len) {
            say("music: %s is not a WAV file SDL can read: %s", path, SDL_GetError());
            file_close();
            return 0;
        }
        SDL_free(file);
        file = pcm;
        file_n = len;
        wav_at = 0;
    } else if (k == K_OGG) {
        int err = 0;
        ogg = stb_vorbis_open_memory(file, (int)file_n, &err, NULL);
        if (!ogg) {
            say("music: %s is not an Ogg Vorbis file (error %d)", path, err);
            file_close();
            return 0;
        }
        stb_vorbis_info in = stb_vorbis_get_info(ogg);
        src.channels = in.channels > 2 ? 2 : in.channels;     /* (more are mixed down to two by the decoder) */
        src.freq = (int)in.sample_rate;
    } else {
        if (!drmp3_init_memory(&mp3, file, file_n, NULL)) {
            say("music: %s is not an MP3 file", path);
            kind = K_NONE;
            file_close();
            return 0;
        }
        src.channels = (int)mp3.channels;
        src.freq = (int)mp3.sampleRate;
    }
    SDL_AudioSpec dst = { SDL_AUDIO_S16, 2, 44100 };
    if (src.channels < 1 || src.freq < 4000 || !(conv = SDL_CreateAudioStream(&src, &dst))) {
        say("music: %s cannot be played (%d channels, %d Hz)", path, src.channels, src.freq);
        file_close();
        return 0;
    }
    return 1;
}

int music_tune(int tune)
{
    if (!dir[0] || tune == tune_now)
        return kind != K_NONE;
    tune_now = tune;
    file_close();
    char name[2][32];
    if (!names_of(tune, name))
        return 0;
    static const struct { const char *ext; int kind; const char *what; } ends[] = {
        { "wav", K_WAV, "WAV" }, { "ogg", K_OGG, "Ogg Vorbis" }, { "mp3", K_MP3, "MP3" } };
    for (int n = 0; n < 2 && name[n][0]; n++)
        for (unsigned e = 0; e < 3; e++) {
            char path[4200];
            SDL_snprintf(path, sizeof path, "%s%s.%s", dir, name[n], ends[e].ext);
            if (!SDL_GetPathInfo(path, NULL))
                continue;
            if (file_open(path, ends[e].kind)) {
                say("music: %s: the player's own, music/%s.%s (%s, %d Hz, %d channel%s), in place of the game's",
                    name[0], name[n], ends[e].ext, ends[e].what, src.freq, src.channels, src.channels == 1 ? "" : "s");
                return 1;
            }
        }
    say("music: %s: the game's own (no %s.wav, .ogg or .mp3 in the user folder's music)", name[0], name[0]);
    return 0;
}

/* decoded sound into conv until it holds want bytes; the file starts again at its end */
static void feed(int want)
{
    static short buf[2 * 2048];
    int ends = 0;
    while (SDL_GetAudioStreamAvailable(conv) < want && ends < 2) {
        int frames = 0;
        if (kind == K_WAV) {
            Uint32 fs = SDL_AUDIO_FRAMESIZE(src), left = (Uint32)file_n - wav_at;
            Uint32 n = left < 8192 * fs ? left / fs * fs : 8192 * fs;
            if (n) {
                SDL_PutAudioStreamData(conv, (Uint8 *)file + wav_at, (int)n);
                wav_at += n;
                ends = 0;
                continue;
            }
            wav_at = 0;
        } else if (kind == K_OGG) {
            frames = stb_vorbis_get_samples_short_interleaved(ogg, src.channels, buf, 2048 * src.channels);
            if (!frames)
                stb_vorbis_seek_start(ogg);
        } else {
            frames = (int)drmp3_read_pcm_frames_s16(&mp3, 2048, buf);
            if (!frames)
                drmp3_seek_to_pcm_frame(&mp3, 0);
        }
        if (frames) {
            SDL_PutAudioStreamData(conv, buf, frames * src.channels * 2);
            ends = 0;
        } else
            ends++;         /* twice in a row: a file with no sound in it */
    }
}

static void restart(void)
{
    SDL_ClearAudioStream(conv);
    if (kind == K_WAV)
        wav_at = 0;
    else if (kind == K_OGG)
        stb_vorbis_seek_start(ogg);
    else
        drmp3_seek_to_pcm_frame(&mp3, 0);
    ref = 1;
    gain = 0;
    playing = 1;
}

void music_mix(short *out, const unsigned short *level, const unsigned char *banks, unsigned n)
{
    if (kind == K_NONE || !n)
        return;
    /* where the file runs: it starts when the game's music does (after a quarter of a second without, or from
     * another bank), and stops when the game's has been still for half a second */
    static short mus[2 * 4096];
    static float g[4096];
    unsigned from = n;      /* the first sample of this block the file sounds at */
    for (unsigned i = 0; i < n && i < 4096; i++) {
        unsigned lv = level[i];
        if (lv) {
            if (!playing || quiet > 11025 || banks[i] != bank) {
                restart();
                from = i;
            }
            bank = banks[i];
            quiet = 0;
            if (lv > ref)
                ref = lv;
        } else if (quiet < 0x7fffffff)
            quiet++;
        if (playing && quiet > 22050)
            playing = 0;
        float want = playing && lv ? (float)lv / (float)ref : 0.0f;
        gain += (want - gain) * (want > gain ? 0.01f : 0.0008f);    /* up in about 2 ms, down in about 30 */
        g[i] = playing || gain > 0.0005f ? gain : 0.0f;
        if (from == n && g[i] > 0)
            from = i;
    }
    if (from >= n || !conv)
        return;
    unsigned m = (n > 4096 ? 4096 : n) - from;
    feed((int)m * 4);
    int got = SDL_GetAudioStreamData(conv, mus, (int)m * 4);
    if (got <= 0)
        return;
    unsigned frames = (unsigned)got / 4;
    float vol = (float)volume / 100.0f;
    for (unsigned i = 0; i < frames; i++) {
        float k = g[from + i] * vol;
        for (int c = 0; c < 2; c++) {
            int v = out[2 * (from + i) + c] + (int)((float)mus[2 * i + c] * k);
            out[2 * (from + i) + c] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    mixed += frames;
}

void music_init(const char *user_dir, void (*log_line)(const char *fmt, ...))
{
    say = log_line;
    SDL_snprintf(dir, sizeof dir, "%smusic/", user_dir);
    if (!SDL_GetPathInfo(dir, NULL)) {      /* no folder: nothing is looked for, nothing is said */
        dir[0] = 0;
        return;
    }
    say("music: the player's own tunes are taken from %s (stage1 to stage24, playerselect, nameentry, ending, "
        "attract; .wav, .ogg or .mp3)", dir);
}

void music_quit(void)
{
    if (dir[0] && mixed)
        say("music: %.1f s of the player's own tunes were played", (double)mixed / 44100.0);
    file_close();
    dir[0] = 0;
    tune_now = -1;
}
