/* recomp: which tune the game has loaded (docs/design.md section 134).
 *
 * The game loads every tune into its music bank through two routines of its sound library, as the
 * decompilation names and describes them: stage_sound_banks_load(stage, attract set, how) for a stage's
 * tune (with the attract set flag: the attract sequence's tune instead), and other_bgm_load(kind, how) for
 * the tunes that are no stage's (kind 0 the select screen's, 2 the name entry's, 3 the ending's). A hook at
 * each one's entry keeps what was asked for last. The host reads it to choose a file of the player's; the
 * machine itself never reads it, so it is no part of the machine's state.
 */
#include "hle.h"
#include "dispatch.h"
#include "tables.h"

static int tune;        /* HLE_TUNE_*, or HLE_TUNE_STAGE + the game's stage number */

int hle_music_tune(void)
{
    return __atomic_load_n(&tune, __ATOMIC_RELAXED);
}

static void hook_stage(sh4 *c, routine *r)
{
    (void)r;
    u32 stage = arg(c, 0), attract = arg(c, 1);
    __atomic_store_n(&tune, attract ? HLE_TUNE_ATTRACT : HLE_TUNE_STAGE + (int)(stage & 0xff), __ATOMIC_RELAXED);
}

static void hook_other(sh4 *c, routine *r)
{
    (void)r;
    u32 kind = arg(c, 0);
    int t = kind == 0 ? HLE_TUNE_SELECT : kind == 2 ? HLE_TUNE_NAME_ENTRY : kind == 3 ? HLE_TUNE_ENDING : HLE_TUNE_NONE;
    __atomic_store_n(&tune, t, __ATOMIC_RELAXED);
}

void hle_music_install(sh4 *c)
{
    (void)c;
    if (disp_program != PROGRAM_MAIN)
        return;
    disp_hook("stage_sound_banks_load", hook_stage, "custom music: which stage's tune is loaded");
    disp_hook("other_bgm_load", hook_other, "custom music: which screen's tune is loaded");
}
