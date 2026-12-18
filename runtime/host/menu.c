/* The game's own menu: see menu.h. */
#include "menu.h"

#include <string.h>

#include "card_editor.h"
#include "cards.h"
#include "options.h"
#include "controls.h"
#include "ui.h"
#include "updates.h"

/* section 169: TAB_PICTURE is the tab named Graphics. TAB_PIPE is no tab: its Pipeline page, opened from
 * that tab's Pipeline row (section 162's rows), with the Graphics tab still the one marked */
enum { TAB_GAME, TAB_CARDS, TAB_PICTURE, TAB_SOUND, TAB_PAD, TAB_KEYS, TABS, TAB_PIPE = TABS, TAB_HDR, TABS_ALL };
static const char *const tab_names[TABS] = { "Game", "Cards", "Graphics", "Sound", "Gamepad", "Keyboard" };

/* a row: an option (options.h), one of these actions, or a control */
enum { A_RESUME = OPT_COUNT, A_TEST, A_RESTART, A_UPDATES, A_KOFI, A_LAUNCHER, A_QUIT, A_EDIT1, A_EDIT2, A_CONTROL,
       A_CODE, A_HDRROOM, A_STAGE };

#define ROWS 26
#define ROWS_X 70.0f        /* the rows' place on the panel (menu_draw), for the mouse */
#define ROWS_W 640.0f
#define ROW_H 39.0f
/* the Upscaler row (docs/design.md sections 122 and 127) */
#define UPSCALER_ROW OPT_UPSCALER,
static const int tab_rows[TABS_ALL][ROWS] = {
    [TAB_GAME] = { A_RESUME, A_CODE, OPT_CREDITS, OPT_NETWORK, OPT_REGION, OPT_LANGUAGE, OPT_LATENCY, A_TEST, A_RESTART, A_UPDATES,
                   A_KOFI, A_LAUNCHER, A_QUIT, -1 },
    [TAB_CARDS] = { OPT_CARD1, A_EDIT1, OPT_CARD2, A_EDIT2, OPT_CARDS, -1 },
    [TAB_PICTURE] = { OPT_PROFILE, OPT_FULLSCREEN, OPT_PICTURE, OPT_SCREENMODE, OPT_DISPLAY, OPT_WINDOW, OPT_FILTER,
                      OPT_RENDERER, OPT_PIPELINE, OPT_SCALE, UPSCALER_ROW OPT_OCCLUSION, OPT_RAYTRACING, OPT_RAYQUALITY,
                      OPT_LIGHTING, OPT_DETAIL, OPT_SKIP, OPT_PACING, OPT_LIMITER, OPT_VRR, A_HDRROOM, OPT_STATS, -1 },
    /* section 162: the two cards and the screen, to read; then what chooses between them */
    [TAB_PIPE] = { OPT_PIPE_BACK, OPT_GFX_DRAWS, OPT_GFX_SHOWS, OPT_GFX_ADVICE, OPT_RENDERER, OPT_GPU, OPT_LIMITER,
                   OPT_HANDOVER, -1 },
    /* section 185: the page Adjust HDR opens: a fight on a stage of the player's choice above these rows */
    [TAB_HDR] = { OPT_HDR, OPT_PAPERWHITE, OPT_HIGHLIGHTS, A_STAGE, OPT_BOOST, OPT_BOOST_STAGE, OPT_BOOST_FIGHTERS,
                  OPT_BOOST_DISPLAY, OPT_BOOST_MENU, -1 },
    [TAB_SOUND] = { OPT_VOLUME, OPT_MUSICVOLUME, OPT_SOUND, -1 },
};
static int shown_rows[TABS_ALL][ROWS], nshown[TABS_ALL];   /* tab_rows without Updates and the launcher outside a release folder */

static settings *s;
static menu_run run;
static settings before;     /* as it was when opened */
static int tab, row, top, armed = -1; /* armed: Restart or Quit, chosen once (the second choice does it) */
static int notice, notice_focus;    /* MENU_NOTICE_* (0 none); the Ko-fi notice's buttons: 0 Support on Ko-fi, 1 Close */
static int kofi_said = -1;          /* the Ko-fi page was opened (1) or not (0) since the menu opened */
/* for the mouse: the last drawing's target (0 until it is drawn after
 * opening: the hit tests are its), the notice's buttons and Ko-fi's badge
 * (logical units; w 0 when not drawn) */
static int drawn_w, drawn_h;
static SDL_FRect room_box;      /* the card editor's see-through box as last drawn (w 0: none) */
static int scene_stage;         /* section 185: the stage Adjust HDR shows (the game's number) */
static float rows_x_now = 70.0f, rows_w_now = 640.0f;   /* where the rows were drawn last, for the mouse */

/* the card editor with the dressing room: its rows are narrower, the fighter's box stands beside them */
#define ED_ROOM_ROWS_W 440.0f
#define ED_ROOM_W 250.0f

static float ed_rows_w(void)
{
    return run.room_now && run.room_now() >= 0 ? ED_ROOM_ROWS_W : ROWS_W;
}

int menu_room_box(float *x, float *y, float *w, float *h)
{
    if (room_box.w <= 0)
        return 0;
    *x = room_box.x;
    *y = room_box.y;
    *w = room_box.w;
    *h = room_box.h;
    return 1;
}
static SDL_FRect notice_btn[2], badge_at;

/* the card editor (docs/design.md section 42): in the tabs' place while it
 * is up, on the card in ed_name; its ring name note (typing) over it */
static int ed_on, ed_held;          /* ed_held: a game is using the card (its Save waits for the game) */
static card_editor ed;
static char ed_name[CARD_NAME_MAX];
static int ed_side;                     /* whose card the editor is on (0, 1) */
static Uint8 ed_card[CARD_SIZE];        /* the card the editor opened on (the dressing room shows it as edited) */
static int asking, ask_focus;       /* leaving a changed card: 0 Save, 1 Don't save, 2 Keep editing */
static SDL_FRect ask_btn[3];
static int typing, ty_fresh, ty_focus;      /* ty_focus: 0 OK, 1 Cancel */
static unsigned edits;              /* Saves so far: the Cards tab reads its card again after one */
static char ty_text[CARD_NAME_LEN + 1];
static SDL_FRect ty_btn[2];         /* OK, Cancel */
#define HELD_NOTE "A game is using this card. Save keeps the changes, and they go onto the card when the game lets " \
                  "go of it; the game's own (the record, games left) stay."

void menu_open(settings *cfg, const menu_run *r)
{
    s = cfg;
    run = *r;
    before = *cfg;
    tab = TAB_GAME;
    row = top = 0;
    armed = -1;
    notice = 0;
    kofi_said = -1;
    drawn_w = drawn_h = 0;
    ed_on = typing = asking = 0;
    for (int t = 0; t < TABS_ALL; t++) {
        nshown[t] = 0;
        for (int i = 0; i < ROWS && tab_rows[t][i] >= 0; i++) {
            int id = tab_rows[t][i];
            /* a two-PC game runs on both PCs alike: the test menu, a restart and the cards in the
             * units would change one of them only (the Cards tab keeps its Card units row) */
            if (run.session && (id == A_TEST || id == A_RESTART || id == OPT_CARD1 || id == OPT_CARD2 ||
                                id == A_EDIT1 || id == A_EDIT2))
                continue;
            if (id == A_CODE && !run.join_code)     /* the host of a two-PC game only */
                continue;
            if (id == OPT_LATENCY && !run.session)  /* a two-PC game only (the launcher's Settings always) */
                continue;
            if ((id != A_UPDATES || gu_state() != GU_OFF) && (id != A_LAUNCHER || gu_launcher()))
                shown_rows[t][nshown[t]++] = id;
        }
    }
}

void menu_open_notice(settings *cfg, const menu_run *r, int kind)
{
    menu_open(cfg, r);
    notice = kind;
    notice_focus = 1;       /* Close (Ko-fi's): a button pressed as the notice comes up opens no browser */
}

void menu_kofi(int opened)
{
    kofi_said = opened != 0;
}

static char mode_what[96];      /* "Keep this screen mode?": the mode in words, and the seconds left */
static int mode_left;

void menu_mode_ask(const char *what, int seconds)
{
    SDL_strlcpy(mode_what, what ? what : "", sizeof mode_what);
    mode_left = seconds;
    notice = MENU_NOTICE_MODE;
    notice_focus = 1;           /* Go back: a key pressed blind does not keep a mode that shows nothing */
}

void menu_mode_left(int seconds)
{
    mode_left = seconds;
}

void menu_mode_done(void)
{
    if (notice == MENU_NOTICE_MODE)
        notice = 0;
}

int menu_changed(void)
{
    return s && memcmp(s, &before, sizeof before) != 0;
}

/* the Gamepad and Keyboard tabs: the controls pages (runtime/ui/controls.h),
 * as the launcher's Settings has them (docs/design.md section 72) */
static ctl_page ctl;
static int controls_tab(void)
{
    return tab == TAB_PAD || tab == TAB_KEYS;
}

static int rows_in(int t)
{
    return t == TAB_PAD || t == TAB_KEYS ? ctl_count(&ctl) : nshown[t];
}

static int row_id(int r)
{
    return controls_tab() ? A_CONTROL : shown_rows[tab][r];
}

/* to tab t: its first row, or the controls page it is */
static void tab_to(int t)
{
    tab = t;
    row = top = 0;
    if (controls_tab())
        ctl_open(&ctl, tab == TAB_PAD);
}

/* section 169: into the Pipeline page, on its first row to read; and back, on the row that opened it */
static void pipe_open(void)
{
    tab = TAB_PIPE;
    row = 1;
    top = 0;
}

static void pipe_back(void)
{
    tab = TAB_PICTURE;
    row = top = 0;
    for (int i = 0; i < nshown[TAB_PICTURE]; i++)
        if (shown_rows[TAB_PICTURE][i] == OPT_PIPELINE)
            row = i;
}

/* section 185: into the Adjust HDR page (the game starts again as a fight on the stage), and back */
static void hdr_open(void)
{
    tab = TAB_HDR;
    row = 0;
    top = 0;
    run.scene(1, scene_stage);
}

/* section 187: the launcher's HDR row (main.c): the page from outside, and whether it is the one shown */
int menu_hdr_page(void)
{
    if (!s || !run.scene)
        return 0;
    hdr_open();
    return 1;
}

int menu_on_hdr(void)
{
    return s && tab == TAB_HDR;
}

static void hdr_back(void)
{
    run.scene(0, 0);
    tab = TAB_PICTURE;
    row = top = 0;
    for (int i = 0; i < nshown[TAB_PICTURE]; i++)
        if (shown_rows[TAB_PICTURE][i] == A_HDRROOM)
            row = i;
}

/* the menu's scale and place: the panel in the window's middle; the Adjust HDR page's rows at its foot */
static void fit_now(int pw, int ph)
{
    if (tab != TAB_HDR) {
        ui_fit(1180, 680, pw, ph);
        return;
    }
    float k = SDL_min((float)pw / 1180, (float)ph / 680);
    ui_set_scale(k, SDL_floorf(((float)pw - 1180 * k) / 2), SDL_floorf((float)ph - 680 * k));
}

/* the tab a step from the one shown (the page is its tab's) */
static int tab_step(int d)
{
    return ((tab >= TABS ? TAB_PICTURE : tab) + d + TABS) % TABS;
}

int menu_capturing(void)
{
    return s && !notice && !ed_on && !typing && controls_tab() && ctl.capturing;
}

int menu_capture(const SDL_Event *e)
{
    return menu_capturing() ? ctl_event(s, &ctl, e) : 0;
}

/* Updates is a toggle once a newer release is out: "Update when I quit" */
static int updates_toggle(void)
{
    return gu_state() == GU_AVAILABLE || gu_state() == GU_ASKED;
}

static int wrap(int v, int d, int n)
{
    return ((v + d) % n + n) % n;
}

/* Left/Right (d -1, +1) on an option; MENU_LIVE when it applies at once */
static int later(int id);

/* Section 178: why the row does nothing now, or NULL: options.h's rule, and what this run knows past the
 * settings. Such a row is grayed, Left and Right leave it alone, and its note says this */
static const char *rests(int id)
{
    if (id >= OPT_COUNT)
        return NULL;
    if (id == OPT_VOLUME || id == OPT_MUSICVOLUME)      /* the sound this run started with, not the next one's */
        return run.sound ? NULL : "Sound is off: turn it on below, for the next start.";
    /* the units this run started with read the cards: a change of Card units waits for the next start */
    if ((id == OPT_CARD1 || id == OPT_CARD2) && !s->cards && !later(OPT_CARDS))
        return "Card units are off (below): the game uses no card.";
    return option_rests(s, id);
}

static int change(int d)
{
    int id = row_id(row);
    if (id == OPT_PIPELINE || id == OPT_PIPE_BACK) {     /* section 169 */
        if (id == OPT_PIPE_BACK)
            pipe_back();    /* Left as well as Right and Enter */
        else
            pipe_open();    /* a click on either half of the row too */
        return MENU_STAY;
    }
    if (id == A_HDRROOM) {
        if (run.scene)          /* (the row rests in a two-PC game) */
            hdr_open();
        return MENU_STAY;
    }
    if (id == A_STAGE) {
        /* the next stage the game has that way; not while one is on its way */
        unsigned have = run.scene_stages ? run.scene_stages() : 0;
        if (!have || !run.room_now || run.room_now() <= 0)
            return MENU_STAY;
        int n = scene_stage;
        for (int i = 0; i < 32; i++) {
            n = (n + (d < 0 ? 31 : 1)) & 31;
            if (have >> n & 1)
                break;
        }
        if (n != scene_stage) {
            scene_stage = n;
            run.scene(1, n);
        }
        return MENU_STAY;
    }
    if (id == A_UPDATES && updates_toggle())
        gu_press();
    if (id >= OPT_COUNT)
        return MENU_STAY;
    if (rests(id))
        return MENU_STAY;           /* section 178 */
    option_change(s, id, d);
    return id == OPT_PICTURE || id == OPT_FILTER || id == OPT_FULLSCREEN || id == OPT_WINDOW || id == OPT_VOLUME || id == OPT_MUSICVOLUME ||
                   id == OPT_SCREENMODE || id == OPT_STATS ||
                   id == OPT_DISPLAY || id == OPT_RENDERER || id == OPT_GPU || id == OPT_SCALE || id == OPT_PACING ||
                   id == OPT_LIMITER || id == OPT_VRR || id == OPT_HDR || id == OPT_PAPERWHITE || id == OPT_HIGHLIGHTS ||
                   id == OPT_BOOST || id == OPT_BOOST_STAGE || id == OPT_BOOST_FIGHTERS || id == OPT_BOOST_DISPLAY || id == OPT_BOOST_MENU ||
                   id == OPT_LIGHTING || id == OPT_SKIP || id == OPT_DETAIL || id == OPT_OCCLUSION || id == OPT_RAYTRACING || id == OPT_RAYQUALITY ||
                   id == OPT_UPSCALER ||
                   id == OPT_PROFILE
               ? MENU_LIVE
               : MENU_STAY;
}

/* ---- the card editor ---- */

/* player side's card as the menu shows it (a Saved edit in): 1 a card (in
 * card and v), 0 not made yet, -1 none or not a card; *held */
static int card_state_of(const char *name, Uint8 *card, card_view *v, int *held)
{
    SDL_zerop(v);
    *held = 0;
    if (!name[0] || !run.card_peek)
        return -1;
    int file = run.card_peek(name, card, held);
    if (file > 0)
        card_view_of(card, v);
    return file;
}

static int card_state(int side, Uint8 *card, card_view *v, int *held)
{
    return card_state_of(s->card[side], card, v, held);
}

/* why player side's card cannot be edited now, or NULL; *held */
static const char *edit_why(int side, int *held)
{
    Uint8 c[CARD_SIZE];
    card_view v;
    if (!s->card[side][0]) {
        *held = 0;
        return side ? "Player 2 has no card: choose one above first." : "Player 1 has no card: choose one above first.";
    }
    int file = card_state(side, c, &v, held);
    if (ced_editable(&v, file))
        return NULL;
    if (file < 0)
        return "Its file is not a card (it is not 128 bytes), so it is left alone.";
    if (v.format != 4)
        return "A card from an older version of the game: the game brings it up to date at its next game, and it "
               "can be edited then.";
    if (!v.header_ok || !v.body_ok)
        return "Its checks do not hold, so the game would not read it.";
    return "It is Dural's, whom no player can be.";
}

/* the editor on the card profile name; other 1: not the card the dressing room's game reads itself from
 * player 1's unit. 0 when the card cannot be edited */
static int editor_open_on(const char *name, int other)
{
    Uint8 card[CARD_SIZE];
    card_view v;
    int held, file = card_state_of(name, card, &v, &held);
    if (!name[0] || !ced_editable(&v, file))
        return 0;
    int fresh = file == 0 || v.blank;
    if (fresh)      /* as Save will make it (its number is the machine thread's to give) */
        card_starter(card, file > 0 ? (Uint32)card[4] << 24 | (Uint32)card[5] << 16 | (Uint32)card[6] << 8 | card[7]
                                    : 0x20050000u);
    ced_open(&ed, card, fresh);
    memcpy(ed_card, card, CARD_SIZE);
    ed_side = other;
    SDL_strlcpy(ed_name, name, sizeof ed_name);
    ed_held = held;
    ed_on = 1;
    typing = 0;
    if (run.room)
        run.room(1);
    return 1;
}

static void editor_open(int side)
{
    editor_open_on(s->card[side], side);
}

int menu_edit_card(const char *name)
{
    return s ? editor_open_on(name, 1) : 0;
}

int menu_editing(void)
{
    return s && ed_on;
}

/* the editor closes, with its changes saved or not: back to the Cards tab; a saved change goes to main.c,
 * which puts it onto the card as the menu closes */
static void editor_close(int save)
{
    if (save && (ed.fresh || ced_changed(&ed)) && run.card_edit) {
        run.card_edit(ed_name, &ed.f0, &ed.f, ed.fresh);
        edits++;
    }
    ed_on = typing = asking = 0;
    if (run.room)
        run.room(0);
}

/* Back: a card with changes asks what to do with them first */
static void editor_back(void)
{
    if (ed.fresh || ced_changed(&ed)) {
        asking = 1;
        ask_focus = 0;
    } else {
        editor_close(0);
    }
}

static void asking_done(int b)
{
    asking = 0;
    if (b == 0 || b == 1)
        editor_close(b == 0);
}

static int asking_command(int cmd)
{
    switch (cmd) {
    case MENU_LEFT:
    case MENU_UP: ask_focus = (ask_focus + 2) % 3; break;
    case MENU_RIGHT:
    case MENU_DOWN: ask_focus = (ask_focus + 1) % 3; break;
    case MENU_OK: asking_done(ask_focus); break;
    case MENU_BACK:
    case MENU_ESCAPE: asking_done(2); break;
    }
    return MENU_STAY;
}

static void typing_open(void)
{
    ced_name_text(&ed, ty_text, sizeof ty_text);
    ty_fresh = 1;           /* chosen: the first letter typed replaces it */
    ty_focus = 0;
    typing = 1;
}

int menu_typing(void)
{
    return s && ed_on && typing;
}

void menu_text(const char *t)
{
    if (!menu_typing())
        return;
    if (ty_fresh)
        ty_text[0] = 0;
    ty_fresh = 0;
    size_t len = strlen(ty_text);
    for (; *t; t++)
        if (ced_name_char((unsigned char)*t, len)) {
            ty_text[len++] = *t;
            ty_text[len] = 0;
        }
}

/* the note's OK (focus 0) or Cancel */
static void typing_done(int ok)
{
    if (ok)
        ced_name_set(&ed, ty_text);
    typing = 0;
}

static int typing_command(int cmd)
{
    switch (cmd) {
    case MENU_LEFT:
    case MENU_RIGHT: ty_focus ^= 1; break;
    case MENU_OK: typing_done(ty_focus == 0); break;
    case MENU_BACK:
    case MENU_ESCAPE: typing_done(0); break;
    case MENU_ERASE:
    case MENU_CLEAR: {
        size_t len = strlen(ty_text);
        ty_text[ty_fresh || !len ? 0 : len - 1] = 0;
        ty_fresh = 0;
        break;
    }
    }
    return MENU_STAY;
}

static int editor_command(int cmd)
{
    switch (cmd) {
    case MENU_UP: ced_move(&ed, -1); break;
    case MENU_DOWN: ced_move(&ed, 1); break;
    case MENU_PREV: ced_tab_to(&ed, ed.tab - 1); break;
    case MENU_NEXT: ced_tab_to(&ed, ed.tab + 1); break;
    case MENU_LEFT: ced_change(&ed, -1); break;
    case MENU_RIGHT: ced_change(&ed, 1); break;
    case MENU_OK:
        if (ced_on_name(&ed))
            typing_open();
        else
            ced_change(&ed, 1);
        break;
    case MENU_ERASE:
    case MENU_UNDO: ced_undo(&ed); break;
    case MENU_BACK:
    case MENU_ESCAPE: editor_back(); break;
    }
    return MENU_STAY;
}

int menu_command(int cmd)
{
    if (notice == MENU_NOTICE_REFRESH) {    /* its one button, OK */
        switch (cmd) {
        case MENU_OK:
        case MENU_BACK:
        case MENU_ESCAPE:
        case MENU_ERASE: return MENU_RESUME;
        default: return MENU_STAY;
        }
    }
    if (notice == MENU_NOTICE_MODE) {       /* Keep, Go back (section 87) */
        switch (cmd) {
        case MENU_UP:
        case MENU_DOWN:
        case MENU_LEFT:
        case MENU_RIGHT: notice_focus ^= 1; return MENU_STAY;
        case MENU_OK: return notice_focus == 0 ? MENU_MODE_KEEP : MENU_MODE_BACK;
        case MENU_BACK:
        case MENU_ESCAPE:
        case MENU_ERASE: return MENU_MODE_BACK;
        default: return MENU_STAY;
        }
    }
    if (notice) {
        switch (cmd) {
        case MENU_UP:
        case MENU_DOWN:
        case MENU_LEFT:
        case MENU_RIGHT: notice_focus ^= 1; return MENU_STAY;
        case MENU_OK: return notice_focus == 0 ? MENU_KOFI_CLOSE : MENU_RESUME;
        case MENU_BACK:
        case MENU_ESCAPE:
        case MENU_ERASE: return MENU_RESUME;
        default: return MENU_STAY;
        }
    }
    if (asking)
        return asking_command(cmd);
    if (typing)
        return typing_command(cmd);
    if (ed_on)
        return editor_command(cmd);
    if (controls_tab()) {
        /* the controls page: Left and Right are the two players' cells; a
         * cell is set, emptied, or given its default back */
        armed = -1;
        switch (cmd) {
        case MENU_UP: ctl_move(&ctl, -1, 1); return MENU_STAY;
        case MENU_DOWN: ctl_move(&ctl, 1, 1); return MENU_STAY;
        case MENU_LEFT: ctl_side(&ctl, 0); return MENU_STAY;
        case MENU_RIGHT: ctl_side(&ctl, 1); return MENU_STAY;
        case MENU_OK: ctl_set(s, &ctl); return MENU_LIVE;
        case MENU_CLEAR: ctl_clear(s, &ctl); return MENU_LIVE;
        case MENU_UNDO:
        case MENU_ERASE: ctl_default(s, &ctl); return MENU_LIVE;
        case MENU_PREV:
        case MENU_NEXT: tab_to(tab_step(cmd == MENU_PREV ? -1 : 1)); return MENU_STAY;
        default: return MENU_RESUME;        /* Back, Escape */
        }
    }
    if (cmd == MENU_UNDO || cmd == MENU_CLEAR)
        return MENU_STAY;
    if (cmd == MENU_ESCAPE || cmd == MENU_ERASE)
        cmd = MENU_BACK;
    int was_armed = armed;
    armed = -1;
    if (tab == TAB_HDR && (cmd == MENU_PREV || cmd == MENU_NEXT))
        return MENU_STAY;
    if (tab == TAB_HDR && cmd == MENU_BACK) {
        hdr_back();
        return MENU_STAY;
    }
    switch (cmd) {
    case MENU_UP: row = wrap(row, -1, rows_in(tab)); return MENU_STAY;
    case MENU_DOWN: row = wrap(row, 1, rows_in(tab)); return MENU_STAY;
    case MENU_PREV:
    case MENU_NEXT:
        tab_to(tab_step(cmd == MENU_PREV ? -1 : 1));
        return MENU_STAY;
    case MENU_LEFT: return change(-1);
    case MENU_RIGHT: return change(1);
    case MENU_BACK:
        if (tab == TAB_PIPE) {      /* section 169: out of the page first */
            pipe_back();
            return MENU_STAY;
        }
        return MENU_RESUME;
    case MENU_OK:
        switch (row_id(row)) {
        case A_RESUME: return MENU_RESUME;
        case A_TEST: return run.test_program ? MENU_OPERATOR : MENU_TEST;
        case A_RESTART:
        case A_LAUNCHER:
        case A_QUIT:
            if (was_armed != row_id(row)) {
                armed = row_id(row);    /* asks once more */
                return MENU_STAY;
            }
            return row_id(row) == A_RESTART ? MENU_RESTART : row_id(row) == A_LAUNCHER ? MENU_LAUNCHER : MENU_QUIT;
        case A_UPDATES: gu_press(); return MENU_STAY;
        case A_KOFI: return MENU_KOFI;
        case A_CODE:
            if (run.join_code && run.join_code(NULL, 0) != MENU_CODE_NONE)
                run.join_code_new();
            return MENU_STAY;
        case A_EDIT1:
        case A_EDIT2: editor_open(row_id(row) - A_EDIT1); return MENU_STAY;
        case A_CONTROL: return MENU_STAY;
        default: return change(1);
        }
    }
    return MENU_STAY;
}

/* ---- the mouse ---- */

static int inside(const SDL_FRect *r, float x, float y)
{
    return r->w > 0 && x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

/* chooses row r (another row: Restart or Quit asks from the start again) */
static void choose(int r)
{
    if (r != row)
        armed = -1;
    row = r;
}

int menu_mouse(int what, float px, float py, int d)
{
    if (!drawn_w)
        return -1;
    float x, y;
    fit_now(drawn_w, drawn_h);      /* menu_draw's: the operator bar draws at its own scale */
    ui_to_logical(px, py, &x, &y);
    if (notice == MENU_NOTICE_REFRESH) {
        int b = inside(&notice_btn[0], x, y);
        switch (what) {
        case MENU_MOUSE_LEFT: return b ? MENU_RESUME : -1;
        case MENU_MOUSE_RIGHT: return MENU_RESUME;
        default: return -1;
        }
    }
    if (notice == MENU_NOTICE_MODE) {
        int b = inside(&notice_btn[0], x, y) ? 0 : inside(&notice_btn[1], x, y) ? 1 : -1;
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (b < 0 || b == notice_focus)
                return -1;
            notice_focus = b;
            return MENU_STAY;
        case MENU_MOUSE_LEFT: return b == 0 ? MENU_MODE_KEEP : b == 1 ? MENU_MODE_BACK : -1;
        default: return -1;
        }
    }
    if (notice) {
        int b = inside(&notice_btn[0], x, y) || inside(&badge_at, x, y) ? 0 : inside(&notice_btn[1], x, y) ? 1 : -1;
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (b < 0 || b == notice_focus)
                return -1;
            notice_focus = b;
            return MENU_STAY;
        case MENU_MOUSE_LEFT: return b == 0 ? MENU_KOFI_CLOSE : b == 1 ? MENU_RESUME : -1;
        case MENU_MOUSE_RIGHT: return MENU_RESUME;
        default: return -1;
        }
    }
    if (asking) {           /* the question on leaving: its buttons only */
        int b = inside(&ask_btn[0], x, y) ? 0 : inside(&ask_btn[1], x, y) ? 1 : inside(&ask_btn[2], x, y) ? 2 : -1;
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (b < 0 || b == ask_focus)
                return -1;
            ask_focus = b;
            return MENU_STAY;
        case MENU_MOUSE_LEFT:
            if (b < 0)
                return -1;
            asking_done(b);
            return MENU_STAY;
        case MENU_MOUSE_RIGHT: asking_done(2); return MENU_STAY;
        default: return -1;
        }
    }
    if (typing) {           /* the ring name's note: its buttons only */
        int b = inside(&ty_btn[0], x, y) ? 0 : inside(&ty_btn[1], x, y) ? 1 : -1;
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (b < 0 || b == ty_focus)
                return -1;
            ty_focus = b;
            return MENU_STAY;
        case MENU_MOUSE_LEFT:
            if (b < 0)
                return -1;
            typing_done(b == 0);
            return MENU_STAY;
        case MENU_MOUSE_RIGHT: typing_done(0); return MENU_STAY;
        default: return -1;
        }
    }
    int r = controls_tab() ? -1 : ui_rows_hit(x, y), t = tab == TAB_HDR ? -1 : ui_tabs_hit(x, y);
    if (!ed_on && controls_tab() && t < 0 && t != UI_TAB_PREV && t != UI_TAB_NEXT) {
        /* the controls page: the row under the mouse, a click sets its cell,
         * a right click closes as elsewhere, the wheel moves the choice */
        int was_row = ctl.row, was_col = ctl.col;
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (ctl.capturing)
                return -1;
            return ctl_point(s, &ctl, x, y, 0) && (ctl.row != was_row || ctl.col != was_col) ? MENU_STAY : -1;
        case MENU_MOUSE_WHEEL:
            ctl_move(&ctl, d, 0);
            return ctl.row != was_row ? MENU_STAY : -1;
        case MENU_MOUSE_LEFT:
            if (inside(&badge_at, x, y))
                return -1;
            return ctl_point(s, &ctl, x, y, 1) == 2 ? MENU_LIVE : MENU_STAY;
        case MENU_MOUSE_RIGHT:
            return menu_command(MENU_BACK);
        default:
            return -1;
        }
    }
    if (ed_on) {
        switch (what) {
        case MENU_MOUSE_MOVE:
            if (r < 0 || r == ed.row)
                return -1;
            ed.row = r;
            return MENU_STAY;
        case MENU_MOUSE_WHEEL: {
            int to = SDL_clamp(ed.row + d, 0, ced_rows(&ed) - 1);
            if (to == ed.row)
                return -1;
            ed.row = to;
            return MENU_STAY;
        }
        case MENU_MOUSE_LEFT:
            if (t == UI_TAB_PREV || t == UI_TAB_NEXT || t >= 0) {
                if (t == ed.tab)
                    return -1;
                ced_tab_to(&ed, t >= 0 ? t : ed.tab + (t == UI_TAB_PREV ? -1 : 1));
                return MENU_STAY;
            }
            if (r < 0)
                return -1;
            {
                /* a choice's left half goes back, its right half on (ui_rows:
                 * the value's box ends 0.35 rows in from the right) */
                float rw = ed_rows_w();
                float right = ROWS_X + rw - ROW_H * 0.35f, bw = SDL_min(rw * 0.42f, ROW_H * 5.6f);
                int was = ed.row;
                ed.row = r;
                if (ced_on_name(&ed))
                    typing_open();
                else if (x >= right - bw && x <= right + 4)
                    ced_change(&ed, x < right - bw / 2 ? -1 : 1);
                else if (r == was)
                    ced_change(&ed, 1);
            }
            return MENU_STAY;
        case MENU_MOUSE_RIGHT:
            if (r < 0) {
                editor_back();
                return MENU_STAY;
            }
            ed.row = r;
            ced_change(&ed, -1);
            return MENU_STAY;
        default:
            return -1;
        }
    }
    switch (what) {
    case MENU_MOUSE_MOVE:
        if (r < 0 || r == row)
            return -1;
        choose(r);
        return MENU_STAY;
    case MENU_MOUSE_WHEEL: {
        int to = SDL_clamp(row + d, 0, rows_in(tab) - 1);
        if (to == row)
            return -1;
        choose(to);
        return MENU_STAY;
    }
    case MENU_MOUSE_LEFT:
        if (t == UI_TAB_PREV || t == UI_TAB_NEXT)
            return menu_command(t == UI_TAB_PREV ? MENU_PREV : MENU_NEXT);
        if (t >= 0) {
            if (t == tab)
                return -1;
            tab_to(t);
            armed = -1;
            return MENU_STAY;
        }
        if (inside(&badge_at, x, y))
            return MENU_KOFI;
        if (r < 0)
            return -1;
        choose(r);
        if (row_id(r) < OPT_COUNT) {
            /* a choice's left half goes back, its right half on (ui_rows: the value's box ends 0.35
             * rows in from the right), as in the card editor: Window size does not wrap */
            float right = rows_x_now + rows_w_now - ROW_H * 0.35f, bw = SDL_min(rows_w_now * 0.42f, ROW_H * 5.6f);
            if (x >= right - bw && x < right - bw / 2)
                return menu_command(MENU_LEFT);
        }
        if (row_id(r) == A_STAGE && x < rows_x_now + rows_w_now - ROW_H * 0.35f - SDL_min(rows_w_now * 0.42f, ROW_H * 5.6f) / 2)
            return menu_command(MENU_LEFT);
        return menu_command(MENU_OK);   /* Restart, Quit and Open the launcher: a second click */
    case MENU_MOUSE_RIGHT:
        if (r < 0)
            return menu_command(MENU_BACK);
        choose(r);
        return menu_command(MENU_LEFT); /* an option one back; nothing on an action */
    default:
        return -1;
    }
}

/* ---- drawing ---- */

/* Ko-fi's badge, w wide (its own shape: 672 x 356); a plain button in its
 * color when SDL cannot read PNGs (before 3.4) */
static float kofi_badge(float x, float y, float w)
{
    float h = w * 356 / 672;
    if (!ui_png(ui_kofi_badge_png, ui_kofi_badge_png_size, x, y, w, h)) {
        ui_round(x, y, w, h, h * 0.2f, (SDL_Color){ 255, 90, 22, 255 });
        ui_text_in(UI_BOLD, h * 0.2f, x, y + h / 2, w, 1, 0, (SDL_Color){ 255, 255, 255, 255 },
                   "Support me on Ko-fi");
    }
    return h;
}

/* a button of the notice; focused, it is in the accent */
static float notice_button(float x, float y, const char *label, int on)
{
    float w = ui_text_w(UI_MEDIUM, 16, label) + 52;
    ui_round(x, y, w, 46, 12, on ? UI_ACCENT : UI_RAISED);
    ui_text_in(UI_MEDIUM, 16, x, y + 23, w, 1, 0, on ? UI_ON_ACCENT : UI_TEXT, label);
    return w;
}

/* what the screen's refresh rate does to the game's motion, for the refresh
 * notice and the Fullscreen row (docs/design.md section 44); NULL when it
 * is even (or not known, off a Steam Deck OLED) */
static const char *refresh_text(void)
{
    static char t[520];
    if (run.deck == STEAM_DECK_OLED)
        SDL_snprintf(t, sizeof t,
                     "The game shows 60 pictures a second, and a Steam Deck OLED's screen can refresh 90 times a "
                     "second: then the motion is uneven. Press the Quick Access button (the one with three dots), "
                     "open Performance, turn on Use per-game profile, and set Refresh rate to 60. At 60 already, "
                     "nothing needs to change.");
    else if (settings_refresh_uneven(run.refresh) && run.refresh_own)
        SDL_snprintf(t, sizeof t,
                     "The game shows 60 pictures a second, and this screen seems to refresh about %.0f times a "
                     "second, which is not a multiple of 60: the motion may look uneven. If it does, set the "
                     "screen to a multiple of 60 Hz (60, 120, 180, 240) in the system's display settings. "
                     "FreeSync or G-Sync, where the screen has it, can smooth it in fullscreen too.",
                     (double)run.refresh);
    else if (settings_refresh_uneven(run.refresh))
        SDL_snprintf(t, sizeof t,
                     "The game shows 60 pictures a second, and this screen refreshes %.0f times a second: the "
                     "motion is uneven. Set the screen to a multiple of 60 Hz (60, 120, 180, 240) in the "
                     "system's display settings. FreeSync or G-Sync, where the screen has it, can smooth it in "
                     "fullscreen too.",
                     (double)run.refresh);
    else
        return NULL;
    return t;
}

/* the refresh rate's notice (menu_open_notice: MENU_NOTICE_REFRESH), with OK */
static void draw_refresh_notice(void)
{
    const char *t = refresh_text();
    if (!t)
        t = "";
    const float W = 620, P = 34;
    /* the text's lines from 84 down, the faint line, then the button and the hints (128 at the foot) */
    const float H = 84 + 23 * (float)ui_wrap_lines(UI_REGULAR, 15.5f, W - 2 * P, t) + 58 + 128;
    const float X = (1180 - W) / 2, Y = (680 - H) / 2;
    ui_round_line(X, Y, W, H, 20, 1, UI_LINE, UI_PANEL);
    ui_text(UI_BOLD, 21, X + P, Y + 44, UI_TEXT,
            run.deck == STEAM_DECK_OLED ? "Set the screen to 60 Hz"
            : run.refresh_own           ? "The screen may not be at a multiple of 60 Hz"
                                        : "Set the screen to a multiple of 60 Hz");
    float y = Y + 84;
    y += 23 * (float)ui_wrap(UI_REGULAR, 15.5f, X + P, y, W - 2 * P, 23, UI_MUTED, t);
    ui_text_in(UI_REGULAR, 13.5f, X, y + 16, W, 1, 0, UI_FAINT,
               "The Graphics tab's Fullscreen row says it too. This notice won't show again.");
    const char *l0 = "OK";
    float w0 = ui_text_w(UI_MEDIUM, 16, l0) + 52 + 40;
    float bx = X + (W - w0) / 2, by = Y + H - 62 - 66;
    notice_btn[0] = (SDL_FRect){ bx, by, w0, 46 };
    notice_btn[1] = (SDL_FRect){ 0, 0, 0, 0 };
    ui_round(bx, by, w0, 46, 12, UI_ACCENT);
    ui_text_in(UI_MEDIUM, 16, bx, by + 23, w0, 1, 0, UI_ON_ACCENT, l0);
    ui_fill(X + 30, Y + H - 62, W - 60, 1, UI_LINE);
    static const ui_hint hints[] = {
        { "Close", { UI_IN_OK, UI_IN_NONE } },
    };
    ui_hints(X + W - 32, Y + H - 31, 26, hints, (int)SDL_arraysize(hints), 2);
}

/* "Keep this screen mode?" (menu_mode_ask), with Keep and Go back and the seconds left */
static void draw_mode_notice(void)
{
    char t[400];
    SDL_snprintf(t, sizeof t, "The screen is now at %s, for Fullscreen Exclusive. Keep it if the picture is "
                 "right. Without an answer the game goes back to what it had in %d second%s.", mode_what,
                 mode_left, mode_left == 1 ? "" : "s");
    const float W = 620, P = 34;
    /* the text's lines from 84 down, then the buttons and the hints (128 at the foot) */
    const float H = 84 + 23 * (float)ui_wrap_lines(UI_REGULAR, 15.5f, W - 2 * P, t) + 34 + 128;
    const float X = (1180 - W) / 2, Y = (680 - H) / 2;
    ui_round_line(X, Y, W, H, 20, 1, UI_LINE, UI_PANEL);
    ui_text(UI_BOLD, 21, X + P, Y + 44, UI_TEXT, "Keep this screen mode?");
    ui_wrap(UI_REGULAR, 15.5f, X + P, Y + 84, W - 2 * P, 23, UI_MUTED, t);
    const char *l0 = "Keep", *l1 = "Go back";
    float w0 = ui_text_w(UI_MEDIUM, 16, l0) + 52, w1 = ui_text_w(UI_MEDIUM, 16, l1) + 52;
    float bx = X + (W - w0 - 14 - w1) / 2, by = Y + H - 62 - 66;
    notice_btn[0] = (SDL_FRect){ bx, by, w0, 46 };
    notice_btn[1] = (SDL_FRect){ bx + w0 + 14, by, w1, 46 };
    bx += notice_button(bx, by, l0, notice_focus == 0) + 14;
    notice_button(bx, by, l1, notice_focus == 1);
    ui_fill(X + 30, Y + H - 62, W - 60, 1, UI_LINE);
    static const ui_hint hints[] = {
        { "Choose", { UI_IN_LEFTRIGHT, UI_IN_NONE } }, { "Select", { UI_IN_OK, UI_IN_NONE } },
        { "Go back", { UI_IN_BACK, UI_IN_NONE } },
    };
    ui_hints(X + W - 32, Y + H - 31, 26, hints, (int)SDL_arraysize(hints), 2);
}

/* the first start's notice (menu_open_notice), like the author's pcbview's */
static void draw_notice(void)
{
    if (notice == MENU_NOTICE_REFRESH) {
        draw_refresh_notice();
        return;
    }
    if (notice == MENU_NOTICE_MODE) {
        draw_mode_notice();
        return;
    }
    const float W = 620, H = 512, X = (1180 - W) / 2, Y = (680 - H) / 2, P = 34;
    ui_round_line(X, Y, W, H, 20, 1, UI_LINE, UI_PANEL);
    ui_text(UI_BOLD, 21, X + P, Y + 44, UI_TEXT, "Support this recomp");
    float y = Y + 84;
    y += 23 * (float)ui_wrap(UI_REGULAR, 15.5f, X + P, y, W - 2 * P, 23, UI_MUTED,
                             "This recomp of Virtua Fighter 4 Final Tuned is free. If you enjoy it, you can "
                             "support its development on Ko-fi.");
    float bw = 250, bh = kofi_badge(X + (W - bw) / 2, y, bw);
    badge_at = (SDL_FRect){ X + (W - bw) / 2, y, bw, bh };
    y += bh + 26;
    ui_text_in(UI_MEDIUM, 15, X, y, W, 1, 0, UI_TEXT, MENU_KOFI_SHOWN);
    y += 34;
    ui_text_in(UI_REGULAR, 13.5f, X, y, W, 1, 0, UI_FAINT,
               "Support on Ko-fi stays in the game's menu, on the Game tab.");
    ui_text_in(UI_REGULAR, 13.5f, X, y + 20, W, 1, 0, UI_FAINT, "This notice won't show again.");
    /* the buttons, in the middle */
    const char *l0 = "Support on Ko-fi", *l1 = "Close";
    float w0 = ui_text_w(UI_MEDIUM, 16, l0) + 52, w1 = ui_text_w(UI_MEDIUM, 16, l1) + 52;
    float bx = X + (W - w0 - 14 - w1) / 2, by = Y + H - 62 - 66;
    notice_btn[0] = (SDL_FRect){ bx, by, w0, 46 };
    notice_btn[1] = (SDL_FRect){ bx + w0 + 14, by, w1, 46 };
    bx += notice_button(bx, by, l0, notice_focus == 0) + 14;
    notice_button(bx, by, l1, notice_focus == 1);
    ui_fill(X + 30, Y + H - 62, W - 60, 1, UI_LINE);
    static const ui_hint hints[] = {
        { "Choose", { UI_IN_LEFTRIGHT, UI_IN_NONE } }, { "Select", { UI_IN_OK, UI_IN_NONE } },
        { "Close", { UI_IN_BACK, UI_IN_NONE } },
    };
    ui_hints(X + W - 32, Y + H - 31, 26, hints, (int)SDL_arraysize(hints), 2);
}

/* the option's value differs from the run's and it applies at the next start */
static int later(int id)
{
    switch (id) {
    case OPT_CREDITS: return s->coins != run.start.coins;
    case OPT_CARDS: return s->cards != run.start.cards;
    case OPT_NETWORK: return s->network != run.start.network;
    case OPT_REGION: return s->region != run.start.region;
    case OPT_SOUND: return s->sound != run.start.sound;
    /* Vulkan or DirectX 12 is the run's from its start (docs/design.md section 103); GPU or Software applies at once */
    case OPT_RENDERER: return s->renderer == RENDERER_GPU && s->graphics != run.start.graphics;
    /* and with DirectX 12 so is the card it draws on (section 180) */
    case OPT_GPU:
        return s->renderer == RENDERER_GPU && run.d3d12_now && *run.d3d12_now && SDL_strcasecmp(s->gpu, run.start.gpu);
    }
    return 0;
}

/* Player 1 card or Player 2 card with a card chosen: the card's details
 * (card_view_text, as the launcher's Cards tab shows them), read from its
 * file again when another card is chosen or half a second has gone by (the
 * game writes the units' cards as the menu opens) */
static void card_about(int side, const char **title, const char **text, const char **note)
{
    static char name[CARD_NAME_MAX], body[600];
    static Uint64 at;
    static unsigned seen;
    Uint64 now = SDL_GetTicks();
    if (strcmp(name, s->card[side]) || now - at >= 500 || !body[0] || edits != seen) {
        Uint8 c[CARD_SIZE];
        card_view v;
        int held;
        SDL_strlcpy(name, s->card[side], sizeof name);
        at = now;
        seen = edits;
        int file = card_state(side, c, &v, &held);     /* with a Saved edit in */
        card_view_text(&v, file, body, sizeof body);
    }
    *title = name;
    *text = body;
    *note = !s->cards ? "Card units are off (below): the game uses none."
                      : "Left and Right choose the card (None: no card, every character free); the other player's "
                        "card swaps the two. Cards change as the menu closes.";
}

static void about_of(int id, const char **title, const char **text, const char **note)
{
    static char up_note[240];
    const char *un;
    *note = NULL;
    if (id == A_HDRROOM) {      /* section 185 */
        *title = "HDR";
        *text = "For an HDR screen with HDR turned on in the system. Opens the HDR page: a fight on a stage of your "
                "choice with the HDR settings beside it, so you can set them by eye. "
                "Your game is set aside meanwhile and goes on where it was when you come back.";
        if (!run.scene)
            *note = "Not in a two-PC game: the HDR settings are set with a stage in view, and this game "
                    "cannot be set aside for one. Set them before the game, here or from the launcher.";
        return;
    }
    if ((id == OPT_CARD1 || id == OPT_CARD2) && s->card[id - OPT_CARD1][0]) {
        card_about(id - OPT_CARD1, title, text, note);
        return;
    }
    if (id < OPT_COUNT) {
        *title = options[id].label;
        *text = option_about(id);
        if (id == OPT_CREDITS || id == OPT_NETWORK || id == OPT_REGION)
            *note = "Applies when the game restarts (Restart the game).";
        else if ((id == OPT_VOLUME || id == OPT_MUSICVOLUME) && run.no_device)
            *note = "No sound: no audio device could be opened when the game started. Check the PC's sound "
                    "output, then quit and start the game again.";
        /* section 178 (GPU with DirectX 12: its own note below names the chip) */
        else if (rests(id) && !(id == OPT_GPU && s->renderer == RENDERER_GPU))
            *note = rests(id);
        else if (id == OPT_UPSCALER && (un = option_note(s, id, up_note, sizeof up_note)) != NULL)
            *note = un;     /* section 171: why the row is not what was saved */
        else if ((id == OPT_RENDERER || id == OPT_GPU || id == OPT_SCALE) && s->renderer == RENDERER_GPU &&
                 !(run.gpu_now && run.gpu_now[0]))
            *note = "The GPU renderer could not start on any GPU: the game is drawn with Software for now. The "
                    "game's log (vf4ft.log) says why.";
        else if (id == OPT_RENDERER && later(id))
            *note = "Changed: Vulkan or DirectX 12 is taken the next time the game starts.";
        else if (id == OPT_RENDERER && s->renderer == RENDERER_GPU && s->graphics == GRAPHICS_DIRECTX &&
                 !(run.d3d12_now && *run.d3d12_now))
            *note = "DirectX 12 could not start: the game is drawn through Vulkan for now. The game's log "
                    "(vf4ft.log) says why.";
        else if (id == OPT_GPU && run.d3d12_now && *run.d3d12_now) {
            /* section 180: the card is the run's from its start, the GPU setting's where DirectX can be given it */
            static char dn[2 * GPU_NAME_MAX + 200];
            if (later(id))
                SDL_snprintf(dn, sizeof dn, "Changed: with DirectX 12 the card is taken the next time the game "
                             "starts. Drawing on %s now.", run.gpu_now);
            else if (!s->gpu[0])
                SDL_snprintf(dn, sizeof dn, "Auto: with DirectX 12, Windows chooses the card. Drawing on %s.",
                             run.gpu_now);
            else if (run.d3d12_system && *run.d3d12_system)
                SDL_snprintf(dn, sizeof dn, "DirectX 12 could not be given %s: drawing on Windows' choice, %s. "
                             "GPU (Vulkan) can use any card.", s->gpu, run.gpu_now);
            else
                SDL_snprintf(dn, sizeof dn, "Drawing on %s now.", run.gpu_now);
            *note = dn;
        } else if (id == OPT_GPU) {
            /* the whole names: the row cuts a long one short (section 53: as it is now) */
            static char gn[2 * GPU_NAME_MAX + 100];
            if (s->gpu[0] && SDL_strcasecmp(s->gpu, run.gpu_now))
                SDL_snprintf(gn, sizeof gn, "%s could not be used: drawing on %s.", s->gpu, run.gpu_now);
            else if (s->gpu[0])
                SDL_snprintf(gn, sizeof gn, "Drawing on %s now.", run.gpu_now);
            else
                SDL_snprintf(gn, sizeof gn, "Auto: drawing on %s.", run.gpu_now);
            *note = gn;
        } else if (id == OPT_GFX_DRAWS || id == OPT_GFX_SHOWS || id == OPT_GFX_ADVICE || id == OPT_HANDOVER) {
            static char an[600];        /* the Graphics tab's three (section 162) */
            *note = option_note(s, id, an, sizeof an);
        } else if (id == OPT_DISPLAY) {
            static char dn[DISPLAY_NAME_MAX + 32];
            *note = option_note(s, id, dn, sizeof dn);
        } else if (id == OPT_LATENCY && run.latency_now) {
            static char ln[240];
            run.latency_now(ln, sizeof ln);
            if (ln[0])
                *note = ln;
        } else if (id == OPT_PACING && run.pacing_now) {
            static char pn[240];
            run.pacing_now(pn, sizeof pn);
            if (pn[0])
                *note = pn;
        } else if ((id == OPT_LIMITER || id == OPT_VRR || id == OPT_HDR) && run.limit_note) {
            static char mn[240];
            run.limit_note(id == OPT_VRR ? 1 : id == OPT_HDR ? 2 : 0, mn, sizeof mn);
            if (mn[0])
                *note = mn;
        }
        else if (id == OPT_SCALE || id == OPT_RAYQUALITY || id == OPT_PROFILE || id == OPT_OCCLUSION) {
            /* what a profile sets; the size that ray tracing traces (docs/design.md section 107) */
            static char pn[200];
            *note = option_note(s, id, pn, sizeof pn);
        }
        else if (id == OPT_FULLSCREEN && refresh_text())
            *note = refresh_text();
        else if (options[id].at_start)
            *note = later(id) ? "Changed: applies the next time the game starts." : "Applies the next time the game starts.";
        return;
    }
    switch (id) {
    case A_RESUME: *title = "Resume"; *text = "Back to the game, where it paused."; break;
    case A_EDIT1:
    case A_EDIT2: {
        int held;
        *title = id == A_EDIT1 ? "Edit player 1's card" : "Edit player 2's card";
        *text = "The card editor, as in the launcher: the ring name, character, rank, games left and items, and "
                "each costume's colors and worn items. A card holds its player to its character at the select "
                "screen. Saved changes go onto the card as the menu closes.";
        *note = edit_why(id - A_EDIT1, &held);
        if (!*note && held)
            *note = HELD_NOTE;
        break;
    }
    case A_TEST:
        if (run.test_program) {
            *title = "Operator buttons";
            *text = "The test menu runs. While the operator bar shows, A is the Test switch (it chooses) "
                    "and X is Service (it moves). B gives the buttons back to the game.";
        } else {
            *title = "Operator test menu";
            *text = "The cabinet's Test switch: the game's own test menu, for its settings, records and "
                    "checks. Then A is Test (it chooses) and X is Service (it moves), as F2 and F3 are.";
        }
        break;
    case A_CODE: {
        int st = run.join_code ? run.join_code(NULL, 0) : MENU_CODE_NONE;
        *title = "Join code";
        *text = "Another PC joins this game with this PC's address and this code (on the launcher's Join "
                "page). A code works once, and a new one is made each time a player leaves. Choose this for a "
                "new code: the one before no longer works.";
        if (st == MENU_CODE_NONE)
            *note = "No other PC can join now: a player is here, or joining.";
        else if (st == MENU_CODE_GONE)
            *note = "Three wrong codes were typed, so the code no longer works. Choose this for a new one.";
        break;
    }
    case A_RESTART:
        *title = "Restart the game";
        *text = "Off and on again, as the cabinet's power switch. Records and settings are kept.";
        break;
    case A_QUIT:
        *title = "Quit";
        *text = "Saves the records and closes the game, and the launcher too when it started the game (Open the "
                "launcher goes back to it).";
        break;
    case A_LAUNCHER:
        *title = "Open the launcher";
        *text = "Saves the records, closes the game and opens the launcher: its settings, the install folder, "
                "your game files, updates, and Start the game directly.";
        break;
    case A_KOFI:
        *title = "Support on Ko-fi";
        *text = "This recomp is free. If you enjoy it, you can support its development on Ko-fi: "
                MENU_KOFI_SHOWN;
        if (kofi_said == 1)
            *note = "Sent to your browser.";
        else if (kofi_said == 0)
            *note = "No browser opened: the address is above.";
        break;
    case A_UPDATES: {
        static char t[600], mb[48];
        *title = "Check for updates";
        switch (gu_state()) {
        case GU_CHECKING: *text = "Asking GitHub\xE2\x80\xA6"; break;
        case GU_NONE: SDL_snprintf(t, sizeof t, "%s is the newest release.", gu_version()); *text = t; break;
        case GU_FAILED: SDL_snprintf(t, sizeof t, "The check did not work: %s", gu_error()); *text = t; break;
        case GU_AVAILABLE:
        case GU_ASKED:
            *title = "Update when I quit";
            mb[0] = 0;
            if (gu_size() > 0)
                SDL_snprintf(mb, sizeof mb, " (%lld MB)", SDL_max(gu_size() / 1000000, 1));
            SDL_snprintf(t, sizeof t,
                         gu_by_launcher()
                             ? "%s is out (this is %s). With this on, when you quit, the launcher downloads it%s, "
                               "puts it in place and builds the game again. Your records and settings stay."
                             : "%s is out (this is %s). With this on, quitting the game starts the launcher: it "
                               "downloads the update%s, puts it in place, builds the game again and closes. Your "
                               "records and settings stay.",
                         gu_newer(), gu_version(), mb);
            *text = t;
            if (gu_state() == GU_ASKED)
                *note = "On: it goes in when you quit.";
            break;
        default:
            SDL_snprintf(t, sizeof t, "Asks GitHub whether a newer release of the launcher and builder is out. "
                         "This is %s.", gu_version());
            *text = t;
            break;
        }
        break;
    }
    default:
        *title = "Controls";
        *text = "";
        break;
    }
}

/* a button at the panel's foot, its middle at y, ending at x; returns its box */
static SDL_FRect foot_button(float x, float y, const char *label, int accent)
{
    float w = ui_text_w(UI_MEDIUM, 15, label) + 40, h = 38;
    ui_round(x - w, y - h / 2, w, h, 10, accent ? UI_ACCENT : UI_RAISED);
    ui_text_in(UI_MEDIUM, 15, x - w, y, w, 1, 0, accent ? UI_ON_ACCENT : UI_TEXT, label);
    return (SDL_FRect){ x - w, y - h / 2, w, h };
}

/* the card editor, in the tabs' place: its tabs (Card, Costume 1, Costume
 * 2), its rows and the chosen row's description; Save and Cancel at the foot */
static void draw_editor(float X, float Y, float W, float H)
{
    ui_tabs(X + 30, Y + 70, W - 60, 46, ced_tab_names, CED_TABS, ed.tab);
    ui_fill(X + 30, Y + 132, W - 60, 1, UI_LINE);
    ui_row rows[CED_COSTUME_ROWS];
    static char vals[CED_COSTUME_ROWS][64];
    const char *abouts[CED_COSTUME_ROWS];
    int n = ced_rows(&ed);
    for (int i = 0; i < n; i++)
        ced_row(&ed, i, &rows[i], vals[i], sizeof vals[i], &abouts[i]);
    float ry = Y + 150, rh = H - 150 - 76;
    ui_rows(ROWS_X, ry, ed_rows_w(), rh, ROW_H, rows, n, ed.row, &ed.top);
    /* the dressing room: the fighter in a box of the panel's height between the rows (narrower then) and
     * the row's text; the box is a hole in the menu, and the game's picture beneath shows the fighter
     * there (main.c aims the game's camera at it) */
    float ax = X + 694, aw = W - 694 - 30;
    int room = run.room_now ? run.room_now() : -1;
    room_box.w = 0;
    if (room >= 0) {
        if (run.room_items && ed.items_chara != ed.f.chara) {
            Uint8 ok[CED_ITEMS_SIZE];
            if (run.room_items(ed.f.chara, ok))
                ced_items(&ed, ed.f.chara, ok);
        }
        if (run.room_look) {
            /* the card as it would be saved now, in the costume of the tab shown */
            Uint8 now[CARD_SIZE];
            memcpy(now, ed_card, CARD_SIZE);
            card_fields_put(now, &ed.f);
            run.room_look(now, ed.f.chara, ed.tab ? ed.tab - 1 : -1, ed.fresh || ed_side || ced_changed(&ed));
        }
        if (run.room_move) {
            int version = 0, which = ced_move_row(&ed, &version);
            run.room_move(which, version);
        }
        float bx = ROWS_X + ED_ROOM_ROWS_W + 16, bw = ED_ROOM_W;
        ui_round_line(bx, ry, bw, rh, 14, 1, UI_LINE, UI_BG);
        if (room > 0 && !asking && !typing)   /* a note lies over the box: no hole beneath it */
            ui_hole(bx + 6, ry + 6, bw - 12, rh - 12, &room_box);
        else if (room <= 0)
            ui_wrap(UI_REGULAR, 15, bx + 30, ry + rh / 2 - 22, bw - 60, 22, UI_FAINT, "Preparing the dressing room");
        ax = bx + bw + 14;
        aw = X + W - 30 - ax;
    }
    ui_about(ax, ry, aw, rh, rows[ed.row].label, abouts[ed.row], ed_held ? HELD_NOTE : ced_note(&ed));
    if (room > 0)       /* how the fighter's view is moved, at the text's foot */
        ui_wrap(UI_REGULAR, 13.5f, ax + 22, ry + rh - 82, aw - 44, 19, UI_FAINT,
                "Turn the fighter: drag it, the right stick, or A and D. Nearer: the wheel, the triggers, or "
                "W and S. Higher: R and F. X or a right click resets.");

    ui_fill(X + 30, Y + H - 62, W - 60, 1, UI_LINE);
    static const ui_hint hints[] = {
        { "Choose", { UI_IN_UPDOWN, UI_IN_NONE } }, { "Change", { UI_IN_LEFTRIGHT, UI_IN_NONE } },
        { "Tabs", { UI_IN_PREV, UI_IN_NEXT } }, { "Undo", { UI_IN_DEFAULT, UI_IN_NONE } },
    };
    ui_hints(X + 34, Y + H - 31, 26, hints, (int)SDL_arraysize(hints), 0);
    /* one way out: Back, which asks about changes (draw_asking) */
    static const ui_hint back_hint[] = { { "Back", { UI_IN_BACK, UI_IN_NONE } } };
    ui_hints(X + W - 34, Y + H - 31, 26, back_hint, 1, 2);
}

/* the question over the editor when a changed card is left: Save, Don't save, Keep editing (Back and
 * Escape keep editing, so a second press never loses or saves anything) */
static void draw_asking(void)
{
    ui_fill(-2000, -2000, 5180, 4680, (SDL_Color){ 6, 7, 10, 200 });
    const float W = 620, P = 36;
    const char *text = ed.fresh ? "This card is new. Save it?" : "This card has changes. Save them?";
    float H = 88 + 23 + 30 + 46 + 34, X = (1180 - W) / 2, Y = (680 - H) / 2;
    ui_round_line(X, Y, W, H, 16, 1, UI_LINE, UI_CARD);
    ui_text(UI_BOLD, 21, X + P, Y + 46, UI_TEXT, "Leave the card editor");
    ui_wrap(UI_REGULAR, 15.5f, X + P, Y + 84, W - 2 * P, 23, UI_MUTED, text);
    float by = Y + H - 34 - 23;
    ask_btn[2] = foot_button(X + W - P, by, "Keep editing", ask_focus == 2);
    ask_btn[1] = foot_button(ask_btn[2].x - 12, by, "Don't save", ask_focus == 1);
    ask_btn[0] = foot_button(ask_btn[1].x - 12, by, "Save", ask_focus == 0);
}

/* the ring name's note over the editor: the name typed so far (chosen at
 * first: a letter typed replaces it), OK and Cancel */
static void draw_typing(void)
{
    ui_fill(-2000, -2000, 5180, 4680, (SDL_Color){ 6, 7, 10, 200 });    /* the whole window, past the panel's shape */
    const float W = 620, P = 36;
    const char *text = "The name the game shows for this player: up to 20 letters (A to Z, without accents), "
                       "numbers, spaces and marks.";
    int lines = ui_wrap_lines(UI_REGULAR, 15.5f, W - 2 * P, text);
    float H = 88 + 23 * (float)lines + 24 + 48 + 40 + 46 + 34, X = (1180 - W) / 2, Y = (680 - H) / 2;
    ui_round_line(X, Y, W, H, 16, 1, UI_LINE, UI_CARD);
    ui_text(UI_BOLD, 21, X + P, Y + 46, UI_TEXT, "Ring name");
    float y = Y + 84;
    y += 23 * (float)ui_wrap(UI_REGULAR, 15.5f, X + P, y, W - 2 * P, 23, UI_MUTED, text) + 12;
    ui_round_line(X + P, y, W - 2 * P, 48, 10, 2, UI_ACCENT, UI_BG);
    if (ty_fresh && ty_text[0])
        ui_round(X + P + 12, y + 10, ui_text_w(UI_MEDIUM, 18, ty_text) + 8, 28, 5, UI_HOVER);
    float tw = ui_text(UI_MEDIUM, 18, X + P + 16, y + 24, UI_TEXT, ty_text);
    ui_fill(X + P + 16 + tw + 2, y + 12, 2, 24, UI_ACCENT);       /* the caret (it does not blink: the menu is drawn
                                                                     * again only when something changes) */
    y += 48 + 24;
    ui_text_in(UI_REGULAR, 14, X + P, y, W - 2 * P, 0, 0, UI_FAINT, "On a Steam Deck, Steam + X shows the keyboard.");
    float by = Y + H - 34 - 23;
    ty_btn[1] = foot_button(X + W - P, by, "Cancel", ty_focus == 1);
    ty_btn[0] = foot_button(ty_btn[1].x - 12, by, "OK", ty_focus == 0);
}

/* section 185: the Adjust HDR page. The game's picture fills the window (a hole in the menu, as the
 * dressing room's box is one), and the rows lie in a band at its foot */
#define HDR_BAND 214.0f
static void draw_hdr_page(int pw, int ph)
{
    int room = run.room_now ? run.room_now() : -1;
    float k = SDL_min((float)pw / 1180, (float)ph / 680), band = SDL_floorf((float)ph - HDR_BAND * k);
    ui_set_scale(1, 0, 0);
    ui_fill(0, band, (float)pw, (float)ph - band, UI_PANEL);
    ui_fill(0, band, (float)pw, 1, UI_LINE);
    if (room > 0 && band >= 1)
        ui_hole(0, 0, (float)pw, band, &room_box);
    fit_now(pw, ph);
    drawn_w = pw;
    drawn_h = ph;
    badge_at.w = 0;
    const float Y0 = 680 - HDR_BAND;
    if (room <= 0) {
        const char *m = room < 0 ? "The game could not be set aside for this: the rows below still work." : "Loading the stage";
        ui_text(UI_REGULAR, 17, (1180 - ui_text_w(UI_REGULAR, 17, m)) / 2, Y0 / 2, UI_MUTED, m);
    }
    ui_row rows[ROWS];
    char vals[ROWS][160];
    static char stage[48];
    int n = rows_in(tab);
    for (int i = 0; i < n; i++) {
        int id = row_id(i);
        ui_row *w = &rows[i];
        if (id < OPT_COUNT) {
            option_row(s, id, w, vals[i], sizeof vals[i]);
            w->later = options[id].at_start && later(id);
            if (rests(id))
                w->off = 1;
            continue;
        }
        SDL_zerop(w);
        unsigned have = run.scene_stages ? run.scene_stages() : 0;
        int count = 0, at = 0;
        for (int b = 0; b < 32; b++)
            if (have >> b & 1) {
                count++;
                if (b <= scene_stage)
                    at = count;
            }
        w->label = "Stage";
        w->kind = UI_ROW_CHOICE;
        if (count && (have >> scene_stage & 1))
            SDL_snprintf(stage, sizeof stage, "%d of %d", at, count);
        else
            SDL_snprintf(stage, sizeof stage, "%d", scene_stage + 1);
        w->value = stage;
        w->off = room <= 0;
    }
    rows_x_now = 70;
    rows_w_now = 560;
    ui_rows(rows_x_now, Y0 + 12, rows_w_now, 4 * ROW_H, ROW_H, rows, n, row, &top);
    const char *title, *text, *note;
    if (row_id(row) == A_STAGE) {
        title = "Stage";
        text = "The stage the fight above is on. The fight does not end: the clock is held and nobody loses. "
               "A change of stage starts the fight again, which takes a moment.";
        note = NULL;
    } else
        about_of(row_id(row), &title, &text, &note);
    ui_about(660, Y0 + 12, 1180 - 660 - 40, HDR_BAND - 58, title, text, NULL);
    static const ui_hint hdr_hints[] = {
        { "Choose", { UI_IN_UPDOWN, UI_IN_NONE } }, { "Change", { UI_IN_LEFTRIGHT, UI_IN_NONE } },
        { "Back", { UI_IN_BACK, UI_IN_NONE } },
    };
    ui_hints(1180 - 40, 680 - 24, 26, hdr_hints, (int)SDL_arraysize(hdr_hints), 2);
    ui_text(UI_BOLD, 15, 70, 680 - 24, UI_MUTED, "HDR");
}

void menu_draw(SDL_Renderer *r, int pw, int ph, SDL_Texture *backdrop)
{
    (void)r;
    room_box.w = 0;
    ui_set_scale(1, 0, 0);
    if (backdrop)
        ui_image(backdrop, 0, 0, (float)pw, (float)ph);     /* blurred and darkened already (main.c) */
    else
        ui_fill(0, 0, (float)pw, (float)ph, UI_BG);

    if (tab == TAB_HDR && !notice && !ed_on) {
        draw_hdr_page(pw, ph);
        return;
    }
    rows_x_now = ROWS_X;
    rows_w_now = ROWS_W;
    /* the panel: 1100 x 620 units in the middle */
    ui_fit(1180, 680, pw, ph);
    drawn_w = pw;
    drawn_h = ph;
    badge_at.w = 0;
    if (notice) {
        draw_notice();
        return;
    }
    const float X = 40, Y = 30, W = 1100, H = 620;
    ui_round_line(X, Y, W, H, 20, 1, UI_LINE, UI_PANEL);
    char heading[64];
    SDL_snprintf(heading, sizeof heading, "Card: %s", ed_name);
    ui_text(UI_BOLD, 21, X + 34, Y + 40, UI_TEXT, ed_on ? heading : "Virtua Fighter 4 Final Tuned");
    float cw = ui_text_w(UI_MEDIUM, 13.5f, "PAUSED") + 26;
    ui_round(X + W - 34 - cw, Y + 27, cw, 26, 13, UI_RAISED);
    ui_text(UI_MEDIUM, 13.5f, X + W - 34 - cw + 13, Y + 40, UI_MUTED, "PAUSED");
    if (ed_on) {
        draw_editor(X, Y, W, H);
        if (asking)
            draw_asking();
        else if (typing)
            draw_typing();
        return;
    }
    ui_tabs(X + 30, Y + 70, W - 60, 46, tab_names, TABS, tab >= TABS ? TAB_PICTURE : tab);
    ui_fill(X + 30, Y + 132, W - 60, 1, UI_LINE);

    float ry = Y + 150, rh = H - 150 - 76;
    int any_later = 0;      /* a row is marked: it applies at the next start */
    if (controls_tab()) {
        ctl_draw(s, &ctl, X + 30, ry, W - 60, rh, ROW_H);
    } else {
        /* the rows */
        /* recomp: ROWS of them, a tab's most (tab_rows). They were ACT_COUNT, 15, which is the
         * controls' count and nothing of a tab's: the Picture tab's sixteenth row (the frame
         * rate display, section 88) was written past both, and the release's Linux game fell
         * over on that tab */
        ui_row rows[ROWS];
        char vals[ROWS][160];
        int n = rows_in(tab);
        for (int i = 0; i < n; i++) {
            int id = row_id(i);
            ui_row *w = &rows[i];
            if (id < OPT_COUNT) {
                option_row(s, id, w, vals[i], sizeof vals[i]);
                w->later = options[id].at_start && later(id);
                if (id == OPT_CREDITS || id == OPT_NETWORK || id == OPT_REGION || id == OPT_RENDERER || id == OPT_GPU)
                    w->later = later(id);
                /* section 178. (These three by what the run knows: rests. The others keep what option_row
                 * grayed besides: an upscaler row with nothing to choose from) */
                if (id == OPT_GPU || id == OPT_VOLUME || id == OPT_MUSICVOLUME)
                    w->off = rests(id) != NULL;
                else if (rests(id))
                    w->off = 1;
                continue;
            }
            SDL_zerop(w);
            w->kind = UI_ROW_ACTION;
            switch (id) {
            case A_RESUME: w->label = "Resume"; break;
            case A_TEST: w->label = run.test_program ? "Operator buttons" : "Operator test menu"; break;
            case A_RESTART: w->label = armed == A_RESTART ? "Restart the game? Choose it again" : "Restart the game"; break;
            case A_QUIT: w->label = armed == A_QUIT ? "Quit? Choose it again" : "Quit"; break;
            case A_KOFI: w->label = "Support on Ko-fi"; break;
            case A_HDRROOM:
                w->label = "HDR";
                w->off = !run.scene;
                break;
            case A_CODE: {
                static char code[16];
                int st = run.join_code ? run.join_code(code, sizeof code) : MENU_CODE_NONE;
                w->label = "Join code";
                w->kind = UI_ROW_TEXT;
                w->value = st == MENU_CODE_SHOWN ? code : st == MENU_CODE_GONE ? "None: choose for a new one" : "None now";
                w->strong = st == MENU_CODE_SHOWN;
                break;
            }
            case A_EDIT1:
            case A_EDIT2: {
                int held;
                w->label = id == A_EDIT1 ? "Edit player 1's card" : "Edit player 2's card";
                w->off = edit_why(id - A_EDIT1, &held) != NULL;
                break;
            }
            case A_LAUNCHER: w->label = armed == A_LAUNCHER ? "Open the launcher? Choose it again" : "Open the launcher"; break;
            case A_UPDATES: {
                static char label[96];
                int st = gu_state();
                w->label = "Check for updates";
                if (updates_toggle()) {
                    SDL_snprintf(label, sizeof label, "Update to %s when I quit", gu_newer());
                    w->label = label;
                    w->kind = UI_ROW_TOGGLE;
                    w->on = st == GU_ASKED;
                } else if (st != GU_IDLE) {
                    w->kind = UI_ROW_TEXT;
                    w->value = st == GU_CHECKING ? "Checking\xE2\x80\xA6" : st == GU_NONE ? "Up to date" : "Could not check";
                }
                break;
            }
            default: break;
            }
            w->warn = armed >= 0 && armed == id;
        }
        /* 39 units a row: a release's Game tab (ten rows, with Network, Region,
         * Check for updates and Open the launcher) fits in rh = 394 without
         * scrolling; at 46 Quit was below the fold (nine rows then), at 43 the
         * tenth was. An eleventh row there needs this looked at again (Join
         * code and Latency optimization show only in a two-PC game, which has no
         * Test or Restart: ten rows). The Controls tab scrolls. */
        ui_rows(ROWS_X, ry, ROWS_W, rh, ROW_H, rows, n, row, &top);

        const char *title, *text, *note;
        about_of(row_id(row), &title, &text, &note);
        ui_about(X + 694, ry, W - 694 - 30, rh, title, text, note);
        if (row_id(row) == A_KOFI) {         /* the badge at the foot of the panel */
            float bw = 220, aw = W - 694 - 30, bh = bw * 356 / 672;
            badge_at = (SDL_FRect){ X + 694 + (aw - bw) / 2, ry + rh - 24 - bh, bw, bh };
            kofi_badge(badge_at.x, badge_at.y, bw);
        }

        for (int i = 0; i < n; i++)
            any_later |= rows[i].later;
    }

    ui_fill(X + 30, Y + H - 62, W - 60, 1, UI_LINE);
    static const ui_hint hints[] = {
        { "Choose", { UI_IN_UPDOWN, UI_IN_NONE } }, { "Change", { UI_IN_LEFTRIGHT, UI_IN_NONE } },
        { "Tabs", { UI_IN_PREV, UI_IN_NEXT } }, { "Select", { UI_IN_OK, UI_IN_NONE } },
        { "Close", { UI_IN_BACK, UI_IN_NONE } },
    };
    static const ui_hint page_hints[] = {       /* section 169: in the Pipeline page Back leaves the page */
        { "Choose", { UI_IN_UPDOWN, UI_IN_NONE } }, { "Change", { UI_IN_LEFTRIGHT, UI_IN_NONE } },
        { "Tabs", { UI_IN_PREV, UI_IN_NEXT } }, { "Select", { UI_IN_OK, UI_IN_NONE } },
        { "Back", { UI_IN_BACK, UI_IN_NONE } },
    };
    static const ui_hint ctl_hints[] = {
        { "Set", { UI_IN_OK, UI_IN_NONE } }, { "Clear", { UI_IN_CLEAR, UI_IN_NONE } },
        { "Default", { UI_IN_DEFAULT, UI_IN_NONE } }, { "Player", { UI_IN_LEFTRIGHT, UI_IN_NONE } },
        { "Tabs", { UI_IN_PREV, UI_IN_NEXT } }, { "Close", { UI_IN_BACK, UI_IN_NONE } },
    };
    static const ui_hint wait_hints[] = {
        { "Leave it", { UI_IN_BACK, UI_IN_NONE } }, { "Clear", { UI_IN_CLEAR, UI_IN_NONE } },
        { "Default", { UI_IN_DEFAULT, UI_IN_NONE } },
    };
    if (controls_tab() && ctl_waiting(&ctl)) {
        if (ctl_waiting(&ctl) == 1)     /* a cell waits: these still do what they say (controls.h) */
            ui_hints(X + W - 32, Y + H - 31, 26, wait_hints, (int)SDL_arraysize(wait_hints), 2);
    } else if (controls_tab())
        ui_hints(X + W - 32, Y + H - 31, 26, ctl_hints, (int)SDL_arraysize(ctl_hints), 2);
    else
        ui_hints(X + W - 32, Y + H - 31, 26, tab == TAB_PIPE ? page_hints : hints, (int)SDL_arraysize(hints), 2);
    if (any_later) {
        ui_icon(UI_I_DOT, X + 40, Y + H - 31, 14, UI_ACCENT);
        ui_text(UI_REGULAR, 14, X + 52, Y + H - 31, UI_MUTED, "Applies at the next start");
    }
}

int menu_bar_height(int ph)
{
    int h = ph * 6 / 100;
    return h < 30 ? 30 : h;
}

void menu_draw_bar(SDL_Renderer *r, int pw, int ph)
{
    (void)r;
    float k = (float)ph / 44;
    ui_set_scale(k, 0, 0);
    float w = (float)pw / k;
    ui_fill(0, 0, w, 44, UI_PANEL);
    ui_fill(0, 43, w, 1, UI_LINE);
    float x = 16 + ui_text(UI_BOLD, 16, 16, 22, UI_ACCENT, "Operator");
    x += 20;
    float h = 26;
    x += ui_text(UI_REGULAR, 15, x, 22, UI_MUTED, "Test") + 8;
    x += ui_cap_input(x, 22, h, ui_pad_face_name(UI_IN_OK), 1) + 6;        /* A, X and B by label */
    x += ui_cap_input(x, 22, h, "F2", 0) + 22;
    x += ui_text(UI_REGULAR, 15, x, 22, UI_MUTED, "Service") + 8;
    x += ui_cap_input(x, 22, h, ui_pad_face_name(UI_IN_CLEAR), 1) + 6;
    x += ui_cap_input(x, 22, h, "F3", 0) + 22;
    x += ui_text(UI_REGULAR, 15, x, 22, UI_MUTED, "Done") + 8;
    ui_cap_input(x, 22, h, ui_pad_face_name(UI_IN_BACK), 1);
}

void menu_draw_note(SDL_Renderer *r, int pw, int ph, const char *title, const char *text)
{
    (void)r;
    float k = (float)ph / 44;
    ui_set_scale(k, 0, 0);
    float w = (float)pw / k;
    ui_fill(0, 0, w, 44, UI_PANEL);
    ui_fill(0, 43, w, 1, UI_LINE);
    float x = 16 + (title && title[0] ? ui_text(UI_BOLD, 16, 16, 22, UI_ACCENT, title) + 20 : 0);
    /* smaller when it would not fit */
    float size = 15;
    while (size > 9 && x + ui_text_w(UI_REGULAR, size, text) > w - 16)
        size -= 1;
    ui_text(UI_REGULAR, size, x, 22, UI_TEXT, text);
}
