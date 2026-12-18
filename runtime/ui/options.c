/* The player's settings as rows: see options.h. */
#include "options.h"

/* a no-break space (U+00A0): the wrap keeps "1920 x 1080" on one line */
#define NB "\xc2\xa0"

/* Ray tracing's text, around the sentence about DirectX 12 that is said only where DirectX 12 is
 * offered (options_directx). No longer than this: the launcher's box holds nine lines over the two
 * of "The Software renderer does not use it." (docs/design.md section 107: with eleven, that note
 * ran out of the box). */
#define RT_ABOUT_1 "Off: the game's own light. On: the graphics chip traces rays: soft shadows under " \
                   "the fighters, shade from what is near, reflections in glass. "
#define RT_ABOUT_2 "It needs a fast chip with ray tracing; the log says if it could not start. Replaces " \
                   "ambient occlusion."
/* Renderer's text where the game can draw through DirectX 12 too (docs/design.md section 103). No longer
 * than the other one: the launcher's panel holds eight lines of it over a note of three. (That a change
 * between Vulkan and DirectX 12 waits for the next start is the menu's own mark and note, when it is made.) */
static const char renderer_about_directx[] =
    "GPU (Vulkan) draws the game with the graphics chip at the internal resolution below. GPU (DirectX 12) is "
    "the same picture through DirectX: try it if Vulkan freezes or fails. Software draws on the processor at "
    "the cabinet's 640 x 480, also when no GPU can draw.";

const option_info options[OPT_COUNT] = {
    [OPT_CREDITS] = { "Credits",
                      "Free play: Start begins a game. Arcade coins: a credit for each coin (the Coin key or "
                      "button), as on the cabinet.", 0 },
    [OPT_CARDS] = { "Card units",
                    "The cabinet's two VF.NET card readers: a card keeps its player's ring name, rank, "
                    "record and items, and holds the player to its character. Player 1 card and Player 2 card "
                    "choose whose card is in each.", 1 },
    [OPT_CARD1] = { "Player 1 card",
                    "None (the default): player 1 picks any character. With a card in, the select screen holds "
                    "the player to the card's character, as a cabinet does. A card is one in the game's "
                    "user/cards folder (the launcher's Settings, Cards tab makes them; Edit changes one), or a "
                    "new one (p1) the game makes at the player's first game. Choosing player 2's card swaps the "
                    "two cards. They change as the menu closes; a card in use in a game leaves once the game has "
                    "written it.", 0 },
    [OPT_CARD2] = { "Player 2 card",
                    "None (the default): player 2 picks any character. With a card in, the select screen holds "
                    "the player to the card's character, as a cabinet does. A card is one in the game's "
                    "user/cards folder (the launcher's Settings, Cards tab makes them; Edit changes one), or a "
                    "new one (p2) the game makes at the player's first game. Choosing player 1's card swaps the "
                    "two cards. They change as the menu closes; a card in use in a game leaves once the game has "
                    "written it.", 0 },
    [OPT_FULLSCREEN] = { "Fullscreen",
                         "Borderless window covers the screen and leaves its resolution and refresh rate "
                         "alone. Exclusive sets the screen to Screen mode while the game is fullscreen. "
                         "Auto is Borderless window on the Steam Deck and in Big Picture, a window "
                         "elsewhere. F11 or Alt+Enter switches in the game. The launcher is never "
                         "Exclusive, so a mode that fails can be set back there.", 0 },
    [OPT_SCREENMODE] = { "Screen mode",
                         "For Fullscreen Exclusive: the resolution and refresh rate the game sets the "
                         "screen to, from the display's own list. Auto is the desktop's. The game shows "
                         "60 frames a second, which a mode at 60 or 120" NB "Hz shows evenly. On Linux "
                         "with Wayland the screen keeps its mode, and the picture is scaled to "
                         "it.", 0 },
    [OPT_WINDOW] = { "Window size",
                     "The game's window, at the picture's shape, in the usual screens' sizes (1366" NB "x" NB "768, "
                     "1920" NB "x" NB "1080, 2560" NB "x" NB "1080 at 21:9 and so on), smallest first. "
                     "Maximized, the default, fills the screen's free room. "
                     "Auto is the largest size that leaves a tenth of the screen free; only the sizes that fit "
                     "the screen are offered. Fullscreen "
                     "fills the screen whatever this is, and the window has this size outside it. Dragging "
                     "the window's edges still resizes it.", 0 },
    [OPT_DISPLAY] = { "Display",
                      "The display the game opens on, in a window or fullscreen. Auto leaves it to the system "
                      "(the main display, as a rule). One not connected is passed over (Auto) until it is back. "
                      "A Linux desktop with Wayland places windows itself: there only fullscreen goes to the "
                      "display chosen.", 0 },
    /* (the row was "Picture" to 0.5.31; the maintainer: players change it right after a profile) */
    [OPT_PICTURE] = { "Aspect ratio",
                      "4:3 is the cabinet's screen, with bars at the sides of a wide one. 16:10 (the Steam "
                      "Deck's, its default there), 16:9 and 21:9 are wide: the cabinet's screen in the middle, "
                      "nothing stretched, and the camera's view goes on at the sides (the writing and the 2D "
                      "screens stay 4:3). Stretch fills the screen with the 4:3 picture.", 0 },
    [OPT_FILTER] = { "Scaling",
                     "How the picture is scaled to the screen: Sharp keeps its pixels square, Smooth blends "
                     "them.", 0 },
    [OPT_RENDERER] = { "Renderer",
                       "GPU draws the game with Vulkan at the internal resolution below. Software draws it on "
                       "the processor at the cabinet's 640 x 480 (wider with a wide picture). The launcher's "
                       "window follows it too. When no GPU can draw, Software is used. A change applies at "
                       "once.", 0 },
    [OPT_GPU] = { "GPU",
                  "The graphics card the game and the launcher draw on. Auto takes the first in this list that "
                  "works. One chosen that is missing or cannot draw gives way to the first that works; when "
                  "none works, Software is used.", 0 },
    /* eight lines in the launcher's panel, for the note under it (docs/design.md section 107) */
    [OPT_SCALE] = { "Internal resolution",
                    "The size the GPU renderer draws the game at, before it is scaled to the window: 1 to 4 "
                    "times the cabinet's 640 x 480 (854 x 480 at 16:9). Higher is sharper and needs a faster "
                    "GPU. Ray tracing's cost follows it most of all. A change applies at once.", 0 },
    [OPT_SOUND] = { "Sound",
                    "The sound processor and its effects. Off saves processor time, and the game is "
                    "silent.", 1 },
    [OPT_VOLUME] = { "Volume", "The game's volume.", 0 },
    /* the player's own music files (section 134) */
    [OPT_MUSICVOLUME] = { "Custom music volume",
                         "How loud your own music files play: the ones in the user folder's music folder, "
                         "named stage1 to stage24, playerselect, nameentry, ending or attract (.wav, .ogg "
                         "or .mp3). The game's own tunes are not changed by it. Volume applies on top.", 0 },
    [OPT_NETWORK] = { "Network",
                      "The game's own network setting (its test menu's Game Assignments). Off, it skips "
                      "its network check as it starts. There is no network service yet: On only waits at "
                      "the start and reports a time-out.", 1 },
    [OPT_REGION] = { "Region",
                     "The board's region, as the cabinet's BIOS gives it. Japan shows a warning screen as "
                     "the game starts and win streaks in Japanese. The others skip the warning and show "
                     "win streaks in English, and USA adds a rating screen to the attract loop. The "
                     "game's text is the same in every region: see Language.", 1 },
    [OPT_LANGUAGE] = { "Language",
                       "The game's own text is Japanese. English puts this project's translation in place of "
                       "the card and network messages and the quest and challenge goals; the rest is as the "
                       "game has it. Not in a two-PC game.", 0 },
    [OPT_LATENCY] = { "Latency optimization",
                      "For two PCs over a slow connection. On, this PC doesn't wait for the other player's late "
                      "controls: it guesses them, and puts a wrong guess right at once, unseen (rollback). Off, "
                      "the game waits for them. Auto turns it on when the connection needs it. Each PC chooses "
                      "for itself. A Steam Deck may not be fast enough for it: if the game slows down there, "
                      "choose Off on the Deck.", 0 },
    [OPT_PACING] = { "Frame pacing",
                     "How the game's 60 frames a second meet the screen's refresh. Game clock: the game keeps "
                     "its own time. + interpolation: use it on a high refresh rate screen (90 Hz and up): pictures are "
                     "drawn between the frames, for smoother motion and some more delay; it rests while under 30 of the "
                     "game's frames a second are shown. Screen refresh: the game follows "
                     "a screen at 60 Hz or a multiple of it. Off: as before 0.5.12. A two-PC game uses the "
                     "host's choice.", 0 },
    [OPT_LIMITER] = { "Frame limiter",
                      "How many pictures a second the game hands to the screen. Off: one at every refresh "
                      "(each frame twice at 120 Hz). 60: one for each frame of the game: less work, and "
                      "evener where pictures reach the screen slowly. Auto: Off; 60 with VRR in use, or "
                      "where another graphics card drives the screen. 90 to 240: with interpolation, that "
                      "many a second on a faster screen; else as 60.", 0 },
    /* nine lines in the launcher's panel at most, for the note under it (section 178: why it rests) */
    [OPT_VRR] = { "VRR",
                  "For a screen using VRR: the screen updates at the rate the game sends pictures. Frame "
                  "limiter sets that rate: Auto or 60 is the game's own 60 a second; choose 90 or more in "
                  "the frame limiter setting if using interpolation (Auto then sends a picture at every "
                  "refresh, and VRR does nothing). Only turn this on if your system and screen support VRR: "
                  "the game cannot check. Fullscreen only. On a screen under 63 Hz it is not used.", 0 },
    [OPT_HDR] = { "HDR",
                  "For an HDR screen with HDR turned on in the system. The game's window becomes an HDR one, "
                  "and the picture is shown with full white at the brightness Paper white sets. "
                  "HDR highlights then shows the light the game adds over white brighter than white. Where the system "
                  "offers no HDR window, the game goes on as without it.", 0 },
    [OPT_HIGHLIGHTS] = { "HDR highlights",
                         "With HDR on: where the game itself adds more light than full white (a highlight on a "
                         "lit surface, sparks, glows), that light is shown brighter than white, up to what the "
                         "screen can do. Everything else stays at Paper white. Off: the same picture as without "
                         "HDR.", 0 },
    [OPT_BOOST] = { "HDR boost",
                    "With HDR highlights on: the bright parts of the picture (a sky, lamps, a sunlit floor) are "
                    "shown brighter than white, full white at so many times Paper white. The dark and the middle "
                    "of the picture stay as they are. The rows below say which parts of the picture take it.", 0 },
    [OPT_BOOST_STAGE] = { "Boost the stage", "HDR boost for the stage: its floor, its scenery and its sky.", 0 },
    [OPT_BOOST_FIGHTERS] = { "Boost the fighters", "HDR boost for the fighters. Skin and clothes can look chalky with it.", 0 },
    [OPT_BOOST_DISPLAY] = { "Boost the display", "HDR boost for the life bars, the clock and the game's other texts and pictures.", 0 },
    [OPT_BOOST_MENU] = { "Boost the menu", "HDR boost for the game's menu.", 0 },
    [OPT_PAPERWHITE] = { "Paper white",
                         "How bright full white is with HDR on, in nits. 200 is a common desktop level; "
                         "match what your system uses for SDR content, then set it to taste. Higher is "
                         "brighter overall, not more contrast.", 0 },
    [OPT_SKIP] = { "Frame skip",
                   "Off: every picture is drawn, 60 a second. Every other frame: the game keeps its full speed "
                   "and its timing, and every second picture is drawn, 30 a second. Try it if the game runs in "
                   "slow motion on a PC with a slow processor, after Lighting: GPU. In a two-PC game each PC "
                   "chooses for itself.", 0 },
    /* section 132 */
    [OPT_DETAIL] = { "Background detail",
                     "Full: everything the cabinet draws. Low: without a stage's audience and its falling "
                     "leaves, and with flat water, which takes work off a slow processor on the stages "
                     "that have them. The fight itself is the same. Try it before Frame skip. In a two-PC game both "
                     "PCs draw Full.", 0 },
    [OPT_STATS] = { "Frame rate display",
                    "At the window's bottom left while the game runs: the pictures shown a second (more "
                    "than 60 with interpolation) and the time between them, then the game's own frames "
                    "a second and time a frame, the ray tracing's, and the slowest of the last 120 "
                    "pictures. Numbers and graph adds a bar for each: the line is the time a picture "
                    "should take; a slow one is marked.", 0 },
    /* nine lines in the launcher's panel at most, for the Software renderer's note under it (section 107) */
    [OPT_OCCLUSION] = { "Ambient occlusion",
                        "Off: the picture as the cabinet draws it. SSAO: corners, folds and the places where things "
                        "meet (a foot on the floor) are a little darker, which gives the picture more depth. It "
                        "needs a little more of the graphics chip. The scores and bars are not touched. A change "
                        "applies at once.", 0 },
    /* section 122. (NVIDIA and DLSS are NVIDIA Corporation's names: said as plain words, no mark of theirs) */
    /* nine lines in the launcher's panel */
    [OPT_UPSCALER] = { "Upscaler",
#ifdef _WIN32
                       "Off: the picture is drawn at the size it is shown at. DLSS, FSR: the 3D scene is drawn "
                       "smaller (Quality two thirds, Performance half) and brought up by NVIDIA's DLSS (an RTX "
                       "chip) or AMD's FSR (any chip); scores and bars stay sharp. Each needs its "
                       "maker's files, which the launcher fetches.", 0 },
#else
                       "Off: the picture is drawn at the size it is shown at. DLSS: the 3D scene is drawn smaller "
                       "(Quality two thirds, Performance half) and brought up by NVIDIA's DLSS Super Resolution; "
                       "scores and bars stay sharp. It needs an NVIDIA RTX graphics chip and a file of NVIDIA's "
                       "that the launcher fetches when you ask.", 0 },
#endif
    /* option_about has this text with DirectX 12's sentence where that is offered */
    [OPT_RAYTRACING] = { "Ray tracing", RT_ABOUT_1 RT_ABOUT_2, 0 },
    /* eight lines in the launcher's panel, for the note under it (docs/design.md section 107) */
    [OPT_RAYQUALITY] = { "Ray tracing quality",
                         "High traces every pixel of the internal resolution. Medium: a quarter of them (half "
                         "each way), filled in: much less work, shadows a little softer. Low: that with fewer "
                         "rays. Internal resolution counts as much: each step down is far less to trace.", 0 },
    [OPT_LIGHTING] = { "Lighting",
                       "Which chip works out the lights with the GPU renderer. GPU: the graphics chip, which "
                       "takes that work off the processor. CPU: the processor, as before 0.5.24: choose it "
                       "if the picture looks wrong with GPU. The picture is the same. The software renderer "
                       "always uses the processor.", 0 },
    /* eight lines in the launcher's panel at most: the note under it says what the profile sets */
    [OPT_PROFILE] = { "Profile",
                      "Several of the settings below in one step. Default is the game as installed. Potato "
                      "Mode is the least work, for a slow PC; Super Spud also draws every other frame. The RT "
                      "ones turn ray tracing on. Change a setting by hand and this says Custom.", 0 },
    /* the Graphics tab's three to read (docs/design.md section 162) */
    [OPT_GFX_DRAWS] = { "Draws the game",
                        "The graphics card the game is drawn on. GPU, below, chooses it.", 0 },
    [OPT_GFX_SHOWS] = { "Drives the screen",
                        "The graphics card the screen is plugged into, as the system says. Where it is not the "
                        "one that draws, every picture crosses from one card to the other on its way to the "
                        "screen, and that takes the drawing card's time: the more, the larger the screen and "
                        "the more pictures a second.", 0 },
    [OPT_GFX_ADVICE] = { "Recommended",
                         "For these cards and this screen, with the settings as they are now. It "
                         "changes nothing by itself.", 0 },
    /* section 163 */
    [OPT_HANDOVER] = { "Picture handed over",
                       "What a borderless fullscreen hands to the screen. The screen's size: the game scales "
                       "its picture itself. The internal size: the screen mode nearest the internal "
                       "resolution, which the system scales on the card that drives the screen. Auto: that "
                       "where the two cards differ.", 0 },
    [OPT_PIPELINE] = { "Pipeline",
                       "Opens the page that says which graphics card draws the game and which drives the "
                       "screen, what is recommended for the two, and holds the settings that choose between "
                       "them: Renderer, GPU, Frame limiter and Picture handed over.", 0 },
    [OPT_PIPE_BACK] = { "Back to Graphics", "Returns to the Graphics tab.", 0 },
    [OPT_HDRPAGE] = { "HDR",
                      "For an HDR screen with HDR turned on in the system. Starts the game on its HDR page: a "
                      "fight on a stage of your choice with the HDR settings beside it, so you can set them by "
                      "eye on the screen you play on. Back there returns here.", 0 },
};

static int wrap(int v, int d, int n)
{
    return ((v + d) % n + n) % n;
}

static int directx_offered;

void options_directx(int offered)
{
    directx_offered = offered;
}

const char *option_about(int o)
{
    if (o == OPT_RENDERER && directx_offered)
        return renderer_about_directx;
    return options[o].about;
}

static const char *const *card_names;
static int card_n;

void options_card_names(const char *const *names, int n)
{
    card_names = names;
    card_n = n;
}

/* 1: the card profile's file is in user/cards (the list the menu was given) */
static int card_is_file(const char *name)
{
    for (int i = 0; i < card_n; i++)
        if (!SDL_strcasecmp(card_names[i], name))
            return 1;
    return 0;
}

static int by_name(const void *a, const void *b)
{
    return SDL_strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

static window_room screen = { 0, 0, 1.0f };

void options_screen(const window_room *room)
{
    screen = *room;
}

static const char *const *gpu_names;
static const char *const *display_names;
static const char *const *mode_names;
static int gpu_n, display_n, mode_n;

void options_screen_modes(const char *const *names, int n)
{
    mode_names = names;
    mode_n = n;
}

/* section 171 */
static char up_card[160];
void options_upscaler_card(const char *name)
{
    SDL_strlcpy(up_card, name ? name : "", sizeof up_card);
}

/* DLSS on the card that draws: NVIDIA's RTX cards run it; a card not known is given the benefit */
static int dlss_here(void)
{
    return !up_card[0] || (SDL_strcasestr(up_card, "NVIDIA") && SDL_strstr(up_card, "RTX"));
}

static int up_offered(const settings *s, int u)
{
    if (u == UPSCALER_OFF)
        return 1;
    if (u >= UPSCALERS_HERE)
        return 0;
    (void)s;    /* (sections 173 and 174: both run with DirectX 12 too) */
    return !UPSCALER_IS_DLSS(u) || dlss_here();
}

/* any upscaler to choose here at all */
static int up_any(const settings *s)
{
    for (int u = UPSCALER_OFF + 1; u < UPSCALERS_HERE; u++)
        if (up_offered(s, u))
            return 1;
    return 0;
}

void options_gpu_names(const char *const *names, int n)
{
    gpu_names = names;
    gpu_n = n;
}

void options_display_names(const char *const *names, int n)
{
    display_names = names;
    display_n = n;
}

static options_gfx gfx = { NULL, NULL, 0, -1, 0, 0, 0, 0.0f, 0, NULL, 0, NULL };

void options_gfx_set(const options_gfx *g)
{
    gfx = *g;
}

/* 1: the picture crosses from one card to another; 0: it does not; -1: not known */
static int gfx_across(void)
{
    if (!gfx.known || !gfx.draws || !gfx.draws[0] || !gfx.shows || !gfx.shows[0])
        return -1;
    return SDL_strcasecmp(gfx.draws, gfx.shows) != 0;
}

static int name_in(const char *const *names, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (!SDL_strcasecmp(names[i], name))
            return i;
    return -1;
}

/* GPU or Display: Auto (""), then the names there now; a chosen one that
 * is not there now stays in the list after them while it is chosen */
static void name_change(char *v, size_t size, const char *const *names, int n, int d)
{
    int at = v[0] ? name_in(names, n, v) : -1, count = n + 1 + (v[0] && at < 0);
    int pos = !v[0] ? 0 : at >= 0 ? at + 1 : n + 1;
    pos = wrap(pos, d, count);
    if (pos == 0)
        v[0] = 0;
    else if (pos <= n)
        SDL_strlcpy(v, names[pos - 1], size);
}

/* the window's height in pixels for Window size value v (settings_window_size) */
static int window_height(const settings *s, int v)
{
    settings t = *s;
    int w, h;
    t.window = v;
    settings_window_size(&t, &screen, &w, &h);
    return h;
}

/* Window size (docs/design.md section 51): the listed heights that fit the
 * screen, smallest first, with Auto in the place of the size it gives (in
 * the place of the listed height of that size, which it stands for). Left
 * is always a smaller window and Right a larger one: the ends do not wrap.
 * Maximized is past the largest, at the right end.
 * A value not in the list (a hand edit, another screen's size, a listed
 * height that is Auto's size here) steps from the window it gives to the
 * next smaller or larger one, so no size shows twice. The value after Left
 * (d -1) or Right (+1): s->window itself at that end */
static int window_step(const settings *s, int d)
{
    int list[WINDOW_SIZES + 2], hs[WINDOW_SIZES + 2], n = 0, auto_h = window_height(s, WINDOW_AUTO), auto_in = 0;
    for (int i = 0; i < WINDOW_SIZES; i++) {
        int h = settings_window_heights[i];
        if (!settings_window_fits(s->picture, h, &screen))
            continue;
        if (!auto_in && h >= auto_h) {      /* Auto's place; a listed height of its size gives way to it */
            list[n] = WINDOW_AUTO, hs[n++] = auto_h, auto_in = 1;
            if (h == auto_h)
                continue;
        }
        list[n] = h, hs[n++] = h;
    }
    if (!auto_in)
        list[n] = WINDOW_AUTO, hs[n++] = auto_h;
    list[n] = WINDOW_MAXIMIZED, hs[n++] = 1 << 30;      /* past the largest: the whole of the screen's room */
    int at = -1;
    for (int i = 0; i < n; i++)
        if (list[i] == s->window)
            at = i;
    if (at >= 0)
        return at + d >= 0 && at + d < n ? list[at + d] : s->window;
    int now = window_height(s, s->window);
    if (d > 0) {
        for (int i = 0; i < n; i++)
            if (hs[i] > now)
                return list[i];
    } else {
        for (int i = n - 1; i >= 0; i--)
            if (hs[i] < now)
                return list[i];
    }
    return s->window;
}

#define CARD_CHOICES 72

/* Player 1 card or Player 2 card: None, then by name every card in
 * user/cards, the players' cards the game has not made yet, and the
 * player's own new card (p1, p2) while no file has that name. Choosing the
 * other player's card swaps the two: that player gets this one's */
static void card_change(settings *s, int side, int d)
{
    const char *names[CARD_CHOICES], *list[CARD_CHOICES + 1];
    const char *more[3] = { s->card[side], s->card[!side], settings_card_default[side] };
    int n = 0;
    for (int i = 0; i < card_n && n < CARD_CHOICES - 3; i++)
        names[n++] = card_names[i];
    for (int k = 0; k < 3; k++) {
        int listed = !more[k][0];
        for (int i = 0; i < n && !listed; i++)
            listed = !SDL_strcasecmp(names[i], more[k]);
        if (!listed)
            names[n++] = more[k];
    }
    SDL_qsort(names, (size_t)n, sizeof names[0], by_name);
    int at = 0;
    list[0] = "";
    for (int i = 0; i < n; i++) {
        list[i + 1] = names[i];
        if (s->card[side][0] && !SDL_strcasecmp(names[i], s->card[side]))
            at = i + 1;
    }
    char next[CARD_NAME_MAX], old[CARD_NAME_MAX];   /* list points into s */
    SDL_strlcpy(next, list[wrap(at, d, n + 1)], sizeof next);
    SDL_strlcpy(old, s->card[side], sizeof old);
    if (next[0] && !SDL_strcasecmp(next, s->card[!side]))
        SDL_strlcpy(s->card[!side], old, sizeof s->card[!side]);
    SDL_strlcpy(s->card[side], next, sizeof s->card[side]);
}

/* the profile s's settings are (settings_profile_settle, on a copy) */
static int profile_of(const settings *s)
{
    static settings t;
    t = *s;
    settings_profile_settle(&t);
    return t.profile;
}

/* the game is, or will be, in a window (options_gfx's full_now) */
static int in_window(const settings *s)
{
    return gfx.full_now ? !gfx.full_now() : !settings_fullscreen_wanted(s);
}

const char *option_rests(const settings *s, int o)
{
    static const char soft[] = "The Software renderer does not use it.";
    int gpu = s->renderer == RENDERER_GPU;
    switch (o) {
    case OPT_SCALE:
    case OPT_LIGHTING:
    case OPT_UPSCALER:
    case OPT_OCCLUSION:     /* (not by Ray tracing: a card that cannot trace still draws it. option_note says) */
    case OPT_RAYTRACING:
        return gpu ? NULL : soft;
    case OPT_RAYQUALITY:
        return !gpu ? soft : s->raytracing == RAYTRACING_OFF ? "Ray tracing is off: turn it on to choose its quality." : NULL;
    case OPT_GPU:           /* (with DirectX 12 too: section 180) */
        return gpu ? NULL : soft;
    case OPT_SCREENMODE:
        return s->fullscreen == FULLSCREEN_EXCLUSIVE ? NULL : "Only Fullscreen Exclusive uses it.";
    case OPT_VOLUME:
    case OPT_MUSICVOLUME:
        return s->sound ? NULL : "Sound is off: turn it on to set the volume.";
    case OPT_VRR:
        return in_window(s) ? "Fullscreen only: a window does not use it." : NULL;
    case OPT_HDR:
    case OPT_HDRPAGE:
        return gpu ? NULL : soft;
    case OPT_PAPERWHITE:
        return !gpu ? soft : s->hdr ? NULL : "HDR is off: turn it on to set its paper white.";
    case OPT_HIGHLIGHTS:
        return !gpu ? soft : !s->hdr ? "HDR is off: turn it on to use its highlights." : NULL;
    case OPT_BOOST:
        return !gpu ? soft : !s->hdr ? "HDR is off: turn it on to use its boost."
               : !s->highlights ? "HDR highlights is off: turn it on to use the boost." : NULL;
    case OPT_BOOST_STAGE:
    case OPT_BOOST_FIGHTERS:
    case OPT_BOOST_DISPLAY:
    case OPT_BOOST_MENU:
        return !gpu ? soft : !s->hdr ? "HDR is off: turn it on to use its boost."
               : !s->highlights ? "HDR highlights is off: turn it on to use the boost."
               : s->boost <= SETTINGS_BOOST_MIN ? "HDR boost is off." : NULL;
    case OPT_HANDOVER:
        return !gfx.handover_can ? "Not used here: only the Linux game on Wayland can do it."
               : !gpu ? soft
               : s->fullscreen == FULLSCREEN_EXCLUSIVE ? "Not used: Fullscreen Exclusive hands over its Screen mode."
               : in_window(s) ? "Borderless fullscreen only: a window does not use it."
               : NULL;
    }
    return NULL;
}

void option_row(const settings *s, int o, ui_row *row, char *buf, size_t n)
{
    static const char *const fs[] = { "Auto", "Off", "Borderless window", "Exclusive" };
    SDL_zerop(row);
    row->label = options[o].label;
    row->kind = UI_ROW_CHOICE;
    row->value = buf;
    buf[0] = 0;
    switch (o) {
    case OPT_CREDITS: SDL_strlcpy(buf, s->coins == COINS_ARCADE ? "Arcade coins" : "Free play", n); break;
    case OPT_CARDS: row->kind = UI_ROW_TOGGLE; row->on = s->cards; break;
    case OPT_NETWORK: row->kind = UI_ROW_TOGGLE; row->on = s->network; break;
    case OPT_REGION: SDL_strlcpy(buf, settings_region_text[s->region], n); break;
    case OPT_LANGUAGE: SDL_strlcpy(buf, s->english ? "English" : "Japanese", n); break;
    case OPT_LATENCY: {
        static const char *const lt[LATENCIES] = { "Auto", "On", "Off" };
        SDL_strlcpy(buf, lt[s->latency], n);
        break;
    }
    case OPT_PACING: {
        static const char *const pt[PACINGS] = { "Game clock", "Screen refresh", "Off", "Game clock + interpolation" };
        SDL_strlcpy(buf, pt[s->pacing], n);
        break;
    }
    case OPT_LIMITER: {
        static const char *const lm[LIMITERS] = { "Auto", "Off", "60", "90", "120", "144", "180", "240" };
        SDL_strlcpy(buf, lm[s->limiter], n);
        break;
    }
    case OPT_VRR: row->kind = UI_ROW_TOGGLE; row->on = s->vrr; break;
    case OPT_HDR: row->kind = UI_ROW_TOGGLE; row->on = s->hdr; break;
    case OPT_HIGHLIGHTS: row->kind = UI_ROW_TOGGLE; row->on = s->highlights; break;
    case OPT_PAPERWHITE: SDL_snprintf(buf, n, "%d nits", s->paper_white); break;
    case OPT_BOOST:
        if (s->boost <= SETTINGS_BOOST_MIN)
            SDL_strlcpy(buf, "Off", n);
        else
            SDL_snprintf(buf, n, "%d.%dx", s->boost / 10, s->boost % 10);
        break;
    case OPT_BOOST_STAGE: row->kind = UI_ROW_TOGGLE; row->on = s->boost_stage; break;
    case OPT_BOOST_FIGHTERS: row->kind = UI_ROW_TOGGLE; row->on = s->boost_fighters; break;
    case OPT_BOOST_DISPLAY: row->kind = UI_ROW_TOGGLE; row->on = s->boost_display; break;
    case OPT_BOOST_MENU: row->kind = UI_ROW_TOGGLE; row->on = s->boost_menu; break;
    case OPT_LIGHTING: {
        static const char *const lt[LIGHTINGS] = { "CPU", "GPU" };
        SDL_strlcpy(buf, lt[s->lighting], n);
        break;
    }
    case OPT_STATS: {
        static const char *const st[STATS] = { "Off", "Numbers", "Numbers and graph" };
        SDL_strlcpy(buf, st[s->stats], n);
        break;
    }
    case OPT_SKIP: {
        static const char *const sk[SKIPS] = { "Off", "Every other frame" };
        SDL_strlcpy(buf, sk[s->skip], n);
        break;
    }
    case OPT_DETAIL: {
        static const char *const dt[DETAILS] = { "Full", "Low" };
        SDL_strlcpy(buf, dt[s->detail], n);
        break;
    }
    case OPT_OCCLUSION: {
        static const char *const oc[OCCLUSIONS] = { "Off", "SSAO" };
        SDL_strlcpy(buf, oc[s->occlusion], n);
        break;
    }
    case OPT_UPSCALER: {
        static const char *const up[UPSCALERS] = { "Off", "DLSS Quality", "DLSS Balanced", "DLSS Performance",
                                                   "FSR Quality", "FSR Balanced", "FSR Performance" };
        /* section 171: one the drawing card cannot run is not shown (it stays saved) */
        SDL_strlcpy(buf, up[up_offered(s, s->upscaler) ? s->upscaler : UPSCALER_OFF], n);
        row->off = !up_any(s);      /* (nothing to choose from here; Software: option_rests) */
        break;
    }
    case OPT_RAYTRACING: {
        static const char *const rt[RAYTRACINGS] = { "Off", "On" };
        /* DirectX 12 where it is not offered: the game draws without (the hosts set it to off on reading) */
        SDL_strlcpy(buf, rt[s->raytracing], n);
        break;
    }
    case OPT_RAYQUALITY: {
        static const char *const rq[RAYQUALITIES] = { "Low", "Medium", "High" };
        SDL_strlcpy(buf, rq[s->rayquality], n);
        break;
    }
    case OPT_CARD1:
    case OPT_CARD2: {
        const char *name = s->card[o - OPT_CARD1];
        if (!name[0])
            SDL_strlcpy(buf, "None", n);
        else
            SDL_snprintf(buf, n, card_is_file(name) ? "%s" : "%s (new)", name);
        break;
    }
    case OPT_FULLSCREEN: SDL_strlcpy(buf, fs[s->fullscreen + 1], n); break;
    case OPT_SCREENMODE: {
        int w, h;
        const char *at = SDL_strchr(s->screenmode, '@');
        if (!s->screenmode[0] || !at || !settings_screenmode_parse(s->screenmode, &w, &h, NULL))
            SDL_strlcpy(buf, "Auto", n);
        else        /* one the display does not list: its nearest is taken, and the row says so */
            SDL_snprintf(buf, n, "%d x %d, %s Hz%s", w, h, at + 1,
                         !mode_n || name_in(mode_names, mode_n, s->screenmode) >= 0 ? "" : " (nearest)");
        break;
    }
    case OPT_WINDOW: {
        int w, h;
        settings_window_size(s, &screen, &w, &h);
        if (s->window == WINDOW_MAXIMIZED)
            SDL_strlcpy(buf, "Maximized", n);
        else if (s->window != WINDOW_AUTO)
            SDL_snprintf(buf, n, "%d x %d", w, h);
        else if (screen.w > 0 && screen.h > 0)
            SDL_snprintf(buf, n, "Auto (%d x %d)", w, h);
        else
            SDL_strlcpy(buf, "Auto", n);
        row->ends = (window_step(s, -1) == s->window ? UI_END_LEFT : 0) |
                    (window_step(s, 1) == s->window ? UI_END_RIGHT : 0);
        break;
    }
    case OPT_PICTURE: {
        static const char *const pic[PICTURES] = { "4:3", "16:10 wide", "16:9 wide", "21:9 ultrawide", "Stretch" };
        SDL_strlcpy(buf, pic[s->picture], n);
        break;
    }
    case OPT_FILTER: SDL_strlcpy(buf, s->filter == FILTER_SHARP ? "Sharp" : "Smooth", n); break;
    case OPT_RENDERER:
        SDL_strlcpy(buf, s->renderer != RENDERER_GPU ? "Software"
                         : directx_offered && s->graphics == GRAPHICS_DIRECTX ? "GPU (DirectX 12)" : "GPU (Vulkan)", n);
        break;
    case OPT_SCALE:
        SDL_snprintf(buf, n, "%d x %d", settings_picture_width(s->picture) * s->scale, 480 * s->scale);
        break;
    case OPT_GFX_DRAWS:
        row->kind = UI_ROW_TEXT;
        row->strong = 1;
        SDL_strlcpy(buf, s->renderer != RENDERER_GPU ? "The processor (Software)"
                         : gfx.draws && gfx.draws[0] ? gfx.draws
                         : gfx.by_system ? "Chosen when the game starts" : "Not known", n);
        break;
    case OPT_GFX_SHOWS:
        row->kind = UI_ROW_TEXT;
        row->strong = 1;
        SDL_strlcpy(buf, gfx.known && gfx.shows && gfx.shows[0] ? gfx.shows : "Not known", n);
        break;
    case OPT_GFX_ADVICE:
        row->kind = UI_ROW_TEXT;
        row->strong = 1;
        SDL_strlcpy(buf, s->renderer != RENDERER_GPU ? "Nothing to change" : gfx_across() < 0 ? "Cannot tell here"
                         : gfx_across() ? "Pictures cross between cards" : "Nothing to change", n);
        break;
    case OPT_PIPELINE:
    case OPT_PIPE_BACK:
    case OPT_HDRPAGE:
        row->kind = UI_ROW_ACTION;
        break;
    case OPT_HANDOVER: {
        static const char *const ho[HANDOVERS] = { "Auto", "The screen's size", "The internal size" };
        SDL_strlcpy(buf, ho[s->handover], n);
        break;
    }
    case OPT_GPU:
        if (!s->gpu[0])
            SDL_strlcpy(buf, "Auto", n);    /* which GPU that is: option_note */
        else
            SDL_snprintf(buf, n, name_in(gpu_names, gpu_n, s->gpu) >= 0 ? "%s" : "Not connected: %s", s->gpu);
        break;
    case OPT_DISPLAY:
        if (!s->display[0])
            SDL_strlcpy(buf, "Auto", n);
        else
            SDL_snprintf(buf, n, name_in(display_names, display_n, s->display) >= 0 ? "%s" : "%s (not connected)",
                         s->display);
        break;
    case OPT_SOUND: row->kind = UI_ROW_TOGGLE; row->on = s->sound; break;
    case OPT_VOLUME:
        row->kind = UI_ROW_SLIDER;
        row->level = s->volume;
        break;
    case OPT_MUSICVOLUME:
        row->kind = UI_ROW_SLIDER;
        row->level = s->music_volume;
        break;
    case OPT_PROFILE: SDL_strlcpy(buf, settings_profile_text[profile_of(s)], n); break;
    }
    if (option_rests(s, o))     /* section 178 */
        row->off = 1;
}

/* ray tracing as the game will take it: on with the GPU renderer, and not DirectX 12's where that
 * is not offered */
/* What graphics chip a profile suits, after its note (docs/design.md section 161: measured on a fast integrated
 * chip and on a fast discrete card; the Steam Deck is an estimate from the first) */
static const char *const profile_suits[PROFILES] = {
    [PROFILE_DEFAULT] = " Light work for integrated graphics.",
    [PROFILE_ARCADE] = "",
    [PROFILE_POTATO] = "",
    [PROFILE_SPUD] = "",
    [PROFILE_RT_PERFORMANCE] = " Suits fast integrated graphics.",
    [PROFILE_RT_QUALITY] = " Suits a discrete graphics card.",
    [PROFILE_RT_ULTRA] = " Suits a fast discrete graphics card.",
    [PROFILE_DECK] = " The Steam Deck's screen shape.",
    [PROFILE_CUSTOM] = "",
};

static int tracing(const settings *s)
{
    return s->renderer == RENDERER_GPU && s->raytracing != RAYTRACING_OFF;
}

const char *option_note(const settings *s, int o, char *buf, size_t n)
{
    /* the size ray tracing traces: the internal resolution, or half of it each way below High */
    int div = s->rayquality == RAYQUALITY_HIGH ? 1 : 2;
    int tw = (settings_picture_width(s->picture) * s->scale + div - 1) / div, th = (480 * s->scale + div - 1) / div;
    if (o == OPT_UPSCALER && s->renderer == RENDERER_GPU && (!up_any(s) || !up_offered(s, s->upscaler))) {
        /* section 171: why the row is not what was saved */
        static const char *const kept[UPSCALERS] = { "", "DLSS Quality", "DLSS Balanced", "DLSS Performance",
                                                     "FSR Quality", "FSR Balanced", "FSR Performance" };
        if (s->upscaler == UPSCALER_OFF)
            SDL_strlcpy(buf, "DLSS needs an NVIDIA RTX card.", n);
        else if (UPSCALER_IS_DLSS(s->upscaler) && s->upscaler < UPSCALERS_HERE)
            SDL_snprintf(buf, n, "DLSS needs an NVIDIA RTX card. %s stays saved.", kept[s->upscaler]);
        else
            SDL_snprintf(buf, n, "%s is not this game's to run.", kept[s->upscaler]);
        return buf;
    }
    if (o == OPT_OCCLUSION) {
        /* section 178 (gpu_render.c: the occlusion out of the depth buffer is left out of a traced frame) */
        if (!tracing(s) || s->occlusion == OCCLUSION_OFF)
            return NULL;
        SDL_strlcpy(buf, "Not used while ray tracing draws: its rays bring their own. A card that cannot trace "
                    "still uses it.", n);
        return buf;
    }
    if (o == OPT_GFX_DRAWS) {
        if (s->renderer != RENDERER_GPU)
            return NULL;
        if (!gfx.draws || !gfx.draws[0]) {
            /* section 168: never without its reason */
            SDL_strlcpy(buf, gfx.by_system ? "With DirectX 12 the system chooses the card when the game starts. This "
                                             "launcher is a Linux program and cannot ask it beforehand: the game's own "
                                             "menu names the card."
                                           : "Vulkan lists no graphics card here.", n);
            return buf;
        }
        SDL_snprintf(buf, n, "%s%s%s", gfx.draws, gfx.external == 1 ? ": an external card (Thunderbolt or USB4)."
                     : gfx.external == 0 ? ": inside this PC." : ".",
                     !gfx.by_system ? ""
                     : s->gpu[0] ? " With DirectX 12, Windows chose it (its high-performance card): DirectX 12 "
                                   "cannot be given the card that GPU, below, names."
                                 : " With DirectX 12 and GPU, below, on Auto, Windows chooses it (its "
                                   "high-performance card).");
        if (!gfx.by_system && s->gpu[0] && name_in(gpu_names, gpu_n, s->gpu) < 0 && SDL_strcasecmp(gfx.draws, s->gpu)) {
            size_t at = SDL_strlen(buf);
            SDL_snprintf(buf + at, n - at, " It draws in place of %s, which is not connected.", s->gpu);
        }
    } else if (o == OPT_GFX_SHOWS) {
        if (!gfx.known)
            SDL_strlcpy(buf, "The system does not say which card the screen is plugged into.", n);
        else if (!gfx.shows || !gfx.shows[0])
            SDL_strlcpy(buf, "Screens are plugged into more than one card, and which of them this one is could "
                        "not be told.", n);
        else if (gfx.w > 0 && gfx.hz > 0)
            SDL_snprintf(buf, n, "%s. The screen: %d x %d at %.0f Hz.", gfx.shows, gfx.w, gfx.h, (double)gfx.hz);
        else
            SDL_snprintf(buf, n, "%s.", gfx.shows);
    } else if (o == OPT_GFX_ADVICE) {
        int across = s->renderer == RENDERER_GPU ? gfx_across() : -1;
        if (across < 0) {       /* section 168: why there is nothing to advise */
            SDL_strlcpy(buf, s->renderer != RENDERER_GPU
                                 ? "The Software renderer draws on the processor: no card's picture is handed over."
                             : !gfx.draws || !gfx.draws[0]
                                 ? "Which card draws the game is not known here (Draws the game, above, says why)."
                                 : "Which card drives the screen is not known here (Drives the screen, above, says "
                                   "why).", n);
            return buf;
        }
        if (!across) {
            SDL_strlcpy(buf, "The card that draws the game drives the screen too: no picture crosses between "
                        "cards.", n);
            return buf;
        }
        /* what was measured (section 162): a picture at every refresh crosses twice as often as one a
         * frame; with ray tracing on a screen much larger than the picture drawn, the Linux game's
         * Exclusive hands over a smaller one */
        const char *pictures =
            !(gfx.hz >= 60.0f + SETTINGS_LIMIT_UNDER) ? ""
            : s->pacing == PACING_SMOOTH && settings_limiter_rate(s->limiter) != 60
                  ? " Interpolation sends one at every refresh: Frame pacing on Game clock halves "
                    "that."
            : s->limiter == LIMITER_OFF ? " Frame limiter on Off sends one at every refresh: 60 halves "
                                          "that."
            : s->limiter == LIMITER_AUTO && !gfx.auto_limit ? " Frame limiter on 60 hands each frame over once, "
                                                              "not at every refresh."
            : s->limiter == LIMITER_AUTO ? " Frame limiter on Auto hands each frame over once here."
            : "";
        int big = gfx.w * gfx.h > settings_picture_width(s->picture) * s->scale * 480 * s->scale;
        const char *size = !gfx.handover_can || !big || s->fullscreen == FULLSCREEN_EXCLUSIVE || s->fullscreen == FULLSCREEN_OFF ? ""
                           : s->handover == HANDOVER_SCREEN ? " Picture handed over on Auto sends a smaller picture across in "
                                                              "fullscreen."
                           : " In fullscreen a picture near the internal size is sent across (Picture handed over).";
        SDL_snprintf(buf, n, "Every picture crosses from one card to the other.%s%s", pictures, size);
    } else if (o == OPT_HANDOVER) {
        int w = 0, h = 0;
        if (option_rests(s, o))     /* (section 178: the hosts show that sentence) */
            return NULL;
        else if (gfx.handover_now && SDL_sscanf(gfx.handover_now, "%dx%d", &w, &h) == 2)
            SDL_snprintf(buf, n, "In use: %d x %d is handed over, and the system brings it up to the screen.", w, h);
        else if (s->handover == HANDOVER_AUTO && gfx_across() == 0)
            SDL_strlcpy(buf, "Auto: the screen's size (one card draws and shows).", n);
        else if (s->handover == HANDOVER_AUTO && gfx_across() < 0)
            SDL_strlcpy(buf, "Auto: the screen's size (which card drives the screen is not known).", n);
        else if (gfx.handover_now && s->handover != HANDOVER_SCREEN)
            SDL_strlcpy(buf, "Not in use now: in a window, or the screen has no smaller mode of its shape that "
                        "holds the internal resolution.", n);
        else if (s->handover == HANDOVER_AUTO)
            SDL_strlcpy(buf, "Auto: the internal size in fullscreen (the two cards differ).", n);
        else
            return NULL;
    } else if (o == OPT_GPU && s->gpu[0])
    {
        /* section 168: a chosen card that is not here, and what draws meanwhile */
        if (name_in(gpu_names, gpu_n, s->gpu) >= 0)
            SDL_snprintf(buf, n, "%s.", s->gpu);
        else if (gfx.draws && gfx.draws[0] && !gfx.by_system && SDL_strcasecmp(gfx.draws, s->gpu))
            SDL_snprintf(buf, n, "%s is not connected. Until it is, the game draws on %s.", s->gpu, gfx.draws);
        else
            SDL_snprintf(buf, n, "%s is not connected.", s->gpu);
    }
    else if (o == OPT_DISPLAY && s->display[0])
        SDL_snprintf(buf, n, name_in(display_names, display_n, s->display) >= 0 ? "%s." : "%s: not connected.",
                     s->display);
    else if (o == OPT_SCALE && tracing(s))
        SDL_snprintf(buf, n, "Ray tracing is on and traces %d x %d of this.", tw, th);
    else if (o == OPT_RAYQUALITY && tracing(s) && s->rayquality == RAYQUALITY_HIGH)       /* section 154 */
        SDL_snprintf(buf, n, "Traces %d x %d now. Needs a fast graphics chip: Medium if it stutters.", tw, th);
    else if (o == OPT_RAYQUALITY && tracing(s))
        SDL_snprintf(buf, n, "Traces %d x %d now. A lower Internal resolution traces less.", tw, th);
    else if (o == OPT_PROFILE) {
        if (profile_of(s) == PROFILE_CUSTOM)
            SDL_strlcpy(buf, "Your own settings: no profile's.", n);
        else if (tracing(s))
            SDL_snprintf(buf, n, "%d x %d, ray tracing %s%s.%s", settings_picture_width(s->picture) * s->scale, 480 * s->scale,
                         s->rayquality == RAYQUALITY_HIGH ? "High" : s->rayquality == RAYQUALITY_MEDIUM ? "Medium" : "Low",
                         s->skip == SKIP_HALF ? ", every other frame" : "", profile_suits[profile_of(s)]);
        else
            SDL_snprintf(buf, n, "%d x %d, %s%s.%s", settings_picture_width(s->picture) * s->scale, 480 * s->scale,
                         s->detail == DETAIL_LOW ? "low detail" : "no ray tracing",
                         s->skip == SKIP_HALF ? ", every other frame" : "", profile_suits[profile_of(s)]);
    } else
        return NULL;
    return buf;
}

/* Profile (docs/design.md section 107). The settings a profile may set, as the player had them
 * (own), and as the row's last step left them (left): one set of each for the program.
 *
 * A profile does not own everything: the picture's shape (but Original Arcade's, Steam Deck's and the
 * two potato ones'), the upscaler (but the two potato ones', which turn it off),
 * the ray tracing quality (but the RT ones'), and which tracer, Vulkan or DirectX 12. Those are
 * the player's own under every profile that leaves them alone: without that, a step through Steam
 * Deck left its 16:10 on every profile after it, and a step through Low spec (0.5.33's) turned a player's
 * DirectX 12 tracer into Vulkan. (Never DirectX of a profile's doing: only what the player's
 * settings said, and where this game has it.)
 *
 * The player's own are taken when the row is stepped from settings that are not as its last step
 * left them (the first time, from the file, after a change by hand): all of them when they are no
 * profile's (Custom then brings them back), else the four a hand has changed since. */
typedef struct {
    int have, renderer, lighting, scale, occlusion, raytracing, rayquality, skip, picture, detail, upscaler;
} profile_set;
static profile_set own, left;
static int own_custom;      /* own were no profile's: the row offers Custom */

static void set_take(profile_set *k, const settings *s)
{
    k->have = 1;
    k->renderer = s->renderer; k->lighting = s->lighting; k->scale = s->scale; k->occlusion = s->occlusion;
    k->raytracing = s->raytracing; k->rayquality = s->rayquality; k->skip = s->skip; k->picture = s->picture;
    k->detail = s->detail; k->upscaler = s->upscaler;
}

static int set_same(const profile_set *k, const settings *s)
{
    return k->renderer == s->renderer && k->lighting == s->lighting && k->scale == s->scale &&
           k->occlusion == s->occlusion && k->raytracing == s->raytracing && k->rayquality == s->rayquality &&
           k->skip == s->skip && k->picture == s->picture && k->detail == s->detail && k->upscaler == s->upscaler;
}

static void profile_change(settings *s, int d)
{
    settings_profile_settle(s);
    if (!left.have || (s->profile == PROFILE_CUSTOM && !set_same(&left, s))) {
        set_take(&own, s);
        own_custom |= s->profile == PROFILE_CUSTOM;
    } else if (!set_same(&left, s)) {       /* a profile's still, or another's: what a hand has changed of the four */
        if (s->picture != left.picture) own.picture = s->picture;
        if (s->upscaler != left.upscaler) own.upscaler = s->upscaler;
        if (s->rayquality != left.rayquality) own.rayquality = s->rayquality;
        if (s->raytracing != left.raytracing) own.raytracing = s->raytracing;
    }
    /* the profiles in their order, then Custom when there are settings of the player's own to go back to */
    int p = wrap(s->profile, d, own_custom ? PROFILES : PROFILE_CUSTOM);
    if (p == PROFILE_CUSTOM) {
        s->renderer = own.renderer; s->lighting = own.lighting; s->scale = own.scale; s->occlusion = own.occlusion;
        s->raytracing = own.raytracing; s->rayquality = own.rayquality; s->skip = own.skip; s->picture = own.picture;
        s->detail = own.detail; s->upscaler = own.upscaler;
        s->profile = PROFILE_CUSTOM;
        settings_profile_settle(s);     /* (the player's own may be a profile's by now) */
    } else {
        /* the player's own first, then what the profile owns over them: ray tracing off, or on
         * with the player's tracer (Vulkan when they had none) */
        s->picture = own.picture;
        s->upscaler = own.upscaler;
        s->rayquality = own.rayquality;
        s->raytracing = own.raytracing;
        settings_profile_apply(s, p);
    }
    set_take(&left, s);
}

void option_change(settings *s, int o, int d)
{
    switch (o) {
    case OPT_CREDITS: s->coins = wrap(s->coins, d, 2); break;
    case OPT_CARDS: s->cards = !s->cards; break;
    case OPT_NETWORK: s->network = !s->network; break;
    case OPT_REGION: s->region = wrap(s->region, d, REGIONS); break;
    case OPT_LANGUAGE: s->english = !s->english; break;
    case OPT_LATENCY: s->latency = wrap(s->latency, d, LATENCIES); break;
    case OPT_PACING: {
        /* (the order shown: interpolation beside Game clock; the numbers are settings.h's) */
        static const int order[PACINGS] = { PACING_GAME, PACING_SMOOTH, PACING_SCREEN, PACING_OFF };
        int at = 0;
        for (int i = 0; i < PACINGS; i++)
            if (order[i] == s->pacing)
                at = i;
        s->pacing = order[wrap(at, d, PACINGS)];
        break;
    }
    case OPT_LIMITER: s->limiter = wrap(s->limiter, d, LIMITERS); break;
    case OPT_VRR: s->vrr = !s->vrr; break;
    case OPT_HDR: s->hdr = !s->hdr; break;
    case OPT_HIGHLIGHTS: s->highlights = !s->highlights; break;
    case OPT_BOOST:
        s->boost = SDL_clamp(s->boost + SETTINGS_BOOST_STEP * d, SETTINGS_BOOST_MIN, SETTINGS_BOOST_MAX);
        break;
    case OPT_BOOST_STAGE: s->boost_stage = !s->boost_stage; break;
    case OPT_BOOST_FIGHTERS: s->boost_fighters = !s->boost_fighters; break;
    case OPT_BOOST_DISPLAY: s->boost_display = !s->boost_display; break;
    case OPT_BOOST_MENU: s->boost_menu = !s->boost_menu; break;
    case OPT_PAPERWHITE:
        s->paper_white = SDL_clamp(s->paper_white + SETTINGS_WHITE_STEP * d, SETTINGS_WHITE_MIN, SETTINGS_WHITE_MAX);
        break;
    case OPT_LIGHTING: s->lighting = wrap(s->lighting, d, LIGHTINGS); break;
    case OPT_SKIP: s->skip = wrap(s->skip, d, SKIPS); break;
    case OPT_DETAIL: s->detail = wrap(s->detail, d, DETAILS); break;
    case OPT_STATS: s->stats = wrap(s->stats, d, STATS); break;
    case OPT_OCCLUSION: s->occlusion = wrap(s->occlusion, d, OCCLUSIONS); break;
    case OPT_UPSCALER: {    /* (a value this game or this card cannot run: on from Off, among the ones it can) */
        if (!up_any(s))
            break;      /* (what is saved stays) */
        int u = up_offered(s, s->upscaler) ? s->upscaler : UPSCALER_OFF;
        do
            u = wrap(u, d, UPSCALERS_HERE);
        while (!up_offered(s, u));
        s->upscaler = u;
        break;
    }
    case OPT_RAYTRACING:
        s->raytracing = wrap(s->raytracing, d, RAYTRACINGS);
        break;
    case OPT_RAYQUALITY: s->rayquality = wrap(s->rayquality, d, RAYQUALITIES); break;
    case OPT_CARD1:
    case OPT_CARD2: card_change(s, o - OPT_CARD1, d); break;
    case OPT_FULLSCREEN: s->fullscreen = wrap(s->fullscreen + 1, d, 4) - 1; break;
    case OPT_SCREENMODE: name_change(s->screenmode, sizeof s->screenmode, mode_names, mode_n, d); break;
    case OPT_WINDOW: s->window = window_step(s, d); break;
    case OPT_PICTURE: s->picture = wrap(s->picture, d, PICTURES); break;
    case OPT_FILTER: s->filter = wrap(s->filter, d, 2); break;
    case OPT_RENDERER: {
        /* GPU (Vulkan), then GPU (DirectX 12) where the game can use it (section 103), then Software */
        int kinds = directx_offered ? 3 : 2;
        int at = s->renderer != RENDERER_GPU ? kinds - 1 : directx_offered && s->graphics == GRAPHICS_DIRECTX ? 1 : 0;
        at = wrap(at, d, kinds);
        s->renderer = at == kinds - 1 ? RENDERER_SOFTWARE : RENDERER_GPU;
        if (directx_offered && at != kinds - 1)
            s->graphics = at == 1 ? GRAPHICS_DIRECTX : GRAPHICS_VULKAN;
        break;
    }
    case OPT_SCALE: s->scale = wrap(s->scale - 1, d, 4) + 1; break;
    case OPT_GPU: name_change(s->gpu, sizeof s->gpu, gpu_names, gpu_n, d); break;
    case OPT_DISPLAY: name_change(s->display, sizeof s->display, display_names, display_n, d); break;
    case OPT_SOUND: s->sound = !s->sound; break;
    case OPT_VOLUME:
        s->volume += 10 * d;
        if (s->volume < 0) s->volume = 0;
        if (s->volume > 100) s->volume = 100;
        break;
    case OPT_MUSICVOLUME:
        s->music_volume += 10 * d;
        if (s->music_volume < 0) s->music_volume = 0;
        if (s->music_volume > 100) s->music_volume = 100;
        break;
    case OPT_PROFILE: profile_change(s, d); return;
    case OPT_GFX_DRAWS: case OPT_GFX_SHOWS: case OPT_GFX_ADVICE: return;    /* to read */
    case OPT_HANDOVER: s->handover = wrap(s->handover, d, HANDOVERS); break;
    }
    settings_profile_settle(s);     /* a setting changed by hand: the Profile row says what the settings are now */
}
