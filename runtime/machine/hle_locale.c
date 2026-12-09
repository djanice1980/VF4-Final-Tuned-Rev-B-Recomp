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
 *   strings in its image, drawn with a font that has Latin letters too. english_texts.h lists strings by
 *   their place in the image with the English to put there; a string is replaced only when its bytes are
 *   the ones the English was written for (length and CRC-32), and the English is never longer than the room
 *   the string has. The English is the project's own writing; nothing of the game's text is here.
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

static const struct { u32 at; u32 len; u32 crc; const char *text; } english[] = {
#include "english_texts.h"
};
#define ENGLISH_N (int)(sizeof english / sizeof english[0])

static int language;            /* the host's choice: 0 the game's own, 1 English (any thread) */
/* the game's own bytes of each string replaced, kept while the run lasts so that the choice can be undone
 * (a restart need not load the image again); in memory only */
#define ENGLISH_ROOM 96
static u8 own[ENGLISH_N][ENGLISH_ROOM];
static u8 replaced[ENGLISH_N];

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
    int done = 0;
    for (int i = 0; i < ENGLISH_N; i++) {
        u32 a = IMAGE_BASE + english[i].at, len = english[i].len;
        if (!want) {
            if (replaced[i])
                for (u32 k = 0; k <= len; k++)
                    g_w8(a + k, own[i][k]);
            done += replaced[i];
            replaced[i] = 0;
            continue;
        }
        /* the game's own string, whole: its length, its end and its bytes */
        if (len >= ENGLISH_ROOM || g_r8(a + len) != 0 || crc_of(a, len) != english[i].crc)
            continue;
        for (u32 k = 0; k <= len; k++)
            own[i][k] = (u8)g_r8(a + k);
        u32 n = (u32)strlen(english[i].text);
        for (u32 k = 0; k < n; k++)
            g_w8(a + k, (u8)english[i].text[k]);
        /* zeros to the old end: the room past it was zeros already */
        for (u32 k = n; k < len || k == n; k++)
            g_w8(a + k, 0);
        replaced[i] = 1;
        done++;
    }
    fprintf(stderr, "locale: %d of %d texts %s\n", done, ENGLISH_N, want ? "in English" : "back as the game has them");
    if (want && !done)
        __atomic_store_n(&language, 0, __ATOMIC_RELAXED);      /* another image: not asked again */
}

void hle_locale_install(sh4 *c)
{
    (void)c;
    memset(replaced, 0, sizeof replaced);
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
