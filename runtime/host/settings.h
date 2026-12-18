/* The player's settings (M6, docs/design.md section 10): user/settings.txt
 * beside the game, a text file of "name = value" lines that the launcher's
 * Settings page writes and the game reads when it starts. Shared by the
 * game (runtime/host/main.c) and the launcher (runtime/launcher). Unknown
 * names and bad values are skipped with a message, so an old file or a
 * hand edit never stops the game; the defaults fill in what is missing. */
#ifndef VF4FT_SETTINGS_H
#define VF4FT_SETTINGS_H

#include <stddef.h>

#define SETTINGS_FILE "user/settings.txt"

/* what a control does in the game; the game's own three buttons, the usual
 * pairs on one button, start and coin, and the cabinet's Test and Service
 * switches (the operator's: Test starts the game's test mode, where Service
 * moves and Test chooses) */
enum {
    ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT,
    ACT_GUARD, ACT_PUNCH, ACT_KICK,
    ACT_THROW,          /* P+G */
    ACT_PK,             /* P+K */
    ACT_PKG,            /* P+K+G */
    ACT_KG,             /* K+G (the PlayStation 2 version's R2) */
    ACT_START, ACT_COIN,
    ACT_TEST, ACT_SERVICE,
    ACT_COUNT
};

#define BIND_MAX 4          /* inputs one action can have */
#define CARD_NAME_MAX 32    /* a card profile's name, with its 0 (user/cards/NAME.card) */
#define BIND_NAME 24        /* an SDL key or gamepad button name */
#define PAD_WISH_MAX 160    /* the controller a player asks for (ui.h, ui_pad_wish_of), with its 0 */
#define GPU_NAME_MAX 128    /* a GPU's name (Vulkan's), with its 0: a longer one is cut */
#define DISPLAY_NAME_MAX 128    /* a display's name (SDL's), with its 0 */
#define SCREENMODE_MAX 24       /* a display mode as text, "WIDTHxHEIGHT@HZ", with its 0 */

typedef struct binding {
    char name[BIND_MAX][BIND_NAME];     /* SDL_GetScancodeName / SDL_GetGamepadStringForButton (or a
                                         * trigger: "lefttrigger", "righttrigger"); "" unused */
} binding;

enum { COINS_FREE_PLAY, COINS_ARCADE };
/* Fullscreen (docs/design.md section 86). ON is the borderless window: the game's window over the
 * whole screen, the display left as it is ("on" in files older than the two kinds, "borderless"
 * since). EXCLUSIVE: the game sets the display's mode (screenmode) while it is fullscreen. The
 * launcher's own window is a borderless one for either */
enum { FULLSCREEN_AUTO = -1, FULLSCREEN_OFF = 0, FULLSCREEN_ON = 1, FULLSCREEN_EXCLUSIVE = 2 };
enum { PICTURE_4_3, PICTURE_16_10, PICTURE_16_9, PICTURE_21_9, PICTURE_STRETCH, PICTURES };
/* the board's region: the country number the BIOS gives the game (its board
 * settings, docs/design.md section 41) */
enum { REGION_JAPAN, REGION_USA, REGION_EXPORT, REGION_KOREA, REGION_AUSTRALIA, REGIONS };
enum { WINDOW_MAXIMIZED = -1, WINDOW_AUTO = 0, WINDOW_MIN = 240, WINDOW_MAX = 4320 };
/* the settings file's layout: 2 since Window size's default is Maximized (a file
 * of layout 1 that says auto, its default then, is read as maximized); 3 since
 * Lighting's default is the GPU (a file of an earlier layout that says cpu, its
 * default then, is read as gpu: docs/design.md section 79) */
#define SETTINGS_LAYOUT 3
enum { FILTER_SMOOTH, FILTER_SHARP };
enum { RENDERER_GPU, RENDERER_SOFTWARE };
/* latency optimization in a two-PC game (rollback, docs/design.md section
 * 57): session.h's SESSION_ROLLBACK_*, in that order */
enum { LATENCY_AUTO, LATENCY_ON, LATENCY_OFF, LATENCIES };
/* Frame pacing (docs/design.md sections 58 and 59): how the game's 60 frames
 * a second meet the screen's refresh. Game clock: the game keeps its own
 * clock and each frame is put on a refresh; Screen refresh: the game follows
 * a screen at 60 Hz or a multiple of it; Off: the newest frame at each
 * refresh, as before 0.5.12 */
/* Game clock + interpolation (docs/design.md section 148): Game clock, and on a screen at twice the
 * game's rate each frame is drawn twice: first halfway from the frame before, then as it is. It is the
 * last of the list because a two-PC game sends the first three (session.c) */
enum { PACING_GAME, PACING_SCREEN, PACING_OFF, PACING_SMOOTH, PACINGS };
/* Frame limiter (docs/design.md section 112): how many pictures a second
 * the game hands to the screen. Off: one at every refresh of the screen, as
 * ever (each frame twice at 120 Hz); 60: one for each frame of the game;
 * Auto (the default): Off, and 60 while VRR is in use. Section 150: 90, 120,
 * 144, 180 and 240 are 60 too, and with Game clock + interpolation that many pictures
 * a second (settings_limiter_rate) */
enum { LIMITER_AUTO, LIMITER_OFF, LIMITER_ON, LIMITER_90, LIMITER_120, LIMITER_144, LIMITER_180, LIMITER_240, LIMITERS };
/* The picture handed to the screen in a borderless fullscreen (docs/design.md section 163): the
 * screen's size, or the screen mode nearest over the internal resolution, which the system brings
 * up to the screen (on the GPU that shows). Auto: the smaller one where the picture crosses from
 * one GPU to another, the Linux game on Wayland; else the screen's */
enum { HANDOVER_AUTO, HANDOVER_SCREEN, HANDOVER_INTERNAL, HANDOVERS };
/* how far under a screen's rate the limit stays: the game's 60 frames need a
 * screen of 63 Hz or more for the limiter or VRR to be used */
#define SETTINGS_LIMIT_UNDER 3.0f
#define SETTINGS_WHITE_MIN 80
#define SETTINGS_WHITE_MAX 500
#define SETTINGS_WHITE_STEP 20
#define SETTINGS_BOOST_MIN 10
#define SETTINGS_BOOST_MAX 40
#define SETTINGS_BOOST_STEP 5
#define SETTINGS_BOOST_DEFAULT 20
/* Lighting (docs/design.md section 67): where the GPU renderer's lights are
 * worked out: by the GPU's vertex shader, which takes that work off the
 * processor (the default since section 79), or by the processor as before.
 * The software renderer's are always the processor's. */
enum { LIGHTING_CPU, LIGHTING_GPU, LIGHTINGS };
/* Frame skip (docs/design.md section 71): the screen drawn for every frame, or for every second one */
enum { SKIP_OFF, SKIP_HALF, SKIPS };
/* Background detail (docs/design.md section 132): everything the cabinet draws, or without a stage's
 * audience and leaves, for a slow processor */
enum { DETAIL_FULL, DETAIL_LOW, DETAILS };
/* the frame rate display (docs/design.md section 88): off, its numbers, or the numbers and a graph */
enum { STATS_OFF, STATS_NUMBERS, STATS_GRAPH, STATS };
/* Ambient occlusion (docs/design.md section 73): none, as the cabinet draws; or SSAO, the GPU
 * renderer's, out of the depth buffer: corners and the places where things meet are a little
 * darker. The software renderer has none. */
enum { OCCLUSION_OFF, OCCLUSION_SSAO, OCCLUSIONS };
/* An upscaler (docs/design.md section 122): none, the picture drawn at the size it is shown at; or NVIDIA's
 * DLSS Super Resolution, the GPU renderer's 3D scene drawn smaller and brought up by NVIDIA's model (the
 * Linux game, an NVIDIA RTX chip, and NVIDIA's file, which the launcher fetches when the player asks).
 * Where it cannot run the picture is drawn as with none. */
/* DLSS at three draw sizes (section 125): Quality two thirds of the shown size each way, Balanced 0.58,
 * Performance half; each with the model NVIDIA has for that level */
/* AMD's FSR at the same three sizes (section 128): the Windows game's Vulkan renderer, any graphics chip,
 * with AMD's two libraries, which the launcher fetches when the player asks. UPSCALERS_HERE: the values
 * this game can run, the ones its menus offer */
enum { UPSCALER_OFF, UPSCALER_DLSS_QUALITY, UPSCALER_DLSS_BALANCED, UPSCALER_DLSS_PERFORMANCE,
       UPSCALER_FSR_QUALITY, UPSCALER_FSR_BALANCED, UPSCALER_FSR_PERFORMANCE, UPSCALERS };
#ifdef _WIN32
#define UPSCALERS_HERE UPSCALERS
#else
#define UPSCALERS_HERE UPSCALER_FSR_QUALITY
#endif
#define UPSCALER_IS_FSR(u) ((u) >= UPSCALER_FSR_QUALITY && (u) <= UPSCALER_FSR_PERFORMANCE)
#define UPSCALER_IS_DLSS(u) ((u) >= UPSCALER_DLSS_QUALITY && (u) <= UPSCALER_DLSS_PERFORMANCE)
/* Ray tracing (docs/design.md section 74): off, or the light of the GPU renderer's picture traced
 * by the GPU's ray tracing through Vulkan: shadows with soft edges, light and shade from what is
 * around, reflections in glass. It needs a GPU with ray tracing. Or the same through DirectX 12
 * (section 75): the Windows game only (on Windows, or under Proton). The word is read in every
 * build, because a Linux launcher keeps the settings of the Windows game it builds for Steam;
 * the game built for Linux takes it as off (main.c), and nothing offers it for that game. */
/* Off or on since 0.5.32: the tracer is the one of the renderer's own way, Vulkan's with Vulkan, DirectX 12's
 * with DirectX 12 (to 0.5.31 the setting named one, and the two could be mixed: the traced light then went
 * through the processor's memory). The words vulkan and directx of older files are read as on */
enum { RAYTRACING_OFF, RAYTRACING_ON, RAYTRACINGS };
/* What the GPU renderer draws through (docs/design.md section 103). vulkan: Vulkan, in every
 * game. directx: Direct3D 12, the Windows game only (on Windows, or under Proton), for a PC
 * whose graphics driver gives trouble with Vulkan; the picture is the same. Never a default:
 * only the player chooses it. The word is read in every build, as raytracing's is; the game
 * built for Linux takes it as vulkan (main.c), and nothing offers it for that game. */
enum { GRAPHICS_VULKAN, GRAPHICS_DIRECTX, GRAPHICS_KINDS };
/* Ray tracing quality (docs/design.md section 76): how much work the traced light is. High: every
 * pixel of the picture is traced, with the most rays. Medium: a quarter of the pixels (half the
 * internal resolution each way), filled in over the picture by its depth. Low: that with a
 * quarter of the rays. What each is in numbers: gpu_render.c. */
enum { RAYQUALITY_LOW, RAYQUALITY_MEDIUM, RAYQUALITY_HIGH, RAYQUALITIES };
/* Profile (docs/design.md section 107): a named set of the picture's settings, taken in one step.
 * Every profile owns the renderer (the GPU), the lighting (the GPU's), the internal resolution,
 * ambient occlusion, frame skip, and whether ray tracing is on; some own the ray tracing's
 * quality or the picture's shape too. None says which of Vulkan and DirectX 12 draws or traces:
 * a profile that turns ray tracing on leaves a choice the player made and takes Vulkan
 * otherwise, and `graphics` is never touched. CUSTOM: the settings are no profile's. The word in
 * the file only names what the settings are: settings_profile_settle sets it right. */
/* Potato Mode and Super Spud (section 133; Low spec's place, whose file word lowspec is read as Super
 * Spud): everything that makes the picture cheaper, Super Spud with every other frame drawn besides. The
 * two own the upscaler too (off) */
enum { PROFILE_DEFAULT, PROFILE_ARCADE, PROFILE_POTATO, PROFILE_SPUD, PROFILE_RT_PERFORMANCE, PROFILE_RT_QUALITY, PROFILE_RT_ULTRA,
       PROFILE_DECK, PROFILE_CUSTOM, PROFILES };

typedef struct settings {
    int coins;              /* COINS_*: free play is the default */
    int fullscreen;         /* FULLSCREEN_*: auto is on for the Steam Deck and Big Picture */
    int window;             /* the game's window: WINDOW_MAXIMIZED (the default), WINDOW_AUTO, or its
                             * height in pixels (the width is the picture's shape: settings_window_size) */
    int picture;            /* PICTURE_* */
    int filter;             /* FILTER_* */
    int renderer;           /* RENDERER_*: the GPU (Vulkan) by default, the software picture when it cannot */
    char gpu[GPU_NAME_MAX]; /* the GPU the GPU renderer draws on, by its name (devices.h); "" Auto: SDL's
                             * choice. One not there at the start: Auto for that run, kept for the next */
    char display[DISPLAY_NAME_MAX]; /* the display the game opens on, by its name (devices.h); "" Auto:
                                     * where the system puts it. One not connected: Auto, kept as for gpu */
    char screenmode[SCREENMODE_MAX]; /* Fullscreen Exclusive's display mode, "WIDTHxHEIGHT@HZ" (the
                                      * display's nearest is taken); "" Auto: the desktop's own */
    char screenkept[SCREENMODE_MAX]; /* the screenmode the player kept when the game asked (section
                                      * 87); "" none: the game asks before it keeps another */
    int scale;              /* the GPU renderer's resolution: 1..4 times 640 x 480 */
    int sound;              /* 1 on */
    int volume;             /* 0..100 (%), the game's menu changes it while it plays */
    int music_volume;       /* 0..100 (%): the player's own music files against their own level (section 134) */
    int cards;              /* 1: the cabinet has its two card units */
    char card[2][CARD_NAME_MAX];    /* the card profile in each player's unit: user/cards/NAME.card
                                     * (one not there yet: a card never used, kept under that name
                                     * once the game has written it); "" none (the unit stays empty) */
    int network;            /* 1: the game's own NETWORK setting on; 0 off (the default: no network check at start) */
    int region;             /* REGION_*: the board's region, Japan by default (the game reads it as it starts) */
    int english;            /* 1: the game's messages in English where the project has them; 0 (the default) as the game has them */
    int latency;            /* LATENCY_*: Auto by default; this PC's own choice in a two-PC game */
    int pacing;             /* PACING_*: Game clock by default */
    int limiter;            /* LIMITER_*: Auto by default */
    int handover;           /* HANDOVER_*: Auto by default */
    int vrr;                /* 1: the screen's variable refresh is on in the system (the game cannot ask): off by default */
    int hdr;                /* 1: the window is opened as an HDR one where the screen and system offer it (section 182) */
    int paper_white;        /* HDR: the nits full white is shown at, SETTINGS_WHITE_MIN to _MAX */
    int highlights;         /* HDR: 1 (the default): what the game adds over full white is shown brighter than white (section 184) */
    /* Section 186 (HDR boost), with highlights on: boost: full white's light in tenths of a white,
     * SETTINGS_BOOST_MIN (off) to _MAX, _DEFAULT at first; and which parts of the picture take it */
    int boost, boost_stage, boost_fighters, boost_display, boost_menu;
    int lighting;           /* LIGHTING_*: the GPU's by default */
    int skip;               /* SKIP_*: off by default */
    int detail;             /* DETAIL_*: full by default */
    int stats;              /* STATS_*: the frame rate display, off by default */
    int occlusion;          /* OCCLUSION_*: off by default */
    int upscaler;           /* UPSCALER_*: off by default */
    int raytracing;         /* RAYTRACING_*: off by default */
    int rayquality;         /* RAYQUALITY_*: medium by default */
    int graphics;           /* GRAPHICS_*: vulkan by default, and never directx unless the player says so */
    int profile;            /* PROFILE_*: which profile the settings above are (settings_profile_settle) */
    binding key[2][ACT_COUNT];      /* keyboard, player 1 and player 2 */
    binding pad[2][ACT_COUNT];      /* gamepad, player 1's and player 2's (the same by default) */
    char pad_wish[2][PAD_WISH_MAX]; /* the controller each player asks for: "" Auto (the pads in the
                                     * order they connected: the first is player 1's), else one
                                     * controller (ui_pad_wish_of; docs/design.md section 69) */
} settings;

extern const char *const settings_action_name[ACT_COUNT];   /* "up", "guard", "throw", ... */
extern const char *const settings_action_text[ACT_COUNT];   /* "Up", "Guard", "Throw (P+G)", ... */

void settings_defaults(settings *s);

/* The Steam Deck (docs/design.md section 44): STEAM_DECK_NONE, or a Deck:
 * the LCD model (its firmware's product name Jupiter), the OLED (Galileo),
 * or one whose model is not known (Steam's SteamDeck=1 alone). The product
 * name is /sys/class/dmi/id/product_name, read under Proton through Wine's
 * Z: drive; it is read once. */
enum { STEAM_DECK_NONE, STEAM_DECK_UNKNOWN_MODEL, STEAM_DECK_LCD, STEAM_DECK_OLED };
int settings_steam_deck(void);
extern const char *const settings_steam_deck_name[4];  /* "", "Steam Deck", "Steam Deck LCD", "Steam Deck OLED" */
/* for tests: the product name from this file instead (before the first
 * settings_steam_deck) */
void settings_steam_deck_test(const char *product_file);

/* 1 when the window is to be fullscreen: Fullscreen at either of its kinds, or auto on a Steam
 * Deck or in Steam's Big Picture (SteamTenfoot=1). The game's window and the
 * launcher's both follow it (the launcher's as a borderless window always) */
int settings_fullscreen_wanted(const settings *s);

/* A display mode as the settings write it, "WIDTHxHEIGHT@HZ" (1920x1080@60, 1280x720@59.94: HZ
 * with at most two decimals). settings_screenmode_text writes one into buf (n bytes);
 * settings_screenmode_parse reads one: 1 and its three numbers (each may be NULL), or 0 when
 * the text is not one */
void settings_screenmode_text(char *buf, size_t n, int w, int h, float hz);
int settings_screenmode_parse(const char *text, int *w, int *h, float *hz);

/* 1 when a screen refreshing hz times a second shows the game's 60
 * pictures a second unevenly: hz known and not within 1 Hz of a multiple of
 * 60 (90 on a Steam Deck OLED, 144, 75, 50; not 59.94, 120 or 240) */
int settings_refresh_uneven(float hz);

/* The screen's refresh rate for its notice (docs/design.md section 61): the
 * system's report (sys; 0: none) held against the rate the game's own
 * presents came at (seen; 0: none that counts. The caller gives one only
 * once it is settled, with the window in front). Returns the rate to go by
 * (0: not known). *own: it is the presents' rate, a guess, and not the
 * report.
 *
 * The report can be wrong (under Proton 60 was reported on screens at 120
 * and at 50 Hz), and so can the presents' rate: an overlay shows every
 * other present, a covered window is shown a third as often on Wayland, and
 * by a timer of Xwayland's under Wine (61 to 62.5, or 76 to 83.5 times a
 * second). So the presents' rate is taken only where none of those
 * explains it:
 *   within 1% of the report: the report's figure;
 *   in one of the timer's two ranges: the report stands;
 *   a tenth or more above the report (to 400 Hz): the presents' rate;
 *   below an uneven report, and at 60 Hz or a multiple of it: the presents'
 *     rate (the screen was set to it since; no notice is due);
 *   a tenth or more below the report, 48 Hz or more, and not about a half,
 *     a third or a quarter of it: the presents' rate;
 *   anything else: the report.
 *
 * sure: the report is one to hold to (settings_refresh_sure). Then it
 * stands whatever the presents do, before any of the rules above: a steady
 * rate of presents that is not the screen's has other causes too (a frame
 * limiter; an external graphics card whose pictures cannot cross to the
 * screen's own chip as fast as the screen refreshes: 99.5 a second were
 * measured on a screen at 120 Hz. docs/design.md section 110). */
float settings_refresh_choose(float sys, float seen, int sure, int *own);

/* 1 when the system's report of a screen's rate (sys, Hz) is one to hold
 * to (docs/design.md section 110): there is one, and it is none of the two
 * that were seen wrong or never checked. Wine's 60.00 (wine: the game runs
 * under Wine or Proton): Proton has reported it for screens at 120 and at
 * 50 Hz (section 62). And any report under gamescope (gamescope): what it
 * reports while Steam changes a Deck's rate for one game was never looked
 * at. For those the presents' rate may overrule the report, as before. */
int settings_refresh_sure(float sys, int wine, int gamescope);

/* 1 when the game runs under Wine or Proton (the Windows game; the Linux
 * game: 0): ntdll.dll has wine_get_version, or Wine's or Steam's variables
 * are set. Found once. */
int settings_wine(void);

/* the defaults on this machine: settings_defaults, and on a Steam Deck the
 * 16:10 picture, its screen's shape (the player's settings.txt says
 * otherwise once written) */
void settings_defaults_here(settings *s);

/* reads path over the defaults; a missing file is no error. Messages (bad
 * lines) go to say, which may be NULL. 0, or -1 when the file is there and
 * cannot be read */
int settings_load(settings *s, const char *path, void (*say)(const char *msg));

/* writes the whole file (through path.tmp and a rename); 0 or -1 */
int settings_save(const settings *s, const char *path);

/* a GPU's or a display's name as settings.txt keeps it (gpu, display): src
 * with '#' (settings.txt's comments) and control characters as spaces,
 * spaces at the ends dropped, cut to n - 1 bytes at a whole character. The
 * lists of GPUs and displays (devices.h) hold their names so, so that a
 * saved name and a listed one compare equal */
void settings_name_clean(char *dst, size_t n, const char *src);

/* name can be a card profile's: a file name on every system and a value in
 * settings.txt (1 to 31 characters, no / \ : * ? " < > | # or control
 * characters, no space or dot at either end, not "none") */
int settings_card_name_ok(const char *name);

/* each player's own new card, offered in the game menu's card list while no
 * card has that name: "p1" and "p2" (the game makes it at its player's
 * first game). No player has a card by default */
extern const char *const settings_card_default[2];
extern const char *const settings_region_text[REGIONS];      /* "Japan", "USA", "Export", "Korea", "Australia" */
extern const char *const settings_latency_name[LATENCIES];   /* "auto", "on", "off" (settings.txt's) */
extern const char *const settings_lighting_name[LIGHTINGS];   /* "cpu", "gpu" (settings.txt's) */
extern const char *const settings_skip_name[SKIPS];           /* "off", "half" */
extern const char *const settings_detail_name[DETAILS];       /* "full", "low" */
extern const char *const settings_stats_name[STATS];          /* "off", "numbers", "graph" */
extern const char *const settings_occlusion_name[OCCLUSIONS]; /* "off", "ssao" */
extern const char *const settings_upscaler_name[UPSCALERS];   /* "off", "dlss-quality", ..., "fsr-quality", ... */
extern const char *const settings_raytracing_name[RAYTRACINGS]; /* "off", "on" */
extern const char *const settings_rayquality_name[RAYQUALITIES]; /* "low", "medium", "high" */
extern const char *const settings_graphics_name[GRAPHICS_KINDS]; /* "vulkan", "directx" */
extern const char *const settings_profile_name[PROFILES];     /* "default", "arcade", ... "custom" (settings.txt's) */
extern const char *const settings_profile_text[PROFILES];     /* "Default", "Original Arcade", ... "Custom" */
/* 1 when s has every setting profile p owns at p's value (CUSTOM: always) */
int settings_profile_matches(const settings *s, int p);
/* s takes profile p: what p owns is set, and s->profile is p (CUSTOM changes nothing else) */
void settings_profile_apply(settings *s, int p);
/* s->profile made true: left when the settings are still that profile's, else the first profile
 * whose they are, else CUSTOM */
void settings_profile_settle(settings *s);
extern const char *const settings_pacing_name[PACINGS];       /* "game", "screen", "off", "interpolate" (settings.txt's) */
extern const char *const settings_limiter_name[LIMITERS];     /* "auto", "off", "60", "90", "120", "144", "180", "240" (settings.txt's) */
extern const char *const settings_handover_name[HANDOVERS];   /* "auto", "screen", "internal" */
int settings_limiter_rate(int limiter);         /* the pictures a second a choice names (60 and up), 0 for Auto and Off */

/* The frame limiter and VRR as the game goes by them (docs/design.md section
 * 112): 0 a picture at every refresh of the screen; 1 one for each frame of
 * the game; 2 the same, with the screen taken to follow (VRR). limiter, vrr:
 * the two settings; fullscreen: the window is (VRR is a fullscreen window's);
 * hz: the rate the system reports for the screen, which is its top rate
 * where it is a VRR screen (0: not known). A screen whose rate less
 * SETTINGS_LIMIT_UNDER is under the game's 60 has no room under its top
 * rate: it paces the pictures itself, as with both off (0). across: the
 * picture is drawn on one GPU and shown by another (section 162): Auto is
 * one picture for each frame then, as a picture shown again crosses again */
int settings_limit(int limiter, int vrr, int fullscreen, float hz, int across);

/* the Picture setting's name in settings.txt ("4:3", "16:10", "16:9",
 * "21:9", "stretch"), and the width the game's screen is drawn at for it,
 * 480 lines tall: 640 for 4:3 and stretch; 768, 854 and 1146 for the wide
 * screens (21:9's is a 3440 x 1440 screen's shape) */
const char *settings_picture_name(int picture);
int settings_picture_width(int picture);

/* The Window size setting (docs/design.md sections 40 and 43): the window's
 * height in pixels, its width the picture's screen shape (16:9 at 1080 is
 * 1920 x 1080; stretch is 4:3; 21:9 is the ultrawide screens' own widths at
 * their heights). The listed heights, smallest first: the GPU renderer's
 * four (480 to 1920, a pixel for each of its pixels) and the heights of the
 * usual 4:3, 16:10, 16:9 and 21:9 screens, from 1024 x 576 to 5120 x 2160 */
#define WINDOW_SIZES 16
extern const int settings_window_heights[WINDOW_SIZES];
/* the game's window is never smaller than this in window units, so its
 * menu fits (menu.h): in pixels, times the screen's pixel density (1280 x
 * 800 on a Wayland screen at 200%) */
#define WINDOW_MIN_UNITS_W 640
#define WINDOW_MIN_UNITS_H 400
/* the room for the window's picture: the screen's usable area less the
 * window's frame, in pixels (0 x 0: not known), and the pixel density */
typedef struct window_room {
    int w, h;
    float density;
} window_room;
/* the width for a height at the picture's shape (even) */
int settings_window_width(int picture, int height);
/* 1: a height's window fits the room and is no smaller than the smallest
 * window */
int settings_window_fits(int picture, int height, const window_room *room);
/* the window's size in pixels for s in that room: the setting's height,
 * or Auto's (the largest listed one that fits in nine tenths of the room;
 * 720 when the room is not known), made smaller at the same shape when it
 * is larger than the room, and larger when it is smaller than the
 * smallest window */
void settings_window_size(const settings *s, const window_room *room, int *w, int *h);

/* a binding as text: "Up, W" (empty: "-") */
void settings_binding_text(const binding *b, char *out, size_t n);

/* adds name to b (at the end; the oldest goes when it is full); a name it
 * has already is left where it is */
void settings_binding_add(binding *b, const char *name);

#endif
