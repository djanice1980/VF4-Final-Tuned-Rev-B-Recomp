/* recomp: the dressing room's scene (docs/design.md section 135).
 *
 * The card editor shows the card's fighter standing in the game itself. The scene is one of the game's own
 * fights, held still: the computer players off (cpu_on_off, the debug menu's switch), the second fighter
 * not drawn (disp_sw, the switch the game's item test uses for the same), the round's clock held, the
 * console's drawings left out, the camera fixed (the game's FIX mode) where the host asks. The scenery is
 * the game's stage 18, asked for at the one call that loads a match's stage (stage_load_apply) while the
 * match itself stays on the stage the game chose: a match the game makes on stage 18 loads its fighters as
 * other models, without the card's costume, and draws them through rob_draw_mode_set, left out here.
 *
 * The routines and words are the game's, by the names the decompilation gives them; nothing of the game's
 * data is here. The room changes what the machine does, so it is for a machine that plays no game: the
 * host turns it on for a run of its own and never in a two-PC game.
 */
#include "hle.h"
#include "dispatch.h"
#include "tables.h"
#include "mem.h"
#include "observe.h"

void rt_continue(sh4 *c);       /* runtime/native/rt_native.c */

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MODE_ADVERTISE 1
#define MODE_SELECTOR 2
#define MODE_GAME 3
#define SUB_GAME_ROUND 9        /* GAME_ROUND_DISP: the round's opening */
#define SUB_GAME_DISP 10        /* GAME_DISP: the fight */
#define STAGE_ROOM 18
#define CAMERA_FIX 2

/* the console's drawings a fight makes, and the routine that swaps a fighter's model on stage 18 */
static const char *const left_out[] = {
    "hud_draw", "cns_nn_players_draw", "console_frame_draw", "nickname_disp", "player_plate_draw",
    "credit_display_frame", "rob_draw_mode_set",
};
#define LEFT_OUT_N (int)(sizeof left_out / sizeof left_out[0])

static struct {
    u32 cpu_on_off, disp_sw, round_time, camera, robs, match_stage, stage_cur_no, stage_table, rob_light_num;
} at;
static int usable;      /* every name above and every routine was found */
static int want;        /* the host's switch (any thread) */
static int scene = -1;  /* any thread: -1 the dressing room; else a plain fight on this stage (section 185) */
static int left;        /* the machine's thread: the routines are left out */
static unsigned stages; /* any thread reads: the stages the game's table has, a bit a number (0: not read yet) */
static int on;          /* the machine's thread: the routines are left out */
static int stage_asked; /* this match's stage was loaded as the room's */
static int ready;       /* frames the scene has stood, up to 255 (any thread reads) */
static unsigned entry_t;
static float view_yaw = 135.0f, view_dist = 2.8f, view_fov = 45.0f, view_up = 0.95f;   /* any thread */
static float view_pan_x, view_pan_y;    /* the whole camera moved right and up by so much (any thread) */

/* The look: the card as the editor has it now, its character and the costume to wear. When it differs from
 * what the fighter wears, the game reads it as it reads a card from a unit (card_unpack on the record's
 * bytes, card_record_to_image) and the fighter is loaded again the way the game's item test does it
 * (itmtst_next_chara): rob_reload_chara and rob_reload_costume, the models' banks freed, the fighters'
 * records cleared, rob0_reload and rob1_reload. Those are the game's routines, run at the end of one of
 * its frames (a hook at render_done_wait: the game's own thread of control, where a load can wait for the
 * hardware as the game's loads do). */
#define LOOK_AT 20              /* the record's first byte in a card's 128 (its word 5) */
#define LOOK_N 108              /* the record: what card_unpack reads */
typedef struct {
    u8 card[LOOK_N];
    int chara, costume;         /* costume: the card's set, 0 or 1 (given), then the fighter's costume; -1: as worn */
    int edited;                 /* 0: the card as the unit holds it, which the room's game read itself */
    unsigned gen;               /* 0: none given */
} room_look;
static room_look look;          /* under look_lock */
static char look_lock;
static unsigned look_done;      /* the machine's thread: the last one looked at */
static room_look worn;          /* the machine's thread: what the fighter wears (gen 0: as the game read it) */
static int reloading;           /* the machine's thread: inside the reload's calls */
static int seen;                /* the scene has stood once since the room was asked for (any thread reads) */
static struct {
    u32 reload_chara, reload_costume;
    u32 card_records, entry_flags, costume_swap;
    u32 wait, unpack, to_image, release, bank_free, hands_clear, flags_clear, match_clear, reload0, reload1;
} rl;
static int can_reload;

/* The items that work: a card's four worn items are numbers in the character's own list, and the game
 * wears one only where its entry says so (rob_items_setup: the entry exists for the costume, and with bit
 * 2 of rob_item_flags its slot byte is the slot). The lists are read out of the game's table as it stands
 * in memory (chara_item_table: a character 16 bytes, a count and its entries of 12), per character, per
 * set of the card and per slot a bit an item number, so that an editor offers only those. After them,
 * per set, the items of slot 1 with which the game leaves slot 2 off (bit 2 of the item's own first
 * byte, for an entry of kind 0 or 1). */
#define ITEMS_CHARAS 20
#define ITEMS_BYTES 25          /* a bit an item number, 0 to 199 */
#define ITEMS_SIZE (2 * 4 * ITEMS_BYTES + 2 * ITEMS_BYTES)
static u8 items_ok[ITEMS_CHARAS][ITEMS_SIZE];           /* under look_lock */
static int items_have;          /* any thread reads */
static struct { u32 table, flags; } it;

static void items_read(void)
{
    static u8 ok[ITEMS_CHARAS][ITEMS_SIZE];
    memset(ok, 0, sizeof ok);
    int strict = g_r8(it.flags) >> 2 & 1, any = 0;
    for (u32 ch = 0; ch < ITEMS_CHARAS; ch++) {
        u32 row = it.table + ch * 16u, count = g_r32(row) & 0xffffu, ent = g_r32(row + 4);
        u32 swap = g_r8(rl.costume_swap + ch) & 1u;
        if (count > 199 || ent < 0x0c000000u || ent >= 0x0d000000u - 199u * 12u)
            continue;
        for (u32 k = 0; k < count; k++) {
            u32 e = ent + k * 12u, n = k + 1;
            int slot = (signed char)g_r8(e);
            for (u32 set = 0; set < 2; set++) {
                u32 costume = set ^ swap;
                int kind = (signed char)g_r8(e + 1 + costume);
                u32 data = g_r32(e + 4 + 4 * costume);
                if (kind == -1 || !data)
                    continue;
                for (u32 i = 0; i < 4; i++)
                    if (!strict || slot == (int)i) {
                        ok[ch][(set * 4 + i) * ITEMS_BYTES + (n >> 3)] |= (u8)(1u << (n & 7));
                        any = 1;
                    }
                if ((kind == 0 || kind == 1) && (!strict || slot == 0) && data >= 0x0c000000u &&
                    data < 0x0d000000u && (g_r8(data) & 4))
                    ok[ch][(8 + set) * ITEMS_BYTES + (n >> 3)] |= (u8)(1u << (n & 7));
            }
        }
    }
    if (!any)
        return;         /* the table is not there yet */
    while (__atomic_test_and_set(&look_lock, __ATOMIC_ACQUIRE))
        ;
    memcpy(items_ok, ok, sizeof ok);
    __atomic_clear(&look_lock, __ATOMIC_RELEASE);
    __atomic_store_n(&items_have, 1, __ATOMIC_RELAXED);
}

static void w_float(u32 a, float f)
{
    u32 w;
    memcpy(&w, &f, 4);
    g_w32(a, w);
}

static float r_float(u32 a)
{
    u32 w = g_r32(a);
    float f;
    memcpy(&f, &w, 4);
    return f;
}

/* The card's two moves (docs/design.md section 140). A card's bits "move A" and "move B" each choose
 * between two moves on one command: the character's command script holds, per bit, an instruction
 * "this move if the card's bit is set" (the game's script operation 77) followed by the move played
 * otherwise. Both numbers are read here out of the script as the game loaded it: each of the fighter's
 * control sets is walked by the instruction sizes of the game's own table (move_script_ops), and per bit
 * the first pair of two different moves is kept. The room plays one by writing it to the fighter's
 * pending request (rob_action_request_take moves a pending request into the request), the way the game's
 * own collision code asks for a move, and when the fighter stands again puts both fighters back where
 * they stood. */
#define ROB_CHARA 0x01
#define ROB_MOVE_NO 0x08
#define ROB_HEADING 0x0c        /* heading and facing, two words */
#define ROB_LIFE 0x10
#define ROB_OPP 0x34
#define ROB_CTRL 0x48
#define ROB_ACTION 0x60
#define ROB_PENDING 0x68
#define ROB_PLACE 0x7c          /* the floor's heights and the four places: 0x38 bytes */
#define ROB_PLACE_N 0x38
#define ROB_LIFE_MAX 0xf8
#define CTRL_SETS 0x5c
#define OP_MOVE_IF_CARD 77
#define MOVE_AWAY 2.5f          /* the second fighter stands so much farther off */
static struct {
    u32 ops;                    /* move_script_ops: 8 bytes an operation, the handler and the size */
    int chara;                  /* the character the pairs are of; -1: to be read */
    u32 pair[2][2];             /* [the card's bit][0: clear, 1: set]; 0: none */
    int phase, t, still, rest;  /* 0: standing; 1: a move plays */
    int home;                   /* the places are kept */
    u32 idle;                   /* the move number of standing */
    u8 place[2][ROB_PLACE_N];
    u32 heading[2];
    int last;                   /* the move asked for when the last one started */
    int hold;                   /* vertical blanks the camera stays after the fighter is put back */
} mv;
static int mv_ask = -1;         /* any thread: -1 none, else the card's bit * 2 + its value */

void hle_room_move(int which, int version)
{
    __atomic_store_n(&mv_ask, which < 0 || which > 1 ? -1 : which * 2 + (version & 1), __ATOMIC_RELAXED);
}

static int in_ram(u32 a)
{
    return a >= 0x0c000000u && a < 0x0e000000u - 0x40u;     /* the main memory: 32 MiB */
}

static void moves_read(u32 rob)
{
    memset(mv.pair, 0, sizeof mv.pair);
    mv.chara = (int)g_r8(rob + ROB_CHARA);
    u32 ctrl = g_r32(rob + ROB_CTRL), sets = in_ram(ctrl) ? g_r32(ctrl + CTRL_SETS) : 0, list[9];
    int n = 0;
    if (!mv.ops || !in_ram(sets))
        return;
    while (n < 9 && in_ram(list[n] = g_r32(sets + 4u * (u32)n)))
        n++;
    for (int s = 0; s + 1 < n; s++) {
        u32 pc = list[s] + 0x20u, stop = g_r32(list[s] + 24u);
        if (stop <= list[s] || stop > list[s + 1])
            stop = list[s + 1];         /* a set with no table: up to the next one */
        for (int guard = 0; pc + 12u <= stop && guard < 40000; guard++) {
            u32 op = g_r8(pc), size = op < 80 ? g_r32(mv.ops + op * 8u + 4u) : 4;
            if (size < 4 || size > 16 || (size & 3))
                size = 4;
            if (op == OP_MOVE_IF_CARD && g_r8(pc + 1) < 2) {
                u32 bit = g_r8(pc + 1), set = g_r32(pc + 4) & 0x7fffu, clear = 0, q = pc + size;
                for (int k = 0; k < 6 && q + 8u <= stop && !clear; k++) {
                    u32 o = g_r8(q), z = o < 80 ? g_r32(mv.ops + o * 8u + 4u) : 4;
                    if (o == 2 || o == 3 || o == 45 || o == 46 || o == 59)      /* the operations that play a move */
                        clear = g_r32(q + 4) & 0x7fffu;
                    q += z >= 4 && z <= 16 ? z : 4;
                }
                if (set && clear && set != clear && !mv.pair[bit][1]) {
                    mv.pair[bit][0] = clear;
                    mv.pair[bit][1] = set;
                }
            }
            pc += size;
        }
    }
    fprintf(stderr, "room: character %d: move A %u or %u, move B %u or %u\n", mv.chara, mv.pair[0][0], mv.pair[0][1],
            mv.pair[1][0], mv.pair[1][1]);
}

static void places_keep(u32 rob, u32 opp)
{
    /* the second fighter farther off along the line between the two, so that no move reaches it */
    float dx = r_float(opp + 0x84) - r_float(rob + 0x84), dz = r_float(opp + 0x8c) - r_float(rob + 0x8c);
    float d = sqrtf(dx * dx + dz * dz);
    if (d > 0.1f && d < 6.0f)
        for (u32 v = 0x84; v < 0xb4; v += 12) {
            w_float(opp + v, r_float(opp + v) + dx / d * MOVE_AWAY);
            w_float(opp + v + 8, r_float(opp + v + 8) + dz / d * MOVE_AWAY);
        }
    for (int i = 0; i < 2; i++) {
        u32 r = i ? opp : rob;
        for (u32 k = 0; k < ROB_PLACE_N; k++)
            mv.place[i][k] = (u8)g_r8(r + ROB_PLACE + k);
        mv.heading[i] = g_r32(r + ROB_HEADING);
    }
    mv.idle = g_r16(rob + ROB_MOVE_NO);
    mv.home = 1;
}

static void places_back(u32 rob, u32 opp)
{
    for (int i = 0; i < 2; i++) {
        u32 r = i ? opp : rob;
        for (u32 k = 0; k < ROB_PLACE_N; k++)
            g_w8(r + ROB_PLACE + k, mv.place[i][k]);
        g_w32(r + ROB_HEADING, mv.heading[i]);
    }
}

static int force_reload;        /* the machine's thread: the fighter is loaded again whatever it wears */

/* once a vertical blank while the scene stands */
static void moves_frame(void)
{
    u32 rob = at.robs, opp = g_r32(rob + ROB_OPP);
    if (!in_ram(opp))
        return;
    g_w16(rob + ROB_LIFE, g_r16(rob + ROB_LIFE_MAX));
    g_w16(opp + ROB_LIFE, g_r16(opp + ROB_LIFE_MAX));
    int ask = __atomic_load_n(&mv_ask, __ATOMIC_RELAXED);
    u32 no = g_r16(rob + ROB_MOVE_NO);
    if (mv.phase == 1) {
        mv.t++;
        /* standing: the action's kind 1 (a move of a stance ends standing in that stance, with another
         * move number than the one the fighter stood in at first) */
        mv.still = mv.t > 8 && g_r32(rob + ROB_ACTION) >> 24 == 1 ? mv.still + 1 : 0;
        if (mv.still >= 12 || mv.t > 600) {
            if (mv.still < 12 || no != mv.idle)
                force_reload = 1;       /* it stands otherwise than at first, or never stood: loaded anew */
            places_back(rob, opp);
            mv.phase = 0;
            mv.rest = 50;
            mv.hold = 2;
        }
        return;
    }
    if (ask < 0)
        return;
    if (mv.chara != (int)g_r8(rob + ROB_CHARA))
        moves_read(rob);
    if (!mv.home)
        places_keep(rob, opp);
    if (ask != mv.last && mv.rest > 12)
        mv.rest = 12;                   /* another move chosen: shown soon */
    if (mv.rest > 0) {
        mv.rest--;
        return;
    }
    u32 move = mv.pair[ask >> 1][ask & 1];
    if (!move || no != mv.idle || force_reload)
        return;
    g_w32(rob + ROB_PENDING, move);
    mv.last = ask;
    mv.phase = 1;
    mv.t = mv.still = 0;
}

int hle_room_items(int chara, unsigned char *out)
{
    if (chara < 0 || chara >= ITEMS_CHARAS || !__atomic_load_n(&items_have, __ATOMIC_RELAXED))
        return 0;
    while (__atomic_test_and_set(&look_lock, __ATOMIC_ACQUIRE))
        ;
    memcpy(out, items_ok[chara], sizeof items_ok[chara]);
    __atomic_clear(&look_lock, __ATOMIC_RELEASE);
    return 1;
}

void hle_room_look(const unsigned char *card, int chara, int costume, int edited)
{
    while (__atomic_test_and_set(&look_lock, __ATOMIC_ACQUIRE))
        ;
    memcpy(look.card, card + LOOK_AT, LOOK_N);
    look.chara = chara;
    look.costume = costume;
    look.edited = edited;
    if (!++look.gen)
        look.gen = 1;
    __atomic_clear(&look_lock, __ATOMIC_RELEASE);
}

int hle_room_seen(void)
{
    return __atomic_load_n(&seen, __ATOMIC_RELAXED);
}

unsigned hle_room_stages(void)
{
    return __atomic_load_n(&stages, __ATOMIC_RELAXED);
}

void hle_room_scene(int stage)
{
    if ((stage < 0 || stage > 31 ? -1 : stage) != __atomic_load_n(&scene, __ATOMIC_RELAXED)) {
        __atomic_store_n(&seen, 0, __ATOMIC_RELAXED);       /* another scene: this one is not shown as it */
        __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&scene, stage < 0 || stage > 31 ? -1 : stage, __ATOMIC_RELAXED);
}

static int scene_now(void)
{
    return __atomic_load_n(&scene, __ATOMIC_RELAXED);
}

void hle_room_want(int w)
{
    __atomic_store_n(&want, w, __ATOMIC_RELAXED);
}

int hle_room_wanted(void)
{
    return __atomic_load_n(&want, __ATOMIC_RELAXED) && usable;
}

int hle_room_ready(void)
{
    return __atomic_load_n(&ready, __ATOMIC_RELAXED) >= 30;
}

void hle_room_view(float yaw_degrees, float distance, float fov_degrees, float up, float pan_x, float pan_y)
{
    u32 w[4];
    float v[4] = { yaw_degrees, distance, fov_degrees, up };
    memcpy(w, v, sizeof w);
    __atomic_store_n((u32 *)&view_yaw, w[0], __ATOMIC_RELAXED);
    __atomic_store_n((u32 *)&view_dist, w[1], __ATOMIC_RELAXED);
    __atomic_store_n((u32 *)&view_fov, w[2], __ATOMIC_RELAXED);
    __atomic_store_n((u32 *)&view_up, w[3], __ATOMIC_RELAXED);
    memcpy(w, &pan_x, 4);
    memcpy(w + 1, &pan_y, 4);
    __atomic_store_n((u32 *)&view_pan_x, w[0], __ATOMIC_RELAXED);
    __atomic_store_n((u32 *)&view_pan_y, w[1], __ATOMIC_RELAXED);
}

static float view_get(const float *p)
{
    u32 w = __atomic_load_n((const u32 *)p, __ATOMIC_RELAXED);
    float f;
    memcpy(&f, &w, 4);
    return f;
}

static void leave_out(int out)
{
    on = out;
    if (out && scene_now() >= 0)    /* a plain fight: everything of it is drawn */
        return;
    if (!out && !left)
        return;
    left = out;
    for (int i = 0; i < LEFT_OUT_N; i++) {
        routine *r = routine_by_name(left_out[i]);
        if (!r)
            continue;
        if (out) {
            r->kind = RK_HOST;
            r->host = hle_nothing;
            r->why = "dressing room: not drawn while the room is up";
            disp_set_flag(r, DF_HOST, 1);
        } else {
            r->kind = RK_ORIGINAL;
            r->host = NULL;
            if (!r->hook)
                disp_set_flag(r, DF_HOST, 0);
        }
    }
    on = out;
}

/* stage_load_apply(stage): the one call that loads a match's stage (game_mask) */
static void hook_stage_load(sh4 *c, routine *r)
{
    (void)r;
    if (!on || game_mode_main() != MODE_GAME)
        return;
    int sc = scene_now();
    if (sc >= 0) {      /* the match is on that stage too: its lights, its floor, its walls */
        c->r[4] = (u32)sc;
        g_w32(at.match_stage, (u32)sc);
    } else
        c->r[4] = STAGE_ROOM;
    stage_asked = 1;
}

/* stage_lights_load(): reads rob_light_num, which stage_apply has just set from the stage's record. The
 * room's stage lights a fighter dimly; the fighter keeps the lights of the stage the match is on */
static void hook_lights(sh4 *c, routine *r)
{
    (void)c;
    (void)r;
    if (!on || !stage_asked || scene_now() >= 0)
        return;
    u32 rec = g_r32(at.stage_table + 4u * (g_r32(at.match_stage) & 0x1f));
    if (rec)
        g_w16(at.rob_light_num, g_r16(rec + 0x16));
}

static void room_call2(sh4 *c, u32 routine_at, u32 a0, u32 a1, u32 back)
{
    c->r[4] = a0;
    c->r[5] = a1;
    c->pr = back;
    c->pc = routine_at;
    rt_continue(c);
}

static void room_call(sh4 *c, u32 routine_at, u32 a0, u32 back)
{
    c->r[4] = a0;
    c->pr = back;
    c->pc = routine_at;
    rt_continue(c);
}

/* render_done_wait(): the end of a frame of the game's */
static void hook_frame_end(sh4 *c, routine *r)
{
    if (!on || !can_reload || reloading || !hle_room_ready() || scene_now() >= 0)
        return;
    if (it.table && it.flags && !__atomic_load_n(&items_have, __ATOMIC_RELAXED))
        items_read();
    while (__atomic_test_and_set(&look_lock, __ATOMIC_ACQUIRE))
        ;
    room_look l = look;
    __atomic_clear(&look_lock, __ATOMIC_RELEASE);
    if (!l.gen || (l.gen == look_done && !force_reload))
        return;
    look_done = l.gen;
    /* The editor's costume is the card's: its first or second set of colors and items. Which of the
     * fighter's two costumes wears the first set is the game's own table, a byte a character
     * (chara_costume_swap, as rob_items_setup reads it): Sarah's first set is on her costume 1. */
    if (l.costume >= 0)
        l.costume = (l.costume ^ (int)g_r8(rl.costume_swap + ((u32)l.chara % 20u))) & 1;
    else
        l.costume = worn.gen ? worn.costume : (int)g_r8(rl.reload_costume) & 1;
    if (!worn.gen && !l.edited) {
        worn = l;       /* the card the room's game read from the unit itself: nothing to load */
        return;
    }
    if (worn.gen && worn.chara == l.chara && worn.costume == l.costume && !memcmp(worn.card, l.card, LOOK_N) &&
        !force_reload)
        return;
    if (mv.phase) {     /* a move plays: loaded when the fighter stands again */
        look_done = 0;
        return;
    }
    force_reload = 0;
    worn = l;
    mv.chara = -1;
    mv.home = 0;
    /* the processor as the game has it here, back as it was after the calls (the memory keeps what
     * they did; time has passed) */
    sh4 before = *c;
    reloading = 1;
    __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
    static const u8 banks[] = { 5, 6, 7, 8, 0xd, 0xe, 0xf, 0x10, 0x11, 0x12, 0x13, 0x14 };
    u32 back = r->addr;
    /* the record's bytes on the stack, beneath the game's own, and the calls' stack beneath them */
    u32 buf = (c->r[15] - 0x100u) & ~3u;
    for (u32 i = 0; i < LOOK_N; i++)
        g_w8(buf + i, l.card[i]);
    c->r[15] = buf - 0x40u;
    room_call2(c, rl.unpack, 0, buf, back);
    room_call(c, rl.to_image, 0, back);
    /* The game dresses a fighter from a card only for a side that entered with one whose record is in
     * use (rob_items_setup: bit 2 of the side's entry flags, and the record's word at +0x104). The
     * room's game may have started with no card in the unit, so both are set for player 1. */
    g_w32(rl.card_records + 0x104, 1);
    g_w8(rl.entry_flags, g_r8(rl.entry_flags) | 4);
    g_w8(rl.reload_chara, (u32)l.chara);
    g_w8(rl.reload_costume, (u32)l.costume);
    room_call(c, rl.release, at.robs, back);
    for (size_t i = 0; i < sizeof banks; i++)
        room_call(c, rl.bank_free, banks[i], back);
    room_call(c, rl.hands_clear, 0, back);
    room_call(c, rl.hands_clear, 1, back);
    room_call(c, rl.flags_clear, 0, back);
    room_call(c, rl.match_clear, 0, back);
    room_call(c, rl.reload0, 0, back);
    room_call(c, rl.reload1, 0, back);
    u64 cycles = c->cycles, insns = c->insns;
    int stop = c->stop;
    *c = before;
    c->cycles = cycles;
    c->insns = insns;
    c->stop = stop;
    c->next_event = 0;
    reloading = 0;
    __atomic_store_n(&ready, 20, __ATOMIC_RELAXED);     /* ten frames more before it is shown */
}

void hle_room_install(sh4 *c)
{
    (void)c;
    usable = 0;
    if (disp_program != PROGRAM_MAIN)
        return;
    static const struct { const char *name; u32 *to; } names[] = {
        { "cpu_on_off", &at.cpu_on_off }, { "disp_sw", &at.disp_sw }, { "round_time_float", &at.round_time },
        { "camera", &at.camera }, { "robs", &at.robs }, { "match_stage", &at.match_stage },
        { "stage_cur_no", &at.stage_cur_no }, { "stage_table", &at.stage_table },
        { "rob_light_num", &at.rob_light_num },
    };
    int missing = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        *names[i].to = global_addr(names[i].name);
        if (!*names[i].to) {
            fprintf(stderr, "room: no global named %s\n", names[i].name);
            missing++;
        }
    }
    for (int i = 0; i < LEFT_OUT_N; i++)
        if (!routine_by_name(left_out[i])) {
            fprintf(stderr, "room: no routine named %s\n", left_out[i]);
            missing++;
        }
    if (disp_hook("stage_load_apply", hook_stage_load, "dressing room: the room's scenery for the match's stage"))
        missing++;
    if (disp_hook("stage_lights_load", hook_lights, "dressing room: the fighter keeps the match's own lights"))
        missing++;
    usable = !missing;
    /* the reload: without one of its names the room stands, with the card as the game read it */
    static const struct { const char *name; u32 *to; } gl[] = {
        { "rob_reload_chara", &rl.reload_chara }, { "rob_reload_costume", &rl.reload_costume },
        { "card_records", &rl.card_records }, { "side_entry_flags", &rl.entry_flags },
        { "chara_costume_swap", &rl.costume_swap },
    };
    static const struct { const char *name; u32 *to; } rn[] = {
        { "card_unpack", &rl.unpack }, { "card_record_to_image", &rl.to_image },
        { "render_done_wait", &rl.wait }, { "rob_disp_release", &rl.release }, { "objbank_free", &rl.bank_free },
        { "rob_hand_models_clear", &rl.hands_clear }, { "robs_flags_clear", &rl.flags_clear },
        { "robs_match_clear", &rl.match_clear }, { "rob0_reload", &rl.reload0 }, { "rob1_reload", &rl.reload1 },
    };
    int lacking = 0;
    for (size_t i = 0; i < sizeof gl / sizeof gl[0]; i++)
        if (!(*gl[i].to = global_addr(gl[i].name))) {
            fprintf(stderr, "room: no global named %s (no reload)\n", gl[i].name);
            lacking++;
        }
    for (size_t i = 0; i < sizeof rn / sizeof rn[0]; i++) {
        routine *r = routine_by_name(rn[i].name);
        if (!r) {
            fprintf(stderr, "room: no routine named %s (no reload)\n", rn[i].name);
            lacking++;
        } else {
            *rn[i].to = r->addr;
        }
    }
    can_reload = usable && !lacking &&
                 !disp_hook("render_done_wait", hook_frame_end, "dressing room: the fighter loaded again at a frame's end");
    it.table = global_addr("chara_item_table");
    it.flags = global_addr("rob_item_flags");
    if (!it.table || !it.flags)
        fprintf(stderr, "room: no global named chara_item_table or rob_item_flags (the editor offers every item number)\n");
    __atomic_store_n(&items_have, 0, __ATOMIC_RELAXED);
    mv.ops = global_addr("move_script_ops");
    if (!mv.ops)
        fprintf(stderr, "room: no global named move_script_ops (the card's moves are not played)\n");
    reloading = 0;
    look_done = 0;
    on = 0;
    stage_asked = 0;
    entry_t = 0;
    __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
}

/* Once per vertical blank, on the machine's thread, after the host's controls are known. Returns 1 while
 * the room is wanted, and then *player and *coin are the controls of player 1 for this vertical blank:
 * the ones that take the game from its attract sequence into a fight, none once the scene stands. */
int hle_room_frame(sh4 *c, unsigned *player, int *coin)
{
    (void)c;
    int w = hle_room_wanted();
    if (w != on) {
        leave_out(w);
        stage_asked = 0;
        entry_t = 0;
        __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&seen, 0, __ATOMIC_RELAXED);
        worn.gen = 0;
        look_done = 0;
        mv.chara = -1;
        mv.phase = mv.home = mv.rest = mv.hold = 0;
        mv.last = -1;
        force_reload = 0;
    }
    if (!on)
        return 0;
    *player = 0;
    *coin = 0;
    int m = game_mode_main(), s = game_mode_sub();
    if (m != MODE_GAME) {
        __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
        stage_asked = 0;
        /* a coin, then Start, then the first button through the select screens; each held six vertical
         * blanks, one a second */
        unsigned t = entry_t++ % 60;
        if (m == MODE_ADVERTISE) {
            if (entry_t <= 60)
                *coin = t < 6;
            else
                *player = t < 6 ? 0x100 : 0;        /* Start */
        } else if (m == MODE_SELECTOR) {
            *player = t < 6 ? 0x10 : 0;             /* P */
        }
        return 1;
    }
    entry_t = 61;       /* a game over leads back through Start, not another coin */
    if (scene_now() >= 0) {
        /* a plain fight that does not end: the clock held, both fighters' lives full */
        if (s != SUB_GAME_DISP) {
            __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
            return 1;
        }
        if (!__atomic_load_n(&stages, __ATOMIC_RELAXED)) {
            /* the stages the game has: the numbers whose record its own table names */
            unsigned have = 0;
            for (u32 n = 0; n < 32; n++)
                if (in_ram(g_r32(at.stage_table + 4u * n)))
                    have |= 1u << n;
            /* of those, the ones with scenery: found by standing a fight on each (section 185); the others
             * are a bare floor in the dark, and two do not load */
            have &= 0x01ff083fu;
            __atomic_store_n(&stages, have, __ATOMIC_RELAXED);
            fprintf(stderr, "room: the game's stages: %08x\n", have);
        }
        w_float(at.round_time, 1800.0f);
        u32 opp = g_r32(at.robs + ROB_OPP);
        g_w16(at.robs + ROB_LIFE, g_r16(at.robs + ROB_LIFE_MAX));
        if (in_ram(opp))
            g_w16(opp + ROB_LIFE, g_r16(opp + ROB_LIFE_MAX));
        int k = __atomic_load_n(&ready, __ATOMIC_RELAXED);
        if (k < 255)
            __atomic_store_n(&ready, k + 1, __ATOMIC_RELAXED);
        if (k + 1 >= 30)
            __atomic_store_n(&seen, 1, __ATOMIC_RELAXED);
        return 1;
    }
    g_w32(at.disp_sw + 4, 3);
    if (stage_asked)
        g_w32(at.stage_cur_no, g_r32(at.match_stage));
    if (s < SUB_GAME_ROUND)
        return 1;
    g_w32(at.cpu_on_off, 1);
    if (s != SUB_GAME_DISP) {
        __atomic_store_n(&ready, 0, __ATOMIC_RELAXED);
        return 1;
    }
    w_float(at.round_time, 1800.0f);
    /* the camera: the game's FIX mode, its eye on a circle around fighter 1 */
    float yaw = view_get(&view_yaw) * 3.14159265f / 180.0f, dist = view_get(&view_dist);
    float tx = r_float(at.robs + 0x84), ty = r_float(at.robs + 0x88) + view_get(&view_up), tz = r_float(at.robs + 0x8c);
    /* While a move plays the fighter's place stays where the move began and its body goes on (rob +0x90):
     * the camera's target follows the body, a share of the way each vertical blank, and is the place
     * again when the fighter is put back */
    static float follow_x, follow_z;
    if (mv.phase == 1) {
        follow_x += (r_float(at.robs + 0x90) - follow_x) * 0.35f;
        follow_z += (r_float(at.robs + 0x98) - follow_z) * 0.35f;
        tx = follow_x;
        tz = follow_z;
    } else if (mv.hold > 0) {       /* the figure drawn is the last frame's: the camera a moment more */
        mv.hold--;
        tx = follow_x;
        tz = follow_z;
    } else {
        follow_x = tx;
        follow_z = tz;
    }
    /* the camera moved sideways and up whole (eye and target alike): the fighter then stands off the
     * picture's middle with no turn of the view */
    float pan_x = view_get(&view_pan_x), pan_y = view_get(&view_pan_y);
    tx += pan_x * cosf(yaw);
    tz -= pan_x * sinf(yaw);
    ty += pan_y;
    float ex = tx + dist * sinf(yaw), ez = tz + dist * cosf(yaw), fov = view_get(&view_fov);
    g_w8(at.camera + 0x40, CAMERA_FIX);
    w_float(at.camera + 0x00, ex);
    w_float(at.camera + 0x04, ty);
    w_float(at.camera + 0x08, ez);
    w_float(at.camera + 0x0c, ex);
    w_float(at.camera + 0x10, ty);
    w_float(at.camera + 0x14, ez);
    w_float(at.camera + 0x18, tx);
    w_float(at.camera + 0x1c, ty);
    w_float(at.camera + 0x20, tz);
    w_float(at.camera + 0x4c, fov);
    w_float(at.camera + 0x54, fov);
    g_w32(at.camera + 0x68, 0);
    if (reloading)      /* a vertical blank inside the reload's calls: not shown */
        return 1;
    int n = __atomic_load_n(&ready, __ATOMIC_RELAXED);
    if (n < 255)
        __atomic_store_n(&ready, n + 1, __ATOMIC_RELAXED);
    if (n + 1 >= 30) {
        __atomic_store_n(&seen, 1, __ATOMIC_RELAXED);
        moves_frame();
    }
    return 1;
}
