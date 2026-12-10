/* recomp: what the game shows by region and by language (docs/design.md section 141).
 *
 * Two things, both the recomp's own and both about what the player sees, not how the game plays:
 *
 * - Shun Di reddens as he drinks in every region. The game does it only for country 0 (Japan): its
 *   shun_drink_tint_apply asks system_param_country_get and does nothing for another country. Here the
 *   country's word reads 0 for that one question: a hook at the routine's entry writes 0 over it, and a
 *   hook at obj_set_materials_tint, the first routine it calls after the question, writes it back.
 *
 * - English text (the host's Language setting; off, nothing is done). The game's messages are Japanese
 *   strings in its image, drawn with a font that has Latin letters too. english_texts.h has the English in
 *   two kinds (docs/design.md sections 141 to 143):
 *     in place: a string the game's code reaches by its address (a constant of the translated code). The
 *       English is written over it and is never longer than the room the string has.
 *     moved: a string the game reaches only through pointer words of its data (tables). The stretches of
 *       the image such strings fill, and the linker's padding at the end of the read-only data, are room
 *       laid out anew: the English goes anywhere in it, whatever its length, and each pointer word is set
 *       to its text. Two words that share one of the game's strings can so have texts of their own.
 *   Nothing is changed unless the image's bytes are the ones the English was written for (length and
 *   CRC-32 of a string or a stretch, the value of a word). The English is the project's own translation,
 *   with the wording of Sega's English release of VF4 Evolution where that game has the same line; nothing
 *   of the game's Japanese text is here.
 *
 * The routines and words are the game's, by the names the decompilation gives them.
 */
#include "hle.h"
#include "dispatch.h"
#include "tables.h"
#include "mem.h"

#include <stdio.h>
#include <string.h>

/* ---- Shun Di ---- */

static u32 country_at;          /* system_param_value's country word */
static int shun_kept = -1;      /* the country put aside between the two hooks; -1: none */

static void hook_shun_tint(sh4 *c, routine *r)
{
    (void)c;
    (void)r;
    u32 country = g_r32(country_at);
    if (country && country < 16) {
        shun_kept = (int)country;
        g_w32(country_at, 0);
    }
}

static void hook_materials_tint(sh4 *c, routine *r)
{
    (void)c;
    (void)r;
    if (shun_kept >= 0) {
        g_w32(country_at, (u32)shun_kept);
        shun_kept = -1;
    }
}

/* ---- English ---- */

/* english_texts.h is read four times, once per kind of line */
#define E_RUN(at, len, crc)
#define E_TEXT(at, text)
#define E_WORD(word, was, text)
#define E_ROW(at, len, crc, text) { at, len, crc, text },
static const struct { u32 at; u32 len; u32 crc; const char *text; } english[] = {
#include "english_texts.h"
};
#undef E_ROW
#define E_ROW(at, len, crc, text)
#define ENGLISH_N (int)(sizeof english / sizeof english[0])

/* the moved strings: the stretches of the image that are their room, the English laid out in them, and the
 * pointer words (the offset a word holds in the game's image, and the text it gets) */
#undef E_RUN
#define E_RUN(at, len, crc) { at, len, crc },
static const struct { u32 at; u32 len; u32 crc; } runs[] = {
#include "english_texts.h"
};
#undef E_RUN
#define E_RUN(at, len, crc)
#define RUNS_N (int)(sizeof runs / sizeof runs[0])
#undef E_TEXT
#define E_TEXT(at, text) { at, text },
static const struct { u32 at; const char *text; } moved_texts[] = {
#include "english_texts.h"
};
#undef E_TEXT
#define E_TEXT(at, text)
#define MOVED_TEXTS_N (int)(sizeof moved_texts / sizeof moved_texts[0])
#undef E_WORD
#define E_WORD(word, was, text) { word, was, text },
static const struct { u32 word; u32 was; u32 text; } moved_words[] = {
#include "english_texts.h"
};
#undef E_WORD
#define MOVED_WORDS_N (int)(sizeof moved_words / sizeof moved_words[0])
#define RUNS_ROOM 8192u         /* the stretches' bytes together, at most (checked before anything is moved) */

/* Words in round brackets inside the command notes (a stance, "rising", ...): the notes are the game's
 * command lists with such a word here and there, so the word alone is replaced where it stands, found by the
 * CRC-32 of its bytes; the English is never longer than the word. */
static const struct { u32 crc; u32 len; const char *text; } phrases[] = {
#include "english_phrases.h"
};
#define PHRASES_N (int)(sizeof phrases / sizeof phrases[0])
#define NOTES_AT 0x218ec8u      /* the notes' strings in the image: from, to */
#define NOTES_END 0x219aa0u

static int language;            /* the host's choice: 0 the game's own, 1 English (any thread) */
/* the game's own bytes of each string replaced, kept while the run lasts so that the choice can be undone
 * (a restart need not load the image again); in memory only */
#define ENGLISH_ROOM 136
static u8 own[ENGLISH_N][ENGLISH_ROOM];
static u8 replaced[ENGLISH_N];
static u8 notes_own[NOTES_END - NOTES_AT];
static int notes_kept;
static u8 runs_own[RUNS_ROOM];  /* the stretches' own bytes, one after the other */
static int moved_on;            /* the strings are moved: the stretches hold the English, the words point there */
/* The game uses the tail of some notes as a string of its own (its pointers into the middle of a string):
 * tails[] has a 1 at each such place, found by reading every word of the image once. */
#define IMAGE_WORDS_END 0x0c2c0000u
static u8 tails[NOTES_END - NOTES_AT];

static void tails_find(void)
{
    memset(tails, 0, sizeof tails);
    for (u32 a = IMAGE_BASE; a < IMAGE_WORDS_END; a += 4) {
        u32 v = g_r32(a);
        if (v > IMAGE_BASE + NOTES_AT && v < IMAGE_BASE + NOTES_END && g_r8(v - 1))
            tails[v - IMAGE_BASE - NOTES_AT] = 1;
    }
}

void hle_locale_language(int english_on)
{
    __atomic_store_n(&language, english_on != 0, __ATOMIC_RELAXED);
}

static u32 crc_of(u32 a, u32 n)
{
    u32 crc = 0xffffffffu;
    for (u32 i = 0; i < n; i++) {
        crc ^= g_r8(a + i);
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

/* the bytes a row covers: the game's string or the English, whichever is longer, and the zero */
static u32 row_span(int i)
{
    u32 n = (u32)strlen(english[i].text);
    return (n > english[i].len ? n : english[i].len) + 1;
}

/* The moved strings, all or none: every stretch must hold the game's bytes and every word the game's value.
 * Then the stretches are kept and cleared, the English is written and the words are set. Returns the words
 * set (0: the image is another one, nothing was changed). */
static int moved_apply(void)
{
    u32 room = 0;
    for (int i = 0; i < RUNS_N; i++) {
        room += runs[i].len;
        if (room > RUNS_ROOM || crc_of(IMAGE_BASE + runs[i].at, runs[i].len) != runs[i].crc)
            return 0;
    }
    for (int i = 0; i < MOVED_WORDS_N; i++)
        if (g_r32(IMAGE_BASE + moved_words[i].word) != IMAGE_BASE + moved_words[i].was ||
            moved_words[i].text >= (u32)MOVED_TEXTS_N)
            return 0;
    u32 k = 0;
    for (int i = 0; i < RUNS_N; i++)
        for (u32 b = 0; b < runs[i].len; b++) {
            runs_own[k++] = (u8)g_r8(IMAGE_BASE + runs[i].at + b);
            g_w8(IMAGE_BASE + runs[i].at + b, 0);
        }
    for (int i = 0; i < MOVED_TEXTS_N; i++) {
        u32 a = IMAGE_BASE + moved_texts[i].at;
        for (const char *t = moved_texts[i].text; *t; t++)
            g_w8(a++, (u8)*t);
    }
    for (int i = 0; i < MOVED_WORDS_N; i++)
        g_w32(IMAGE_BASE + moved_words[i].word, IMAGE_BASE + moved_texts[moved_words[i].text].at);
    moved_on = 1;
    return MOVED_WORDS_N;
}

/* the way back: the words first, then the stretches' own bytes */
static void moved_undo(void)
{
    if (!moved_on)
        return;
    for (int i = 0; i < MOVED_WORDS_N; i++)
        g_w32(IMAGE_BASE + moved_words[i].word, IMAGE_BASE + moved_words[i].was);
    u32 k = 0;
    for (int i = 0; i < RUNS_N; i++)
        for (u32 b = 0; b < runs[i].len; b++)
            g_w8(IMAGE_BASE + runs[i].at + b, runs_own[k++]);
    moved_on = 0;
}

/* One note: each "(word)" whose word has a byte above 0x7F and is in the table gets its English; the rest
 * of the string moves up and zeros fill the end. Where the game uses a tail of the note, spaces after the
 * bracket keep that tail where it is. Returns the words replaced. */
static int note_words(u32 a, u32 end)
{
    int done = 0;
    u32 r = a, w = a;
    while (r < end && g_r8(r)) {
        u8 ch = (u8)g_r8(r);
        if (ch == '(') {
            u32 e = r + 1;
            int high = 0;
            while (e < end && g_r8(e) && g_r8(e) != ')') {
                high |= g_r8(e) >= 0x80;
                e++;
            }
            if (high && g_r8(e) == ')') {
                u32 n = e - r - 1, crc = crc_of(r + 1, n);
                int f = -1;
                for (int i = 0; i < PHRASES_N; i++)
                    if (phrases[i].crc == crc && phrases[i].len == n && strlen(phrases[i].text) <= n)
                        f = i;
                if (f >= 0) {
                    g_w8(w++, '(');
                    for (const char *t = phrases[f].text; *t; t++)
                        g_w8(w++, (u8)*t);
                    g_w8(w++, ')');
                    r = e + 1;
                    int tail = 0;
                    for (u32 k = r; k < end; k++)
                        tail |= tails[k - IMAGE_BASE - NOTES_AT];
                    while (tail && w < r)
                        g_w8(w++, ' ');
                    done++;
                    continue;
                }
            }
        }
        /* a two-byte character is copied whole: its second byte may look like a bracket's */
        if (ch >= 0x80 && r + 1 < end && g_r8(r + 1)) {
            u8 c2 = (u8)g_r8(r + 1);
            g_w8(w++, ch);
            g_w8(w++, c2);
            r += 2;
            continue;
        }
        g_w8(w++, ch);
        r++;
    }
    while (w < r)
        g_w8(w++, 0);
    return done;
}

/* Once a vertical blank after the game has started (its image is in memory by then), on the machine's
 * thread. Whether the texts are in place is read from memory, the first one's first byte (a Japanese
 * string starts with a byte above 0xA0), so a machine started again with a fresh image is done again. */
void hle_locale_frame(void)
{
    if (disp_program != PROGRAM_MAIN)
        return;
    int want = __atomic_load_n(&language, __ATOMIC_RELAXED);
    u32 first = IMAGE_BASE + english[0].at;
    int have = g_r8(first) == (u8)english[0].text[0];
    if (want == have)
        return;
    int done = 0, words = 0;
    if (!want) {
        for (int i = 0; i < ENGLISH_N; i++) {
            u32 a = IMAGE_BASE + english[i].at;
            if (replaced[i])
                for (u32 k = 0; k < row_span(i); k++)
                    g_w8(a + k, own[i][k]);
            done += replaced[i];
            replaced[i] = 0;
        }
        if (notes_kept)
            for (u32 k = 0; k < NOTES_END - NOTES_AT; k++)
                g_w8(IMAGE_BASE + NOTES_AT + k, notes_own[k]);
        notes_kept = 0;
        int back = moved_on ? MOVED_WORDS_N : 0;
        moved_undo();
        fprintf(stderr, "locale: %d texts and %d moved ones back as the game has them\n", done, back);
        return;
    }
    /* first every row is checked against the game's own string, whole (its length, its end and its bytes),
     * and its bytes are kept; then the rows are written, in the table's order (by offset): a row may be the
     * tail of the one before it */
    for (int i = 0; i < ENGLISH_N; i++) {
        u32 a = IMAGE_BASE + english[i].at, len = english[i].len;
        replaced[i] = 0;
        if (row_span(i) > ENGLISH_ROOM || g_r8(a + len) != 0 || crc_of(a, len) != english[i].crc)
            continue;
        for (u32 k = 0; k < row_span(i); k++)
            own[i][k] = (u8)g_r8(a + k);
        replaced[i] = 1;
    }
    for (u32 k = 0; k < NOTES_END - NOTES_AT; k++)
        notes_own[k] = (u8)g_r8(IMAGE_BASE + NOTES_AT + k);
    tails_find();
    notes_kept = 1;
    for (int i = 0; i < ENGLISH_N; i++) {
        if (!replaced[i])
            continue;
        u32 a = IMAGE_BASE + english[i].at, n = (u32)strlen(english[i].text);
        for (u32 k = 0; k < n; k++)
            g_w8(a + k, (u8)english[i].text[k]);
        /* zeros to the old end: the room past it was zeros already */
        for (u32 k = n; k < english[i].len || k == n; k++)
            g_w8(a + k, 0);
        done++;
    }
    for (u32 a = IMAGE_BASE + NOTES_AT; a < IMAGE_BASE + NOTES_END; ) {
        if (!g_r8(a)) {
            a++;
            continue;
        }
        u32 e = a;
        while (e < IMAGE_BASE + NOTES_END && g_r8(e))
            e++;
        words += note_words(a, e);
        a = e;
    }
    int moved = moved_apply();
    fprintf(stderr, "locale: %d of %d texts in English in place, %d of %d pointers to moved ones, "
            "%d words in the command notes\n", done, ENGLISH_N, moved, MOVED_WORDS_N, words);
    if (!done)
        __atomic_store_n(&language, 0, __ATOMIC_RELAXED);      /* another image: not asked again */
}

void hle_locale_install(sh4 *c)
{
    (void)c;
    memset(replaced, 0, sizeof replaced);
    notes_kept = 0;
    moved_on = 0;
    shun_kept = -1;
    if (disp_program != PROGRAM_MAIN)
        return;
    u32 v = global_addr("system_param_value");
    country_at = v ? v + 4 : 0;
    if (!country_at ||
        disp_hook("shun_drink_tint_apply", hook_shun_tint, "locale: Shun Di reddens in every region") ||
        disp_hook("obj_set_materials_tint", hook_materials_tint, "locale: the country back after Shun Di's question")) {
        fprintf(stderr, "locale: Shun Di reddens in Japan only (a name was not found)\n");
        country_at = 0;
    }
}
