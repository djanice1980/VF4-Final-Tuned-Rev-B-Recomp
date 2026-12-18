/* The player's settings: see settings.h. */
#include "settings.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const settings_action_name[ACT_COUNT] = {
    "up", "down", "left", "right", "guard", "punch", "kick", "throw", "pk", "pkg", "kg", "start", "coin", "test",
    "service",
};
const char *const settings_action_text[ACT_COUNT] = {
    "Up", "Down", "Left", "Right", "Guard", "Punch", "Kick", "Throw (P+G)", "P+K", "P+K+G", "K+G", "Start", "Coin",
    "Test (operator)", "Service (operator)",
};

static void set(binding *b, const char *a, const char *c)
{
    memset(b, 0, sizeof *b);
    if (a)
        settings_binding_add(b, a);
    if (c)
        settings_binding_add(b, c);
}

const char *const settings_card_default[2] = { "p1", "p2" };
const char *const settings_region_text[REGIONS] = { "Japan", "USA", "Export", "Korea", "Australia" };
const char *const settings_latency_name[LATENCIES] = { "auto", "on", "off" };
const char *const settings_pacing_name[PACINGS] = { "game", "screen", "off", "interpolate" };
const char *const settings_limiter_name[LIMITERS] = { "auto", "off", "60", "90", "120", "144", "180", "240" };
const char *const settings_handover_name[HANDOVERS] = { "auto", "screen", "internal" };
const char *const settings_lighting_name[LIGHTINGS] = { "cpu", "gpu" };
const char *const settings_skip_name[SKIPS] = { "off", "half" };
const char *const settings_detail_name[DETAILS] = { "full", "low" };
const char *const settings_stats_name[STATS] = { "off", "numbers", "graph" };
const char *const settings_occlusion_name[OCCLUSIONS] = { "off", "ssao" };
const char *const settings_upscaler_name[UPSCALERS] = { "off", "dlss-quality", "dlss-balanced", "dlss-performance",
                                                         "fsr-quality", "fsr-balanced", "fsr-performance" };
const char *const settings_raytracing_name[RAYTRACINGS] = { "off", "on" };
const char *const settings_rayquality_name[RAYQUALITIES] = { "low", "medium", "high" };
const char *const settings_graphics_name[GRAPHICS_KINDS] = { "vulkan", "directx" };
const char *const settings_profile_name[PROFILES] = { "default", "arcade", "potato", "superspud", "rtperformance", "rtquality",
                                                      "rtultra", "deck", "custom" };
const char *const settings_profile_text[PROFILES] = { "Default", "Original Arcade", "Potato Mode", "Super Spud", "RT Performance",
                                                      "RT Quality", "RT Ultra", "Steam Deck", "Custom" };

/* What each profile owns beside the GPU renderer and the GPU's lighting (docs/design.md section
 * 107): the internal resolution, ambient occlusion, ray tracing on (1) or off, its quality (-1:
 * not owned), frame skip, the picture's shape (-1: not owned). Default is the game as installed.
 * Potato Mode is everything that is less work with every frame drawn, Super Spud that with every other
 * frame drawn (section 133; what Low spec was, with more: section 71). upscaler: -1 not owned. RT Quality is Medium at
 * three times the size, RT Ultra High at that: the maintainer's choices. Default is three times the size since
 * 0.5.50 (twice before): section 161's measurements. */
static const struct profile {
    int scale, occlusion, rt, quality, skip, picture, detail, upscaler;    /* (detail: section 132) */
} profiles[PROFILE_CUSTOM] = {
    [PROFILE_DEFAULT] = { 3, OCCLUSION_OFF, 0, -1, SKIP_OFF, -1, DETAIL_FULL, -1 },
    [PROFILE_ARCADE] = { 1, OCCLUSION_OFF, 0, -1, SKIP_OFF, PICTURE_4_3, DETAIL_FULL, -1 },
    [PROFILE_POTATO] = { 1, OCCLUSION_OFF, 0, -1, SKIP_OFF, PICTURE_4_3, DETAIL_LOW, UPSCALER_OFF },
    [PROFILE_SPUD] = { 1, OCCLUSION_OFF, 0, -1, SKIP_HALF, PICTURE_4_3, DETAIL_LOW, UPSCALER_OFF },
    [PROFILE_RT_PERFORMANCE] = { 2, OCCLUSION_OFF, 1, RAYQUALITY_MEDIUM, SKIP_OFF, -1, DETAIL_FULL, -1 },
    [PROFILE_RT_QUALITY] = { 3, OCCLUSION_OFF, 1, RAYQUALITY_MEDIUM, SKIP_OFF, -1, DETAIL_FULL, -1 },
    [PROFILE_RT_ULTRA] = { 3, OCCLUSION_OFF, 1, RAYQUALITY_HIGH, SKIP_OFF, -1, DETAIL_FULL, -1 },
    [PROFILE_DECK] = { 2, OCCLUSION_OFF, 0, -1, SKIP_OFF, PICTURE_16_10, DETAIL_FULL, -1 },
};

int settings_profile_matches(const settings *s, int p)
{
    if (p < 0 || p >= PROFILE_CUSTOM)
        return p == PROFILE_CUSTOM;
    const struct profile *q = &profiles[p];
    return s->renderer == RENDERER_GPU && s->lighting == LIGHTING_GPU && s->scale == q->scale &&
           s->occlusion == q->occlusion && (s->raytracing != RAYTRACING_OFF) == q->rt &&
           (q->quality < 0 || s->rayquality == q->quality) && s->skip == q->skip && s->detail == q->detail &&
           (q->picture < 0 || s->picture == q->picture) && (q->upscaler < 0 || s->upscaler == q->upscaler);
}

void settings_profile_apply(settings *s, int p)
{
    if (p < 0 || p >= PROFILES)
        return;
    if (p < PROFILE_CUSTOM) {
        const struct profile *q = &profiles[p];
        s->renderer = RENDERER_GPU;
        s->lighting = LIGHTING_GPU;
        s->scale = q->scale;
        s->occlusion = q->occlusion;
        s->skip = q->skip;
        s->detail = q->detail;
        s->raytracing = q->rt ? RAYTRACING_ON : RAYTRACING_OFF;
        if (q->quality >= 0)
            s->rayquality = q->quality;
        if (q->picture >= 0)
            s->picture = q->picture;
        if (q->upscaler >= 0)
            s->upscaler = q->upscaler;
    }
    s->profile = p;
}

void settings_profile_settle(settings *s)
{
    if (s->profile >= 0 && s->profile < PROFILE_CUSTOM && settings_profile_matches(s, s->profile))
        return;
    for (int p = 0; p < PROFILE_CUSTOM; p++)
        if (settings_profile_matches(s, p)) {
            s->profile = p;
            return;
        }
    s->profile = PROFILE_CUSTOM;
}

int settings_card_name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n >= CARD_NAME_MAX || !SDL_strcasecmp(name, "none"))
        return 0;
    if (name[0] == ' ' || name[0] == '.' || name[n - 1] == ' ' || name[n - 1] == '.')
        return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7f || strchr("/\\:*?\"<>|#", c))
            return 0;
    }
    /* Windows' device names, which no file can have */
    static const char *const dev[] = { "con", "prn", "aux", "nul" };
    for (size_t i = 0; i < SDL_arraysize(dev); i++)
        if (!SDL_strcasecmp(name, dev[i]))
            return 0;
    if (n == 4 && (!SDL_strncasecmp(name, "com", 3) || !SDL_strncasecmp(name, "lpt", 3)) && name[3] >= '0' &&
        name[3] <= '9')
        return 0;
    return 1;
}

const char *const settings_steam_deck_name[4] = { "", "Steam Deck", "Steam Deck LCD", "Steam Deck OLED" };
static const char *deck_test_file;

void settings_steam_deck_test(const char *product_file)
{
    deck_test_file = product_file;
}

/* the model from the firmware's product name: Valve's names for the two
 * boards, Jupiter (the LCD Deck) and Galileo (the OLED) */
static int deck_model(const char *path)
{
    size_t n = 0;
    char *text = path ? SDL_LoadFile(path, &n) : NULL;
    int model = STEAM_DECK_NONE;
    if (text) {
        if (!SDL_strncmp(text, "Jupiter", 7))
            model = STEAM_DECK_LCD;
        else if (!SDL_strncmp(text, "Galileo", 7))
            model = STEAM_DECK_OLED;
        SDL_free(text);
    }
    return model;
}

int settings_steam_deck(void)
{
    static int known = -1;
    if (known >= 0)
        return known;
    const char *path = "/sys/class/dmi/id/product_name";
#ifdef _WIN32
    /* under Proton the Linux files are on Wine's Z: drive; on a real Windows
     * PC Z: is whatever it is, so it is only looked at under Wine */
    path = SDL_getenv("WINEPREFIX") || SDL_getenv("STEAM_COMPAT_DATA_PATH") ? "Z:\\sys\\class\\dmi\\id\\product_name"
                                                                            : NULL;
#endif
    if (deck_test_file)
        path = deck_test_file;
    known = deck_model(path);
    const char *env = SDL_getenv("SteamDeck");
    if (known == STEAM_DECK_NONE && env && atoi(env))
        known = STEAM_DECK_UNKNOWN_MODEL;
    return known;
}

int settings_fullscreen_wanted(const settings *s)
{
    const char *tenfoot = SDL_getenv("SteamTenfoot");
    return s->fullscreen == FULLSCREEN_ON || s->fullscreen == FULLSCREEN_EXCLUSIVE ||
           (s->fullscreen == FULLSCREEN_AUTO &&
            (settings_steam_deck() != STEAM_DECK_NONE || (tenfoot && atoi(tenfoot))));
}

void settings_screenmode_text(char *buf, size_t n, int w, int h, float hz)
{
    char r[24];
    size_t k;
    SDL_snprintf(r, sizeof r, "%.2f", (double)hz);
    k = strlen(r);
    while (k && r[k - 1] == '0')        /* 60.00 is 60, 59.940 is 59.94 */
        r[--k] = 0;
    if (k && r[k - 1] == '.')
        r[--k] = 0;
    SDL_snprintf(buf, n, "%dx%d@%s", w, h, r);
}

int settings_screenmode_parse(const char *text, int *w, int *h, float *hz)
{
    char *end;
    long a, b;
    double c;
    if (!text)
        return 0;
    a = strtol(text, &end, 10);
    if (end == text || (*end != 'x' && *end != 'X'))
        return 0;
    text = end + 1;
    b = strtol(text, &end, 10);
    if (end == text || *end != '@')
        return 0;
    text = end + 1;
    c = SDL_strtod(text, &end);
    if (end == text || *end || a < 320 || b < 200 || a > 16384 || b > 16384 || c < 1 || c > 1000)
        return 0;
    if (w)
        *w = (int)a;
    if (h)
        *h = (int)b;
    if (hz)
        *hz = (float)c;
    return 1;
}

int settings_refresh_uneven(float hz)
{
    if (!(hz > 0))
        return 0;
    float k = SDL_roundf(hz / 60.0f);
    if (k < 1)
        k = 1;
    return SDL_fabsf(hz - 60.0f * k) > 1.0f;
}

#define REFRESH_SEEN_MIN 48.0f          /* fewer presents a second than this are no screen's rate */
#define REFRESH_SEEN_MAX 400.0f         /* more are presents not held to the refresh at all */
#define REFRESH_SEEN_APART 1.10f        /* the presents' rate and the report are apart by this at least */

int settings_wine(void)
{
    static int known = -1;
    if (known >= 0)
        return known;
    known = 0;
#ifdef _WIN32
    /* Wine's ntdll says its version; a Proton that hides that from a game still sets these */
    SDL_SharedObject *ntdll = SDL_LoadObject("ntdll.dll");
    if (ntdll) {
        known = SDL_LoadFunction(ntdll, "wine_get_version") != NULL;
        SDL_UnloadObject(ntdll);
    }
    if (!known)
        known = SDL_getenv("WINEPREFIX") || SDL_getenv("STEAM_COMPAT_DATA_PATH");
#endif
    return known;
}

int settings_limiter_rate(int limiter)
{
    static const int rate[LIMITERS] = { 0, 0, 60, 90, 120, 144, 180, 240 };
    return limiter >= 0 && limiter < LIMITERS ? rate[limiter] : 0;
}

int settings_limit(int limiter, int vrr, int fullscreen, float hz, int across)
{
    int follows = vrr && fullscreen;
    if (limiter == LIMITER_OFF || (limiter == LIMITER_AUTO && !follows && !across))
        return 0;
    if (hz > 0 && hz - SETTINGS_LIMIT_UNDER < 60.0f)
        return 0;
    return follows ? 2 : 1;
}

int settings_refresh_sure(float sys, int wine, int gamescope)
{
    if (!(sys > 0) || gamescope)
        return 0;
    return !(wine && SDL_fabsf(sys - 60.0f) < 0.005f);
}

float settings_refresh_choose(float sys, float seen, int sure, int *own)
{
    if (own)
        *own = 0;
    if (!(sys > 0))
        sys = 0;
    if (!(seen > 0) || (sure && sys > 0))
        return sys;
    if (sys > 0 && SDL_fabsf(seen - sys) <= 0.01f * sys)
        return sys;
    /* A window that is covered is shown by a timer under Xwayland, not by the screen: 16 ms or 12 ms
     * a present, less what the presents take. 61.0 to 62.2 and 79.2 to 82.5 a second were measured
     * (62.5 and 83.3 at most). No screen runs at these rates */
    if ((seen >= 60.6f && seen <= 62.7f) || (seen >= 76.0f && seen <= 83.6f))
        return sys;
    if (!(sys > 0)) {
        if (seen < REFRESH_SEEN_MIN || seen > REFRESH_SEEN_MAX)
            return 0;
    } else if (seen > sys) {
        if (seen < REFRESH_SEEN_APART * sys || seen > REFRESH_SEEN_MAX)
            return sys;
    } else if (settings_refresh_uneven(sys) && seen >= 59 && !settings_refresh_uneven(seen)) {
        /* set to an even rate since the report: the presents' rate, and no notice */
    } else {
        if (seen < REFRESH_SEEN_MIN || seen * REFRESH_SEEN_APART > sys)
            return sys;
        for (int k = 2; k <= 4; k++)
            if (SDL_fabsf(seen * (float)k - sys) <= 0.05f * sys)
                return sys;         /* every 2nd, 3rd or 4th refresh: held back, or covered */
    }
    if (own)
        *own = 1;
    return seen;
}

void settings_defaults_here(settings *s)
{
    settings_defaults(s);
    if (settings_steam_deck() != STEAM_DECK_NONE)
        s->picture = PICTURE_16_10;     /* the Deck's own shape: the 3D fills its screen */
}

void settings_defaults(settings *s)
{
    memset(s, 0, sizeof *s);
    s->coins = COINS_FREE_PLAY;
    s->fullscreen = FULLSCREEN_AUTO;
    s->window = WINDOW_MAXIMIZED;
    s->picture = PICTURE_4_3;
    s->filter = FILTER_SMOOTH;
    s->renderer = RENDERER_GPU;
    s->scale = 3;                   /* Default's (docs/design.md section 161) */
    s->sound = 1;
    s->volume = 100;
    s->music_volume = 40;
    s->cards = 1;
    /* no card in either unit (s->card[] stays empty): a card is one
     * character's, and the select screen holds a player with a card to it,
     * so without one every player picks freely (docs/design.md section 42) */
    s->network = 0;
    s->region = REGION_JAPAN;
    s->english = 0;
    s->latency = LATENCY_AUTO;
    s->pacing = PACING_GAME;
    s->limiter = LIMITER_AUTO;
    s->handover = HANDOVER_AUTO;
    s->vrr = 0;
    s->hdr = 0;
    s->paper_white = 200;
    s->highlights = 1;
    s->boost = SETTINGS_BOOST_DEFAULT;
    s->boost_stage = 1;
    s->boost_fighters = 0;
    s->boost_display = 1;
    s->boost_menu = 1;
    s->lighting = LIGHTING_GPU;
    s->skip = SKIP_OFF;
    s->detail = DETAIL_FULL;
    s->occlusion = OCCLUSION_OFF;
    s->upscaler = UPSCALER_OFF;
    s->raytracing = RAYTRACING_OFF;
    s->rayquality = RAYQUALITY_MEDIUM;
    s->graphics = GRAPHICS_VULKAN;
    s->profile = PROFILE_DEFAULT;
    /* keyboard, player 1 (M3's keys); player 2 has none until bound */
    binding *k = s->key[0];
    set(&k[ACT_UP], "Up", "W");
    set(&k[ACT_DOWN], "Down", "S");
    set(&k[ACT_LEFT], "Left", "A");
    set(&k[ACT_RIGHT], "Right", "D");
    set(&k[ACT_GUARD], "J", NULL);
    set(&k[ACT_PUNCH], "K", NULL);
    set(&k[ACT_KICK], "L", NULL);
    set(&k[ACT_THROW], "U", NULL);
    set(&k[ACT_PK], "I", NULL);
    set(&k[ACT_PKG], "O", NULL);
    set(&k[ACT_KG], "P", NULL);
    set(&k[ACT_START], "Return", NULL);
    set(&k[ACT_COIN], "5", NULL);
    set(&k[ACT_TEST], "F2", NULL);          /* M3's keys; no gamepad button by default, so a match */
    set(&k[ACT_SERVICE], "F3", NULL);       /* is never left for test mode by accident */
    /* gamepads, by SDL's names for the positions: south/east/west/north are
     * A/B/X/Y on an Xbox pad and the Steam Deck. The left stick always
     * steers as well */
    for (int who = 0; who < 2; who++) {     /* both players' the same */
        binding *p = s->pad[who];
        set(&p[ACT_UP], "dpup", NULL);
        set(&p[ACT_DOWN], "dpdown", NULL);
        set(&p[ACT_LEFT], "dpleft", NULL);
        set(&p[ACT_RIGHT], "dpright", NULL);
        /* the PlayStation 2 versions' defaults, by position (their manuals: square
         * guard, triangle and cross punch, circle kick; VF4 Evolution's TYPE A:
         * L1 P+G, R1 P+K, L2 P+K+G, R2 K+G) */
        set(&p[ACT_GUARD], "x", NULL);
        set(&p[ACT_PUNCH], "y", "a");
        set(&p[ACT_KICK], "b", NULL);
        set(&p[ACT_THROW], "leftshoulder", NULL);
        set(&p[ACT_PK], "rightshoulder", NULL);
        set(&p[ACT_PKG], "lefttrigger", NULL);
        set(&p[ACT_KG], "righttrigger", NULL);
        set(&p[ACT_START], "start", NULL);
        set(&p[ACT_COIN], "back", NULL);
    }
}

void settings_binding_add(binding *b, const char *name)
{
    if (!name || !*name)
        return;
    for (int i = 0; i < BIND_MAX; i++)
        if (!SDL_strcasecmp(b->name[i], name))
            return;
    int i = 0;
    while (i < BIND_MAX && b->name[i][0])
        i++;
    if (i == BIND_MAX) {
        memmove(b->name[0], b->name[1], sizeof b->name[0] * (BIND_MAX - 1));
        i = BIND_MAX - 1;
    }
    SDL_strlcpy(b->name[i], name, BIND_NAME);
}

void settings_binding_text(const binding *b, char *out, size_t n)
{
    size_t at = 0;
    out[0] = 0;
    for (int i = 0; i < BIND_MAX && at + 1 < n; i++) {
        if (!b->name[i][0])
            continue;
        at += (size_t)SDL_snprintf(out + at, n - at, "%s%s", at ? ", " : "", b->name[i]);
    }
    if (!out[0])
        SDL_strlcpy(out, "-", n);
}

static char *trim(char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    size_t n = strlen(p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r'))
        p[--n] = 0;
    return p;
}

void settings_name_clean(char *dst, size_t n, const char *src)
{
    size_t at = 0;
    if (!n)
        return;
    while (*src && (*src == ' ' || *src == '#' || (unsigned char)*src < 0x20))
        src++;
    for (; *src && at + 1 < n; src++) {
        unsigned char c = (unsigned char)*src;
        dst[at++] = c == '#' || c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    if (((unsigned char)*src & 0xc0) == 0x80) {
        /* cut in the middle of a character: its first bytes go too */
        while (at && ((unsigned char)dst[at - 1] & 0xc0) == 0x80)
            at--;
        if (at)
            at--;
    }
    while (at && dst[at - 1] == ' ')
        at--;
    dst[at] = 0;
}

static int choice(const char *v, const char *const *names, int count, int *out)
{
    for (int i = 0; i < count; i++)
        if (!SDL_strcasecmp(v, names[i])) {
            *out = i;
            return 1;
        }
    return 0;
}

static const char *const coins_names[] = { "free play", "arcade" };
static const char *const onoff_names[] = { "off", "on" };
static const char *const region_names[REGIONS] = { "japan", "usa", "export", "korea", "australia" };
static const char *const language_names[] = { "japanese", "english" };
static const char *const picture_names[PICTURES] = { "4:3", "16:10", "16:9", "21:9", "stretch" };

const char *settings_picture_name(int picture)
{
    return picture_names[picture >= 0 && picture < PICTURES ? picture : 0];
}

/* the cabinet's 480 lines at the picture's shape; even, for the middle */
int settings_picture_width(int picture)
{
    switch (picture) {
    case PICTURE_16_10: return 768;
    case PICTURE_16_9: return 854;
    case PICTURE_21_9: return 1146;
    default: return 640;
    }
}

/* 576 1024 x 576; 600 800 x 600; 768 1024 x 768 and 1366 x 768; 800 1280 x
 * 800 (a Steam Deck); 900 1440 x 900 and 1600 x 900; 1050 1400 x 1050 and
 * 1680 x 1050; 1200 1600 x 1200 and 1920 x 1200; 1536 2048 x 1536; 1600
 * 2560 x 1600 and 3840 x 1600 */
const int settings_window_heights[WINDOW_SIZES] = {
    480, 576, 600, 720, 768, 800, 900, 960, 1050, 1080, 1200, 1440, 1536, 1600, 1920, 2160
};

/* the screen's shape, not the picture's width over 480 (854 is a pixel more
 * than 16:9's): 16:9 at 1080 is 1920. 21:9 is 3440 x 1440's, but the
 * ultrawide screens are not one shape: at their own heights the window is
 * their width (2560 x 1080 and 5120 x 2160 are 64:27, 3840 x 1600 is 12:5) */
int settings_window_width(int picture, int height)
{
    int num = 4, den = 3;
    switch (picture) {
    case PICTURE_16_10: num = 16, den = 10; break;
    case PICTURE_16_9: num = 16, den = 9; break;
    case PICTURE_21_9:
        if (height == 1080)
            return 2560;
        if (height == 1600)
            return 3840;
        if (height == 2160)
            return 5120;
        num = 43, den = 18;
        break;
    }
    int w = (height * num + den / 2) / den;
    return w + (w & 1);
}

/* the smallest window in pixels */
static void window_min(const window_room *room, int *mw, int *mh)
{
    float den = room->density > 0 ? room->density : 1.0f;
    *mw = (int)(WINDOW_MIN_UNITS_W * den + 0.5f);
    *mh = (int)(WINDOW_MIN_UNITS_H * den + 0.5f);
}

int settings_window_fits(int picture, int height, const window_room *room)
{
    int mw, mh, w = settings_window_width(picture, height);
    window_min(room, &mw, &mh);
    if (w < mw || height < mh)
        return 0;
    return room->w <= 0 || room->h <= 0 || (w <= room->w && height <= room->h);
}

/* w x h at the same shape, scaled to fit in (big 0) or cover (big 1) bw x bh */
static void window_scale(int *w, int *h, int bw, int bh, int big)
{
    if (((long long)*w * bh > (long long)*h * bw) != big) {
        *h = (int)((long long)*h * bw / *w);
        *w = bw;
    } else {
        *w = (int)((long long)*w * bh / *h);
        *h = bh;
    }
}

void settings_window_size(const settings *s, const window_room *room, int *w, int *h)
{
    int known = room->w > 0 && room->h > 0, ht = s->window, mw, mh;
    window_min(room, &mw, &mh);
    if (ht == WINDOW_AUTO || ht == WINDOW_MAXIMIZED) {     /* maximized: Auto's size when it is taken out of it */
        window_room most = *room;
        most.w = room->w * 9 / 10;
        most.h = room->h * 9 / 10;
        ht = known ? 0 : 720;
        for (int i = 0; known && i < WINDOW_SIZES; i++)
            if (settings_window_fits(s->picture, settings_window_heights[i], &most))
                ht = settings_window_heights[i];
        for (int i = 0; !ht && i < WINDOW_SIZES; i++) {     /* a small screen: the smallest there is */
            int h1 = settings_window_heights[i];
            if (settings_window_width(s->picture, h1) >= mw && h1 >= mh)
                ht = h1;
        }
        if (!ht)
            ht = settings_window_heights[WINDOW_SIZES - 1];
    }
    *h = ht;
    *w = settings_window_width(s->picture, ht);
    if (known && (*w > room->w || *h > room->h))
        window_scale(w, h, room->w, room->h, 0);    /* the largest at this shape in the room */
    if (*w < mw || *h < mh)
        window_scale(w, h, mw, mh, 1);              /* the smallest at this shape there can be */
}

static const char *const filter_names[] = { "smooth", "sharp" };
static const char *const renderer_names[] = { "gpu", "software" };

static void parse_binding(binding *b, char *v)
{
    memset(b, 0, sizeof *b);
    if (!strcmp(v, "-"))
        return;
    for (char *tok = v; tok;) {
        char *comma = strchr(tok, ',');
        if (comma)
            *comma = 0;
        settings_binding_add(b, trim(tok));
        tok = comma ? comma + 1 : NULL;
    }
}

int settings_load(settings *s, const char *path, void (*say)(const char *msg))
{
    char msg[300];
    if (!SDL_GetPathInfo(path, NULL))
        return 0;
    size_t size = 0;
    char *text = SDL_LoadFile(path, &size);
    if (!text) {
        if (say) {
            SDL_snprintf(msg, sizeof msg, "settings: cannot read %s: %s", path, SDL_GetError());
            say(msg);
        }
        return -1;
    }
    int line_no = 0, layout = 1, window_auto = 0, lighting_cpu = 0;
    for (char *line = text; line;) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = 0;
        line_no++;
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        char *eq = strchr(line, '=');
        char *name = line, *v = NULL;
        if (eq) {
            *eq = 0;
            v = trim(eq + 1);
        }
        name = trim(name);
        if (*name) {
            int ok = 0, x;
            if (!v) {
                ok = 0;
            } else if (!strcmp(name, "coins")) {
                if ((ok = choice(v, coins_names, 2, &x)))
                    s->coins = x;
            } else if (!strcmp(name, "fullscreen")) {
                if (!SDL_strcasecmp(v, "auto"))
                    ok = 1, s->fullscreen = FULLSCREEN_AUTO;
                else if (!SDL_strcasecmp(v, "borderless"))
                    ok = 1, s->fullscreen = FULLSCREEN_ON;
                else if (!SDL_strcasecmp(v, "exclusive"))
                    ok = 1, s->fullscreen = FULLSCREEN_EXCLUSIVE;
                else if ((ok = choice(v, onoff_names, 2, &x)))
                    s->fullscreen = x;      /* on: the borderless window, the only kind there was */
            } else if (!strcmp(name, "layout")) {
                layout = atoi(v);
                ok = layout >= 1;
            } else if (!strcmp(name, "window")) {
                x = atoi(v);
                window_auto = 0;
                if (!strcmp(v, "maximized"))
                    ok = 1, s->window = WINDOW_MAXIMIZED;
                else if (!strcmp(v, "auto"))
                    ok = 1, s->window = WINDOW_AUTO, window_auto = 1;
                else if ((ok = x >= WINDOW_MIN && x <= WINDOW_MAX))
                    s->window = x;
            } else if (!strcmp(name, "picture")) {
                if ((ok = choice(v, picture_names, PICTURES, &x)))
                    s->picture = x;
            } else if (!strcmp(name, "filter")) {
                if ((ok = choice(v, filter_names, 2, &x)))
                    s->filter = x;
            } else if (!strcmp(name, "renderer")) {
                if ((ok = choice(v, renderer_names, 2, &x)))
                    s->renderer = x;
            } else if (!strcmp(name, "gpu") || !strcmp(name, "display")) {
                char *to = name[0] == 'g' ? s->gpu : s->display;
                size_t size = name[0] == 'g' ? sizeof s->gpu : sizeof s->display;
                ok = 1;
                if (!SDL_strcasecmp(v, "auto"))
                    to[0] = 0;
                else
                    settings_name_clean(to, size, v);
            } else if (!strcmp(name, "screenmode") || !strcmp(name, "screenkept")) {
                char *to = name[6] == 'm' ? s->screenmode : s->screenkept;
                int mw, mh;
                float mhz;
                if (!SDL_strcasecmp(v, name[6] == 'm' ? "auto" : "none"))
                    ok = 1, to[0] = 0;
                else if ((ok = settings_screenmode_parse(v, &mw, &mh, &mhz)))
                    settings_screenmode_text(to, SCREENMODE_MAX, mw, mh, mhz);
            } else if (!strcmp(name, "scale")) {
                x = atoi(v);
                if ((ok = x >= 1 && x <= 4))
                    s->scale = x;
            } else if (!strcmp(name, "sound")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->sound = x;
            } else if (!strcmp(name, "volume")) {
                char *end;
                long l = strtol(v, &end, 10);
                if ((ok = end != v && !*end && l >= 0 && l <= 100))
                    s->volume = (int)l;
            } else if (!strcmp(name, "musicvolume")) {
                char *end;
                long l = strtol(v, &end, 10);
                if ((ok = end != v && !*end && l >= 0 && l <= 100))
                    s->music_volume = (int)l;
            } else if (!strcmp(name, "cards")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->cards = x;
            } else if (!strcmp(name, "card1") || !strcmp(name, "card2")) {
                int side = name[4] - '1';
                if (!SDL_strcasecmp(v, "none"))
                    ok = 1, s->card[side][0] = 0;
                else if ((ok = settings_card_name_ok(v)))
                    SDL_strlcpy(s->card[side], v, sizeof s->card[side]);
            } else if (!strcmp(name, "network")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->network = x;
            } else if (!strcmp(name, "region")) {
                if ((ok = choice(v, region_names, REGIONS, &x)))
                    s->region = x;
            } else if (!strcmp(name, "language")) {
                if ((ok = choice(v, language_names, 2, &x)))
                    s->english = x;
            } else if (!strcmp(name, "latency")) {
                if ((ok = choice(v, settings_latency_name, LATENCIES, &x)))
                    s->latency = x;
            } else if (!strcmp(name, "lighting")) {
                if ((ok = choice(v, settings_lighting_name, LIGHTINGS, &x))) {
                    s->lighting = x;
                    lighting_cpu = x == LIGHTING_CPU;
                }
            } else if (!strcmp(name, "frameskip")) {
                if ((ok = choice(v, settings_skip_name, SKIPS, &x)))
                    s->skip = x;
            } else if (!strcmp(name, "detail")) {
                if ((ok = choice(v, settings_detail_name, DETAILS, &x)))
                    s->detail = x;
            } else if (!strcmp(name, "stats")) {
                if ((ok = choice(v, settings_stats_name, STATS, &x)))
                    s->stats = x;
            } else if (!strcmp(name, "occlusion")) {
                if ((ok = choice(v, settings_occlusion_name, OCCLUSIONS, &x)))
                    s->occlusion = x;
            } else if (!strcmp(name, "upscaler")) {
                if ((ok = choice(v, settings_upscaler_name, UPSCALERS, &x)))
                    s->upscaler = x;
                else if ((ok = !strcmp(v, "dlss")))        /* (the word before the levels came) */
                    s->upscaler = UPSCALER_DLSS_QUALITY;
            } else if (!strcmp(name, "raytracing")) {
                if ((ok = choice(v, settings_raytracing_name, RAYTRACINGS, &x)))
                    s->raytracing = x;
                else if ((ok = !strcmp(v, "vulkan") || !strcmp(v, "directx")))   /* (to 0.5.31) */
                    s->raytracing = RAYTRACING_ON;
            } else if (!strcmp(name, "rayquality")) {
                if ((ok = choice(v, settings_rayquality_name, RAYQUALITIES, &x)))
                    s->rayquality = x;
            } else if (!strcmp(name, "graphics")) {
                if ((ok = choice(v, settings_graphics_name, GRAPHICS_KINDS, &x)))
                    s->graphics = x;
            } else if (!strcmp(name, "profile")) {
                if ((ok = choice(v, settings_profile_name, PROFILES, &x)))
                    s->profile = x;
                else if ((ok = !strcmp(v, "lowspec")))     /* to 0.5.33: Super Spud's settings but two */
                    s->profile = PROFILE_SPUD;
            } else if (!strcmp(name, "pacing")) {
                if ((ok = choice(v, settings_pacing_name, PACINGS, &x)))
                    s->pacing = x;
            } else if (!strcmp(name, "limiter")) {
                if ((ok = choice(v, settings_limiter_name, LIMITERS, &x)))
                    s->limiter = x;
            } else if (!strcmp(name, "handover")) {
                if ((ok = choice(v, settings_handover_name, HANDOVERS, &x)))
                    s->handover = x;
            } else if (!strcmp(name, "vrr")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->vrr = x;
            } else if (!strcmp(name, "hdr")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->hdr = x;
            } else if (!strcmp(name, "highlights")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->highlights = x;
            } else if (!strcmp(name, "boost")) {
                char *end;
                double b = !SDL_strcasecmp(v, "off") ? 1.0 : strtod(v, &end);
                int t = (int)(b * 10.0 + 0.5);
                if ((ok = (!SDL_strcasecmp(v, "off") || (end != v && !*end)) && t >= SETTINGS_BOOST_MIN && t <= SETTINGS_BOOST_MAX))
                    s->boost = t;
            } else if (!strcmp(name, "booststage")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->boost_stage = x;
            } else if (!strcmp(name, "boostfighters")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->boost_fighters = x;
            } else if (!strcmp(name, "boostdisplay")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->boost_display = x;
            } else if (!strcmp(name, "boostmenu")) {
                if ((ok = choice(v, onoff_names, 2, &x)))
                    s->boost_menu = x;
            } else if (!strcmp(name, "paperwhite")) {
                char *end;
                long l = strtol(v, &end, 10);
                if ((ok = end != v && !*end && l >= SETTINGS_WHITE_MIN && l <= SETTINGS_WHITE_MAX))
                    s->paper_white = (int)l;
            } else if (!strcmp(name, "pace")) {
                /* 0.5.12's: timer was a choice made (off now); screen was only its default */
                ok = 1;
                if (!SDL_strcasecmp(v, "timer"))
                    s->pacing = PACING_OFF;
            } else {
                /* key1.punch, key2.punch, pad1.punch, pad2.punch, pad1.controller;
                 * pad.punch (0.5.20 and before, one set for every gamepad) is
                 * both players' */
                char *dot = strchr(name, '.');
                binding *set_ = NULL, *also = NULL;
                if (dot) {
                    *dot = 0;
                    int a;
                    if (choice(dot + 1, settings_action_name, ACT_COUNT, &a)) {
                        if (!strcmp(name, "key1")) set_ = &s->key[0][a];
                        else if (!strcmp(name, "key2")) set_ = &s->key[1][a];
                        else if (!strcmp(name, "pad1")) set_ = &s->pad[0][a];
                        else if (!strcmp(name, "pad2")) set_ = &s->pad[1][a];
                        else if (!strcmp(name, "pad")) set_ = &s->pad[0][a], also = &s->pad[1][a];
                    } else if (!strcmp(dot + 1, "controller") && (!strcmp(name, "pad1") || !strcmp(name, "pad2"))) {
                        char *w = s->pad_wish[name[3] - '1'];
                        SDL_strlcpy(w, SDL_strcasecmp(v, "auto") ? v : "", PAD_WISH_MAX);
                        ok = 1;
                    }
                    *dot = '.';
                }
                if (set_) {
                    parse_binding(set_, v);
                    if (also)
                        *also = *set_;
                    ok = 1;
                }
            }
            if (!ok && say) {
                SDL_snprintf(msg, sizeof msg, "settings: %s line %d skipped (\"%s\": %s)", path, line_no, name,
                             v ? "not a setting, or not one of its values" : "no '='");
                say(msg);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    SDL_free(text);
    /* a file from before Maximized was the default: its auto was the default then */
    if (layout < 2 && window_auto)
        s->window = WINDOW_MAXIMIZED;
    /* a file from before the GPU's lighting was the default: its cpu was the default then */
    if (layout < 3 && lighting_cpu)
        s->lighting = LIGHTING_GPU;
    /* the profile: the file's word while the settings are still that profile's, else what they are
     * (a file from before profiles has no word: the first profile its settings are, or custom) */
    settings_profile_settle(s);
    return 0;
}

int settings_save(const settings *s, const char *path)
{
    static char out[16384];
    size_t at = 0;
#define PUT(...) (at += (size_t)SDL_snprintf(out + at, at < sizeof out ? sizeof out - at : 0, __VA_ARGS__))
    PUT("# Virtua Fighter 4 Final Tuned (recomp): settings. The launcher's Settings page and the\n"
        "# game's menu write this file; the game reads it when it starts. Lines it does not know\n"
        "# are skipped.\n\n");
    PUT("layout = %d              # this file's layout (2: Window size's default is maximized; 3: Lighting's is gpu)\n",
        SETTINGS_LAYOUT);
    PUT("coins = %s            # free play | arcade (coins; an operator's own coin setting is kept)\n",
        coins_names[s->coins]);
    PUT("fullscreen = %s       # auto (borderless on the Steam Deck and in Big Picture) | off | borderless\n"
        "                         # (the game's window over the whole screen, the display as it is; \"on\"\n"
        "                         # in older files) | exclusive (the game sets the display to screenmode\n"
        "                         # while it is fullscreen; the launcher's own window never does)\n",
        s->fullscreen == FULLSCREEN_AUTO ? "auto" : s->fullscreen == FULLSCREEN_EXCLUSIVE ? "exclusive"
        : s->fullscreen == FULLSCREEN_ON ? "borderless" : "off");
    PUT("screenmode = %s       # exclusive's display mode: auto (the desktop's own) or WIDTHxHEIGHT@HZ,\n"
        "                         # as 1920x1080@60 (the display's nearest to it is taken)\n",
        s->screenmode[0] ? s->screenmode : "auto");
    PUT("screenkept = %s       # the screenmode kept when the game last asked \"Keep this screen mode?\"\n"
        "                         # (none: it asks before it keeps another; the game writes this)\n",
        s->screenkept[0] ? s->screenkept : "none");
    if (s->window == WINDOW_MAXIMIZED)
        PUT("window = maximized      # maximized (the default), or the window's height: auto (the largest of\n");
    else if (s->window == WINDOW_AUTO)
        PUT("window = auto           # maximized (the default), or the window's height: auto (the largest of\n");
    else
        PUT("window = %-4d           # maximized (the default), or the window's height: auto (the largest of\n",
            s->window);
    PUT("                         # these that leaves a tenth of the screen) | 480 | 576 | 600 | 720 | 768 |\n"
        "                         # 800 | 900 | 960 | 1050 |\n"
        "                         # 1080 | 1200 | 1440 | 1536 | 1600 | 1920 | 2160 (pixels; the width is\n"
        "                         # the picture's shape)\n");
    PUT("picture = %s          # 4:3 | 16:10 | 16:9 | 21:9 (wide: the 3D fills the sides) | stretch\n"
        "                         # (4:3 by default; 16:10, its screen's shape, on a Steam Deck)\n",
        settings_picture_name(s->picture));
    PUT("filter = %s           # smooth | sharp (how the picture is scaled to the window)\n", filter_names[s->filter]);
    PUT("renderer = %s         # gpu (Vulkan) | software (the CPU draws the picture); the launcher's\n"
        "                         # window follows it too, and software is used when no GPU can draw\n",
        renderer_names[s->renderer]);
    PUT("gpu = %s              # the GPU the game and the launcher draw on: auto (the first in the list\n"
        "                         # that works) or a GPU's name as Vulkan gives it (the game's menu and the\n"
        "                         # launcher list them); one not there or that cannot draw: the first that\n"
        "                         # works instead (the setting is kept)\n",
        s->gpu[0] ? s->gpu : "auto");
    PUT("display = %s          # the display the game opens on, windowed or fullscreen: auto (where the\n"
        "                         # system puts it) or a display's name (listed as for gpu); one not connected:\n"
        "                         # auto for that run\n",
        s->display[0] ? s->display : "auto");
    PUT("scale = %d               # the GPU renderer's internal resolution: 1 to 4 times 640 x 480 (the\n"
        "                         # picture's width at a wide one), before it is scaled to the window\n", s->scale);
    PUT("sound = %s\n", onoff_names[s->sound]);
    PUT("volume = %d             # 0 to 100 (%%); the game's menu changes it too\n", s->volume);
    PUT("musicvolume = %d         # 0 to 100 (%%): how loud your own music files play (user/music: stage1 to\n"
        "                         # stage24, playerselect, nameentry, ending, attract; .wav, .ogg or .mp3)\n", s->music_volume);
    PUT("cards = %s            # the two card units\n", onoff_names[s->cards]);
    PUT("card1 = %s            # player 1's card: a profile in user/cards (NAME.card), or none\n",
        s->card[0][0] ? s->card[0] : "none");
    PUT("card2 = %s            # player 2's\n", s->card[1][0] ? s->card[1] : "none");
    PUT("network = %s          # the game's own NETWORK setting (test menu, Game Assignments); off skips\n"
        "                       # its network check as it starts\n", onoff_names[s->network]);
    PUT("region = %s            # japan | usa | export | korea | australia: the board's region, as the\n"
        "                       # cabinet's BIOS gives it (the warning screen, win streaks, ...)\n",
        region_names[s->region]);
    PUT("language = %s       # japanese | english: the game's card and network messages as the game has\n"
        "                       # them, or in English (the project's own translation)\n", language_names[s->english]);
    PUT("latency = %s          # auto | on | off: latency optimization in a two-PC game (rollback): this PC\n"
        "                       # guesses the other player's late controls and puts a wrong guess right\n"
        "                       # instead of waiting; auto turns it on when the connection needs it. It\n"
        "                       # takes processor time: a Steam Deck may not be fast enough (off there)\n",
        settings_latency_name[s->latency]);
    PUT("pacing = %s           # game | screen | off | interpolate: how the game's 60 frames a second meet the screen's\n"
        "                       # refresh. game: the game keeps its own clock and each frame is put on a\n"
        "                       # refresh (one is passed over or shown again when the two have gone a\n"
        "                       # whole refresh apart); screen: the game follows a screen at 60 Hz or a\n"
        "                       # multiple of it (not in a two-PC game); off: the newest frame at each\n"
        "                       # refresh, as before 0.5.12; interpolate: game, and on a screen at 70 Hz\n"
        "                       # or more pictures between the frames are drawn (smoother motion, some\n"
        "                       # more delay; the GPU renderer, not in a two-PC game)\n",
        settings_pacing_name[s->pacing]);
    PUT("limiter = %s          # auto | off | 60 | 90 | 120 | 144 | 180 | 240: the frame limiter: how many\n"
        "                       # pictures a second the game hands to the screen. off: one at every refresh of the screen (each\n"
        "                       # frame twice at 120 Hz); 60: one for each frame of the game; auto: off, and 60\n"
        "                       # while vrr is in use. 90 to 240: with pacing = interpolate that many\n"
        "                       # pictures a second, on a screen faster than that (else as 60); with it, 60\n"
        "                       # means no interpolation and auto means off. Not used on a screen under 63 Hz\n",
        settings_limiter_name[s->limiter]);
    PUT("handover = %s         # auto | screen | internal: the picture a borderless fullscreen hands to the screen:\n"
        "                       # the screen's size, or the screen mode nearest over the internal resolution, which\n"
        "                       # the system brings up to the screen. auto: internal where one graphics card draws\n"
        "                       # and another drives the screen (the Linux game on Wayland), else screen\n",
        settings_handover_name[s->handover]);
    PUT("vrr = %s               # off | on: on when the screen's variable refresh (G-Sync, FreeSync, HDMI VRR)\n"
        "                       # is on in the system: the screen then updates at the rate the game sends\n"
        "                       # pictures, which limiter sets (auto or 60: 60 a second; 90 and up with\n"
        "                       # pacing = interpolate). Fullscreen only; not used on a screen under 63 Hz\n",
        onoff_names[s->vrr]);
    PUT("hdr = %s               # off | on: on an HDR screen with HDR on in the system, the window is an HDR\n"
        "                       # one and the picture is shown with full white at paperwhite. The light the\n"
        "                       # game adds over white is shown by highlights. GPU renderers only\n",
        onoff_names[s->hdr]);
    PUT("paperwhite = %d       # %d to %d (nits): how bright full white is with hdr on\n", s->paper_white,
        SETTINGS_WHITE_MIN, SETTINGS_WHITE_MAX);
    PUT("highlights = %s        # on | off: with hdr on, the light the game adds over full white is shown\n"
        "                       # brighter than white\n",
        onoff_names[s->highlights]);
    if (s->boost <= SETTINGS_BOOST_MIN)
        PUT("boost = off            # off | 1.5 to 4: with hdr and highlights on, the bright parts of the picture\n"
            "                       # are shown brighter than white, full white at so many times paper white\n");
    else
        PUT("boost = %d.%d            # off | 1.5 to 4: with hdr and highlights on, the bright parts of the picture\n"
            "                       # are shown brighter than white, full white at so many times paper white\n",
            s->boost / 10, s->boost % 10);
    PUT("booststage = %s        # on | off: the boost for the stage\n", onoff_names[s->boost_stage]);
    PUT("boostfighters = %s    # on | off: for the fighters\n", onoff_names[s->boost_fighters]);
    PUT("boostdisplay = %s      # on | off: for the life bars, the clock and the game's other 2D\n", onoff_names[s->boost_display]);
    PUT("boostmenu = %s         # on | off: for the game's menu\n", onoff_names[s->boost_menu]);
    PUT("lighting =%s          # gpu | cpu: where the GPU renderer's lights are worked out. gpu: by the\n"
        "                       # graphics chip, which takes that work off the processor; cpu: by the\n"
        "                       # processor (the software renderer's are always the processor's)\n",
        settings_lighting_name[s->lighting]);
    PUT("frameskip = %s        # off | half: half draws every second picture (30 a second) while the game\n"
        "                       # keeps its full speed, for a PC whose processor cannot keep up\n",
        settings_skip_name[s->skip]);
    PUT("detail = %s           # full | low: low leaves out a stage's audience and its falling leaves\n"
        "                       # and draws its water flat, without the reflection,\n"
        "                       # which takes work off a slow processor on the stages that have\n"
        "                       # them. The fight is the same. In a two-PC game both PCs draw full\n",
        settings_detail_name[s->detail]);
    PUT("stats = %s            # off | numbers | graph: the frame rate display at the window's bottom left\n"
        "                       # (the pictures shown a second, with interpolation more than the game's 60, and\n"
        "                       # the time between them; the game's frames a second and time a frame, the ray\n"
        "                       # tracing's; graph adds a bar for each of the last 120 pictures)\n",
        settings_stats_name[s->stats]);
    PUT("occlusion = %s        # off | ssao: ssao darkens corners and the places where things meet a little\n"
        "                       # (ambient occlusion, worked out of the picture's depth by the GPU renderer;\n"
        "                       # the cabinet's picture has none, and the software renderer draws none)\n",
        settings_occlusion_name[s->occlusion]);
    PUT("upscaler = %s         # off | dlss-quality | dlss-balanced | dlss-performance | fsr-quality |\n"
        "                       # fsr-balanced | fsr-performance: the GPU renderer's 3D\n"
        "                       # scene is drawn smaller (two thirds of the size each way, 0.58 of it, half) and\n"
        "                       # brought up by NVIDIA's DLSS Super Resolution (graphics = vulkan, an NVIDIA RTX graphics\n"
        "                       # chip, and a file of NVIDIA's that the launcher fetches when you ask it to;\n"
        "                       # where it cannot run, the picture is drawn as with off). fsr-*: the same by\n"
        "                       # AMD's FSR: the Windows game, graphics = vulkan, any graphics chip, AMD's two\n"
        "                       # files fetched by the launcher likewise\n",
        settings_upscaler_name[s->upscaler]);
    PUT("raytracing = %s       # off | on: traces the light of the GPU renderer's picture with\n"
        "                       # the GPU's ray tracing: soft shadows, light and shade from what is around,\n"
        "                       # reflections in glass. It needs a GPU with ray tracing, and a fast one.\n"
        "                       # It goes the renderer's own way (graphics). An older file's vulkan or\n"
        "                       # directx is read as on\n",
        settings_raytracing_name[s->raytracing]);
    PUT("rayquality = %s    # low | medium | high: how much work ray tracing is. high traces every pixel\n"
        "                       # of the picture; medium a quarter of them (half the internal resolution\n"
        "                       # each way), filled in over the picture; low that with fewer rays\n",
        settings_rayquality_name[s->rayquality]);
    PUT("graphics = %s         # vulkan | directx: what the GPU renderer draws through. directx is DirectX 12\n"
        "                       # (Direct3D 12), for a PC whose graphics driver gives trouble with Vulkan:\n"
        "                       # the picture is the same. The card is gpu's where DirectX can be given it (the\n"
        "                       # system's fast card or its low-power one), else the system's choice. It is the\n"
        "                       # Windows game's alone (the native Linux game takes it as vulkan), and\n"
        "                       # nothing chooses it by itself\n",
        settings_graphics_name[s->graphics]);
    {
        settings named = *s;
        settings_profile_settle(&named);
        PUT("profile = %s      # default | arcade | potato | superspud | rtperformance | rtquality | rtultra |\n"
            "                       # deck | custom:\n"
            "                       # the Profile row's name for the settings above (renderer, scale, lighting,\n"
            "                       # frameskip, detail, occlusion, raytracing, and for some rayquality, picture\n"
            "                       # or upscaler). It\n"
            "                       # only names them: to take a profile, choose it in Settings or in the menu\n",
            settings_profile_name[named.profile]);
    }
    PUT("\n# Controls: SDL's key names, and its gamepad names (a b x y are the positions of an\n"
        "# Xbox pad: south, east, west, north). Several inputs: \"Up, W\". None: \"-\".\n");
    char b[200];
    static const char *const who_name[4] = { "key1", "key2", "pad1", "pad2" };
    for (int who = 0; who < 4; who++) {
        PUT("\n");
        if (who == 2)
            PUT("# A gamepad for each player. controller: auto (the gamepads in the order they\n"
                "# connected: the first is player 1's), or the one chosen in the launcher's Settings.\n");
        if (who >= 2)
            PUT("%s.controller = %s\n", who_name[who], s->pad_wish[who - 2][0] ? s->pad_wish[who - 2] : "auto");
        for (int a = 0; a < ACT_COUNT; a++) {
            const binding *bd = who < 2 ? &s->key[who][a] : &s->pad[who - 2][a];
            settings_binding_text(bd, b, sizeof b);
            PUT("%s.%s = %s\n", who_name[who], settings_action_name[a], b);
        }
    }
#undef PUT
    if (at >= sizeof out)
        return -1;
    char tmp[4200];
    SDL_snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (!SDL_SaveFile(tmp, out, at))
        return -1;
    if (!SDL_RenamePath(tmp, path)) {
        SDL_RemovePath(tmp);
        return -1;
    }
    return 0;
}
