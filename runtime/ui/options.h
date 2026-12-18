/* The player's settings as rows, for the launcher's Settings and the game's
 * menu alike (docs/design.md section 22): each one's name, what it does,
 * its value as a ui_row, and its change. */
#ifndef VF4FT_OPTIONS_H
#define VF4FT_OPTIONS_H

#include <stddef.h>

#include "settings.h"
#include "ui.h"

enum {
    OPT_CREDITS, OPT_CARDS, OPT_FULLSCREEN, OPT_WINDOW, OPT_PICTURE, OPT_FILTER, OPT_RENDERER, OPT_SCALE,
    OPT_SOUND, OPT_VOLUME, OPT_NETWORK, OPT_REGION, OPT_CARD1, OPT_CARD2, OPT_DISPLAY, OPT_GPU, OPT_LATENCY,
    OPT_PACING, OPT_LIGHTING, OPT_SKIP, OPT_DETAIL, OPT_OCCLUSION, OPT_RAYTRACING, OPT_RAYQUALITY, OPT_SCREENMODE, OPT_STATS,
    OPT_PROFILE, OPT_LIMITER, OPT_VRR, OPT_UPSCALER, OPT_MUSICVOLUME, OPT_LANGUAGE,
    OPT_HDR, OPT_PAPERWHITE, OPT_HIGHLIGHTS,        /* sections 182 and 184 */
    OPT_BOOST, OPT_BOOST_STAGE, OPT_BOOST_FIGHTERS, OPT_BOOST_DISPLAY, OPT_BOOST_MENU,     /* section 186 */
    OPT_HDRPAGE,                    /* section 187: the launcher's row that starts the game on its HDR page: the
                                     * launcher's to act on (option_change does nothing with it) */
    OPT_GFX_DRAWS, OPT_GFX_SHOWS, OPT_GFX_ADVICE,   /* the Graphics tab's three to read (options_gfx_set) */
    OPT_HANDOVER,
    OPT_PIPELINE, OPT_PIPE_BACK,    /* section 169: the row that opens the Pipeline page, and the page's way back:
                                     * the hosts' to act on (option_change does nothing with them) */
    OPT_COUNT
};

typedef struct option_info {
    const char *label;
    const char *about;      /* what it does, for the description panel */
    int at_start;           /* the game takes it only when it starts */
} option_info;

extern const option_info options[OPT_COUNT];

/* the row of option o in s: buf (n bytes) holds its value's text */
void option_row(const settings *s, int o, ui_row *row, char *buf, size_t n);

/* Section 178: why option o does nothing with the settings as they are (a sentence for the description
 * panel's note), or NULL when it does something. option_row grays such a row, and the hosts leave it alone
 * on Left and Right: a grayed row never changes. (The game's menu knows more than the settings for a few
 * rows, the sound and the graphics API the run started with: menu.c's rests) */
const char *option_rests(const settings *s, int o);

/* Left (d -1) or Right (+1) on option o */
void option_change(settings *s, int o, int d);

/* the card profiles Player 1 card and Player 2 card go through (None, then
 * these, less the other player's); the names stay the caller's */
void options_card_names(const char *const *names, int n);

/* the room on the screen the game's window is on (or will be), for Window
 * size: its Auto, and the sizes that fit (settings.h; 0 x 0: not known,
 * every size the smallest window allows is offered) */
void options_screen(const window_room *room);

/* Section 171: the card the game draws on, or will (its name as Vulkan gives it; NULL or "": not known), for
 * the Upscaler row: the DLSS choices are offered only where that card is an NVIDIA RTX one, or is not known.
 * A saved DLSS choice that is not offered stays saved: the row reads Off, and its note says what comes back
 * with the card. The name is copied */
void options_upscaler_card(const char *name);

/* the GPUs GPU goes through (Auto, then these; devices.h gpus_list's
 * names). The names stay the caller's */
void options_gpu_names(const char *const *names, int n);

/* the display modes Screen mode goes through (Auto, then these: devices.h screen_modes_list's, the
 * chosen display's). The names stay the caller's */
void options_screen_modes(const char *const *names, int n);

/* GPU and Display: the whole name of the choice (a row cuts a long one
 * short), for the description panel's note: "NAME." (with "not found" or
 * "not connected" when it is not there), or NULL for Auto and the other
 * options. Profile: what the profile sets. Internal resolution and Ray
 * tracing quality while ray tracing is on with the GPU renderer: the size
 * that is traced (docs/design.md section 107). buf holds it (n bytes) */
const char *option_note(const settings *s, int o, char *buf, size_t n);

/* Ray tracing's DirectX 12 (docs/design.md section 75) is the Windows game's alone: offered (1)
 * in the Windows game and in a launcher that keeps one (the Windows launcher, and a Linux
 * launcher whose game is the Windows one, for Steam), never for the native Linux game. Not
 * offered (0, the start), Left and Right pass it by and the row shows Off for it */
void options_directx(int offered);

/* what option o does, for the description panel: options[o].about, but Ray tracing's with its
 * sentence about DirectX 12 where that is offered */
const char *option_about(int o);

/* The Graphics tab's three rows to read (docs/design.md section 162): the card that draws the
 * game, the card that drives the screen, and what suits the two with the settings as they are.
 * The names stay the caller's; a row says "Not known" for what is not given */
typedef struct options_gfx {
    const char *draws;      /* the GPU the game draws on (the launcher: will draw on); NULL or "": not known */
    const char *shows;      /* the GPU the display hangs off; NULL or "": not known */
    int known;              /* the system said where the screens are (devices.h gpus_place) */
    int external;           /* the drawing GPU: 1 behind a link that can be unplugged, 0 on the board, -1 not known */
    int auto_limit;         /* Frame limiter's Auto goes by the two here (not on Windows itself) */
    int w, h;               /* the display's size in pixels (0: not known) */
    float hz;               /* and its rate */
    int handover_can;       /* Picture handed over can do something here: the Linux game on Wayland (section 163) */
    const char *handover_now;   /* the game: the size handed over now, "WxH"; "" the screen's own; NULL: not said (the launcher) */
    int by_system;          /* sections 168 and 180: DirectX 12, and the system chooses the drawing card: GPU is Auto,
                             * or names a card DirectX 12 cannot be given.
                             * With draws not known: it is chosen when the game starts and cannot be asked here */
    int (*full_now)(void);  /* section 178: the game: 1 while its window is fullscreen (a key can take it there
                             * without the Fullscreen setting changing). NULL (the launcher): by that setting */
} options_gfx;
void options_gfx_set(const options_gfx *g);

/* the displays Display goes through (Auto, then these; devices.h
 * displays_list's names). The names stay the caller's */
void options_display_names(const char *const *names, int n);

#endif
