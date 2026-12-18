/* The view: a picture of what the game sends to the graphics hardware,
 * drawn by the harness itself so that a person can watch a run.
 *
 * It reads the display lists the ELAN is told to run, the compiled models
 * in the ELAN's memory they link to, the textures in the first rendering
 * chip's video memory and the chips' registers. The game's state does not
 * depend on it: a run with the view on ends in the same state as one with
 * it off. One thing is written into the machine: when the game renders
 * into a texture (the frame buffer registers name a place in texture
 * memory), the picture of that pass is stored there in the pixel format
 * the game asked for, so that the later pass that uses the texture finds
 * it. The game never reads those bytes (see docs/hle.md).
 *
 * What the streams mean is taken from the game's own code as the
 * decompilation shows it, and from the public documentation of the
 * rendering chip's list input, registers and control words:
 *
 *   - sdk/naomi2_library/model_draw.c (model_list_link_queue,
 *     model_volume_link_queue, model_draw_all_as_translucent,
 *     matrix_cmds_build_*): the link command 0x08000800 with the words
 *     that change a model's polygons, the matrix commands 0x08000100
 *     (vertex) and 0x08000200 (normal, with the environment map offsets),
 *     the no-op 0x08000000, and how a model is sent as a modifier volume
 *     with its closing triangle;
 *   - sdk/naomi2_library/naomi2_library.c (proj_cmd_queue): the projection
 *     command 0x08000300;
 *   - sdk/naomi2_library/elan_light_cmds.c and sdk/kamui/elan_commands.c
 *     (elan_light_masks_queue, elan_light_queue, elan_light_pack_*): the
 *     light commands 0x08000400;
 *   - sdk/naomi2_library/model_compile.c (model_list_compile, the dummy
 *     triangles, vertex_bytes_from_format, strip_vertex_code_1/2): a
 *     compiled model is material commands 0x08000500 (64 bytes: the
 *     specular byte, the lighting flags, base and offset colour) and
 *     strips 0x08000700 (a 32-byte header with the chip's four control
 *     words, the vertex format and count, then the vertices); the same
 *     routine's own environment mapping gives the rule the ELAN's is
 *     drawn by;
 *   - sdk/naomi2_library/object_put.c (object_put_init) and the library's
 *     own bump sender (bump_strip_send): the specular curve and the bump
 *     map's light of the library's own lighting, used for the ELAN's;
 *   - sdk/kamui/strip_context.c (context_hw_words_compute,
 *     pvr_shadow_scale_write) and the libsprite senders: the polygon,
 *     sprite and vertex blocks that pass through the ELAN to the chips
 *     unchanged, the control words, the shadow scale register;
 *   - sdk/naomi_library/fog.c, sdk/kamui/pvr_settings.c and the game's
 *     fog_table_build: the fog table, its index and the density register;
 *   - gfxlib/tex_render.c, tex_passes.c (tex_target_regs_load,
 *     texture_fb_write_regs_build, ta_continue_into_target,
 *     tex_target_bg_plane_write): how a pass is drawn into a texture;
 *   - sdk/kamui/chip_access.c (vram64_write): where textures are.
 *
 * The picture is a plain software rasterizer with a depth buffer. The
 * lists that arrive between two "list init / list continue" writes are a
 * scene; a scene is drawn when the game starts the render that names its
 * object lists: opaque, then punch-through with its alpha test, then the
 * modifier volumes of the opaque list (the shadows), then the translucent
 * list from the back. Transform, lighting and rasterizing run on worker
 * threads while the game waits; the picture does not depend on them.
 *
 * Where the game's code cannot say how the chips turn a word into pixels
 * (what lies inside a volume, the ELAN's specular light, the mip-map
 * level, how a link command's words combine with a polygon's) the rule is
 * reasoned out and checked by eye; docs/hle.md lists those.
 *
 * No emulator code was used.
 */
#define _GNU_SOURCE
#include "view.h"
#include "mem.h"
#include "machine.h"
#include "observe.h"
#include "tables.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>                     /* recomp: _mkdir */
#endif

#define VW 640                          /* the screen */
#define VH 480
_Static_assert(VW == VIEW_W && VH == VIEW_H, "view.h");     /* recomp */
#define PASS_W 1024                     /* the largest target a pass can have */
#define FBW 1280                        /* recomp: the buffers' width: PASS_W, or a wide screen's */
#define FBH 1024
/* recomp: a wide screen (view_host_wide) is drawn 2 * WIDE_MAX pixels wider
 * at most, the game's 640 in its middle */
#define WIDE_MAX ((FBW - VW) / 2)
_Static_assert(VIEW_W_MAX == FBW && FBW >= PASS_W, "view.h");
#define VRAM1 0x04000000u               /* the first chip's video memory, texture addresses as offsets */
#define VRAM1_32 0x05000000u            /* its second window: where the library writes region arrays and planes */
#define VRAM_SIZE 0x01000000u
#define ELAN_RAM 0x0a000000u

int view_on;

/* ---- what was asked for ---- */

static const char *png_dir;             /* --view DIR */
static int every;                       /* draw every Nth frame the game renders; 0 = not set */
static const char *pipe_cmd;            /* --view-cmd / --live / --video: raw RGB frames to a command */
static FILE *pipe_f;
static int pipe_fps = 60;
static int realtime;                    /* --realtime: 60 vertical blanks a second of real time */
static int host_mode;                   /* recomp: the game window draws every frame (view_host_start) */
static int host_every = 1;              /* recomp: or every nth one (view_host_every) */
static int rerun;                       /* recomp: rollback's re-run frames (view_rerun) */
static int marks;                       /* --view-marks: where the game itself says the fighters are */
static u32 view_from;                   /* --view-from N: nothing before this vertical blank */
static int threads_wanted;              /* --view-threads N */
static char pic_path[1024];             /* the script's "picture FILE" */
static int pic_request;
static u32 pic_targets_seen, pic_targets_drawn, pic_waited;
static int verbose_once[16];

static u32 *fb;                         /* 0x00RRGGBB, FBW a row */
static float *zb;                       /* 1/w: larger is nearer */
static u8 *pfb;                         /* per pixel: bit 0 the polygon on top takes shadows */
static u8 *stn;                         /* per pixel: bit 0 inside a modifier volume of the opaque list */
static u8 *shown;                       /* the newest finished picture of the screen, RGB */
static int shown_valid;
static int shown_w = VW;                /* recomp: its width (wider with view_host_wide) */
/* recomp: the wide screen. wide_ox is the host's choice (pixels added on each
 * side); draw_ox the pass being drawn's; keep_left how far left of the game's
 * screen a triangle may lie and still be kept (0 with no wide screen) */
static int wide_ox, draw_ox;
/* recomp (docs/design.md section 65): a pass into a texture on a wide screen. The game draws
 * such a picture (a stage's reflection in its water) for its own 640-wide view and looks it
 * up by where a point is on the screen, so past the game's sides the lookup ran off the
 * texture's edge. The pass is drawn wider by the wide screen's share of its own width, the
 * game's part goes into texture memory as ever, and the whole wide picture is kept here: w x
 * h the pass's own size, ox the columns drawn beyond each side, pix (w + 2 ox) x h */
#define WIDE_TEX 4
static struct wide_tex {
    u32 addr;                           /* the target's place in video memory */
    int w, h, ox;
    u32 seen;                           /* the screen pass it was drawn for (wide_screen_n) */
    u32 serial;
    u32 *pix;                           /* 0x00RRGGBB */
    size_t cap;
} wide_tex[WIDE_TEX];
static u32 wide_screen_n, wide_serial;
static float keep_left;
#define EDGE_SLACK 16.0f                /* a 2D triangle that reaches a side may overhang it this much */
/* recomp (docs/design.md section 106): how many mip levels above its own level of detail a
 * tri-linear polygon's two levels are mixed. Not from the chip's papers: fitted to a frame of the
 * board (stage 11's far floor), which is that much softer than the level of detail alone gives.
 * scene.frag and its DirectX twin have the same number */
#define TRI_LOD_UP 1.0f
static u32 gen = 1;                     /* counts renders: a texture is looked at again after each */
static u32 screens, screen_renders, pictures, target_pictures, png_written, pipe_frames;
static u64 tri_count;
static double draw_seconds, tl_seconds, raster_seconds;

/* ---- worker threads ---- */

#define MAX_THREADS 16
static struct {
    pthread_t th[MAX_THREADS];
    int n, made;
    pthread_mutex_t mu;
    pthread_cond_t go, done;
    void (*fn)(int item, void *arg);
    void *arg;
    int items, next;
    int tickets, started, finished;     /* workers still wanted for this turn; that took part; that are back */
} pool = { .mu = PTHREAD_MUTEX_INITIALIZER, .go = PTHREAD_COND_INITIALIZER, .done = PTHREAD_COND_INITIALIZER };

static void pool_work(void)
{
    for (;;) {
        int i = __sync_fetch_and_add(&pool.next, 1);
        if (i >= pool.items)
            break;
        pool.fn(i, pool.arg);
    }
}

static void *pool_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&pool.mu);
    for (;;) {
        while (pool.tickets == 0)
            pthread_cond_wait(&pool.go, &pool.mu);
        pool.tickets--;
        pool.started++;
        pthread_mutex_unlock(&pool.mu);
        pool_work();
        pthread_mutex_lock(&pool.mu);
        if (++pool.finished == pool.started)
            pthread_cond_signal(&pool.done);
    }
    return NULL;
}

/* fn(0 .. items-1), each item once, on this thread and on the workers that come in time
 * (a worker the host keeps waiting is not waited for); back when all items are done */
static void pool_run(void (*fn)(int, void *), int items, void *arg)
{
    if (items <= 0)
        return;
    if (!pool.made) {
#ifdef _WIN32
        long cpus = pthread_num_processors_np();       /* recomp: Windows (winpthreads) */
#else
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);
#endif
        int want = threads_wanted ? threads_wanted : cpus > 8 ? 8 : (int)cpus;
        if (want > MAX_THREADS)
            want = MAX_THREADS;
        pool.made = 1;
        for (int i = 0; i < want - 1; i++)
            if (!pthread_create(&pool.th[pool.n], NULL, pool_main, NULL))
                pool.n++;
    }
    pool.fn = fn;
    pool.arg = arg;
    pool.items = items;
    pool.next = 0;
    if (pool.n == 0 || items == 1) {
        pool_work();
        return;
    }
    pthread_mutex_lock(&pool.mu);
    pool.tickets = pool.n < items - 1 ? pool.n : items - 1;
    pool.started = pool.finished = 0;
    pthread_cond_broadcast(&pool.go);
    pthread_mutex_unlock(&pool.mu);
    pool_work();
    pthread_mutex_lock(&pool.mu);
    pool.tickets = 0;
    while (pool.finished < pool.started)
        pthread_cond_wait(&pool.done, &pool.mu);
    pthread_mutex_unlock(&pool.mu);
}

/* ---- what a scene is made of ---- */

typedef struct light {
    int on, point, linear;
    float col[3], dir[3], pos[3], ka, kb;
    /* recomp (the light that makes stage objects see-through): how the light's amount is made
     * (elan_light_rec.diffuse: 3 SPECIAL_EFFECT), where it goes (.routing: 4, 5 added to alpha,
     * 12, 13 taken from it; the game's own names for the values, its debug menu's), and a spot
     * light's cone: the amount is ck * x + cb, x the cosine between the light's direction and
     * the way to the vertex (ck > 0) or 1 less that cosine (ck < 0), as elan_light_pack_spot
     * packs it for the ELAN's two revisions */
    int dmode, route;
    float ck, cb;
} light;

/* a vertex ready for the rasterizer: screen x, y, 1/w, texture
 * coordinates, base colour and offset colour 0..255 */
typedef struct rv {
    float x, y, z, u, v, r, g, b, a, or_, og, ob, oa;
    /* recomp (motion vectors, docs/design.md section 117): where it was in the frame before, for the
     * host: that frame's pixel times its depth before the eye (mx, my), and that depth (mw); mw 0:
     * not known (view.h, view_gpu_frame.mv). They go through the near plane's cut and the guard
     * band's with the rest; the rasterizers here do not read them */
    float mx, my, mw;
} rv;
#define RV_FLOATS 16

/* a vertex in the ELAN's view space */
typedef struct vv {
    float X, Y, Z, u, v, r, g, b, a, or_, og, ob, oa;
    float mx, my, mw;                   /* recomp (section 117): as rv's */
} vv;

struct tex;
/* how a polygon is drawn: the chip's four control words, its texture, the user clip */
typedef struct rstate {
    u32 pcw, isp, tsp, tcw;
    const struct tex *t;                /* looked up when the scene is drawn: what video memory holds then */
    s16 clip[4];                        /* x0, y0, x1, y1 in pixels, when pcw bits 16-17 say 2 (inside) or 3 (outside) */
    int textured;
    int wide_u;                         /* recomp: drawn with a wide picture: u is u / 2 + 1/4 (section 65) */
    int target, target_ox;              /* recomp (section 78): 1 + the host's target picture its texture is; 0: none */
    int cls;                            /* recomp (section 186, HDR boost): 0 the 2D layer; 1 a model's strip */
} rstate;

typedef struct dtri {
    rv v[3];
    u32 st;                             /* which rstate of the scene */
    u32 gl;                             /* recomp (section 67): not 0: lit by the GPU, by strip record gl - 1; its
                                         * vertices' colours hold the normal (r, g, b) and the point lit at (or, og, ob) */
    float key;
    s16 ylo, yhi;                       /* the rows it can touch */
    u32 spr;                            /* recomp (section 104): 1: one of a sprite's two triangles */
    int face;                           /* recomp (section 144): view.h's view_gpu_frame.face */
    u32 mdl;                            /* recomp (section 118): 1: of a model's strip (the 3D scene), 0: sent
                                         * to the chips already transformed (the 2D layer) */
    float su, sv;                       /* recomp (section 153): view.h's view_gpu_frame.scroll */
} dtri;

typedef struct run {                    /* a stretch of a list's triangles */
    u32 first, n;
} run;

/* the ELAN's matrices and projection as a strip found them */
typedef struct xform {
    float m[12], near_z;                /* vertex matrix, by columns of the game's matrix */
    float n[9];                         /* normal matrix */
    float env_u, env_v;                 /* what is added to environment-mapped coordinates */
    float sx, cx, sy, cy;               /* projection: x = cx + sx * X / Z */
} xform;

typedef struct lightset {
    float amb[3];
    light l[16];
    int over;           /* recomp (section 93): the header's bit 9: light over full goes into the offset color */
} lightset;

/* a strip of a model, kept (with a copy of its vertices) until the scene is drawn */
typedef struct sjob {
    u32 voff, count;                    /* the vertices: offset in the scene's copy, how many */
    u32 first, run;                     /* its triangles: the first of the room kept for them, and its run */
    u32 st, xf, ls;
    u32 base, offset;                   /* the material's colours */
    u16 size, format;
    u8 k;                               /* 0 opaque, 1 punch-through, 2 translucent */
    u8 unlit, env, spec;                /* from the material: no lights; generated coordinates; its row of the
                                         * library's specular table (the ray tracers know a pane of glass by it) */
    u8 flat, use_ofs;
    u8 gloss;                           /* recomp (section 93): the material's gloss byte as it came: the highlight's power */
    s8 keep;
} sjob;

/* modifier volumes: triangles on the screen, and which of them make a volume */
typedef struct vtri {
    float x[3], y[3], z[3];
    /* recomp (section 151): the model's strip it came of (1 + which vrec; 0: none, it came to the chips
     * transformed), the three vertices of that strip its triangle had, and each corner as weights of
     * those three (a corner the near plane or the guard band made lies between them) */
    u32 rec, vi[3];
    float bw[3][3];
} vtri;
/* recomp (section 151): a model's strip sent as a volume of the opaque list: its vertices' places as
 * the game sent them (pos: where in the scene's vpos, count of them), its matrix and projection */
typedef struct vrec {
    u32 pos, count;
    float m[16], near_z;
} vrec;
typedef struct vol {
    u32 first, n;
    int kind;                           /* 1: inside it is shadow; 2: inside it is not */
    s16 x0, y0, x1, y1;
} vol;

/* the ELAN's state while a scene's lists run */
typedef struct estate {
    int list;                           /* 0 opaque .. 4 punch-through; -1 between lists */
    xform xf;
    lightset ls;
    u32 light_mask;
    int xf_new, ls_new;                 /* changed since a strip last used them */
    u32 xf_at, ls_at;
    u32 base, offset, mat_flags, mat_spec;      /* the material */
    u32 link_cull, link_or0, link_or1, link_or2;       /* the link command's words */
    s16 clip[4];                        /* the user clip rectangle */
    /* blocks that pass through to the chips */
    u32 pcw;
    rstate st;
    int kind;                           /* 0 none, 1 polygon, 2 sprite, 3 modifier volume */
    int vbytes;
    float face[4], face_ofs[4];
    u32 sprite_base, sprite_ofs;
    rv strip[2];
    int strip_n;
    u32 vol_first[2];                   /* where the volume being built starts */
} estate;

#define GROW(p, cap, need) do { \
        if ((need) > (cap)) { \
            u32 c_ = (cap) ? (cap) : 256; \
            while (c_ < (need)) c_ *= 2; \
            void *n_ = realloc((p), (size_t)c_ * sizeof *(p)); \
            if (!n_) { fprintf(stderr, "view: no memory\n"); exit(1); } \
            (p) = n_; \
            (cap) = c_; \
        } \
    } while (0)

typedef struct scene {
    int used, capture;
    int regular;                        /* one of the frames drawn by turns (not only for the script's picture) */
    u32 key;                            /* the object list base the tile accelerator had when its lists came */
    u32 born;
    estate es;
    dtri *tris[3];
    u32 tris_n[3], tris_cap[3];
    run *runs[3];
    u32 runs_n[3], runs_cap[3];
    int run_open[3];                    /* the last run takes triangles sent straight to the chips */
    rstate *st;
    u32 st_n, st_cap;
    xform *xf;
    u32 xf_n, xf_cap;
    lightset *ls;
    u32 ls_n, ls_cap;
    sjob *jobs;
    u32 jobs_n, jobs_cap;
    /* recomp (section 67): lighting on the GPU for this draw, and a record for each strip it lights */
    int gl_on;
    float *gl_rec;
    u32 gl_cap;
    float *tw_rec;                      /* recomp (section 146): view.h's lit_was, a record for each strip */
    u32 tw_cap;
    u8 *vcopy;
    u32 vcopy_n, vcopy_cap;
    vtri *vt[2];                        /* 0: the opaque list's volumes, 1: the translucent list's */
    u32 vt_n[2], vt_cap[2];
    vol *vols[2];
    u32 vols_n[2], vols_cap[2];
    vrec *vr;                           /* recomp (section 151) */
    u32 vr_n, vr_cap;
    float *vpos;
    u32 vpos_n, vpos_cap;
    u32 *order;                        /* the translucent triangles from the back */
    u32 order_n, order_cap;
    u64 *sortv;                         /* recomp: order_sort's keys and numbers, twice */
    u32 sortv_cap;
    u32 *edge;                          /* recomp: the 2D triangles that reach a side (list << 30 | index) */
    u32 edge_n, edge_cap;
    u8 *edge_go;                        /* recomp: which of them go on to a wide picture's side (edge_mark) */
    u32 edge_go_cap;
} scene;

#define SCENES 12
static scene scenes[SCENES];
static scene *cur;                      /* the scene the arriving lists belong to */
static estate es;                       /* its ELAN state */

static u32 bytes_lo, bytes_hi;          /* the game's vertex size tables */
static u8 spec_power[256];              /* material byte to the row of the library's specular table */

/* the target of the scene being drawn, and the registers that matter to all its pixels */
static struct {
    int w, h;
    int to_texture;
    u32 addr, stride, pack;             /* in video memory: where, bytes a row, the pixel format */
    u32 alpha_ref;
    int fog_on;
    u32 fog_tab[129];
    float fog_density;
    u32 fog_col, fog_col_vert;
    int shadow_scale;                   /* 0..256 */
} tg;

/* ---- textures ---- */

typedef struct tex {
    u32 tcw, size_bits, stride;
    int w, h, used, levels;
    u32 *pix;                           /* 0xAARRGGBB, every level in one block */
    u32 *lv[11];                        /* lv[0] the largest */
    u32 sum, checked;
} tex;
#define TEX_SLOTS 4096
static tex texc[TEX_SLOTS];
static u32 tex_used;
static u32 tw_tab[1024];                /* bit k of x at bit 2k */
static u32 tex_decodes;

static u32 tex_sum(const u8 *p, u32 n)
{
    u32 s = n, step = n / 1024 + 1;
    step = (step + 3) & ~3u;
    for (u32 i = 0; i + 4 <= n; i += step)
        s = s * 31 + *(const u32 *)(p + i);
    if (n >= 8)
        s = s * 31 + *(const u32 *)(p + n - 4);
    return s;
}

static inline u32 texel16(u32 v, int fmt)
{
    switch (fmt) {
    case 0: {
        u32 r = v >> 10 & 31, g = v >> 5 & 31, b = v & 31;
        return (v & 0x8000 ? 0xff000000u : 0) | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
    }
    case 1: {
        u32 r = v >> 11 & 31, g = v >> 5 & 63, b = v & 31;
        return 0xff000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    }
    case 2: {
        u32 a = v >> 12 & 15, r = v >> 8 & 15, g = v >> 4 & 15, b = v & 15;
        return (a * 17) << 24 | (r * 17) << 16 | (g * 17) << 8 | (b * 17);
    }
    case 4:                             /* a bump map: the two angles, kept as they are for the rasterizer */
        return 0xff000000u | (v & 0xffffu);
    default:
        return 0xff808080u;
    }
}

/* the position of texel (x, y) in a twiddled texture: bits interleaved, y
 * in the low bit; a non-square one goes on with the longer side's bits */
static inline u32 twiddle(u32 x, u32 y, u32 w, u32 h)
{
    if (w == h)
        return (u32)tw_tab[x] << 1 | tw_tab[y];
    u32 m = w < h ? w : h, bits = 0;
    while ((1u << bits) < m)
        bits++;
    u32 low = (u32)tw_tab[x & (m - 1)] << 1 | tw_tab[y & (m - 1)];
    return low | ((w > h ? x : y) >> bits) << (2 * bits);
}

/* where the level of side 2^k of a mip-mapped texture starts, in texels
 * (twiddled) or, for k - 1, in index bytes (compressed): the smaller
 * levels come first */
static u32 mip_skip(int k)
{
    u32 s = 1;
    for (int i = 1; i <= k; i++)
        s += i == 1 ? 1 : 1u << (2 * (i - 1));
    return s;
}

static void tex_decode(tex *t, const u8 *src, u32 avail)
{
    u32 tcw = t->tcw;
    int fmt = tcw >> 27 & 7, vq = tcw >> 30 & 1, mip = tcw >> 31, raster = tcw >> 26 & 1;
    int w = t->w, h = t->h;
    tex_decodes++;
    if (fmt > 2 && fmt != 4) {
        /* palette and YUV textures: none seen; a signal colour */
        for (int l = 0; l < t->levels; l++)
            for (int i = 0; i < (w >> l) * (h >> l); i++)
                t->lv[l][i] = 0xffff00ffu;
        return;
    }
    int k = 0;
    while ((1 << k) < w)
        k++;
    if (vq) {
        u32 need = 2048 + (u32)(w / 2) * (h / 2) + (mip && k ? mip_skip(k - 1) : 0);
        if (need > avail) {
            memset(t->pix, 0x80, (size_t)w * h * 4);
            t->levels = 1;
            return;
        }
        u32 book[1024];
        for (int i = 0; i < 1024; i++)
            book[i] = texel16(*(const u16 *)(src + 2 * i), fmt);
        for (int l = 0; l < t->levels; l++) {
            int lw = w >> l, lh = h >> l, j = k - l;
            const u8 *idx = src + 2048 + (mip ? (j ? mip_skip(j - 1) : 0) : 0);
            u32 *out = t->lv[l];
            if (lw < 2) {
                out[0] = book[idx[0] * 4];
                continue;
            }
            for (int y = 0; y < lh; y += 2)
                for (int x = 0; x < lw; x += 2) {
                    const u32 *e = &book[idx[twiddle(x / 2, y / 2, lw / 2, lh / 2)] * 4];
                    u32 *o = &out[y * lw + x];
                    o[0] = e[0];
                    o[lw] = e[1];
                    o[1] = e[2];
                    o[lw + 1] = e[3];
                }
        }
        return;
    }
    if (raster && !mip) {
        /* rows, with the texture's own width or the one the stride register gives */
        u32 stride = t->stride ? t->stride : (u32)w;
        if (((u32)(h - 1) * stride + w) * 2 > avail) {
            memset(t->pix, 0x80, (size_t)w * h * 4);
            return;
        }
        const u16 *px = (const u16 *)src;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                t->pix[y * w + x] = texel16(px[(u32)y * stride + x], fmt);
        return;
    }
    /* recomp (docs/design.md section 99): the levels of a mip-mapped texture that is not
     * compressed start 2 texels further on than mip_skip says (the smallest at texel 3, then 4, 8,
     * 0x18, ...; mip_skip's numbers are the compressed kind's index bytes, which start at 1).
     * Read 2 texels early, every level of such a texture was the right picture with its texels
     * shuffled within each block of four: the rooftop stage's office windows were streaks */
    if (((u32)w * h + (mip ? mip_skip(k) + 2 : 0)) * 2 > avail) {
        memset(t->pix, 0x80, (size_t)w * h * 4);
        t->levels = 1;
        return;
    }
    for (int l = 0; l < t->levels; l++) {
        int lw = w >> l, lh = h >> l;
        const u16 *px = (const u16 *)(src + (mip ? (mip_skip(k - l) + 2) * 2 : 0));
        u32 *out = t->lv[l];
        for (int y = 0; y < lh; y++)
            for (int x = 0; x < lw; x++)
                out[y * lw + x] = texel16(px[twiddle(x, y, lw, lh)], fmt);
    }
}

static void tex_flush(void)
{
    for (u32 i = 0; i < TEX_SLOTS; i++) {
        free(texc[i].pix);
        memset(&texc[i], 0, sizeof texc[i]);
    }
    tex_used = 0;
}

static const tex *tex_find(u32 tsp, u32 tcw)
{
    u32 size_bits = tsp & 0x3f;
    u32 stride = (tcw >> 25 & 1) && (tcw >> 26 & 1) ? (view_core_reg(0, 0xe4) & 31) * 32 : 0;
    u32 hsh = (tcw * 2654435761u ^ size_bits * 40503u) >> 16;
    tex *t = NULL;
    for (u32 i = 0; i < TEX_SLOTS; i++) {
        tex *c = &texc[(hsh + i) & (TEX_SLOTS - 1)];
        if (!c->used || (c->tcw == tcw && c->size_bits == size_bits && c->stride == stride)) {
            t = c;
            break;
        }
    }
    if (!t || (!t->used && tex_used >= TEX_SLOTS * 3 / 4))
        return NULL;                    /* full: emptied after this render (render_started) */
    if (t->used && t->checked == gen)
        return t;
    int w = 8 << (size_bits >> 3 & 7), h = 8 << (size_bits & 7);
    u32 addr = (tcw & 0x1fffffu) << 3;
    const u8 *src = mem_ptr(VRAM1 + addr);
    if (!src || addr >= VRAM_SIZE)
        return NULL;
    u32 avail = VRAM_SIZE - addr;
    u32 n = (tcw >> 30 & 1) ? 2048 + (u32)(w / 2) * (h / 2) : (stride ? (u32)h * stride : (u32)w * h) * 2;
    if (tcw >> 31)
        n += n / 3 + (tcw >> 30 & 1 ? 0 : 8);   /* recomp (section 99): and the 3 texels before the levels */
    if (n > avail)
        n = avail;
    u32 sum = tex_sum(src, n);
    if (!t->used) {
        int mip = tcw >> 31 && w == h, levels = 1;
        size_t texels = (size_t)w * h;
        if (mip)
            for (int s = w >> 1; s >= 1; s >>= 1, levels++)
                texels += (size_t)s * s;
        t->pix = malloc(texels * 4);
        if (!t->pix)
            return NULL;
        u32 *p = t->pix;
        for (int l = 0; l < levels; l++) {
            t->lv[l] = p;
            p += (size_t)(w >> l) * (h >> l);
        }
        t->levels = levels;
        t->used = 1;
        t->tcw = tcw;
        t->size_bits = size_bits;
        t->stride = stride;
        t->w = w;
        t->h = h;
        t->sum = ~sum;
        tex_used++;
    }
    if (t->sum != sum) {
        tex_decode(t, src, avail);
        t->sum = sum;
    }
    t->checked = gen;
    return t;
}

static const tex *tex_get(u32 tsp, u32 tcw)
{
    /* the strips of a model ask for the same one over and over */
    static const tex *last;
    static u32 last_tsp, last_tcw, last_gen;
    if (last && last_tcw == tcw && ((last_tsp ^ tsp) & 0x3f) == 0 && last_gen == gen)
        return last;
    last = tex_find(tsp, tcw);
    last_tsp = tsp;
    last_tcw = tcw;
    last_gen = gen;
    return last;
}

/* ---- the rasterizer ---- */

static inline u32 blend_factor(int f, u32 other, u32 a)
{
    /* per channel, 0..255, packed as 0x00RRGGBB weights */
    switch (f) {
    case 0: return 0;
    case 1: return 0x00ffffffu;
    case 2: return other & 0x00ffffffu;
    case 3: return ~other & 0x00ffffffu;
    case 4: return a * 0x010101u;
    case 5: return (255 - a) * 0x010101u;
    case 6: return 0x00ffffffu;         /* the frame's own alpha: kept as opaque */
    default: return 0;
    }
}

/* a texel coordinate brought into the texture: clamped, mirrored or repeated */
static inline int tex_at(int t, int size, int clamp, int flip)
{
    if (clamp)
        return t < 0 ? 0 : t >= size ? size - 1 : t;
    if (flip && (t & size))
        return ~t & (size - 1);
    return t & (size - 1);
}

/* How much fog a pixel at depth 1/w takes, 0..255. The table is the game's
 * (fog_table_build): 128 steps, the step number the power of two of
 * density / w in its upper three bits and the next four bits of it in the
 * lower four; each register holds a step and the next one, and the bits
 * after those four go between the two. */
static inline u32 fog_at(float z)
{
    float s = z * tg.fog_density;
    if (!(s > 1.0f))
        s = 1.0f;
    else if (s > 255.9999f)
        s = 255.9999f;
    union { float f; u32 u; } b = { s };
    u32 i = (b.u >> 19) - (127u << 4), fr = b.u >> 11 & 255;
    return (tg.fog_tab[i] * (256 - fr) + tg.fog_tab[i + 1] * fr) >> 8;
}

/* what a thread keeps while it draws its bands */
typedef struct frag {
    float z;
    s32 next;
    u32 vol;
} frag;
static __thread u8 *th_tog;             /* one bit of work per pixel of a band */
static __thread s32 *th_head;           /* per pixel of a band: its chain of translucent volume faces */
static __thread frag *th_frag;
static __thread u32 th_frag_n, th_frag_cap;
static __thread int th_band_lo;
static __thread int th_tvol;            /* the band has translucent volumes */

/* whether a translucent pixel at depth z lies in one of the translucent list's
 * volumes: an odd number of the volume's faces in front of it */
static int tvol_inside(int x, int y, float z)
{
    s32 f = th_head[(y - th_band_lo) * FBW + x];
    u32 v = 0xffffffffu, odd = 0;
    while (f >= 0) {
        const frag *g = &th_frag[f];
        if (g->vol != v) {
            if (odd)
                return 1;
            v = g->vol;
        }
        if (g->z > z)
            odd ^= 1;
        f = g->next;
    }
    return (int)odd;
}

/* the three edges of a triangle on a grid of sixteenths of a pixel: e(p) =
 * A * (px - xa) + B * (py - ya), inside where all are >= 0; a pixel centre
 * exactly on an edge belongs to one of the two triangles that share it */
typedef struct edges {
    double x0, y0, x1, y1, x2, y2, area;
    double ea[3], eb[3], ec[3];
    int xmin, xmax, ymin, ymax, swapped;
} edges;

static int edges_set(edges *e, float ax, float ay, float bx, float by, float cx, float cy, int lo, int hi)
{
#define SNAP(v) ((int)((double)(v) * 16.0 + 16777216.5) - 16777216)
    int ix0 = SNAP(ax), iy0 = SNAP(ay), ix1 = SNAP(bx), iy1 = SNAP(by), ix2 = SNAP(cx), iy2 = SNAP(cy);
#undef SNAP
    e->x0 = ix0 / 16.0; e->y0 = iy0 / 16.0; e->x1 = ix1 / 16.0; e->y1 = iy1 / 16.0; e->x2 = ix2 / 16.0; e->y2 = iy2 / 16.0;
    e->area = (e->x1 - e->x0) * (e->y2 - e->y0) - (e->x2 - e->x0) * (e->y1 - e->y0);
    e->swapped = 0;
    if (e->area == 0)
        return 0;
    if (e->area < 0) {
        double d = e->x1; e->x1 = e->x2; e->x2 = d;
        d = e->y1; e->y1 = e->y2; e->y2 = d;
        e->area = -e->area;
        e->swapped = 1;
    }
    int ilx = ix0 < ix1 ? ix0 : ix1, ihx = ix0 > ix1 ? ix0 : ix1, ily = iy0 < iy1 ? iy0 : iy1, ihy = iy0 > iy1 ? iy0 : iy1;
    if (ix2 < ilx) ilx = ix2;
    if (ix2 > ihx) ihx = ix2;
    if (iy2 < ily) ily = iy2;
    if (iy2 > ihy) ihy = iy2;
    /* the pixels whose centres can be inside */
    e->xmin = (ilx + 7) >> 4; e->xmax = (ihx - 8) >> 4; e->ymin = (ily + 7) >> 4; e->ymax = (ihy - 8) >> 4;
    if (e->xmin < 0) e->xmin = 0;
    if (e->xmax > tg.w - 1) e->xmax = tg.w - 1;
    if (e->ymin < lo) e->ymin = lo;
    if (e->ymax > hi) e->ymax = hi;
    if (e->xmin > e->xmax || e->ymin > e->ymax)
        return 0;
    const double ex[3] = { e->x0, e->x1, e->x2 }, ey[3] = { e->y0, e->y1, e->y2 };
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        e->ea[i] = -(ey[j] - ey[i]);
        e->eb[i] = ex[j] - ex[i];
        double bias = (e->ea[i] > 0 || (e->ea[i] == 0 && e->eb[i] > 0)) ? 0 : -1.0 / 512;
        e->ec[i] = e->ea[i] * (e->xmin + 0.5 - ex[i]) + e->eb[i] * (e->ymin + 0.5 - ey[i]) + bias;
    }
    return 1;
}

/* the pixels of a row the triangle covers: xl..xr, or 0. er: the edge values at the
 * row's first pixel; qr: where each edge crosses the row, the exact value settling the
 * last pixel */
static inline int edges_span(const edges *e, const double *er, const double *qr, int *xl_out, int *xr_out)
{
    int xl = 0, xr = e->xmax - e->xmin;
    for (int i = 0; i < 3; i++) {
        double v = er[i], A = e->ea[i];
        if (A > 0) {
            if (v >= 0)
                continue;
            double at = qr[i];
            if (at > xr + 1)
                return 0;
            int k = (int)at;
            while (v + A * k < 0)
                k++;
            while (k > 0 && v + A * (k - 1) >= 0)
                k--;
            if (k > xl)
                xl = k;
        } else if (A < 0) {
            if (v < 0)
                return 0;
            double at = qr[i];
            if (at > xr + 1)
                continue;
            int k = (int)at;
            while (k >= 0 && v + A * k < 0)
                k--;
            while (k < xr && v + A * (k + 1) >= 0)
                k++;
            if (k < xr)
                xr = k;
        } else if (v < 0)
            return 0;
    }
    if (xl > xr)
        return 0;
    *xl_out = xl + e->xmin;
    *xr_out = xr + e->xmin;
    return 1;
}

/* recomp (section 166): the translucent list in the chip's order, which is per pixel and not per
 * triangle: a band keeps every translucent pixel it would have blended (colour, alpha, blend, depth,
 * its triangle's number), chained per pixel, and blends each pixel's chain from the back when the
 * list is through. Where two pieces cross (a fighter's hair), each pixel then has its own order.
 * Pieces at one depth stay in the list's order. view_pixel_sort(0): per triangle, as before. */
typedef struct tpx {
    float z;
    u32 tri;
    s32 next;
    u16 r, g, b, a;                     /* 0..65280 */
    u8 sf, df;
} tpx;
static int px_sort = 1;
static __thread s32 *th_px_head;        /* per pixel of a band, -1: none */
static __thread tpx *th_px;
static __thread u32 th_px_n, th_px_cap;
static __thread u32 th_px_tri;
static __thread int th_px_on;

void view_pixel_sort(int on)
{
    __atomic_store_n(&px_sort, on != 0, __ATOMIC_RELAXED);
}

/* a translucent pixel over what is there: 0 when it leaves it as it is */
static inline int px_blend(u32 dst, int *pr, int *pg, int *pb, int ia, int sf, int df)
{
    int ir = *pr, ig = *pg, ib = *pb;
    u32 dr = (dst >> 16 & 255) << 8, dg = (dst >> 8 & 255) << 8, db = (dst & 255) << 8;
    if (sf == 4 && df == 5) {
        if (ia == 0)
            return 0;
        u32 k = (u32)ia, nk = 65280u - k;
        ir = (int)(((u32)ir * k + dr * nk + 32640u) / 65280u);
        ig = (int)(((u32)ig * k + dg * nk + 32640u) / 65280u);
        ib = (int)(((u32)ib * k + db * nk + 32640u) / 65280u);
    } else if (sf == 4 && df == 1) {
        ir = (int)(((u32)ir * (u32)ia + 32640u) / 65280u + dr);
        ig = (int)(((u32)ig * (u32)ia + 32640u) / 65280u + dg);
        ib = (int)(((u32)ib * (u32)ia + 32640u) / 65280u + db);
    } else {
        /* the other blends: their weights are whole numbers of 255, from the colours rounded */
        u32 a8 = (u32)(ia + 128) >> 8;
        u32 s8 = (u32)((ir + 128) >> 8) << 16 | (u32)((ig + 128) >> 8) << 8 | (u32)((ib + 128) >> 8);
        u32 fs = blend_factor(sf, dst, a8), fd = blend_factor(df, s8, a8);
        ir = (int)(((u32)ir * (fs >> 16 & 255) + dr * (fd >> 16 & 255) + 127) / 255);
        ig = (int)(((u32)ig * (fs >> 8 & 255) + dg * (fd >> 8 & 255) + 127) / 255);
        ib = (int)(((u32)ib * (fs & 255) + db * (fd & 255) + 127) / 255);
    }
    *pr = ir > 65280 ? 65280 : ir;
    *pg = ig > 65280 ? 65280 : ig;
    *pb = ib > 65280 ? 65280 : ib;
    return 1;
}

/* the band's chains, blended: each pixel's from the back (the smaller 1/w first), pieces at one
 * depth by their triangles' numbers */
static void px_resolve(int lo, int hi)
{
    tpx *o[64];
    for (int y = lo; y <= hi; y++) {
        s32 *hrow = th_px_head + (y - lo) * FBW;
        u32 *frow = fb + y * FBW;
        for (int x = 0; x < tg.w; x++) {
            if (hrow[x] < 0)
                continue;
            int n = 0;
            /* the chain is newest first; past 64 pieces the oldest, which the list drew first, go */
            for (s32 i = hrow[x]; i >= 0 && n < 64; i = th_px[i].next)
                o[n++] = th_px + i;
            for (int i = 1; i < n; i++) {
                tpx *k = o[i];
                int j = i - 1;
                while (j >= 0 && (o[j]->z > k->z || (o[j]->z == k->z && o[j]->tri > k->tri))) {
                    o[j + 1] = o[j];
                    j--;
                }
                o[j + 1] = k;
            }
            u32 c = frow[x];
            for (int i = 0; i < n; i++) {
                int ir = o[i]->r, ig = o[i]->g, ib = o[i]->b;
                if (px_blend(c, &ir, &ig, &ib, o[i]->a, o[i]->sf, o[i]->df))
                    c = (u32)((ir + 128) >> 8) << 16 | (u32)((ig + 128) >> 8) << 8 | (u32)((ib + 128) >> 8);
            }
            frow[x] = c;
            hrow[x] = -1;
        }
    }
    th_px_n = 0;
}

/* mode: 0 opaque, 1 punch-through (alpha test), 2 translucent (blend, no depth write) */
static void raster(const dtri *d, const rstate *st, int mode, int band_lo, int band_hi)
{
    const rv *p0 = &d->v[0], *p1 = &d->v[1], *p2 = &d->v[2];
    const tex *t = st->t;
    u32 tsp = st->tsp, isp = st->isp, pcw = st->pcw;
    int depth_mode = isp >> 29;
    if (depth_mode == 0)
        return;
    int clip_mode = pcw >> 16 & 3;
    if (clip_mode == 2) {
        if (band_lo < st->clip[1]) band_lo = st->clip[1];
        if (band_hi > st->clip[3]) band_hi = st->clip[3];
    }
    edges e;
    if (!edges_set(&e, p0->x, p0->y, p1->x, p1->y, p2->x, p2->y, band_lo, band_hi))
        return;
    if (e.swapped) {
        const rv *sw = p1; p1 = p2; p2 = sw;
    }
    int ymin = e.ymin, ymax = e.ymax;
    double x0 = e.x0, y0 = e.y0, x1 = e.x1, y1 = e.y1, x2 = e.x2, y2 = e.y2;

    double inv = 1.0 / e.area;
#define GRAD(f0, f1, f2, dx, dy) do { \
        double d1 = (double)(f1) - (f0), d2 = (double)(f2) - (f0); \
        dx = (float)((d1 * (y2 - y0) - d2 * (y1 - y0)) * inv); \
        dy = (float)((d2 * (x1 - x0) - d1 * (x2 - x0)) * inv); \
    } while (0)
    float dzx, dzy, dux = 0, duy = 0, dvx = 0, dvy = 0;
    GRAD(p0->z, p1->z, p2->z, dzx, dzy);
    float u0z = 0, v0z = 0;
    if (t) {
        u0z = p0->u * p0->z;
        v0z = p0->v * p0->z;
        GRAD(u0z, p1->u * p1->z, p2->u * p2->z, dux, duy);
        GRAD(v0z, p1->v * p1->z, p2->v * p2->z, dvx, dvy);
    }
    int flat = p0->r == p1->r && p0->r == p2->r && p0->g == p1->g && p0->g == p2->g && p0->b == p1->b &&
               p0->b == p2->b && p0->a == p1->a && p0->a == p2->a;
    /* recomp (section 95): a vertex's colours go across the triangle with the perspective, as the
     * texture's coordinates do: colour / w is what runs straight on the screen (z here is 1 / w).
     * A triangle of one depth (the HUD, a picture) and one of one colour keep the plain way,
     * which is the same there */
    int persp = !(p0->z == p1->z && p0->z == p2->z);
    int pcol = persp && !flat;
    float kc0 = pcol ? p0->z : 1.0f, kc1 = pcol ? p1->z : 1.0f, kc2 = pcol ? p2->z : 1.0f;
    float r0 = p0->r * kc0, g0 = p0->g * kc0, b0 = p0->b * kc0, a0 = p0->a * kc0;
    float drx = 0, dry = 0, dgx = 0, dgy = 0, dbx = 0, dby = 0, dax = 0, day = 0;
    if (!flat) {
        GRAD(r0, p1->r * kc1, p2->r * kc2, drx, dry);
        GRAD(g0, p1->g * kc1, p2->g * kc2, dgx, dgy);
        GRAD(b0, p1->b * kc1, p2->b * kc2, dbx, dby);
        GRAD(a0, p1->a * kc1, p2->a * kc2, dax, day);
    }
    /* the offset colour: added after the texture; its alpha is the fog of a polygon with fog by vertex */
    int fog_mode = tsp >> 22 & 3;
    int bump = t && (st->tcw >> 27 & 7) == 4;
    int has_ofs = (pcw >> 2 & 1) && t &&
                  (p0->or_ != 0 || p0->og != 0 || p0->ob != 0 || p1->or_ != 0 || p1->og != 0 || p1->ob != 0 ||
                   p2->or_ != 0 || p2->og != 0 || p2->ob != 0 || fog_mode == 1 || bump);
    float dorx = 0, dory = 0, dogx = 0, dogy = 0, dobx = 0, doby = 0, doax = 0, doay = 0;
    int pofs = persp && has_ofs;        /* recomp (section 95): the offset colour the same way */
    float ko0 = pofs ? p0->z : 1.0f, ko1 = pofs ? p1->z : 1.0f, ko2 = pofs ? p2->z : 1.0f;
    float or0 = p0->or_ * ko0, og0 = p0->og * ko0, ob0 = p0->ob * ko0, oa0 = p0->oa * ko0;
    if (has_ofs) {
        GRAD(or0, p1->or_ * ko1, p2->or_ * ko2, dorx, dory);
        GRAD(og0, p1->og * ko1, p2->og * ko2, dogx, dogy);
        GRAD(ob0, p1->ob * ko1, p2->ob * ko2, dobx, doby);
        GRAD(oa0, p1->oa * ko1, p2->oa * ko2, doax, doay);
    }
#undef GRAD

    int zwrite = !(isp >> 26 & 1) && mode != 2;
    int pass_gt = depth_mode == 4 || depth_mode == 5 || depth_mode == 6 || depth_mode == 7;
    int pass_eq = depth_mode == 2 || depth_mode == 3 || depth_mode == 6 || depth_mode == 7;
    int pass_lt = depth_mode == 1 || depth_mode == 3 || depth_mode == 5 || depth_mode == 7;
    int shade = tsp >> 6 & 3, use_alpha = tsp >> 20 & 1, no_tex_alpha = tsp >> 19 & 1;
    int clamp_u = tsp >> 16 & 1, clamp_v = tsp >> 15 & 1, flip_u = tsp >> 18 & 1, flip_v = tsp >> 17 & 1;
    int sf = tsp >> 29, df = tsp >> 26 & 7;
    u32 alpha_ref = tg.alpha_ref;
    int lv = 0, tw = t ? t->w : 0, th = t ? t->h : 0;
    const u32 *tpix = t ? t->pix : NULL;
    float twf = (float)tw, thf = (float)th, tw0 = twf, th0 = thf;
    /* the smaller levels of a mip-mapped texture: by how many texels a pixel covers,
     * times the adjustment the polygon asks for (bits 8-11 of the third word, in quarters) */
    int maxl = t ? t->levels - 1 : 0;
    float dadj = (float)(tsp >> 8 & 15) * 0.25f, dadj2 = dadj * dadj;
    if (dadj == 0)
        maxl = 0;
    /* four texels blended where the chip filters (bits 13-14 of the third word) */
    int smooth = t && (tsp >> 13 & 3) && !bump;
    /* recomp (docs/design.md section 106): the chip's tri-linear filter comes in two passes, filter
     * word 2 and then 3. The game sends a polygon once with each (stage 11's floor: the second in
     * the translucent list, one plus one, at the same depth). Each pass draws one mip level by its
     * share of the pixel's level of detail: the first the level below, times (1 - f), the second
     * the level above, times f. So the second pass's "greater" lets the same depth through */
    int tri = smooth && maxl && (tsp >> 13 & 3) >= 2 ? (int)(tsp >> 13 & 3) : 0;
    float tri_w = 1.0f;
    if (tri == 3 && mode == 2)
        pass_eq = 1;
    int plain_depth = pass_gt && !pass_lt, wrap_uv = !clamp_u && !clamp_v && !flip_u && !flip_v;
    int icr = (int)(drx * 65536.0f), icg = (int)(dgx * 65536.0f), icb = (int)(dbx * 65536.0f), ica = (int)(dax * 65536.0f);
    int ior = (int)(dorx * 65536.0f), iog = (int)(dogx * 65536.0f), iob = (int)(dobx * 65536.0f), ioa = (int)(doax * 65536.0f);
    int fog_lut = tg.fog_on && (fog_mode == 0 || fog_mode == 3), fog_vert = fog_mode == 1 && has_ofs;
    u32 fog_col = fog_vert ? tg.fog_col_vert : tg.fog_col;
    int fcr = fog_col >> 16 & 255, fcg = fog_col >> 8 & 255, fcb = fog_col & 255;
    int stretch = tpix != NULL || pcol || pofs;     /* recomp (section 95): something is worked out by the stretch */
    u8 takes_shadow = pcw >> 7 & 1;
    int tshadow = mode == 2 && takes_shadow && th_tvol && tg.shadow_scale < 256;
    int clip_out = clip_mode == 3;
    int cx0 = st->clip[0], cy0 = st->clip[1], cx1 = st->clip[2], cy1 = st->clip[3];

    double q0[3] = { 0, 0, 0 }, qs[3] = { 0, 0, 0 };
    for (int i = 0; i < 3; i++)
        if (e.ea[i] != 0) {
            q0[i] = -e.ec[i] / e.ea[i];
            qs[i] = -e.eb[i] / e.ea[i];
        }
    double er[3] = { e.ec[0], e.ec[1], e.ec[2] }, qr[3] = { q0[0], q0[1], q0[2] };
    for (int y = ymin; y <= ymax; y++, er[0] += e.eb[0], er[1] += e.eb[1], er[2] += e.eb[2], qr[0] += qs[0], qr[1] += qs[1],
             qr[2] += qs[2]) {
        int xl, xr;
        if (!edges_span(&e, er, qr, &xl, &xr))
            continue;
        if (clip_mode == 2) {
            if (xl < cx0) xl = cx0;
            if (xr > cx1) xr = cx1;
            if (xl > xr)
                continue;
        }
        int row_out = clip_out && y >= cy0 && y <= cy1;
        float px = (float)(xl + 0.5 - x0), py = (float)(y + 0.5 - y0);
        float z = p0->z + dzx * px + dzy * py;
        float uz = u0z + dux * px + duy * py, vz = v0z + dvx * px + dvy * py;
        /* colours as 16.16 fixed point, 0..255. With the perspective (section 95) they are exact
         * every eighth pixel and straight between, as the texture's coordinates are: the row's
         * first colour / w is kept, and each stretch works its two ends out from it */
        float rz = r0 + drx * px + dry * py, gz = g0 + dgx * px + dgy * py;
        float bz = b0 + dbx * px + dby * py, az = a0 + dax * px + day * py;
        int cr = 0, cg = 0, cb = 0, ca = 0;
        int jcr = icr, jcg = icg, jcb = icb, jca = ica;         /* a pixel's step */
        if (!pcol) {
            cr = (int)(rz * 65536.0f);
            cg = (int)(gz * 65536.0f);
            cb = (int)(bz * 65536.0f);
            ca = (int)(az * 65536.0f);
        }
        float orz = 0, ogz = 0, obz = 0, oaz = 0;
        int co_r = 0, co_g = 0, co_b = 0, co_a = 0;
        int jor = ior, jog = iog, job = iob, joa = ioa;
        if (has_ofs) {
            orz = or0 + dorx * px + dory * py;
            ogz = og0 + dogx * px + dogy * py;
            obz = ob0 + dobx * px + doby * py;
            oaz = oa0 + doax * px + doay * py;
            if (!pofs) {
                co_r = (int)(orz * 65536.0f);
                co_g = (int)(ogz * 65536.0f);
                co_b = (int)(obz * 65536.0f);
                co_a = (int)(oaz * 65536.0f);
            }
        }
        u32 *frow = fb + y * FBW;
        float *zrow = zb + y * FBW;
        u8 *prow = pfb + y * FBW;
        /* texture coordinates: exact every eighth pixel, straight between */
        float ua = 0, va = 0, dua = 0, dva = 0;
        int seg = 0;
        for (int x = xl; x <= xr; x++, z += dzx, uz += dux, vz += dvx, ua += dua, va += dva, seg--, cr += jcr, cg += jcg,
                 cb += jcb, ca += jca, co_r += jor, co_g += jog, co_b += job, co_a += joa) {
            if (stretch && seg <= 0) {
                static const float inv_n[8] = { 0, 1.0f, 1.0f / 2, 1.0f / 3, 1.0f / 4, 1.0f / 5, 1.0f / 6, 1.0f / 7 };
                int len = xr - x + 1;
                if (len > 8)
                    len = 8;
                float w = 1.0f / z, n = (float)(len - 1), w1 = len > 1 ? 1.0f / (z + dzx * n) : w;
                if (tpix) {
                    ua = uz * w;
                    va = vz * w;
                    dua = dva = 0;
                    if (len > 1) {
                        dua = ((uz + dux * n) * w1 - ua) * inv_n[len - 1];
                        dva = ((vz + dvx * n) * w1 - va) * inv_n[len - 1];
                    }
                }
                if (pcol || pofs) {
                    /* recomp (section 95): the colours at the stretch's two ends, each its
                     * colour / w divided by its own 1 / w */
                    float na = (float)(x - xl), nb = na + n, ks = inv_n[len - 1] * 65536.0f;
#define ENDS(c0_, d_, c_, j_) do { \
                        float ea_ = ((c0_) + (d_) * na) * w, eb_ = ((c0_) + (d_) * nb) * w1; \
                        c_ = (int)(ea_ * 65536.0f); \
                        j_ = (int)((eb_ - ea_) * ks); \
                    } while (0)
                    if (pcol) {
                        ENDS(rz, drx, cr, jcr);
                        ENDS(gz, dgx, cg, jcg);
                        ENDS(bz, dbx, cb, jcb);
                        ENDS(az, dax, ca, jca);
                    }
                    if (pofs) {
                        ENDS(orz, dorx, co_r, jor);
                        ENDS(ogz, dogx, co_g, jog);
                        ENDS(obz, dobx, co_b, job);
                        ENDS(oaz, doax, co_a, joa);
                    }
#undef ENDS
                }
                seg = len;
                if (maxl) {
                    float ax = (dux - ua * dzx) * w * tw0, bx = (dvx - va * dzx) * w * th0;
                    float ay = (duy - ua * dzy) * w * tw0, by = (dvy - va * dzy) * w * th0;
                    float r2 = ax * ax + bx * bx, r2y = ay * ay + by * by;
                    if (r2y > r2)
                        r2 = r2y;
                    r2 *= dadj2;
                    int l = 0;
                    if (r2 > 2.0f) {
                        union { float f; u32 u; } q = { r2 };
                        l = (int)((q.u >> 23) - 126) >> 1;
                        if (l > maxl)
                            l = maxl;
                    }
                    if (tri) {              /* recomp (section 106): the two levels and this pass's share */
                        float lam = (r2 > 1e-12f ? 0.5f * log2f(r2) : -64.0f) + TRI_LOD_UP;
                        if (lam < 0)
                            lam = 0;
                        if (lam > (float)maxl)
                            lam = (float)maxl;
                        int n = (int)lam;
                        float fr = lam - (float)n;
                        l = tri == 3 ? (n + 1 > maxl ? maxl : n + 1) : n;
                        tri_w = tri == 3 ? fr : 1.0f - fr;
                    }
                    if (l != lv) {
                        lv = l;
                        tpix = t->lv[l];
                        tw = t->w >> l;
                        th = t->h >> l;
                        twf = (float)tw;
                        thf = (float)th;
                    }
                }
            }
            float dz = zrow[x];
            if (plain_depth) {
                if (pass_eq ? z < dz : z <= dz)
                    continue;
            } else if (!((z > dz && pass_gt) || (z == dz && pass_eq) || (z < dz && pass_lt)))
                continue;
            if (row_out && x >= cx0 && x <= cx1)
                continue;
            /* recomp (section 95): the colours carry 8 more bits below the point through the pixel's
             * sum (0..65280 for 0..255) and are rounded once, to the nearest, as the pixel is
             * written. Before, each step cut to the whole number below (the vertex colour, the
             * filtered texel, their product, the fog's step, the blend), which made the picture
             * about 1 of 255 darker than a sum that keeps its fractions */
            int ir = (cr + 128) >> 8, ig = (cg + 128) >> 8, ib = (cb + 128) >> 8, ia = use_alpha ? (ca + 128) >> 8 : 65280;
            if ((unsigned)ir > 65280) ir = ir < 0 ? 0 : 65280;
            if ((unsigned)ig > 65280) ig = ig < 0 ? 0 : 65280;
            if ((unsigned)ib > 65280) ib = ib < 0 ? 0 : 65280;
            if ((unsigned)ia > 65280) ia = ia < 0 ? 0 : 65280;
            if (tpix) {
                u32 c = 0;
                int tr, tg_, tb, ta;            /* the texel, 0..65280 */
                if (smooth) {
                    float fu = ua * twf + 16383.5f, fv = va * thf + 16383.5f;
                    int tx = (int)fu, ty = (int)fv;
                    u32 ax = (u32)((fu - (float)tx) * 256.0f), ay = (u32)((fv - (float)ty) * 256.0f);
                    int x0i = tex_at(tx - 16384, tw, clamp_u, flip_u), x1i = tex_at(tx - 16383, tw, clamp_u, flip_u);
                    int y0i = tex_at(ty - 16384, th, clamp_v, flip_v) * tw, y1i = tex_at(ty - 16383, th, clamp_v, flip_v) * tw;
                    u32 c00 = tpix[y0i + x0i], c10 = tpix[y0i + x1i], c01 = tpix[y1i + x0i], c11 = tpix[y1i + x1i];
                    /* the four channels side by side in 64 bits: across first (16 bits each: b, r,
                     * g, a), then down (two words, 32 bits each), nothing cut between the two */
#define WIDE(c_) (((u64)(c_) & 0x00ff00ffu) | (u64)((c_) & 0xff00ff00u) << 24)
#define PAIR(h_) (((h_) & 0xffffu) | ((h_) & 0xffff0000u) << 16)
                    u64 h0 = WIDE(c00) * (256 - ax) + WIDE(c10) * ax, h1 = WIDE(c01) * (256 - ax) + WIDE(c11) * ax;
                    u64 br = PAIR(h0) * (256 - ay) + PAIR(h1) * ay, ga = PAIR(h0 >> 32) * (256 - ay) + PAIR(h1 >> 32) * ay;
#undef WIDE
#undef PAIR
                    tb = (int)((u32)br >> 8);
                    tr = (int)(br >> 40);
                    tg_ = (int)((u32)ga >> 8);
                    ta = (int)(ga >> 40);
                } else {
                    int tx = (int)(ua * twf + 16384.0f), ty = (int)(va * thf + 16384.0f);
                    if (wrap_uv) {
                        tx &= tw - 1;
                        ty &= th - 1;
                    } else {
                        tx = tex_at(tx - 16384, tw, clamp_u, flip_u);
                        ty = tex_at(ty - 16384, th, clamp_v, flip_v);
                    }
                    c = tpix[ty * tw + tx];
                    tr = (int)(c >> 16 & 255) << 8;
                    tg_ = (int)(c >> 8 & 255) << 8;
                    tb = (int)(c & 255) << 8;
                    ta = (int)(c >> 24) << 8;
                }
                if (tri) {                  /* recomp (section 106): the texel by this pass's share */
                    tr = (int)((float)tr * tri_w);
                    tg_ = (int)((float)tg_ * tri_w);
                    tb = (int)((float)tb * tri_w);
                    ta = (int)((float)ta * tri_w);
                }
                if (bump) {
                    /* a bump map: the texel is two angles (up from the surface, round it), the
                     * offset colour the light: brightness = K1 + K2 sin S + K3 cos S cos (R - Q) */
                    const float part = 1.0f / (65536.0f * 255.0f);
                    float s_ang = (float)(c >> 8 & 255) * (float)(M_PI / 2 / 256), r_ang = (float)(c & 255) * (float)(2 * M_PI / 256);
                    float k1 = (float)co_a * part, k2 = (float)co_r * part, k3 = (float)co_g * part;
                    float q_ang = (float)co_b * (float)(2 * M_PI / 256 / 65536);
                    float i_ = k1 + k2 * sinf(s_ang) + k3 * cosf(s_ang) * cosf(r_ang - q_ang);
                    int v = (int)(i_ * 65280.0f);
                    v = v < 0 ? 0 : v > 65280 ? 65280 : v;
                    tr = tg_ = tb = ta = v;
                }
                if (no_tex_alpha)
                    ta = 65280;
                /* x * y / 255, both 0..65280: the product over 65280, to the nearest */
                if (shade & 1) {
                    ir = (int)(((u32)tr * (u32)ir + 32640u) / 65280u);
                    ig = (int)(((u32)tg_ * (u32)ig + 32640u) / 65280u);
                    ib = (int)(((u32)tb * (u32)ib + 32640u) / 65280u);
                    ia = shade == 1 ? ta : (int)(((u32)ta * (u32)ia + 32640u) / 65280u);
                } else if (shade == 0) {
                    ir = tr;
                    ig = tg_;
                    ib = tb;
                    ia = ta;
                } else {
                    u32 k = (u32)ta, nk = 65280u - k;
                    ir = (int)(((u32)tr * k + (u32)ir * nk + 32640u) / 65280u);
                    ig = (int)(((u32)tg_ * k + (u32)ig * nk + 32640u) / 65280u);
                    ib = (int)(((u32)tb * k + (u32)ib * nk + 32640u) / 65280u);
                }
                if (has_ofs && !bump) {
                    ir += (co_r + 128) >> 8;
                    ig += (co_g + 128) >> 8;
                    ib += (co_b + 128) >> 8;
                    if ((unsigned)ir > 65280) ir = ir < 0 ? 0 : 65280;
                    if ((unsigned)ig > 65280) ig = ig < 0 ? 0 : 65280;
                    if ((unsigned)ib > 65280) ib = ib < 0 ? 0 : 65280;
                }
            }
            if (mode == 1 && (u32)ia < alpha_ref << 8)
                continue;
            if (fog_lut) {
                int f = (int)fog_at(z);
                if (fog_mode == 3) {
                    ir = fcr << 8;
                    ig = fcg << 8;
                    ib = fcb << 8;
                    ia = f << 8;
                } else if (f) {
                    f += f >> 7;
                    ir += ((fcr << 8) - ir) * f >> 8;
                    ig += ((fcg << 8) - ig) * f >> 8;
                    ib += ((fcb << 8) - ib) * f >> 8;
                }
            } else if (fog_vert) {
                int f = (co_a + 128) >> 16;
                f = f < 0 ? 0 : f > 255 ? 256 : f + (f >> 7);
                ir += ((fcr << 8) - ir) * f >> 8;
                ig += ((fcg << 8) - ig) * f >> 8;
                ib += ((fcb << 8) - ib) * f >> 8;
            }
            if (tshadow && tvol_inside(x, y, z)) {
                ir = ir * tg.shadow_scale >> 8;
                ig = ig * tg.shadow_scale >> 8;
                ib = ib * tg.shadow_scale >> 8;
            }
            if (mode == 2) {
                if (th_px_on) {                 /* recomp (section 166): kept, blended by px_resolve */
                    if (sf == 4 && df == 5 && ia == 0)
                        continue;
                    if (th_px_n == th_px_cap) {
                        th_px_cap = th_px_cap ? th_px_cap * 2 : 1u << 16;
                        th_px = realloc(th_px, (size_t)th_px_cap * sizeof *th_px);
                        if (!th_px) {
                            fprintf(stderr, "view: no memory\n");
                            exit(1);
                        }
                    }
                    s32 *h = th_px_head + (y - band_lo) * FBW + x;
                    tpx *q = th_px + th_px_n;
                    q->z = z;
                    q->tri = th_px_tri;
                    q->next = *h;
                    q->r = (u16)ir;
                    q->g = (u16)ig;
                    q->b = (u16)ib;
                    q->a = (u16)ia;
                    q->sf = (u8)sf;
                    q->df = (u8)df;
                    *h = (s32)th_px_n++;
                    continue;
                }
                if (!px_blend(frow[x], &ir, &ig, &ib, ia, sf, df))
                    continue;
            } else
                prow[x] = takes_shadow;
            frow[x] = (u32)((ir + 128) >> 8) << 16 | (u32)((ig + 128) >> 8) << 8 | (u32)((ib + 128) >> 8);
            if (zwrite)
                zrow[x] = z;
        }
    }
}

/* a volume triangle's depth as a plane over the screen, and the rows it covers */
typedef struct vspan {
    edges e;
    float dzx, dzy;
    double er[3], qr[3], qs[3];
} vspan;

static int vspan_set(vspan *s, const vtri *t, int lo, int hi)
{
    if (!edges_set(&s->e, t->x[0], t->y[0], t->x[1], t->y[1], t->x[2], t->y[2], lo, hi))
        return 0;
    double d1x = (double)t->x[1] - t->x[0], d1y = (double)t->y[1] - t->y[0], d2x = (double)t->x[2] - t->x[0],
           d2y = (double)t->y[2] - t->y[0];
    double det = d1x * d2y - d2x * d1y;
    if (det == 0)
        return 0;
    double z1 = (double)t->z[1] - t->z[0], z2 = (double)t->z[2] - t->z[0];
    s->dzx = (float)((z1 * d2y - z2 * d1y) / det);
    s->dzy = (float)((z2 * d1x - z1 * d2x) / det);
    for (int k = 0; k < 3; k++) {
        s->er[k] = s->e.ec[k];
        s->qr[k] = s->e.ea[k] != 0 ? -s->e.ec[k] / s->e.ea[k] : 0;
        s->qs[k] = s->e.ea[k] != 0 ? -s->e.eb[k] / s->e.ea[k] : 0;
    }
    return 1;
}

static inline void vspan_next(vspan *s)
{
    for (int k = 0; k < 3; k++) {
        s->er[k] += s->e.eb[k];
        s->qr[k] += s->qs[k];
    }
}

/* One modifier volume in a band. The chip's rule, as its public
 * description gives it: a pixel is inside a volume when an odd number of
 * the volume's triangles lie in front of what is drawn there. */
static void volume_band(const scene *sc, const vol *v, int lo, int hi)
{
    int x0 = v->x0 < 0 ? 0 : v->x0, x1 = v->x1 > tg.w - 1 ? tg.w - 1 : v->x1;
    int y0 = v->y0 < lo ? lo : v->y0, y1 = v->y1 > hi ? hi : v->y1;
    if (x0 > x1 || y0 > y1)
        return;
    for (int y = y0; y <= y1; y++)
        memset(th_tog + (y - lo) * FBW + x0, 0, (size_t)(x1 - x0 + 1));
    const vtri *t = sc->vt[0] + v->first;
    for (u32 i = 0; i < v->n; i++, t++) {
        vspan s;
        if (!vspan_set(&s, t, y0, y1))
            continue;
        for (int y = s.e.ymin; y <= s.e.ymax; y++, vspan_next(&s)) {
            int xl, xr;
            if (!edges_span(&s.e, s.er, s.qr, &xl, &xr))
                continue;
            float z = t->z[0] + s.dzx * (float)(xl + 0.5 - t->x[0]) + s.dzy * (float)(y + 0.5 - t->y[0]);
            const float *zrow = zb + y * FBW;
            u8 *trow = th_tog + (y - lo) * FBW;
            for (int x = xl; x <= xr; x++, z += s.dzx)
                if (z > zrow[x])
                    trow[x] ^= 1;
        }
    }
    for (int y = y0; y <= y1; y++) {
        const u8 *trow = th_tog + (y - lo) * FBW;
        u8 *srow = stn + y * FBW;
        if (v->kind == 1) {
            for (int x = x0; x <= x1; x++)
                srow[x] |= trow[x];
        } else
            for (int x = x0; x <= x1; x++)
                srow[x] &= (u8)~trow[x];
    }
}

/* the faces of the translucent list's volumes, chained per pixel of the band */
static void tvolumes_band(const scene *sc, int lo, int hi)
{
    th_tvol = 0;
    if (!sc->vols_n[1])
        return;
    for (int i = 0; i < (hi - lo + 1) * FBW; i++)
        th_head[i] = -1;
    th_frag_n = 0;
    for (u32 n = 0; n < sc->vols_n[1]; n++) {
        const vol *v = &sc->vols[1][n];
        if (v->kind != 1 || v->y1 < lo || v->y0 > hi)
            continue;
        const vtri *t = sc->vt[1] + v->first;
        for (u32 i = 0; i < v->n; i++, t++) {
            vspan s;
            if (!vspan_set(&s, t, lo, hi))
                continue;
            for (int y = s.e.ymin; y <= s.e.ymax; y++, vspan_next(&s)) {
                int xl, xr;
                if (!edges_span(&s.e, s.er, s.qr, &xl, &xr))
                    continue;
                float z = t->z[0] + s.dzx * (float)(xl + 0.5 - t->x[0]) + s.dzy * (float)(y + 0.5 - t->y[0]);
                const float *zrow = zb + y * FBW;
                s32 *hrow = th_head + (y - lo) * FBW;
                for (int x = xl; x <= xr; x++, z += s.dzx) {
                    if (z <= zrow[x])
                        continue;       /* behind what is opaque there: no translucent pixel can be behind it */
                    if (th_frag_n == th_frag_cap) {
                        u32 cap = th_frag_cap ? th_frag_cap * 2 : 16384;
                        frag *nf = realloc(th_frag, (size_t)cap * sizeof *nf);
                        if (!nf)
                            return;
                        th_frag = nf;
                        th_frag_cap = cap;
                    }
                    frag *g = &th_frag[th_frag_n];
                    g->z = z;
                    g->vol = n;
                    g->next = hrow[x];
                    hrow[x] = (s32)th_frag_n++;
                    th_tvol = 1;
                }
            }
        }
    }
}

/* ---- from the ELAN's view space to the screen ---- */

typedef struct tlctx {
    const xform *xf;
    dtri *out;
    u32 n, st;
    int flat;
    float near_z;
    u32 spare;                          /* recomp: tri_room's spare left for the guard band's pieces */
    u32 gl;                             /* recomp (section 67): the strip's record + 1 when the GPU lights it */
    int recut;                          /* recomp (section 98): a triangle the GPU was to light needs cutting */
    int face;                           /* recomp (section 144): the triangle in hand's (dtri.face) */
} tlctx;

/* recomp: the guard band. A triangle cut at the near plane, or one close to
 * the eye, can reach millions of pixels past the screen: past GUARD_FAR the
 * rasterizers' floats no longer place its edges to the pixel, and tri_fill
 * and vol_tri leave such a triangle out. Left out, the sky above a victory
 * pose's low camera was the background plane's black. So such a triangle
 * is cut in view space, as the near plane cuts it, at four planes GUARD
 * pixels outside the target: what lies on the screen is the same, and its
 * pieces stay small. A triangle within GUARD_FAR is drawn as before. */
#define GUARD 4096.0f
#define GUARD_FAR 1e6f
/* a strip's triangles: n vertices make at most n - 2, each cut by the near
 * plane into at most two; the guard band cuts one into at most six, its
 * four more from a spare the strip shares (four a triangle, at most 64:
 * most strips never use it, and room for six each grew the game by 100 MB) */
static inline u32 tri_spare(u32 n)
{
    return n > 2 ? 4 * (n - 2 < 16 ? n - 2 : 16) : 0;
}

static inline u32 tri_room(u32 n)
{
    return n > 2 ? 2 * (n - 2) + tri_spare(n) : 0;
}

_Static_assert(sizeof(vv) == RV_FLOATS * sizeof(float), "vv is RV_FLOATS floats");

/* where a view-space point (X, Y, Z; Z above the near plane) is from guard
 * plane k: 0 or more is inside (x >= -GUARD, x <= PASS_W + GUARD, y ...) */
static inline float guard_dist(const xform *xf, int k, const float *p)
{
    switch (k) {
    case 0: return xf->sx * p[0] + (xf->cx + GUARD) * p[2];
    case 1: return (PASS_W + GUARD - xf->cx) * p[2] - xf->sx * p[0];
    case 2: return xf->sy * p[1] + (xf->cy + GUARD) * p[2];
    default: return (FBH + GUARD - xf->cy) * p[2] - xf->sy * p[1];
    }
}

/* a convex polygon of n points of `floats` floats (X, Y, Z first) through
 * the four guard planes, into out (room for n + 4); returns its points */
static int guard_cut(const xform *xf, const float *in, int n, float *out, int floats)
{
    float buf[2][8 * RV_FLOATS];
    const float *src = in;
    for (int k = 0; k < 4 && n >= 3; k++) {
        float *dst = k == 3 ? out : buf[k & 1];
        int m = 0;
        for (int i = 0; i < n; i++) {
            const float *p = src + i * floats, *q = src + (i + 1) % n * floats;
            float dp = guard_dist(xf, k, p), dq = guard_dist(xf, k, q);
            if (dp >= 0)
                memcpy(dst + m++ * floats, p, (size_t)floats * sizeof(float));
            if ((dp >= 0) != (dq >= 0)) {
                float t = dp / (dp - dq), *r = dst + m++ * floats;
                for (int f = 0; f < floats; f++)
                    r[f] = p[f] + (q[f] - p[f]) * t;
            }
        }
        n = m;
        src = dst;
    }
    if (src != out)
        memcpy(out, src, (size_t)(n > 0 ? n : 0) * floats * sizeof(float));
    return n >= 3 ? n : 0;
}

static inline int beyond_guard(const float *x, const float *y, int n, int stride)
{
    for (int i = 0; i < n; i++)
        if (!(x[i * stride] > -GUARD_FAR && x[i * stride] < GUARD_FAR && y[i * stride] > -GUARD_FAR &&
              y[i * stride] < GUARD_FAR))
            return 1;
    return 0;
}

static inline void project(const xform *xf, const vv *p, rv *o)
{
    float z = 1.0f / p->Z;
    o->x = xf->cx + xf->sx * p->X * z;
    o->y = xf->cy + xf->sy * p->Y * z;
    o->z = z;
    memcpy(&o->u, &p->u, (RV_FLOATS - 3) * sizeof(float));
}

/* fills a triangle's record; 0 when it cannot be seen */
static inline int tri_fill(dtri *d, const rv *a, const rv *b, const rv *c, u32 st, u32 gl, int face)
{
    float lox = a->x < b->x ? a->x : b->x, hix = a->x > b->x ? a->x : b->x;
    float loy = a->y < b->y ? a->y : b->y, hiy = a->y > b->y ? a->y : b->y;
    if (c->x < lox) lox = c->x;
    if (c->x > hix) hix = c->x;
    if (c->y < loy) loy = c->y;
    if (c->y > hiy) hiy = c->y;
    /* off every target, or not a number */
    if (!(hix >= keep_left && lox < PASS_W && hiy >= 0 && loy < FBH && lox > -GUARD_FAR && hix < GUARD_FAR &&
          loy > -GUARD_FAR && hiy < GUARD_FAR))
        return 0;
    d->v[0] = *a;
    d->v[1] = *b;
    d->v[2] = *c;
    d->st = st;
    d->gl = gl;
    d->spr = 0;
    d->face = face;
    d->su = d->sv = 0;                  /* recomp (section 153): strip_job says otherwise */
    d->mdl = 1;                         /* recomp (section 118): emit says otherwise */
    d->key = (a->z + b->z + c->z) * (1.0f / 3);
    d->ylo = (s16)(loy < 0 ? 0 : (int)loy);
    d->yhi = (s16)(hiy > FBH - 1 ? FBH - 1 : (int)hiy);
    return 1;
}

/* recomp: a polygon (already turned the kept way) that reaches past
 * GUARD_FAR, cut at the guard band; its pieces as a fan */
static void tri_guard(tlctx *c, const vv *poly, int n)
{
    vv cut[8];
    rv o[8];
    n = guard_cut(c->xf, &poly->X, n, &cut[0].X, RV_FLOATS);
    for (int i = 0; i < n; i++)
        project(c->xf, &cut[i], &o[i]);
    u32 made = 0;                       /* the triangle's own two, then the spare */
    for (int i = 2; i < n && made < 2 + c->spare; i++) {
        u32 one = (u32)tri_fill(&c->out[c->n], &o[0], &o[i - 1], &o[i], c->st, c->gl, c->face);
        c->n += one;
        made += one;
    }
    if (made > 2)
        c->spare -= made - 2;
}

/* recomp (the picture between two frames, docs/design.md section 144): the board leaves a triangle
 * out when it turns the wrong way on the screen in this frame. A picture drawn between this frame
 * and the one before has the model in another pose: a triangle that turned the right way only then
 * is missing from it, and one that turns the right way only now shows its back where the missing
 * one would have covered it (a spike at a fighter's elbow). So while the host asks (view_host_tween)
 * a triangle that turned the right way in either frame is handed on, with the way it is to turn
 * (face), and the host leaves it out by the pose it draws; at this frame's own pose that is the
 * board's own choice. */
static int tw_on, tw_live;

void view_host_tween(int on)
{
    __atomic_store_n(&tw_on, on != 0, __ATOMIC_RELAXED);
}

/* o: a polygon's first three corners on the screen. 0: left out */
static int face_ask(tlctx *c, const rv *o, int keep)
{
    float now = ((o[1].x - o[0].x) * (o[2].y - o[0].y) - (o[2].x - o[0].x) * (o[1].y - o[0].y)) * (float)keep;
    if (!tw_live)
        return now > 0;
    c->face = keep;
    if (now > 0)
        return 1;
    if (o[0].mw == 0 || o[1].mw == 0 || o[2].mw == 0)
        return 0;
    float x0 = o[0].mx / o[0].mw, y0 = o[0].my / o[0].mw;
    float x1 = o[1].mx / o[1].mw, y1 = o[1].my / o[1].mw;
    float x2 = o[2].mx / o[2].mw, y2 = o[2].my / o[2].mw;
    return ((x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)) * (float)keep > 0;
}

/* keep: 0 both faces; +1 or -1 only the triangles that turn that way on
 * the screen (culling by the strip's control word) */
static void tri_view(tlctx *c, const vv *a, const vv *b, const vv *cc, int keep)
{
    float nz = c->near_z;
    vv fa, fb_;
    c->face = 0;
    if (c->flat) {
        /* one colour for the triangle: its last vertex's */
        fa = *a;
        fb_ = *b;
        memcpy(&fa.r, &cc->r, 8 * sizeof(float));
        memcpy(&fb_.r, &cc->r, 8 * sizeof(float));
        a = &fa;
        b = &fb_;
    }
    const vv *in[3] = { a, b, cc };
    int inside = (a->Z >= nz) + (b->Z >= nz) + (cc->Z >= nz);
    if (inside == 0)
        return;
    rv o[4];
    if (inside == 3) {
        project(c->xf, a, &o[0]);
        project(c->xf, b, &o[1]);
        project(c->xf, cc, &o[2]);
        if (keep && !face_ask(c, o, keep))
            return;
        if (beyond_guard(&o[0].x, &o[0].y, 3, RV_FLOATS)) {     /* recomp: the guard band */
            if (c->gl) {
                c->recut = 1;           /* recomp (section 98): strip_job lights the strip itself */
                return;
            }
            vv poly[3] = { *a, *b, *cc };
            tri_guard(c, poly, 3);
            return;
        }
        c->n += (u32)tri_fill(&c->out[c->n], &o[0], &o[1], &o[2], c->st, c->gl, c->face);
        return;
    }
    if (c->gl) {
        /* recomp (section 98): cut by the near plane. The board lights a model's vertices and
         * cuts afterwards, so a cut point's color lies between its two vertices' colors. The
         * GPU would light the cut point itself (its normal and place lie between), which is
         * another color where a highlight or a spot's cone is near: on the wooden ring's floor
         * under the camera it was up to 20 of 255 off. strip_job lights such a strip itself */
        c->recut = 1;
        return;
    }
    vv cl[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const vv *p = in[i], *q = in[(i + 1) % 3];
        int pin = p->Z >= nz, qin = q->Z >= nz;
        if (pin)
            cl[n++] = *p;
        if (pin != qin) {
            float t = (nz - p->Z) / (q->Z - p->Z);
            vv *r = &cl[n++];
            const float *fp = &p->X, *fq = &q->X;
            float *fr = &r->X;
            for (int k = 0; k < RV_FLOATS; k++)
                fr[k] = fp[k] + (fq[k] - fp[k]) * t;
            r->Z = nz;
        }
    }
    for (int i = 0; i < n; i++)
        project(c->xf, &cl[i], &o[i]);
    if (keep && n >= 3 && !face_ask(c, o, keep))
        return;
    if (beyond_guard(&o[0].x, &o[0].y, n, RV_FLOATS)) {         /* recomp: the guard band */
        tri_guard(c, cl, n);
        return;
    }
    for (int i = 2; i < n; i++)
        c->n += (u32)tri_fill(&c->out[c->n], &o[0], &o[i - 1], &o[i], c->st, c->gl, c->face);
}

/* recomp (motion vectors, docs/design.md section 117): a strip record's place in the frame before,
 * found before the strips are worked through (motion_begin) */
typedef struct mjob {
    const float *m;         /* that frame's vertex matrix for it (12) and its projection (sx, cx, sy, cy); NULL: none */
    const u8 *v;            /* its vertices as they were then; NULL: the same bytes as now */
    /* recomp (section 146): what lit it then: its normal matrix, what was added to its environment-mapped
     * coordinates, its light set's number among that frame's */
    const float *nm;
    float env_u, env_v;
    u32 ls;
    float su, sv;           /* recomp (section 153): what its texture has scrolled by since then (motion_scroll) */
    /* recomp (section 153): a texture changed for another (motion_fade): the texture word it had before the
     * one it has, 0: none known; the frames it has had this one before this frame, and had that one */
    u32 ptcw;
    u8 since, held;
} mjob;
static int mo_scrolled;     /* a record of this scene has scrolled */
/* recomp (section 153): the scene's states whose texture is to be mixed with the one before it: that
 * texture, and the share of the new one at the frame before and at this frame (two floats a state) */
static const struct tex **mo_st_was;
static float *mo_st_fade;
static u32 mo_st_was_cap, mo_st_fade_cap, mo_st_n;
static int mo_fading;

/* recomp (section 146): a normal of length 1 in two floats (an octahedron's faces laid flat) and back.
 * A vertex the GPU lights has two colour floats it does not use (a and oa), and its normal of the frame
 * before goes there; such a vertex is never cut (section 98), so nothing ever lies between two of them */
static inline void oct_put(float x, float y, float z, float *a, float *b)
{
    float s = fabsf(x) + fabsf(y) + fabsf(z);
    if (!(s > 0)) {
        *a = *b = 8.0f;
        return;
    }
    x /= s;
    y /= s;
    if (z < 0) {
        float ox = (1.0f - fabsf(y)) * (x < 0 ? -1.0f : 1.0f), oy = (1.0f - fabsf(x)) * (y < 0 ? -1.0f : 1.0f);
        x = ox;
        y = oy;
    }
    *a = x;
    *b = y;
}

static inline void oct_get(float a, float b, float *n)
{
    float z = 1.0f - fabsf(a) - fabsf(b);
    if (z < 0) {
        float ox = (1.0f - fabsf(b)) * (a < 0 ? -1.0f : 1.0f), oy = (1.0f - fabsf(a)) * (b < 0 ? -1.0f : 1.0f);
        a = ox;
        b = oy;
    }
    float len = sqrtf(a * a + b * b + z * z);
    n[0] = a / len;
    n[1] = b / len;
    n[2] = z / len;
}
static mjob *mo_use;        /* a strip record's, while mo_live */
static int mo_live;         /* the scene being drawn is given them */

static int vertex_bytes(u32 format)
{
    if (bytes_lo && bytes_hi)
        return (int)(g_r32(bytes_lo + 4 * (format & 0x1f)) + g_r32(bytes_hi + 4 * (format >> 5 & 0x1f)));
    return 16 + (format & 4 ? 16 : 0) + (format & 8 ? 8 : 0) + (format & 0x40 ? 8 : 0) + (format & 0x100 ? 16 : 0);
}

/* One strip of a compiled model: its vertices through the vertex matrix,
 * the lights, the near plane and the projection, into the room kept for
 * its triangles. Runs on any thread. */
static void strip_job(scene *sc, sjob *j)
{
    const xform *xf = &sc->xf[j->xf];
    const lightset *ls = &sc->ls[j->ls];
    const u8 *p = sc->vcopy + j->voff;
    u32 format = j->format;
    int size = j->size;
    int has_uv = format >> 3 & 1, has_col = format >> 6 & 1, bumped = format >> 8 & 1;
    int uv_at = 16 + (format & 4 ? 16 : 0), col_at = uv_at + (has_uv ? 8 : 0);
    float br = (float)(j->base >> 16 & 255), bg = (float)(j->base >> 8 & 255), bb = (float)(j->base & 255);
    float ba = (float)(j->base >> 24);
    float sr = (float)(j->offset >> 16 & 255), sg = (float)(j->offset >> 8 & 255), sb = (float)(j->offset & 255);
    /* recomp (sections 93 and 98): the highlight: the material's offset color times the lights,
     * into the base color, by the gloss byte's own number (a small float: 3 bits of exponent, 5
     * of fraction; the library's table of bytes gives its rows' numbers by it: 0x60 is 4, 0x68 5,
     * 0x88 10) */
    int spec = (j->offset & 0xffffff) && !j->unlit;
    float gloss = spec ? ldexpf(1.0f + (float)(j->gloss & 31) / 32.0f, (j->gloss >> 5) - 1) : 0;
    const float *m = xf->m, *nm = xf->n;
    tlctx c = { xf, sc->tris[j->k] + j->first, 0, j->st, j->flat, xf->near_z > 0 ? xf->near_z : 0.05f,
                tri_spare(j->count), 0, 0, 0 };
    /* recomp (section 67): the GPU lights a strip whose every vertex would be lit below: no
     * vertex with colours of its own, no bump map, and not a material that only takes its base
     * colour. Its record says what the lights need of the material */
    int gl = sc->gl_on && !bumped && !(j->unlit && !j->env);
    if (gl && has_col)
        for (u32 i = 0; i < j->count; i++)
            if (*(const u32 *)(p + (size_t)i * (size_t)size + col_at)) {
                gl = 0;
                break;
            }
    if (gl) {
        float *rec = sc->gl_rec + (size_t)(j - sc->jobs) * VIEW_GPU_LIT_FLOATS;
        rec[0] = br; rec[1] = bg; rec[2] = bb; rec[3] = ba;
        rec[4] = sr; rec[5] = sg; rec[6] = sb;
        rec[7] = gloss;                         /* recomp (section 98): the highlight's power; 0: none */
        rec[8] = (float)j->ls;
        rec[9] = j->unlit ? 1.0f : 0.0f;
        rec[10] = j->use_ofs && j->k != 2 ? 1.0f : 0.0f;    /* recomp (sections 93 and 167): light over full has an offset color to go into */
        rec[11] = 0;
        c.gl = (u32)(j - sc->jobs) + 1;
    }
    /* recomp (section 117): the frame before's matrix and projection for this strip record, and its
     * vertices then where the game has moved them since */
    const float *pm = mo_live ? mo_use[j - sc->jobs].m : NULL;
    const u8 *pv = mo_live ? mo_use[j - sc->jobs].v : NULL;
    /* recomp (section 146): its normal matrix then, while the host asks for a picture between */
    const float *pnm = pm && tw_live ? mo_use[j - sc->jobs].nm : NULL;
again:;
    int keep = j->keep, odd = 0;
    vv first, before, prev;             /* the strip's first vertex, and the last two */
    memset(&first, 0, sizeof first);
    before = prev = first;
    int have = 0;
    for (u32 i = 0; i < j->count; i++, p += size) {
        u32 ctl = *(const u32 *)p;
        const float *f = (const float *)(p + 4);
        vv v;
        v.X = f[0] * m[0] + f[1] * m[3] + f[2] * m[6] + m[9];
        v.Y = f[0] * m[1] + f[1] * m[4] + f[2] * m[7] + m[10];
        v.Z = f[0] * m[2] + f[1] * m[5] + f[2] * m[8] + m[11];
        if (pm) {                       /* recomp (section 117) */
            const float *g = pv ? (const float *)(pv + (size_t)i * (size_t)size + 4) : f;
            float PX = g[0] * pm[0] + g[1] * pm[3] + g[2] * pm[6] + pm[9];
            float PY = g[0] * pm[1] + g[1] * pm[4] + g[2] * pm[7] + pm[10];
            float PZ = g[0] * pm[2] + g[1] * pm[5] + g[2] * pm[8] + pm[11];
            v.mx = pm[13] * PZ + pm[12] * PX;
            v.my = pm[15] * PZ + pm[14] * PY;
            v.mw = PZ;
            if (!(fabsf(v.mx) < 1e30f && fabsf(v.my) < 1e30f && fabsf(v.mw) < 1e30f))
                v.mx = v.my = v.mw = 0;
        } else
            v.mx = v.my = v.mw = 0;
        if (has_uv) {
            v.u = *(const float *)(p + uv_at);
            v.v = *(const float *)(p + uv_at + 4);
            if (!(fabsf(v.u) < 1e4f)) v.u = 0;
            if (!(fabsf(v.v) < 1e4f)) v.v = 0;
        } else
            v.u = v.v = 0;
        v.or_ = v.og = v.ob = v.oa = 0;
        u32 cb = has_col && !bumped ? *(const u32 *)(p + col_at) : 0, co = cb ? *(const u32 *)(p + col_at + 4) : 0;
        if (cb) {
            /* colours of its own, base and offset (the two words are zero in the fighters' skinned strips) */
            v.r = (float)(cb >> 16 & 255);
            v.g = (float)(cb >> 8 & 255);
            v.b = (float)(cb & 255);
            v.a = (float)(cb >> 24);
            v.or_ = (float)(co >> 16 & 255);
            v.og = (float)(co >> 8 & 255);
            v.ob = (float)(co & 255);
            v.oa = (float)(co >> 24);
            if (j->env) {
                /* recomp (docs/design.md section 99): and its coordinates from its normal when
                 * the material asks for them, as for a vertex the lights reach (below). Without
                 * them every vertex of such a strip had the texture's corner: the cage's lamp
                 * (a glow in its own colors, the texture laid on by the normals) was dark */
                float nx = (float)(s8)ctl, ny = (float)(s8)(ctl >> 8), nzz = (float)(s8)(ctl >> 16);
                float gx = nx * nm[0] + ny * nm[1] + nzz * nm[2];
                float gy = nx * nm[3] + ny * nm[4] + nzz * nm[5];
                float gz = nx * nm[6] + ny * nm[7] + nzz * nm[8];
                float len = sqrtf(gx * gx + gy * gy + gz * gz);
                if (len > 0) {
                    v.u = (gx / len + 1.0f) * 0.5f + xf->env_u;
                    v.v = (gy / len + 1.0f) * 0.5f + xf->env_v;
                }
            }
        } else if (j->unlit && !j->env) {
            v.r = br;
            v.g = bg;
            v.b = bb;
            v.a = ba;
        } else {
            /* the lights, per vertex, in the game's view space (the normal
             * matrix goes there; the vertex matrix has x and z turned round) */
            float nx = (float)(s8)ctl, ny = (float)(s8)(ctl >> 8), nzz = (float)(s8)(ctl >> 16);
            float gx = nx * nm[0] + ny * nm[1] + nzz * nm[2];
            float gy = nx * nm[3] + ny * nm[4] + nzz * nm[5];
            float gz = nx * nm[6] + ny * nm[7] + nzz * nm[8];
            float len = sqrtf(gx * gx + gy * gy + gz * gz);
            if (gl) {
                /* recomp (section 67): the lights are the GPU's: the normal and the point go on in
                 * the colours' place (a triangle of one colour takes its last vertex's, and the near
                 * plane's cut goes between two vertices', as with colours) */
                if (len > 0) {
                    float il = 1.0f / len;
                    gx *= il; gy *= il; gz *= il;
                } else
                    gx = gy = gz = 0;
                v.r = gx; v.g = gy; v.b = gz; v.a = 0;
                v.or_ = v.X; v.og = v.Y; v.ob = v.Z; v.oa = 0;
                v.a = 8.0f;             /* (section 146: no normal of the frame before) */
                if (pnm) {
                    /* recomp (section 146): the normal it had in the frame before */
                    u32 was = pv ? *(const u32 *)(pv + (size_t)i * (size_t)size) : ctl;
                    float wx = (float)(s8)was, wy = (float)(s8)(was >> 8), wz = (float)(s8)(was >> 16);
                    oct_put(wx * pnm[0] + wy * pnm[1] + wz * pnm[2], wx * pnm[3] + wy * pnm[4] + wz * pnm[5],
                            wx * pnm[6] + wy * pnm[7] + wz * pnm[8], &v.a, &v.oa);
                }
                if (j->env && len > 0) {
                    v.u = (gx + 1.0f) * 0.5f + xf->env_u;
                    v.v = (gy + 1.0f) * 0.5f + xf->env_v;
                }
                goto lit_done;
            }
            float lr = ls->amb[0], lg = ls->amb[1], lb = ls->amb[2];
            float la = 0;                       /* recomp: what the lights add to the alpha, of 1 */
            float qr = 0, qg = 0, qb = 0;       /* recomp (section 93): the highlight, which goes into the base color */
            float ex = 0, ey = 0, ez = 0;       /* from the vertex to the eye */
            float k2 = 0, k3 = 1, q_ang = 0;    /* a bump map's light */
            if (len > 0) {
                float il = 1.0f / len;
                gx *= il; gy *= il; gz *= il;
                if (spec) {
                    float el = sqrtf(v.X * v.X + v.Y * v.Y + v.Z * v.Z);
                    if (el > 0) {
                        ex = v.X / el;
                        ey = -v.Y / el;
                        ez = v.Z / el;
                    }
                }
                for (int k = 0; k < 15; k++) {
                    const light *l = &ls->l[k];
                    if (!l->on)
                        continue;
                    float d, at = 1, tx, ty, tz;        /* t: towards the light */
                    if (l->point) {
                        float dx = l->pos[0] + v.X, dy = l->pos[1] - v.Y, dz = l->pos[2] + v.Z;
                        float dist = sqrtf(dx * dx + dy * dy + dz * dz);
                        if (dist <= 0)
                            continue;
                        tx = dx / dist; ty = dy / dist; tz = dz / dist;
                        at = l->linear ? l->ka * dist + l->kb : l->ka / dist + l->kb;
                        at = at < 0 ? 0 : at > 1 ? 1 : at;
                    } else {
                        tx = -l->dir[0]; ty = -l->dir[1]; tz = -l->dir[2];     /* dir: the way the light travels */
                    }
                    /* recomp: a spot light's cone: full inside it, nothing outside, as section 64
                     * read the two numbers for the light that goes to the alpha. It holds for a
                     * light that goes to the colour as well (docs/design.md section 89): a
                     * light's amount is one sum, and its routing says only where the amount
                     * goes. Before, such a spot lit all round itself like a point light */
                    float cone = 1;
                    if (l->point && l->ck != 0) {
                        float cs = -(tx * l->dir[0] + ty * l->dir[1] + tz * l->dir[2]);
                        cone = l->ck > 0 ? l->ck * cs + l->cb : l->ck * (1 - cs) + l->cb;
                        cone = cone < 0 ? 0 : cone > 1 ? 1 : cone;
                    }
                    if ((l->route & 6) == 4) {
                        /* recomp: a light whose amount goes to the alpha and not to the colour
                         * (routing 4 and 5 add it, 12 and 13 take it away). The game's extra
                         * light is one: a spot at the camera's eye that looks at the fighters
                         * (extra_light_spot_set: SPECIAL_EFFECT, ALPHADIFF_SUB), on while the
                         * stage's objects near the ring are drawn as translucent
                         * (stage_task_exec), so that what stands in the line of sight is seen
                         * through. Its amount: the colour's red, times the fall with distance,
                         * times the cone; SPECIAL_EFFECT (and the two routings named for the
                         * fall alone) without the surface's angle to the light: the game fades
                         * the lens flare's pieces, which face the camera, with a parallel light
                         * of this kind from the side (extra_light_parallel_set). The amount is
                         * added to the material's alpha or taken from it, as the routings are
                         * named. docs/design.md section 64 */
                        float amt = l->col[0] * at;
                        if (l->point && l->ck != 0)
                            amt *= cone;
                        if (l->dmode != 3 && !(l->route & 1)) {
                            float nl = gx * tx + gy * ty + gz * tz;
                            amt *= nl > 0 ? nl : 0;
                        }
                        la += l->route & 8 ? -amt : amt;
                        continue;
                    }
                    at *= cone;                 /* the colour's light and its highlight: inside the cone only */
                    d = (gx * tx + gy * ty + gz * tz) * at;
                    if (d > 0) {
                        lr += l->col[0] * d;
                        lg += l->col[1] * d;
                        lb += l->col[2] * d;
                    }
                    if (spec) {
                        /* the eye's direction mirrored at the surface, against the way to the light,
                         * to the gloss's power; whichever side of the surface the light is on. (Until
                         * section 98 the highlight was the library's own curve, object_put_init's,
                         * into the offset color: twice the power, and not where the chip's words
                         * send it) */
                        float ne = gx * ex + gy * ey + gz * ez;
                        float rl = (2 * ne * gx - ex) * tx + (2 * ne * gy - ey) * ty + (2 * ne * gz - ez) * tz;
                        if (rl > 0) {
                            float s = powf(rl > 1 ? 1 : rl, gloss) * at;
                            qr += l->col[0] * s;
                            qg += l->col[1] * s;
                            qb += l->col[2] * s;
                        }
                    }
                    if (bumped && k == 0) {
                        /* the light a bump map takes, as the library's own bump sender packs it
                         * (bump_strip_send): how high the light stands over the surface, and where
                         * round it in the plane of the two vectors each vertex carries */
                        u32 tw_ = *(const u32 *)(p + 28), bw_ = *(const u32 *)(p + 32);
                        float t0 = (float)(s8)tw_, t1 = (float)(s8)(tw_ >> 8), t2 = (float)(s8)(tw_ >> 16);
                        float b0 = (float)(s8)bw_, b1 = (float)(s8)(bw_ >> 8), b2 = (float)(s8)(bw_ >> 16);
                        float ttx = t0 * nm[0] + t1 * nm[1] + t2 * nm[2], tty = t0 * nm[3] + t1 * nm[4] + t2 * nm[5];
                        float ttz = t0 * nm[6] + t1 * nm[7] + t2 * nm[8];
                        float bbx = b0 * nm[0] + b1 * nm[1] + b2 * nm[2], bby = b0 * nm[3] + b1 * nm[4] + b2 * nm[5];
                        float bbz = b0 * nm[6] + b1 * nm[7] + b2 * nm[8];
                        float nl = gx * tx + gy * ty + gz * tz;
                        nl = nl < 0 ? 0 : nl > 1 ? 1 : nl;
                        k2 = nl;
                        k3 = sqrtf(1 - nl * nl);
                        q_ang = atan2f(bbx * tx + bby * ty + bbz * tz, ttx * tx + tty * ty + ttz * tz);
                    }
                }
            }
            float xr = 0, xg = 0, xb = 0;       /* recomp (section 93): what is over full, for the offset color */
            if (!j->unlit) {
                /* recomp (sections 93 and 98): the product is held to full, not the lights' sum;
                 * and what is over goes into the offset color where the light set asks for it
                 * and the polygon has one. (Until section 98 the sum was held to 1 first, which
                 * left a material made to be lit over full, a white cloth of 80 % under 140 % of
                 * light, at its own color) */
                v.r = br * lr + sr * qr;
                v.g = bg * lg + sg * qg;
                v.b = bb * lb + sb * qb;
                /* recomp (section 167): not on the translucent list: a real board shows a fighter's hair, lit
                 * over full like the skin beside it, in its texture's own color with no pale cap. A rule
                 * that fits the pictures; why the chips do so is not known */
                if (ls->over && j->use_ofs && j->k != 2) {
                    xr = v.r > 255 ? v.r - 255 : 0;
                    xg = v.g > 255 ? v.g - 255 : 0;
                    xb = v.b > 255 ? v.b - 255 : 0;
                }
                v.r = v.r > 255 ? 255 : v.r;
                v.g = v.g > 255 ? 255 : v.g;
                v.b = v.b > 255 ? 255 : v.b;
            } else {
                v.r = br;
                v.g = bg;
                v.b = bb;
            }
            v.a = ba + la * 255.0f;             /* recomp */
            v.a = v.a < 0 ? 0 : v.a > 255 ? 255 : v.a;
            if (xr > 0 || xg > 0 || xb > 0) {   /* recomp (section 93) */
                v.or_ = v.or_ + xr > 255 ? 255 : v.or_ + xr;
                v.og = v.og + xg > 255 ? 255 : v.og + xg;
                v.ob = v.ob + xb > 255 ? 255 : v.ob + xb;
            }
            if (bumped) {
                /* K1 the part that does not depend on the light, the rest shared out by K2 and K3 */
                u32 kw = *(const u32 *)(p + 24);
                float k1 = (float)(kw >> 8 & 255) / 255.0f, depth = (float)(kw & 255) / 255.0f;
                float q = q_ang < 0 ? q_ang + (float)(2 * M_PI) : q_ang;
                v.r = v.g = v.b = 255;
                v.oa = k1 * 255.0f;
                v.or_ = depth * k2 * 255.0f;
                v.og = depth * k3 * 255.0f;
                v.ob = q * (float)(256 / (2 * M_PI));
            }
            if (j->env && len > 0) {
                /* environment mapping as model_list_compile does it itself when the ELAN is not
                 * asked to: the normal in view space, halved and centred, plus the two offsets */
                v.u = (gx + 1.0f) * 0.5f + xf->env_u;
                v.v = (gy + 1.0f) * 0.5f + xf->env_v;
            }
        }
    lit_done:;
        /* bits 29-30: 0 the first two vertices of a strip (or of a triangle), 3 the
         * third, 1 a strip vertex, 2 a fan vertex; bit 31 the last (strip_vertex_code_1/2) */
        int code = ctl >> 29 & 3;
        if (have == 0) {
            first = prev = v;
            have = 1;
        } else if (have == 1) {
            before = prev;
            prev = v;
            have = 2;
        } else {
            if (code == 3)
                odd = 0;
            else if (code == 1)
                odd ^= 1;
            if (code == 2)
                tri_view(&c, &first, &prev, &v, keep);
            else if (code)
                tri_view(&c, &before, &prev, &v, odd ? -keep : keep);
            if (c.recut)
                break;
            if (code == 3)
                first = before;
            before = prev;
            prev = v;
        }
        if (ctl >> 31)
            have = 0;
    }
    if (c.recut) {
        /* recomp (section 98): one of its triangles is cut (tri_view): the strip again, lit here */
        gl = 0;
        c.gl = 0;
        c.recut = 0;
        c.n = 0;
        c.spare = tri_spare(j->count);
        p = sc->vcopy + j->voff;
        goto again;
    }
    if (tw_live && sc->gl_on) {
        /* recomp (section 146): what the host needs to light this strip as in the frame before (view.h,
         * lit_was). gpu_export adds the wide picture's shift to the projection's center */
        float *was = sc->tw_rec + (size_t)(j - sc->jobs) * VIEW_GPU_WAS_FLOATS;
        memset(was, 0, VIEW_GPU_WAS_FLOATS * sizeof(float));
        if (gl && pnm) {
            const mjob *u = &mo_use[j - sc->jobs];
            was[0] = 1.0f;
            memcpy(was + 1, pm + 12, 4 * sizeof(float));
            was[5] = (float)u->ls;
            was[6] = j->env ? 1.0f : 0.0f;
            was[7] = u->env_u;
            was[8] = u->env_v;
        }
    }
    if (mo_live && (mo_use[j - sc->jobs].su != 0 || mo_use[j - sc->jobs].sv != 0)) {
        /* recomp (section 153): its texture has scrolled since the frame before */
        const mjob *u = &mo_use[j - sc->jobs];
        dtri *t = sc->tris[j->k] + j->first;
        for (u32 i = 0; i < c.n; i++) {
            t[i].su = u->su;
            t[i].sv = u->sv;
        }
    }
    sc->runs[j->k][j->run].n = c.n;
}

static void strip_job_item(int i, void *arg)
{
    scene *sc = arg;
    strip_job(sc, &sc->jobs[i]);
}

/* ---- collecting a scene ---- */

static u32 state_add(scene *sc, const rstate *st)
{
    if (sc->st_n && !memcmp(&sc->st[sc->st_n - 1], st, sizeof *st))
        return sc->st_n - 1;
    GROW(sc->st, sc->st_cap, sc->st_n + 1);
    sc->st[sc->st_n] = *st;
    return sc->st_n++;
}

static inline int list_slot(int list)
{
    return list == 0 ? 0 : list == 4 ? 1 : list == 2 ? 2 : -1;
}

/* recomp (docs/design.md section 99): --state-census, for the audit of the renderer: how often each
 * value of each field of a polygon's control words comes, by list, for the strips of models (a
 * strip a count) and for the polygons sent to the chips already transformed (a triangle a count) */
#define SCENSUS_MAX 4096
static struct { u32 key, n; } scensus[SCENSUS_MAX];
static int scensus_on, scensus_n;
#define SREG_MAX 64
static struct { u32 reg, value, n; } sreg[SREG_MAX];       /* the first chip's registers at each frame's start */
static int sreg_n;
static const char *const scensus_name[] = {
    "depth compare", "depth write off", "culling", "fog", "color clamp", "blend source and destination",
    "second buffer bits", "polygon word's low byte", "user clip", "use alpha and ignore the texture's",
    "filter", "shading", "clamp and flip", "texture kind (word >> 25)", "mip D of a mip-mapped texture",
    "supersample", "strip format", "material flags",
};

static void scensus_add(int kind, int src, int list, u32 value)
{
    u32 key = (u32)kind << 26 | (u32)src << 25 | (u32)list << 23 | (value & 0x7fffff);
    for (int i = 0; i < scensus_n; i++)
        if (scensus[i].key == key) {
            scensus[i].n++;
            return;
        }
    if (scensus_n < SCENSUS_MAX) {
        scensus[scensus_n].key = key;
        scensus[scensus_n++].n = 1;
    }
}

static void state_census(const rstate *st, int list, int src, u32 format, u32 mat_flags)
{
    scensus_add(0, src, list, st->isp >> 29);
    scensus_add(1, src, list, st->isp >> 26 & 1);
    scensus_add(2, src, list, st->isp >> 27 & 3);
    scensus_add(3, src, list, st->tsp >> 22 & 3);
    scensus_add(4, src, list, st->tsp >> 21 & 1);
    scensus_add(5, src, list, st->tsp >> 26);
    scensus_add(6, src, list, st->tsp >> 24 & 3);
    scensus_add(7, src, list, st->pcw & 0xff);
    scensus_add(8, src, list, st->pcw >> 16 & 3);
    if (st->textured) {
        scensus_add(9, src, list, st->tsp >> 19 & 3);
        scensus_add(10, src, list, st->tsp >> 13 & 3);
        scensus_add(11, src, list, st->tsp >> 6 & 3);
        scensus_add(12, src, list, st->tsp >> 15 & 15);
        scensus_add(13, src, list, st->tcw >> 25);
        if (st->tcw >> 31)
            scensus_add(14, src, list, st->tsp >> 8 & 15);
        scensus_add(15, src, list, st->tsp >> 12 & 1);
    }
    if (src == 0) {
        scensus_add(16, src, list, format);
        scensus_add(17, src, list, mat_flags & 0x1fff);
    }
}

void view_state_census(int on)
{
    scensus_on = on;
    scensus_n = 0;
    sreg_n = 0;
}

int view_state_census_line(int i, char *buf, int n)
{
    static const char *const lists[3] = { "opaque", "punch-through", "translucent" };
    if (i >= scensus_n && i < scensus_n + sreg_n) {
        int k = i - scensus_n;
        snprintf(buf, (size_t)n, "register | %03x | %08x | %u frames", sreg[k].reg, sreg[k].value, sreg[k].n);
        return 1;
    }
    if (i < 0 || i >= scensus_n)
        return 0;
    u32 k = scensus[i].key;
    snprintf(buf, (size_t)n, "%s | %s | %s | %x | %u", k >> 25 & 1 ? "polygons" : "models", lists[k >> 23 & 3],
             scensus_name[k >> 26], k & 0x7fffff, scensus[i].n);
    return 1;
}

/* a triangle sent to the chips already transformed */
static void emit(const rv *a, const rv *b, const rv *c, const rstate *st)
{
    scene *sc = cur;
    int k = list_slot(es.list);
    if (scensus_on && k >= 0)
        state_census(st, k, 1, 0, 0);
    if (k < 0 || (st->isp >> 29) == 0)
        return;
    GROW(sc->tris[k], sc->tris_cap[k], sc->tris_n[k] + 1);
    dtri *d = &sc->tris[k][sc->tris_n[k]];
    rv fa, fb_;
    if (!(st->pcw >> 1 & 1)) {
        fa = *a;
        fb_ = *b;
        memcpy(&fa.r, &c->r, 8 * sizeof(float));
        memcpy(&fb_.r, &c->r, 8 * sizeof(float));
        a = &fa;
        b = &fb_;
    }
    if (!tri_fill(d, a, b, c, state_add(sc, st), 0, 0))
        return;
    for (int i = 0; i < 3; i++)         /* recomp (section 117): nothing is known of where it was */
        d->v[i].mx = d->v[i].my = d->v[i].mw = 0;
    d->mdl = 0;                         /* recomp (section 118) */
    d->spr = es.kind == 2;             /* recomp (section 104): gpu_tri marks its corners for the host */
    /* recomp: the wide screen: a 2D triangle that reaches a side of the
     * game's screen (edge_mark says which of them scene_shift takes on to
     * the target's side). One side is enough here (section 104): a bar
     * across the screen may be two sprites, a left half and a right half */
    if (keep_left < 0) {
        float lx = fminf(a->x, fminf(b->x, c->x)), hx = fmaxf(a->x, fmaxf(b->x, c->x));
        if ((lx <= 0 || hx >= VW) && lx >= -EDGE_SLACK && hx <= VW + EDGE_SLACK) {
            GROW(sc->edge, sc->edge_cap, sc->edge_n + 1);
            sc->edge[sc->edge_n++] = (u32)k << 30 | sc->tris_n[k];
        }
    }
    if (!sc->run_open[k]) {
        GROW(sc->runs[k], sc->runs_cap[k], sc->runs_n[k] + 1);
        sc->runs[k][sc->runs_n[k]].first = sc->tris_n[k];
        sc->runs[k][sc->runs_n[k]++].n = 0;
        sc->run_open[k] = 1;
    }
    sc->runs[k][sc->runs_n[k] - 1].n++;
    sc->tris_n[k]++;
}

/* a triangle of a modifier volume, on the screen */
static void vol_tri(int which, const float *x, const float *y, const float *z, u32 rec, const u32 *vi, const float *bw)
{
    scene *sc = cur;
    for (int i = 0; i < 3; i++)
        if (!(x[i] > -GUARD_FAR && x[i] < GUARD_FAR && y[i] > -GUARD_FAR && y[i] < GUARD_FAR))
            return;
    GROW(sc->vt[which], sc->vt_cap[which], sc->vt_n[which] + 1);
    vtri *t = &sc->vt[which][sc->vt_n[which]++];
    memcpy(t->x, x, sizeof t->x);
    memcpy(t->y, y, sizeof t->y);
    memcpy(t->z, z, sizeof t->z);
    t->rec = rec;                       /* recomp (section 151) */
    if (rec) {
        memcpy(t->vi, vi, sizeof t->vi);
        memcpy(t->bw, bw, sizeof t->bw);
    }
}

/* the triangle that closes a volume has come: what was collected since the last one is a volume */
static void vol_close(int which, int kind)
{
    scene *sc = cur;
    u32 first = es.vol_first[which], n = sc->vt_n[which] - first;
    es.vol_first[which] = sc->vt_n[which];
    if (!n)
        return;
    GROW(sc->vols[which], sc->vols_cap[which], sc->vols_n[which] + 1);
    vol *v = &sc->vols[which][sc->vols_n[which]++];
    v->first = first;
    v->n = n;
    v->kind = kind;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (u32 i = first; i < first + n; i++)
        for (int k = 0; k < 3; k++) {
            const vtri *t = &sc->vt[which][i];
            if (t->x[k] < x0) x0 = t->x[k];
            if (t->x[k] > x1) x1 = t->x[k];
            if (t->y[k] < y0) y0 = t->y[k];
            if (t->y[k] > y1) y1 = t->y[k];
        }
    v->x0 = (s16)(x0 < keep_left ? keep_left : x0 > PASS_W ? PASS_W : x0);
    v->y0 = (s16)(y0 < 0 ? 0 : y0 > FBH ? FBH : y0);
    v->x1 = (s16)(x1 < keep_left ? keep_left - 1 : x1 > PASS_W - 1 ? PASS_W - 1 : x1);
    v->y1 = (s16)(y1 < 0 ? -1 : y1 > FBH - 1 ? FBH - 1 : y1);
}

/* a volume's triangle in view space: cut at the near plane, projected */
static void vol_tri_view(int which, const float (*p)[3], u32 rec, const u32 *vi)
{
    const xform *xf = &es.xf;
    float nz = xf->near_z > 0 ? xf->near_z : 0.05f;
    /* recomp (section 151): after a corner's place, its weights of the triangle's three vertices; they
     * go through the two cuts as the place does */
    float cl[4][6];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        int k = (i + 1) % 3;
        const float *a = p[i], *b = p[k];
        int ain = a[2] >= nz, bin = b[2] >= nz;
        if (ain) {
            memcpy(cl[n], a, 3 * sizeof(float));
            cl[n][3] = cl[n][4] = cl[n][5] = 0;
            cl[n++][3 + i] = 1.0f;
        }
        if (ain != bin) {
            float t = (nz - a[2]) / (b[2] - a[2]);
            cl[n][0] = a[0] + (b[0] - a[0]) * t;
            cl[n][1] = a[1] + (b[1] - a[1]) * t;
            cl[n][2] = nz;
            cl[n][3] = cl[n][4] = cl[n][5] = 0;
            cl[n][3 + i] = 1.0f - t;
            cl[n++][3 + k] = t;
        }
    }
    float x[8], y[8], z[8], w[8][3];
    for (int i = 0; i < n; i++) {
        z[i] = 1.0f / cl[i][2];
        x[i] = xf->cx + xf->sx * cl[i][0] * z[i];
        y[i] = xf->cy + xf->sy * cl[i][1] * z[i];
        memcpy(w[i], cl[i] + 3, sizeof w[i]);
    }
    if (beyond_guard(x, y, n, 1)) {     /* recomp: the guard band (a volume's count holds on the screen) */
        float cut[8][6];
        n = guard_cut(xf, cl[0], n, cut[0], 6);
        for (int i = 0; i < n; i++) {
            z[i] = 1.0f / cut[i][2];
            x[i] = xf->cx + xf->sx * cut[i][0] * z[i];
            y[i] = xf->cy + xf->sy * cut[i][1] * z[i];
            memcpy(w[i], cut[i] + 3, sizeof w[i]);
        }
    }
    for (int i = 2; i < n; i++) {
        float tx[3] = { x[0], x[i - 1], x[i] }, ty[3] = { y[0], y[i - 1], y[i] }, tz[3] = { z[0], z[i - 1], z[i] };
        float tw[3][3];
        memcpy(tw[0], w[0], sizeof tw[0]);
        memcpy(tw[1], w[i - 1], sizeof tw[0]);
        memcpy(tw[2], w[i], sizeof tw[0]);
        vol_tri(which, tx, ty, tz, rec, vi, tw[0]);
    }
}

/* one strip of a compiled model: 32 bytes of header, then the vertices */
static u32 model_strip(u32 addr, u32 end)
{
    scene *sc = cur;
    u32 h[8];
    if (g_read(addr, h, 32))
        return end;
    u32 format = h[6], count = h[7];
    int size = vertex_bytes(format);
    if (size < 16 || count > 0x100000 || addr + 32 + (u64)size * count > end)
        return end;
    u32 next = addr + 32 + (u32)size * count;
    const u8 *p = mem_ptr(addr + 32);
    if (!p || count < 3)
        return next;
    if (es.list == 1 || es.list == 3) {
        /* a model sent as a modifier volume (model_volume_link_queue): only where its
         * triangles are counts; the triangle with 1 or 2 in the top bits of its second
         * word closes the volume (the dummy triangle the library links after it) */
        int which = es.list == 3, kind = (h[1] ^ es.link_or1) >> 29 & 3;
        const float *m = es.xf.m;
        float first[3] = { 0, 0, 0 }, before[3] = { 0, 0, 0 }, prev[3] = { 0, 0, 0 };
        u32 first_i = 0, before_i = 0, prev_i = 0, rec = 0;
        int have = 0;
        if (!which) {                   /* recomp (section 151): kept for where its corners were a frame ago */
            GROW(sc->vr, sc->vr_cap, sc->vr_n + 1);
            GROW(sc->vpos, sc->vpos_cap, sc->vpos_n + count * 3);
            vrec *r = &sc->vr[sc->vr_n++];
            r->pos = sc->vpos_n;
            r->count = count;
            memcpy(r->m, m, 12 * sizeof(float));
            r->m[12] = es.xf.sx;
            r->m[13] = es.xf.cx;
            r->m[14] = es.xf.sy;
            r->m[15] = es.xf.cy;
            r->near_z = es.xf.near_z > 0 ? es.xf.near_z : 0.05f;
            for (u32 i = 0; i < count; i++)
                memcpy(sc->vpos + sc->vpos_n + i * 3, p + (size_t)i * (size_t)size + 4, 3 * sizeof(float));
            sc->vpos_n += count * 3;
            rec = sc->vr_n;
        }
        for (u32 i = 0; i < count; i++, p += size) {
            u32 ctl = *(const u32 *)p;
            const float *f = (const float *)(p + 4);
            float v[3] = { f[0] * m[0] + f[1] * m[3] + f[2] * m[6] + m[9], f[0] * m[1] + f[1] * m[4] + f[2] * m[7] + m[10],
                           f[0] * m[2] + f[1] * m[5] + f[2] * m[8] + m[11] };
            int code = ctl >> 29 & 3;
            if (have == 0) {
                memcpy(first, v, sizeof v);
                memcpy(prev, v, sizeof v);
                first_i = prev_i = i;
                have = 1;
            } else if (have == 1) {
                memcpy(before, prev, sizeof v);
                memcpy(prev, v, sizeof v);
                before_i = prev_i;
                prev_i = i;
                have = 2;
            } else {
                float t[3][3];
                u32 ti[3] = { code == 2 ? first_i : before_i, prev_i, i };
                memcpy(t[0], code == 2 ? first : before, sizeof v);
                memcpy(t[1], prev, sizeof v);
                memcpy(t[2], v, sizeof v);
                if (code)
                    vol_tri_view(which, (const float (*)[3])t, rec, ti);
                if (code == 3) {
                    memcpy(first, before, sizeof v);
                    first_i = before_i;
                }
                memcpy(before, prev, sizeof v);
                memcpy(prev, v, sizeof v);
                before_i = prev_i;
                prev_i = i;
            }
            if (ctl >> 31)
                have = 0;
        }
        if (kind == 1 || kind == 2)
            vol_close(which, kind);
        return next;
    }
    int k = list_slot(es.list);
    if (k < 0)
        return next;
    /* The words of the link command change the model's polygons: the shadow bit and the
     * user clip in the first, fog, filter and blend in the third. The ELAN combines them
     * bit by bit, a set bit turning the polygon's bit over: the library sends the bits it
     * wants XORed with the ones it knows the polygon has (model_volume_link_queue: the
     * polygon's own depth bits to make them 0, and for the closing triangle the model's
     * clip bits XOR the wanted ones; the translucent draw of an opaque model: its blend
     * XOR the opaque one, m ^ 0x20000000). */
    rstate st;
    memset(&st, 0, sizeof st);
    st.pcw = h[0] ^ (es.link_or0 & 0x000300c0u);
    st.isp = h[1] ^ (es.link_or1 & 0xe0000000u);
    st.tsp = h[2] ^ es.link_or2;
    st.tcw = h[3];
    /* recomp (sections 93 and 98): an environment-mapped material's polygon has no offset color;
     * its texture's alpha and its vertices' alpha count */
    if (es.mat_flags >> 11 & 1) {
        st.pcw &= ~4u;
        st.tsp = (st.tsp | 1u << 20) & ~(1u << 19);
    }
    int has_uv = format >> 3 & 1;
    /* textured with coordinates of its own, or with the ones the ELAN makes from the normals */
    st.textured = (h[0] >> 3 & 1) && (has_uv || (es.mat_flags >> 11 & 3));
    memcpy(st.clip, es.clip, sizeof st.clip);
    st.cls = 1;                         /* recomp (section 186) */
    if (scensus_on)
        state_census(&st, k, 0, format, es.mat_flags);
    if ((st.isp >> 29) == 0)
        return next;
    if (es.xf_new) {
        GROW(sc->xf, sc->xf_cap, sc->xf_n + 1);
        sc->xf[sc->xf_n] = es.xf;
        es.xf_at = sc->xf_n++;
        es.xf_new = 0;
    }
    if (es.ls_new) {
        GROW(sc->ls, sc->ls_cap, sc->ls_n + 1);
        sc->ls[sc->ls_n] = es.ls;
        for (int i = 0; i < 16; i++)
            if (!(es.light_mask >> i & 1))
                sc->ls[sc->ls_n].l[i].on = 0;
        es.ls_at = sc->ls_n++;
        es.ls_new = 0;
    }
    u32 st_at = state_add(sc, &st);
    /* culling: bits 27-28 of the strip's second word say which way its triangles
     * turn (2 or 3; 0 and 1 keep both faces); a link command of a mirrored model
     * turns them round; the triangles of a strip turn alternately */
    int cull = h[1] >> 27 & 3, keep = cull < 2 ? 0 : cull == 2 ? 1 : -1;
    if (es.link_cull == 2)
        keep = -keep;
    if (es.xf.sx * es.xf.sy < 0)
        keep = -keep;
    u32 bytes = (u32)size * count;
    GROW(sc->vcopy, sc->vcopy_cap, sc->vcopy_n + bytes);
    memcpy(sc->vcopy + sc->vcopy_n, p, bytes);
    /* a block holds many strips, each ended by bit 31 of its last vertex: every 256
     * vertices or so the block is cut at such an end, so that a large model is shared
     * out among the threads */
    for (u32 from = 0; from < count;) {
        u32 n = count - from;
        if (n > 384) {
            n = 256;
            while (from + n < count && !(*(const u32 *)(p + (size_t)(from + n - 1) * size) >> 31))
                n++;
        }
        GROW(sc->jobs, sc->jobs_cap, sc->jobs_n + 1);
        sjob *j = &sc->jobs[sc->jobs_n++];
        memset(j, 0, sizeof *j);
        j->voff = sc->vcopy_n + from * (u32)size;
        j->count = n;
        j->size = (u16)size;
        j->format = (u16)format;
        j->st = st_at;
        j->xf = es.xf_at;
        j->ls = es.ls_at;
        j->base = es.base;
        j->offset = es.offset;
        j->k = (u8)k;
        /* the material's second word (model_list_compile): bit 9 no lights, bits 11-12
         * coordinates from the normal; its first the specular power */
        j->unlit = es.mat_flags >> 9 & 1;
        j->env = (es.mat_flags >> 11 & 3) != 0;
        j->spec = spec_power[es.mat_spec & 255];
        j->flat = !(st.pcw >> 1 & 1);
        j->use_ofs = st.pcw >> 2 & 1;
        j->gloss = (u8)(es.mat_spec & 255);     /* recomp (section 93) */
        j->keep = (s8)keep;
        /* room for its triangles (tri_room) */
        u32 room = tri_room(n);         /* recomp: was 2 (n - 2), before the guard band's spare */
        GROW(sc->tris[k], sc->tris_cap[k], sc->tris_n[k] + room);
        GROW(sc->runs[k], sc->runs_cap[k], sc->runs_n[k] + 1);
        j->first = sc->tris_n[k];
        j->run = sc->runs_n[k];
        sc->runs[k][sc->runs_n[k]].first = j->first;
        sc->runs[k][sc->runs_n[k]++].n = 0;
        sc->tris_n[k] += room;
        from += n;
    }
    sc->run_open[k] = 0;
    sc->vcopy_n += bytes;
    return next;
}

/* ---- blocks that pass through to the chips ---- */

static inline float f32(u32 w)
{
    float f;
    memcpy(&f, &w, 4);
    return f;
}

static inline void rgba_of(u32 argb, rv *o)
{
    o->a = (float)(argb >> 24);
    o->r = (float)(argb >> 16 & 255);
    o->g = (float)(argb >> 8 & 255);
    o->b = (float)(argb & 255);
}

static inline void ofs_of(u32 argb, rv *o)
{
    o->oa = (float)(argb >> 24);
    o->or_ = (float)(argb >> 16 & 255);
    o->og = (float)(argb >> 8 & 255);
    o->ob = (float)(argb & 255);
}

static inline float clamp255(float f)
{
    f *= 255.0f;
    return f < 0 ? 0 : f > 255 ? 255 : f;
}

static inline void uv16(u32 w, rv *o)
{
    o->u = f32(w & 0xffff0000u);
    o->v = f32(w << 16);
}

static void chip_header(const u32 *w, int para)
{
    es.pcw = w[0];
    if (es.list < 0)
        es.list = w[0] >> 24 & 7;      /* the list is the one its first block names, until the end of list */
    es.strip_n = 0;
    memset(&es.st, 0, sizeof es.st);
    es.st.pcw = w[0];
    es.st.isp = w[1];
    es.st.tsp = w[2];
    es.st.tcw = w[3];
    memcpy(es.st.clip, es.clip, sizeof es.st.clip);
    if (es.list == 1 || es.list == 3) {
        es.kind = 3;
        es.vbytes = 64;
        return;
    }
    es.st.textured = w[0] >> 3 & 1;
    if (para == 5) {
        es.kind = 2;
        es.vbytes = 64;
        es.sprite_base = w[4];
        es.sprite_ofs = w[5];
        es.st.pcw |= 2;                 /* one colour: nothing to pick */
        return;
    }
    es.kind = 1;
    int txd = w[0] >> 3 & 1, col = w[0] >> 4 & 3, two = w[0] >> 6 & 1;
    es.vbytes = txd && (col == 1 || two) ? 64 : 32;
    if (col == 2 && !(txd && (w[0] >> 2 & 1)) && !two) {
        for (int i = 0; i < 4; i++)
            es.face[i] = f32(w[4 + i]);
        memset(es.face_ofs, 0, sizeof es.face_ofs);
    }
}

/* recomp: the placeholder the Naomi 2 library puts in every list each frame
 * (dummy_tri_link_on_lists): a sprite, or in a modifier-volume list a
 * triangle, from (-1, -1) to (-0.1, 1) at depth 0.1, just left of the screen,
 * so that on the chip it covers no pixel. The wide screen keeps what lies left
 * of the game's x = 0 (keep_left) and drew it: one black pixel left of the 4:3
 * picture's top-left corner (section 39). Found by the library's own words,
 * corner for corner (`corners` 4: a sprite, 3: a volume's triangle). */
static int list_placeholder(const u32 *w, int corners)
{
    static const u32 at[11] = { 0xbf800000u, 0xbf800000u, 0x3dcccccdu, 0xbf800000u, 0x3f800000u, 0x3dcccccdu,
                                0xbdcccccdu, 0x3f800000u, 0x3dcccccdu, 0xbdcccccdu, 0xbf800000u };
    return es.st.isp == 0xe1000000u && es.st.tsp == 0x00800440u && !es.st.textured &&
           memcmp(w + 1, at, (corners == 4 ? 11 : 9) * sizeof(u32)) == 0;
}

static void chip_vertex(const u32 *w)
{
    u32 pcw = es.pcw;
    int txd = pcw >> 3 & 1, col = pcw >> 4 & 3, uv_short = pcw & 1, two = pcw >> 6 & 1, ofs = pcw >> 2 & 1;
    if ((es.kind == 2 || es.kind == 3) && list_placeholder(w, es.kind == 2 ? 4 : 3))
        return;
    if (es.kind == 3) {
        /* a modifier volume's triangle, three corners; the header's top bits close the volume */
        int which = es.list == 3, kind = es.st.isp >> 29 & 3;
        float x[3] = { f32(w[1]), f32(w[4]), f32(w[7]) }, y[3] = { f32(w[2]), f32(w[5]), f32(w[8]) };
        float z[3] = { f32(w[3]), f32(w[6]), f32(w[9]) };
        vol_tri(which, x, y, z, 0, NULL, NULL);
        if (kind == 1 || kind == 2)
            vol_close(which, kind);
        return;
    }
    if (es.kind == 2) {
        /* a sprite: four corners, three texture coordinates */
        rv q[4];
        float base[3][3] = { { f32(w[1]), f32(w[2]), f32(w[3]) }, { f32(w[4]), f32(w[5]), f32(w[6]) },
                             { f32(w[7]), f32(w[8]), f32(w[9]) } };
        for (int i = 0; i < 3; i++) {
            q[i].x = base[i][0];
            q[i].y = base[i][1];
            q[i].z = base[i][2];
            rgba_of(es.sprite_base, &q[i]);
            ofs_of(ofs ? es.sprite_ofs : 0, &q[i]);
            uv16(w[13 + i], &q[i]);
        }
        q[3] = q[0];
        q[3].x = f32(w[10]);
        q[3].y = f32(w[11]);
        q[3].u = q[0].u + q[2].u - q[1].u;
        q[3].v = q[0].v + q[2].v - q[1].v;
        /* the fourth corner's depth lies in the plane of the other three */
        double ax = q[1].x - q[0].x, ay = q[1].y - q[0].y, bx = q[2].x - q[0].x, by = q[2].y - q[0].y;
        double det = ax * by - ay * bx;
        if (det != 0) {
            double dx = q[3].x - q[0].x, dy = q[3].y - q[0].y;
            double s = (dx * by - dy * bx) / det, t = (ax * dy - ay * dx) / det;
            q[3].z = (float)(q[0].z + s * (q[1].z - q[0].z) + t * (q[2].z - q[0].z));
        }
        emit(&q[0], &q[1], &q[2], &es.st);
        emit(&q[0], &q[2], &q[3], &es.st);
        return;
    }
    if (es.kind != 1 || two)
        return;                         /* a polygon with two sets of parameters: not drawn (none seen) */
    rv v;
    memset(&v, 0, sizeof v);
    v.x = f32(w[1]);
    v.y = f32(w[2]);
    v.z = f32(w[3]);
    if (!txd) {
        if (col == 0)
            rgba_of(w[6], &v);
        else if (col == 1) {
            v.a = clamp255(f32(w[4])); v.r = clamp255(f32(w[5])); v.g = clamp255(f32(w[6])); v.b = clamp255(f32(w[7]));
        } else {
            float k = f32(w[6]);
            v.a = clamp255(es.face[0]); v.r = clamp255(es.face[1] * k); v.g = clamp255(es.face[2] * k);
            v.b = clamp255(es.face[3] * k);
        }
    } else {
        if (uv_short)
            uv16(w[4], &v);
        else {
            v.u = f32(w[4]);
            v.v = f32(w[5]);
        }
        if (col == 0) {
            rgba_of(w[6], &v);
            if (ofs)
                ofs_of(w[7], &v);
        } else if (col == 1) {
            v.a = clamp255(f32(w[8])); v.r = clamp255(f32(w[9])); v.g = clamp255(f32(w[10])); v.b = clamp255(f32(w[11]));
            if (ofs) {
                v.oa = clamp255(f32(w[12])); v.or_ = clamp255(f32(w[13])); v.og = clamp255(f32(w[14]));
                v.ob = clamp255(f32(w[15]));
            }
        } else {
            float k = f32(w[6]);
            v.a = clamp255(es.face[0]); v.r = clamp255(es.face[1] * k); v.g = clamp255(es.face[2] * k);
            v.b = clamp255(es.face[3] * k);
            if (ofs) {
                float ko = f32(w[7]);
                v.oa = clamp255(es.face_ofs[0]); v.or_ = clamp255(es.face_ofs[1] * ko);
                v.og = clamp255(es.face_ofs[2] * ko); v.ob = clamp255(es.face_ofs[3] * ko);
            }
        }
    }
    if (es.strip_n >= 2)
        emit(&es.strip[0], &es.strip[1], &v, &es.st);
    es.strip[0] = es.strip[1];
    es.strip[1] = v;
    if (es.strip_n < 2)
        es.strip_n++;
    if (w[0] >> 28 & 1)
        es.strip_n = 0;
}

/* ---- the command stream ---- */

/* recomp: --light-census (docs/design.md section 92): what the game's light commands ask for, counted
 * by kind. A light set's header: its mode bits (the ambient multiplied with the vertex color or
 * added as it is, for the base and for the offset color; the same for a second volume; light
 * over 1 carried into the offset color), whether its diffuse and specular masks differ, whether it
 * has an ambient for the offset color, whether it has a second volume's set. A light: parallel
 * or point, its diffuse and specular modes, its routing, whether it falls with distance and has a
 * cone. The names of the bits are the Flycast emulator's reading of the chip (read, not copied) */
#define CENSUS_MAX 160
static struct { u32 key, n; } census[CENSUS_MAX];
static int census_on, census_n;

static void census_add(u32 key)
{
    for (int i = 0; i < census_n; i++)
        if (census[i].key == key) {
            census[i].n++;
            return;
        }
    if (census_n < CENSUS_MAX) {
        census[census_n].key = key;
        census[census_n++].n = 1;
    }
}

void view_light_census(int on)
{
    census_on = on;
    census_n = 0;
}

int view_light_census_line(int i, char *buf, int n)
{
    static const char *const routes[16] = {
        "base diffuse, base specular", "base diffuse, offset specular", "offset diffuse, base specular",
        "offset diffuse, offset specular", "alpha by diffuse", "alpha by fall", "fog by diffuse", "fog by fall",
        "base diffuse, base specular, taken away", "base diffuse, offset specular, taken away",
        "offset diffuse, base specular, taken away", "offset diffuse, offset specular, taken away",
        "alpha by diffuse, taken away", "alpha by fall, taken away", "fog by diffuse, taken away",
        "fog by fall, taken away",
    };
    if (i < 0 || i >= census_n)
        return 0;
    u32 k = census[i].key;
    if (k >> 31)
        snprintf(buf, (size_t)n, "set header x%u: ambient times vertex color %u (offset %u), second volume %u (offset %u), "
                 "light over 1 into the offset %u; masks %s; offset ambient %s; second volume's set %s", census[i].n,
                 k >> 1 & 1, k >> 2 & 1, k >> 3 & 1, k >> 4 & 1, k >> 5 & 1, k >> 8 & 1 ? "differ" : "the same",
                 k >> 9 & 1 ? "used" : "black", k >> 10 & 1 ? "used" : "empty");
    else
        snprintf(buf, (size_t)n, "light x%u: %s, diffuse mode %u, specular mode %u, routing %u (%s)%s%s", census[i].n,
                 k & 1 ? "point" : "parallel", k >> 2 & 7, k >> 5 & 3, k >> 7 & 15, routes[k >> 7 & 15],
                 k >> 12 & 1 ? ", falls with distance" : "", k >> 11 & 1 ? ", has a cone" : "");
    return 1;
}

static void light_cmd(const u32 *w)
{
    if (w[1] & 0x10) {
        if (census_on)
            census_add(0x80000000u | (w[1] >> 4 & 0x3f) | (u32)((w[2] & 0xffff) != w[2] >> 16) << 8 |
                       (u32)((w[4] & 0xffffff) != 0) << 9 | (u32)(w[5] != 0 || (w[6] & 0xffffff) != 0) << 10);
        /* the light set's header (elan_light_masks_queue): which lights are on, the
         * ambient colour; the lights follow */
        es.ls.amb[0] = (float)(w[3] >> 16 & 255) / 255.0f;
        es.ls.amb[1] = (float)(w[3] >> 8 & 255) / 255.0f;
        es.ls.amb[2] = (float)(w[3] & 255) / 255.0f;
        es.light_mask = (w[2] | w[2] >> 16) & 0xffff;
        es.ls.over = (int)(w[1] >> 9 & 1);  /* recomp (section 93) */
        /* recomp: the lights stay as they were sent. The header says which of them are on (the
         * mask, taken with the lights when a strip is linked) and does not put them out: the
         * game's extra light comes before its header (extra_light_spot_set: elan_light_queue,
         * then elan_light_masks_queue), and was never on while the header cleared the lights */
        es.ls_new = 1;
        return;
    }
    light *l = &es.ls.l[w[1] & 15];
    if ((w[1] & 15) == 15)
        return;                         /* the block the matrix writer sends before each model */
    l->on = 1;
    l->col[0] = (float)(w[1] >> 24) / 127.0f;
    l->col[1] = (float)(w[1] >> 16 & 255) / 127.0f;
    l->col[2] = (float)(w[1] >> 8 & 255) / 127.0f;
    /* recomp (section 96): the direction as the library packs it for this ELAN
     * (elan_light_pack_directional, elan_light_pack_spot): 12 bits a component, the byte and 4
     * more bits in the command's first word, over 2048, which is the length the library itself
     * measures before it makes a cone's two numbers; not brought to length 1. The byte alone
     * over 127 was 1 to 2 % too long for a direction with components below zero */
    l->dir[0] = (float)((int)(s8)(w[2] >> 16) * 16 + (int)(w[0] >> 16 & 15)) / 2048.0f;
    l->dir[1] = (float)((int)(s8)(w[2] >> 8) * 16 + (int)(w[0] >> 4 & 15)) / 2048.0f;
    l->dir[2] = (float)((int)(s8)w[2] * 16 + (int)(w[0] & 15)) / 2048.0f;
    l->point = w[2] >> 30 & 1;
    l->linear = w[2] >> 31;
    l->pos[0] = f32(w[3]);
    l->pos[1] = f32(w[4]);
    l->pos[2] = f32(w[5]);
    l->ka = f32(w[6] & 0xffff0000u);
    l->kb = f32(w[6] << 16);
    l->dmode = w[1] >> 5 & 7;           /* recomp */
    l->route = w[2] >> 24 & 15;
    l->ck = f32(w[7] & 0xffff0000u);
    l->cb = f32(w[7] << 16);
    if (census_on)      /* a parallel light's diffuse mode is in the second word; it has no specular mode */
        census_add((u32)l->point | (u32)l->linear << 1 | (l->point ? (u32)l->dmode : w[2] >> 28 & 3) << 2 |
                   (l->point ? w[2] >> 28 & 3 : 0) << 5 | (u32)l->route << 7 | (u32)(l->point && l->ck != 0) << 11 |
                   (u32)(l->point && !(l->ka == 0 && l->kb == 1)) << 12);
    es.ls_new = 1;
}

static void run_list(u32 addr, u32 len, int depth)
{
    u32 end = addr + len;
    while (addr + 8 <= end) {
        u32 w[16];
        u32 op = g_r32(addr);
        if (op == 0x08000000u) {
            addr += 8;
            continue;
        }
        int cmd = op >> 8 & 0xf, para = op >> 29;
        u32 left = end - addr, size = cmd == 1 || cmd == 2 || cmd == 5 ? 64 : cmd == 0xe || cmd == 0xf ? 16 : 32;
        if (cmd == 0 && para == 7)
            size = es.kind ? (u32)es.vbytes : 32;
        if (cmd == 0 && para == 4) {
            int txd = op >> 3 & 1, col = op >> 4 & 3, ofs = op >> 2 & 1, two = op >> 6 & 1, lst = op >> 24 & 7;
            if (lst != 1 && lst != 3 && col == 2 && ((txd && ofs) || two))
                size = 64;
        }
        if (size > left)
            break;
        memset(w, 0, sizeof w);
        g_read(addr, w, size);
        switch (cmd) {
        case 0:
            if (para == 0) {
                es.list = -1;
                es.kind = 0;
            } else if (para == 1) {
                /* the user clip rectangle, in tiles of 32 pixels */
                es.clip[0] = (s16)(w[4] * 32);
                es.clip[1] = (s16)(w[5] * 32);
                es.clip[2] = (s16)(w[6] * 32 + 31);
                es.clip[3] = (s16)(w[7] * 32 + 31);
            } else if (para == 4 || para == 5) {
                chip_header(w, para);
                if (size == 64)
                    for (int i = 0; i < 4; i++) {
                        es.face[i] = f32(w[8 + i]);
                        es.face_ofs[i] = f32(w[12 + i]);
                    }
            } else if (para == 7)
                chip_vertex(w);
            break;
        case 1:
            es.xf.near_z = f32(w[1]);
            for (int i = 0; i < 12; i++)
                es.xf.m[i] = f32(w[2 + i]);
            es.xf_new = 1;
            break;
        case 2:
            es.xf.env_u = f32(w[1]);
            for (int i = 0; i < 9; i++)
                es.xf.n[i] = f32(w[2 + i]);
            es.xf.env_v = f32(w[11]);
            es.xf_new = 1;
            break;
        case 3:
            es.xf.sx = f32(w[2]);
            es.xf.cx = f32(w[3]);
            es.xf.sy = f32(w[4]);
            es.xf.cy = f32(w[5]);
            es.xf_new = 1;
            break;
        case 4:
            light_cmd(w);
            break;
        case 5:
            es.mat_spec = w[1];
            es.mat_flags = w[2];
            es.base = w[3];
            es.offset = w[4];
            break;
        case 7:
            addr = model_strip(addr, end);
            continue;
        case 8:
            if (depth < 4 && (w[4] & 0x80000000u)) {
                u32 keep = es.link_cull, or0 = es.link_or0, or1 = es.link_or1, or2 = es.link_or2;
                es.link_cull = w[1] >> 27 & 3;
                es.link_or0 = w[0];
                es.link_or1 = w[1];
                es.link_or2 = w[2];
                run_list(ELAN_RAM | (w[4] & 0x01fffff8u), w[6], depth + 1);
                es.link_cull = keep;
                es.link_or0 = or0;
                es.link_or1 = or1;
                es.link_or2 = or2;
            }
            break;
        case 0xe:
        case 0xf:
            break;
        default:
            if (!verbose_once[cmd] && cfg.verbose) {
                verbose_once[cmd] = 1;
                fprintf(stderr, "view: a command the view does not know, %08x at %08x\n", op, addr);
            }
            return;
        }
        addr += size;
    }
}

/* ---- pictures out ---- */

static u32 crc_tab[256];

static void png_tables(void)
{
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1;
        crc_tab[i] = c;
    }
}

static u32 crc32_of(u32 crc, const u8 *p, size_t n)
{
    crc = ~crc;
    while (n--)
        crc = crc_tab[(crc ^ *p++) & 255] ^ crc >> 8;
    return ~crc;
}

static void png_chunk(FILE *f, const char *type, const u8 *data, u32 n)
{
    u8 head[8] = { (u8)(n >> 24), (u8)(n >> 16), (u8)(n >> 8), (u8)n, (u8)type[0], (u8)type[1], (u8)type[2], (u8)type[3] };
    fwrite(head, 1, 8, f);
    if (n)
        fwrite(data, 1, n, f);
    u32 crc = crc32_of(crc32_of(0, head + 4, 4), data, n);
    u8 tail[4] = { (u8)(crc >> 24), (u8)(crc >> 16), (u8)(crc >> 8), (u8)crc };
    fwrite(tail, 1, 4, f);
}

/* A PNG with no library. Each row takes the filter (none, left, up,
 * average, Paeth) that leaves the smallest bytes; the result is packed as
 * deflate: repeats found through a table of three-byte starts, and for
 * every 32,768 symbols a block with its own Huffman codes. */
typedef struct bitw {
    u8 *out;
    size_t n;
    u32 acc;
    int bits;
} bitw;

static inline void put_bits(bitw *b, u32 v, int n)
{
    b->acc |= v << b->bits;
    b->bits += n;
    while (b->bits >= 8) {
        b->out[b->n++] = (u8)b->acc;
        b->acc >>= 8;
        b->bits -= 8;
    }
}

/* code lengths for n symbols with these counts, none longer than limit */
static void huff_lengths(const u32 *freq, int n, int limit, u8 *len)
{
    int sym[288], par[576], used = 0;
    u32 wt[576];
    memset(len, 0, (size_t)n);
    for (int i = 0; i < n; i++)
        if (freq[i])
            sym[used++] = i;
    if (used == 0)
        return;
    if (used == 1) {
        len[sym[0]] = 1;
        return;
    }
    /* the tree: the two lightest nodes joined, until one is left */
    int nodes = used, alive[288], alive_n = used;
    for (int i = 0; i < used; i++) {
        wt[i] = freq[sym[i]];
        par[i] = -1;
        alive[i] = i;
    }
    while (alive_n > 1) {
        int a = 0, b = 1;
        if (wt[alive[b]] < wt[alive[a]]) {
            a = 1;
            b = 0;
        }
        for (int i = 2; i < alive_n; i++) {
            if (wt[alive[i]] < wt[alive[a]]) {
                b = a;
                a = i;
            } else if (wt[alive[i]] < wt[alive[b]])
                b = i;
        }
        wt[nodes] = wt[alive[a]] + wt[alive[b]];
        par[nodes] = -1;
        par[alive[a]] = par[alive[b]] = nodes;
        int lo = a < b ? a : b, hi = a < b ? b : a;
        alive[lo] = nodes++;
        alive[hi] = alive[--alive_n];
    }
    int count[64], order[288];
    memset(count, 0, sizeof count);
    for (int i = 0; i < used; i++) {
        int d = 0;
        for (int p = par[i]; p >= 0; p = par[p])
            d++;
        count[d > 63 ? 63 : d]++;
    }
    /* too long: codes of the longest lengths are brought up to the limit, and one shorter
     * code is lengthened for every two that need room */
    for (int d = limit + 1; d < 64; d++) {
        count[limit] += count[d];
        count[d] = 0;
    }
    u32 total = 0;
    for (int d = 1; d <= limit; d++)
        total += (u32)count[d] << (limit - d);
    while (total > 1u << limit) {
        count[limit]--;
        for (int d = limit - 1; d >= 1; d--)
            if (count[d]) {
                count[d]--;
                count[d + 1] += 2;
                break;
            }
        total--;
    }
    /* the commonest symbols take the shortest codes */
    for (int i = 0; i < used; i++)
        order[i] = sym[i];
    for (int i = 1; i < used; i++) {
        int s = order[i], k = i;
        while (k > 0 && freq[order[k - 1]] < freq[s]) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = s;
    }
    int at = 0;
    for (int d = 1; d <= limit; d++)
        for (int c = count[d]; c > 0 && at < used; c--)
            len[order[at++]] = (u8)d;
}

/* the codes of those lengths, turned round: deflate sends them high bit first */
static void huff_codes(const u8 *len, int n, u16 *code)
{
    int count[16], next[16];
    memset(count, 0, sizeof count);
    for (int i = 0; i < n; i++)
        count[len[i]]++;
    count[0] = 0;
    int c = 0;
    next[0] = 0;
    for (int d = 1; d < 16; d++) {
        c = (c + count[d - 1]) << 1;
        next[d] = c;
    }
    for (int i = 0; i < n; i++) {
        int v = len[i] ? next[len[i]]++ : 0, r = 0;
        for (int k = 0; k < len[i]; k++)
            r |= (v >> k & 1) << (len[i] - 1 - k);
        code[i] = (u16)r;
    }
}

static const u16 len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83,
                                  99, 115, 131, 163, 195, 227, 258 };
static const u8 len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const u16 dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                   1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const u8 dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12,
                                   12, 13, 13 };
static u8 len_sym[259], dist_sym_lo[257];

static inline int dist_sym(u32 d)
{
    return d <= 256 ? dist_sym_lo[d] : 16 + dist_sym_lo[((d - 1) >> 7) + 1] - 2;
}

/* one block: n symbols (a literal when its distance is 0, else length and distance) */
static void deflate_block(bitw *b, const u16 *sl, const u16 *sd, u32 n, int last)
{
    u32 lf[288], df[30], cf[19];
    u8 ll[288], dl[30], cl[19], all[288 + 30], rle[288 + 30], rle_x[288 + 30];
    u16 lc[288], dc[30], cc[19];
    memset(lf, 0, sizeof lf);
    memset(df, 0, sizeof df);
    for (u32 i = 0; i < n; i++)
        if (sd[i]) {
            lf[257 + len_sym[sl[i]]]++;
            df[dist_sym(sd[i])]++;
        } else
            lf[sl[i]]++;
    lf[256] = 1;
    huff_lengths(lf, 288, 15, ll);
    huff_lengths(df, 30, 15, dl);
    int nl = 286, nd = 30;
    while (nl > 257 && !ll[nl - 1])
        nl--;
    while (nd > 1 && !dl[nd - 1])
        nd--;
    memcpy(all, ll, (size_t)nl);
    memcpy(all + nl, dl, (size_t)nd);
    /* the lengths themselves, with runs: 16 the one before again 3-6 times, 17 and 18 runs of zeros */
    int rn = 0;
    for (int i = 0; i < nl + nd;) {
        int v = all[i], rep = 1;
        while (i + rep < nl + nd && all[i + rep] == v)
            rep++;
        if (v == 0 && rep >= 3) {
            int take = rep > 138 ? 138 : rep;
            rle[rn] = take >= 11 ? 18 : 17;
            rle_x[rn++] = (u8)(take >= 11 ? take - 11 : take - 3);
            i += take;
        } else if (v && rep >= 4) {
            int take = rep - 1 > 6 ? 6 : rep - 1;
            rle[rn] = (u8)v;
            rle_x[rn++] = 0;
            rle[rn] = 16;
            rle_x[rn++] = (u8)(take - 3);
            i += 1 + take;
        } else {
            rle[rn] = (u8)v;
            rle_x[rn++] = 0;
            i++;
        }
    }
    memset(cf, 0, sizeof cf);
    for (int i = 0; i < rn; i++)
        cf[rle[i]]++;
    huff_lengths(cf, 19, 7, cl);
    huff_codes(ll, 288, lc);
    huff_codes(dl, 30, dc);
    huff_codes(cl, 19, cc);
    static const u8 cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    int nc = 19;
    while (nc > 4 && !cl[cl_order[nc - 1]])
        nc--;
    put_bits(b, (u32)last, 1);
    put_bits(b, 2, 2);                  /* codes of its own */
    put_bits(b, (u32)(nl - 257), 5);
    put_bits(b, (u32)(nd - 1), 5);
    put_bits(b, (u32)(nc - 4), 4);
    for (int i = 0; i < nc; i++)
        put_bits(b, cl[cl_order[i]], 3);
    for (int i = 0; i < rn; i++) {
        put_bits(b, cc[rle[i]], cl[rle[i]]);
        if (rle[i] == 16)
            put_bits(b, rle_x[i], 2);
        else if (rle[i] == 17)
            put_bits(b, rle_x[i], 3);
        else if (rle[i] == 18)
            put_bits(b, rle_x[i], 7);
    }
    for (u32 i = 0; i < n; i++) {
        if (!sd[i]) {
            put_bits(b, lc[sl[i]], ll[sl[i]]);
            continue;
        }
        int ls = len_sym[sl[i]], ds = dist_sym(sd[i]);
        put_bits(b, lc[257 + ls], ll[257 + ls]);
        if (len_extra[ls])
            put_bits(b, (u32)(sl[i] - len_base[ls]), len_extra[ls]);
        put_bits(b, dc[ds], dl[ds]);
        if (dist_extra[ds]) {
            u32 x = (u32)sd[i] - dist_base[ds];
            if (dist_extra[ds] > 8) {
                put_bits(b, x & 255, 8);
                put_bits(b, x >> 8, dist_extra[ds] - 8);
            } else
                put_bits(b, x, dist_extra[ds]);
        }
    }
    put_bits(b, lc[256], ll[256]);
}

#define PNG_BLOCK 32768
#define PNG_HASH 15

static size_t deflate_all(const u8 *raw, size_t n, u8 *out)
{
    static s32 head[1 << PNG_HASH], prev[32768];
    static u16 sl[PNG_BLOCK], sd[PNG_BLOCK];
    if (!len_sym[258]) {
        for (int i = 0; i < 29; i++)
            for (int l = len_base[i]; l <= 258 && (i == 28 || l < len_base[i + 1]); l++)
                len_sym[l] = (u8)i;
        len_sym[258] = 28;
        for (int i = 0; i < 16; i++)
            for (int d = dist_base[i]; d <= 256 && d < dist_base[i + 1]; d++)
                dist_sym_lo[d] = (u8)i;
    }
    bitw b = { out, 0, 0, 0 };
    out[b.n++] = 0x78;
    out[b.n++] = 0x9c;
    memset(head, 0xff, sizeof head);
    u32 sn = 0;
#define HASH3(p) ((((u32)(p)[0] << 10) ^ ((u32)(p)[1] << 5) ^ (p)[2]) * 2654435761u >> (32 - PNG_HASH))
    for (size_t i = 0; i < n;) {
        int best = 0;
        u32 best_d = 0;
        if (i + 3 <= n) {
            u32 h = HASH3(raw + i);
            size_t max = n - i < 258 ? n - i : 258;
            int chain = 24;
            for (s32 p = head[h]; p >= 0 && i - (size_t)p <= 32768 && chain--; p = prev[p & 32767]) {
                const u8 *a = raw + i, *c = raw + p;
                if (c[best] == a[best] && c[0] == a[0]) {
                    size_t l = 1;
                    while (l < max && c[l] == a[l])
                        l++;
                    if ((int)l > best) {
                        best = (int)l;
                        best_d = (u32)(i - (size_t)p);
                        if (l == max)
                            break;
                    }
                }
                if (prev[p & 32767] >= p)
                    break;
            }
            prev[i & 32767] = head[h];
            head[h] = (s32)i;
        }
        if (best >= 3 && !(best == 3 && best_d > 4096)) {
            sl[sn] = (u16)best;
            sd[sn++] = (u16)best_d;
            /* the bytes of the repeat can start repeats too */
            for (size_t k = i + 1; k < i + (size_t)best && k + 3 <= n; k++) {
                u32 h = HASH3(raw + k);
                prev[k & 32767] = head[h];
                head[h] = (s32)k;
            }
            i += (size_t)best;
        } else {
            sl[sn] = raw[i++];
            sd[sn++] = 0;
        }
        if (sn == PNG_BLOCK || i >= n) {
            deflate_block(&b, sl, sd, sn, i >= n);
            sn = 0;
        }
    }
#undef HASH3
    if (n == 0)
        deflate_block(&b, sl, sd, 0, 1);
    if (b.bits)
        put_bits(&b, 0, 8 - b.bits);
    u32 s1 = 1, s2 = 0;
    for (size_t i = 0; i < n;) {
        size_t stop = i + 5000 < n ? i + 5000 : n;
        for (; i < stop; i++) {
            s1 += raw[i];
            s2 += s1;
        }
        s1 %= 65521;
        s2 %= 65521;
    }
    out[b.n++] = (u8)(s2 >> 8);
    out[b.n++] = (u8)s2;
    out[b.n++] = (u8)(s1 >> 8);
    out[b.n++] = (u8)s1;
    return b.n;
}

static int png_write(const char *path, const u8 *rgb, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return -1;
    }
    size_t stride = 3 * (size_t)w, raw_n = (size_t)h * (1 + stride);
    u8 *raw = malloc(raw_n), *out = malloc(raw_n + raw_n / 2 + 1024), *zero = calloc(1, stride), *try_ = malloc(stride);
    if (!raw || !out || !zero || !try_) {
        free(raw);
        free(out);
        free(zero);
        free(try_);
        fclose(f);
        return -1;
    }
    for (int y = 0; y < h; y++) {
        const u8 *cur_ = rgb + (size_t)y * stride, *up = y ? cur_ - stride : zero;
        u8 *dst = raw + (size_t)y * (1 + stride);
        u32 best = 0xffffffffu;
        for (int ft = 0; ft < 5; ft++) {
            u32 sum = 0;
            for (size_t i = 0; i < stride; i++) {
                int a = i >= 3 ? cur_[i - 3] : 0, bb = up[i], c = i >= 3 ? up[i - 3] : 0, pr;
                switch (ft) {
                case 0: pr = 0; break;
                case 1: pr = a; break;
                case 2: pr = bb; break;
                case 3: pr = (a + bb) >> 1; break;
                default: {
                    int p = a + bb - c, pa = abs(p - a), pb = abs(p - bb), pc = abs(p - c);
                    pr = pa <= pb && pa <= pc ? a : pb <= pc ? bb : c;
                }
                }
                u8 v = (u8)(cur_[i] - pr);
                try_[i] = v;
                sum += v < 128 ? v : 256u - v;
            }
            if (sum < best) {
                best = sum;
                dst[0] = (u8)ft;
                memcpy(dst + 1, try_, stride);
            }
        }
    }
    size_t zn = deflate_all(raw, raw_n, out);
    static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    u8 ihdr[13] = { (u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w, (u8)(h >> 24), (u8)(h >> 16), (u8)(h >> 8), (u8)h,
                    8, 2, 0, 0, 0 };
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", out, (u32)zn);
    png_chunk(f, "IEND", NULL, 0);
    free(raw);
    free(out);
    free(zero);
    free(try_);
    int bad = ferror(f);
    fclose(f);
    return bad ? -1 : 0;
}

static void pipe_open(void)
{
    if (!pipe_cmd || pipe_f)
        return;
#ifdef SIGPIPE                         /* recomp: none on Windows */
    signal(SIGPIPE, SIG_IGN);
#endif
    fflush(stdout);
    fflush(stderr);
    pipe_f = popen(pipe_cmd, "w");
    if (!pipe_f) {
        perror(pipe_cmd);
        pipe_cmd = NULL;
    }
}

/* ---- a scene, from its lists to its picture ---- */

static double now_seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static scene *scene_open(u32 key)
{
    static u32 births;
    scene *s = NULL;
    for (int i = 0; i < SCENES && !s; i++)
        if (scenes[i].used && scenes[i].key == key)
            s = &scenes[i];
    for (int i = 0; i < SCENES && !s; i++)
        if (!scenes[i].used)
            s = &scenes[i];
    if (!s) {
        /* lists that were never rendered: the oldest goes */
        s = &scenes[0];
        for (int i = 1; i < SCENES; i++)
            if (scenes[i].born < s->born)
                s = &scenes[i];
    }
    for (int k = 0; k < 3; k++)
        s->tris_n[k] = s->runs_n[k] = 0, s->run_open[k] = 0;
    s->st_n = s->xf_n = s->ls_n = s->jobs_n = s->vcopy_n = s->order_n = 0;
    s->vt_n[0] = s->vt_n[1] = s->vols_n[0] = s->vols_n[1] = 0;
    s->vr_n = s->vpos_n = 0;
    s->edge_n = 0;
    s->used = 1;
    s->key = key;
    s->born = ++births;
    return s;
}

/* The tile accelerator is told to take lists: from the start (a frame for
 * the screen) or going on into other object lists (a pass into a
 * texture, ta_continue_into_target). What arrives from here on is one
 * scene, known by the object list base. */
static void lists_begin(int pass)
{
    u32 key = view_core_reg(0, 0x124) & 0x00fffffcu;
    int active = (png_dir || pipe_cmd || host_mode) && machine_frame >= view_from, want, regular = 0;   /* recomp: host_mode */
    static int screen_wanted;           /* recomp (section 78): the lists of the last screen begun were taken */
    if (host_mode)                      /* recomp: the game window's frame skip */
        every = __atomic_load_n(&host_every, __ATOMIC_RELAXED);
    if (!pass) {
        regular = active && screens % (u32)every == 0;
        want = pic_request || regular;
        screens++;
    } else if (host_mode) {
        /* recomp (section 78): the game window. The game sends a screen's lists, then those of the
         * pass into a texture that screen uses, renders the pass and then the screen: the pass is
         * wanted when its screen is (frame skip, a re-run frame) */
        want = screen_wanted;
    } else {
        /* its texture is used by the screens that follow: wanted when one of the next few is */
        want = pic_request;
        for (u32 j = 0; active && j < 4; j++)
            if ((screens + j) % (u32)every == 0)
                want = 1;
        if (want && pic_request)
            pic_targets_seen++;
    }
    if (!pass && rerun == VIEW_RERUN)
        want = regular = 0;             /* recomp: a re-run frame's screen (view_rerun) */
    if (!pass)
        screen_wanted = want;
    /* a scene that is not wanted is noted all the same: its render must find it, and nothing else */
    cur = scene_open(key);
    cur->capture = want;
    cur->regular = regular;
    if (!want) {
        cur = NULL;
        return;
    }
    memset(&es, 0, sizeof es);
    es.list = -1;
    es.base = 0xffffffffu;
    es.xf.sx = es.xf.sy = -VH / 2.0f;
    es.xf.cx = VW / 2.0f;
    es.xf.cy = VH / 2.0f;
    es.xf_new = es.ls_new = 1;
    es.ls.amb[0] = es.ls.amb[1] = es.ls.amb[2] = 1;
    es.light_mask = 0xffff;
    es.clip[2] = PASS_W - 1;
    es.clip[3] = FBH - 1;
}

/* The scene a render is of. The registers name a region array (+0x2c), and the
 * library lays each one out right after the object lists it points into (the screen's
 * banks; tex_target_bank_lay_out for a texture's): the scene whose object list base is
 * the nearest below it. */
static scene *scene_of_render(void)
{
    u32 ra = view_core_reg(0, 0x2c) & 0x00fffffcu;
    scene *s = NULL;
    for (int i = 0; i < SCENES; i++)
        if (scenes[i].used && scenes[i].key <= ra && ra - scenes[i].key < 0x40000 && (!s || scenes[i].key > s->key))
            s = &scenes[i];
    return s;
}

/* The background plane: three corners with a colour each, where the
 * register at +0x8c says (bg_plane_defaults_set, tex_target_bg_plane_write);
 * and everything else a new picture starts from. */
typedef struct bgplane {               /* recomp (M6): target_clear's plane, for the GPU path too */
    float c0[3], ga[3], gb[3], x0, y0;
    int flat, fog;
} bgplane;

static void bg_plane(bgplane *bp)
{
    u32 tag = view_core_reg(0, 0x8c), base = view_core_reg(0, 0x20) & 0x00f00000u;
    u32 at = VRAM1_32 + ((base + ((tag >> 3 & 0x1fffffu) << 2)) & 0x00fffffcu);
    u32 skip = tag >> 24 & 7, w[3 + 3 * 10];
    float x[3] = { 0, 0, 0 }, y[3] = { 0, 0, 0 }, c[3][3];
    memset(w, 0, sizeof w);
    memset(c, 0, sizeof c);
    int plane_ok = 0;
    float plane_z = 0;
    if (!g_read(at, w, (3 + 3 * (3 + skip)) * 4) && !(w[0] >> 25 & 1) && skip >= 1) {
        plane_ok = 1;
        plane_z = f32(w[3 + 2]);
        for (int i = 0; i < 3; i++) {
            const u32 *v = &w[3 + i * (3 + skip)];
            x[i] = f32(v[0]);
            y[i] = f32(v[1]);
            c[i][0] = (float)(v[3] >> 16 & 255);
            c[i][1] = (float)(v[3] >> 8 & 255);
            c[i][2] = (float)(v[3] & 255);
        }
    }
    /* the colour over the plane: c0 + a (x - x0) + b (y - y0) */
    double d1x = (double)x[1] - x[0], d1y = (double)y[1] - y[0], d2x = (double)x[2] - x[0], d2y = (double)y[2] - y[0];
    double det = d1x * d2y - d2x * d1y;
    float ga[3] = { 0, 0, 0 }, gb[3] = { 0, 0, 0 };
    int flat = det == 0 || (!memcmp(c[0], c[1], sizeof c[0]) && !memcmp(c[0], c[2], sizeof c[0]));
    if (!flat)
        for (int k = 0; k < 3; k++) {
            double e1 = (double)c[1][k] - c[0][k], e2 = (double)c[2][k] - c[0][k];
            ga[k] = (float)((e1 * d2y - e2 * d1y) / det);
            gb[k] = (float)((e2 * d1x - e1 * d2x) / det);
        }
    /* the plane takes the table's fog like any polygon whose third word asks for it: it
     * lies at the far end, so with the fog the game fades a scene out by, it fades too */
    int fog = tg.fog_on && plane_ok && (w[1] >> 22 & 3) == 0 ? (int)fog_at(plane_z) : 0;
    fog += fog >> 7;
    for (int k = 0; k < 3; k++) {
        bp->c0[k] = c[0][k];
        bp->ga[k] = ga[k];
        bp->gb[k] = gb[k];
    }
    bp->x0 = x[0] + (float)draw_ox;    /* recomp: the wide screen's shift */
    bp->y0 = y[0];
    bp->flat = flat;
    bp->fog = fog;
}

static void target_clear(void)
{
    bgplane bp;
    bg_plane(&bp);
    const float *c0 = bp.c0, *ga = bp.ga, *gb = bp.gb;
    int flat = bp.flat, fog = bp.fog;
    u32 fc[3] = { tg.fog_col >> 16 & 255, tg.fog_col >> 8 & 255, tg.fog_col & 255 };
    /* recomp (section 95): the colour and its fog keep their fractions, rounded once */
    u32 one = 0;
    for (int k = 0; k < 3; k++) {
        float v = c0[k] < 0 ? 0 : c0[k] > 255 ? 255 : c0[k];
        one = one << 8 | (u32)(v + ((float)fc[k] - v) * (float)fog * (1.0f / 256.0f) + 0.5f);
    }
    for (int yy = 0; yy < tg.h; yy++) {
        u32 *frow = fb + yy * FBW;
        if (flat) {
            for (int xx = 0; xx < tg.w; xx++)
                frow[xx] = one;
        } else
            for (int xx = 0; xx < tg.w; xx++) {
                u32 px = 0;
                for (int k = 0; k < 3; k++) {
                    float v = c0[k] + ga[k] * ((float)xx + 0.5f - bp.x0) + gb[k] * ((float)yy + 0.5f - bp.y0);
                    v = v < 0 ? 0 : v > 255 ? 255 : v;
                    px = px << 8 | (u32)(v + ((float)fc[k] - v) * (float)fog * (1.0f / 256.0f) + 0.5f);
                }
                frow[xx] = px;
            }
        memset(zb + yy * FBW, 0, (size_t)tg.w * sizeof(float));
        memset(pfb + yy * FBW, 0, (size_t)tg.w);
        memset(stn + yy * FBW, 0, (size_t)tg.w);
    }
}

static const dtri *sort_base;

static int by_depth(const void *pa, const void *pb)
{
    u32 a = *(const u32 *)pa, b = *(const u32 *)pb;
    float ka = sort_base[a].key, kb = sort_base[b].key;
    if (ka != kb)
        return ka < kb ? -1 : 1;
    return a < b ? -1 : a > b;
}

/* recomp (section 71): by_depth's order without its comparisons. The keys
 * as unsigned numbers that rise as the floats do (-0 as 0, which by_depth
 * takes for equal), each with its triangle's number below it, sorted by the
 * key in three passes that keep the order of equals: triangles of one depth
 * stay in the order of their numbers, as by_depth puts them, when the
 * numbers came in rising. Anything else (numbers not rising, a key that is
 * not a number) is left to qsort as before. */
static void order_sort(scene *sc, int rising)
{
    u32 n = sc->order_n;
    const dtri *base = sc->tris[2];
    int plain = rising;
    if (plain) {
        GROW(sc->sortv, sc->sortv_cap, 2 * n);
        for (u32 i = 0; i < n && plain; i++) {
            u32 u;
            memcpy(&u, &base[sc->order[i]].key, 4);
            if ((u & 0x7fffffffu) > 0x7f800000u)
                plain = 0;                  /* not a number: by_depth's own answer */
            if (u == 0x80000000u)
                u = 0;
            u = u & 0x80000000u ? ~u : u | 0x80000000u;
            sc->sortv[i] = (u64)u << 32 | sc->order[i];
        }
    }
    if (!plain) {
        sort_base = base;
        qsort(sc->order, n, sizeof(u32), by_depth);
        return;
    }
    u64 *a = sc->sortv, *b = sc->sortv + n;
    static const int shift[3] = { 32, 43, 54 }, bits[3] = { 11, 11, 10 };
    for (int pass = 0; pass < 3; pass++) {
        u32 count[2048] = { 0 }, mask = (1u << bits[pass]) - 1, at = 0;
        for (u32 i = 0; i < n; i++)
            count[(a[i] >> shift[pass]) & mask]++;
        for (u32 k = 0; k <= mask; k++) {
            u32 c = count[k];
            count[k] = at;
            at += c;
        }
        for (u32 i = 0; i < n; i++)
            b[count[(a[i] >> shift[pass]) & mask]++] = a[i];
        u64 *t = a;
        a = b;
        b = t;
    }
    for (u32 i = 0; i < n; i++)
        sc->order[i] = (u32)a[i];
}

/* The picture is drawn in horizontal bands, each by one thread: a band has
 * its own rows and takes the triangles in their order, so the picture
 * does not depend on the threads. The game does not run meanwhile. */
#define BANDS 16

static void band_item(int b, void *arg)
{
    const scene *sc = arg;
    int lo = b * tg.h / BANDS, hi = (b + 1) * tg.h / BANDS - 1;
    if (hi < lo)
        return;
    if (!th_tog) {
        th_tog = malloc((size_t)FBW * (FBH / BANDS + 1));
        th_head = malloc((size_t)FBW * (FBH / BANDS + 1) * sizeof(s32));
        if (!th_tog || !th_head) {
            fprintf(stderr, "view: no memory\n");
            exit(1);
        }
    }
    th_band_lo = lo;
    th_tvol = 0;
    for (int k = 0; k < 2; k++)
        for (u32 r = 0; r < sc->runs_n[k]; r++) {
            const dtri *d = sc->tris[k] + sc->runs[k][r].first;
            for (u32 i = sc->runs[k][r].n; i; i--, d++)
                if (d->ylo <= hi && d->yhi >= lo)
                    raster(d, &sc->st[d->st], k, lo, hi);
        }
    /* the shadows: where a pixel lies in a volume and its polygon takes shadows, the
     * colour times the scale the game wrote (pvr_shadow_scale_write), in 256ths */
    if (sc->vols_n[0] && tg.shadow_scale < 256) {
        int any = 0;
        for (u32 n = 0; n < sc->vols_n[0]; n++) {
            const vol *v = &sc->vols[0][n];
            if (v->y1 >= lo && v->y0 <= hi) {
                volume_band(sc, v, lo, hi);
                any = 1;
            }
        }
        for (int y = lo; any && y <= hi; y++) {
            u32 *frow = fb + y * FBW;
            const u8 *srow = stn + y * FBW, *prow = pfb + y * FBW;
            for (int x = 0; x < tg.w; x++)
                if (srow[x] & prow[x] & 1) {
                    /* recomp (section 95): to the nearest, not cut */
                    u32 c = frow[x], s = (u32)tg.shadow_scale;
                    frow[x] = (((c >> 16 & 255) * s + 128) >> 8) << 16 | (((c >> 8 & 255) * s + 128) >> 8) << 8 |
                              (((c & 255) * s + 128) >> 8);
                }
        }
    }
    if (tg.shadow_scale < 256)
        tvolumes_band(sc, lo, hi);
    th_px_on = __atomic_load_n(&px_sort, __ATOMIC_RELAXED) && sc->order_n > 1;
    if (th_px_on && !th_px_head) {
        size_t n = (size_t)FBW * (FBH / BANDS + 1);
        th_px_head = malloc(n * sizeof(s32));
        if (!th_px_head) {
            fprintf(stderr, "view: no memory\n");
            exit(1);
        }
        for (size_t i = 0; i < n; i++)
            th_px_head[i] = -1;
    }
    for (u32 i = 0; i < sc->order_n; i++) {
        const dtri *d = sc->tris[2] + sc->order[i];
        th_px_tri = sc->order[i];
        if (d->ylo <= hi && d->yhi >= lo)
            raster(d, &sc->st[d->st], 2, lo, hi);
    }
    if (th_px_on) {
        px_resolve(lo, hi);
        th_px_on = 0;
    }
}

/* A check that can be seen: the game keeps each fighter's place on the
 * screen in its own record (rob_rec.screen_xy, robs + side * 0x86c + 0xcc,
 * computed by the game's code from its camera). A cross is put there; it
 * has to sit on the fighter the rasterizer drew from the display lists. */
static void marks_draw(void)
{
    static u32 robs;
    if (!robs)
        robs = global_addr("robs");
    if (!robs || game_mode_main() != 3)
        return;
    for (u32 side = 0; side < 2; side++) {
        u32 at = robs + side * 0x86c + 0xcc, wx = g_r32(at), wy = g_r32(at + 4);
        float fx, fy;
        memcpy(&fx, &wx, 4);
        memcpy(&fy, &wy, 4);
        if (!(fx > -1000 && fx < 2000 && fy > -1000 && fy < 2000))
            continue;
        int cx = (int)fx, cy = (int)fy;
        u32 col = side ? 0x0040c0ffu : 0x00ff4040u;
        for (int d = -9; d <= 9; d++)
            for (int t = -1; t <= 1; t++) {
                int px[2] = { cx + d, cx + t }, py[2] = { cy + t, cy + d };
                for (int k = 0; k < 2; k++)
                    if (px[k] >= 0 && px[k] < VW && py[k] >= 0 && py[k] < VH)
                        fb[py[k] * FBW + px[k]] = t == 0 && d > -9 && d < 9 ? col : 0;
            }
    }
}

/* The pass was into a texture: its pixels go where the frame buffer
 * registers say, in the format they say (texture_fb_write_regs_build: the
 * write start in texture memory, 8-byte units a row, the pack mode), so
 * that the polygons that use the texture find them. */
static void target_store(int ox)
{
    static const u8 bytes_of[8] = { 2, 2, 2, 2, 3, 4, 4, 0 };
    u32 bpp = bytes_of[tg.pack & 7];
    int w = tg.w - 2 * ox;              /* recomp: the pass's own width; ox columns were drawn beyond each side */
    if (!bpp || !tg.stride || (u64)tg.addr + (u64)(tg.h - 1) * tg.stride + (u64)w * bpp > VRAM_SIZE)
        return;
    u8 *base = mem_ptr(VRAM1 + tg.addr);
    if (!base)
        return;
    mem_track_host(base, (size_t)(tg.h - 1) * tg.stride + (size_t)w * bpp);     /* recomp */
    for (int y = 0; y < tg.h; y++) {
        const u32 *frow = fb + y * FBW + ox;
        u8 *out = base + (size_t)y * tg.stride;
        for (int x = 0; x < w; x++) {
            u32 c = frow[x], r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
            switch (tg.pack & 7) {
            case 0: *(u16 *)(out + 2 * x) = (u16)(r >> 3 << 10 | g >> 3 << 5 | b >> 3); break;
            case 1: *(u16 *)(out + 2 * x) = (u16)(r >> 3 << 11 | g >> 2 << 5 | b >> 3); break;
            case 2: *(u16 *)(out + 2 * x) = (u16)(0xf000u | r >> 4 << 8 | g >> 4 << 4 | b >> 4); break;
            case 3: *(u16 *)(out + 2 * x) = (u16)(0x8000u | r >> 3 << 10 | g >> 3 << 5 | b >> 3); break;
            case 4: out[3 * x] = (u8)b; out[3 * x + 1] = (u8)g; out[3 * x + 2] = (u8)r; break;
            case 5: *(u32 *)(out + 4 * x) = c & 0x00ffffffu; break;
            default: *(u32 *)(out + 4 * x) = c | 0xff000000u; break;
            }
        }
    }
}

static int tables_done;     /* recomp (test mode): file scope, so that view_program_changed can clear it */

/* recomp (test mode): the other program runs now: its tables are elsewhere */
void view_program_changed(void)
{
    tables_done = 0;
}

static void tables_once(void)
{
    if (tables_done)
        return;
    tables_done = 1;
    bytes_lo = global_addr("vertex_bytes_lo");
    bytes_hi = global_addr("vertex_bytes_hi");
    /* the specular byte of a material command is material_param_byte_table[type]
     * (model_list_compile); the type is the row of the library's own specular table */
    u32 tab = global_addr("material_param_byte_table");
    for (u32 b = 0; b < 256; b++) {
        spec_power[b] = (u8)(b / 8 ? b / 8 : 1);
        for (u32 j = 1; tab && j < 96; j++)
            if ((g_r32(tab + 4 * j) & 255) == b) {
                spec_power[b] = (u8)j;
                break;
            }
    }
}

/* ---- recomp (M6): the GPU path (view.h, view_host_gpu) ----
 *
 * A pass to the screen leaves here as the rasterizer would take it: its
 * triangles with their states, in the order raster() would draw them
 * (opaque, punch-through, the translucent list from the back), the opaque
 * list's volumes, the background plane and the registers. The textures go
 * into an arena of texels that the host keeps on the GPU: a slot of the
 * texture cache keeps its place in the arena until the arena is full, and
 * only what changed is sent. */

static void (*gpu_submit)(const view_gpu_frame *f);
/* recomp (docs/design.md section 78): passes into textures drawn by the host. The game draws a
 * stage's reflection in its water into a texture every frame: as many triangles as the screen's
 * again, which the rasterizer here drew on the processor whatever drew the screen. With
 * view_host_gpu_passes on, a pass of the one kind the game makes (16 bits a pixel as 5, 6 and 5,
 * rows as long as the picture is wide) leaves here as a pass to the screen does, and nothing is
 * written into texture memory, which the game never reads. gpu_tg: where in texture memory each
 * of the host's target pictures would be, and its size; a state of a later pass whose texture is
 * exactly that (the same place, size and format, not twiddled, one level) is drawn with the
 * host's picture. sum: texture memory there as the pass was drawn (the texture cache's own sum of
 * it); once the game has written a texture of its own there, a texture's sum is another, and the
 * picture is no longer what that memory holds. A texture that reads the very same memory another
 * way sends the place back to the rasterizer for good (gpu_tg_bad). */
static int gpu_passes_on;
static struct gpu_target {
    u32 addr;                           /* the target's place in video memory */
    int w, h, ox;                       /* the pass's own size; the columns drawn beyond each side */
    int live;
    int mirror;                         /* recomp (traced water): no pass was drawn for it: the host's rays mirror the scene */
    u32 sum, serial;
} gpu_tg[VIEW_GPU_TARGETS];
static u32 gpu_tg_serial;
static u32 gpu_tg_bad[8];
static int gpu_tg_bad_n;
static int gpu_tg_slot = -1;            /* the pass being drawn is for this one of the host's pictures; -1: not */

void view_host_gpu_passes(int on)
{
    __atomic_store_n(&gpu_passes_on, on != 0, __ATOMIC_RELAXED);
}

/* recomp (traced water): view.h */
static int rt_mirror_on;
static float rt_mirror_bg[3];
static float rt_mirror_fog[VIEW_RT_FOG_FLOATS];

void view_host_rt_mirror(int on)
{
    __atomic_store_n(&rt_mirror_on, on != 0, __ATOMIC_RELAXED);
}

/* the host's picture for the pass about to be drawn (tg is set; own_w is the pass's own width, ox
 * the columns beyond each side), or -1: the rasterizer draws it */
static int gpu_target_take(int own_w, int ox)
{
    u32 bytes = (u32)own_w * (u32)tg.h * 2;
    if ((tg.pack & 7) != 1 || tg.stride != (u32)own_w * 2 || (u64)tg.addr + bytes > VRAM_SIZE)
        return -1;
    const u8 *mem = mem_ptr(VRAM1 + tg.addr);
    if (!mem)
        return -1;
    for (int i = 0; i < gpu_tg_bad_n; i++)
        if (gpu_tg_bad[i] == tg.addr)
            return -1;
    struct gpu_target *e = NULL;
    for (int i = 0; i < VIEW_GPU_TARGETS && !e; i++)
        if (gpu_tg[i].live && gpu_tg[i].addr == tg.addr)
            e = &gpu_tg[i];
    for (int i = 0; i < VIEW_GPU_TARGETS && !e; i++)
        if (!gpu_tg[i].live)
            e = &gpu_tg[i];
    if (!e) {
        e = &gpu_tg[0];
        for (int i = 1; i < VIEW_GPU_TARGETS; i++)
            if (gpu_tg[i].serial < e->serial)
                e = &gpu_tg[i];
    }
    e->addr = tg.addr;
    e->w = own_w;
    e->h = tg.h;
    e->ox = ox;
    e->live = 1;
    e->mirror = 0;
    e->sum = tex_sum(mem, bytes);
    e->serial = ++gpu_tg_serial;
    return (int)(e - gpu_tg);
}

/* a state of a pass the host draws: its texture is one of the host's pictures (but the one being
 * drawn into) */
static void gpu_target_use(rstate *st, int self)
{
    const tex *t = st->t;
    u32 addr = (st->tcw & 0x1fffffu) << 3;
    for (int k = 0; k < VIEW_GPU_TARGETS; k++) {
        struct gpu_target *e = &gpu_tg[k];
        if (!e->live || e->addr != addr || k == self)
            continue;
        if (e->sum != t->sum) {
            e->live = 0;                /* the game has written there since the pass: texture memory's again */
            return;
        }
        /* 5, 6 and 5 bits, row after row, the pass's size, no smaller levels, no codebook */
        if ((st->tcw >> 25 & 0x7f) != 0x06 || t->levels != 1 || t->w != e->w || t->h != e->h) {
            fprintf(stderr, "view: the texture at %06x (control word %08x, %d x %d) reads the pass drawn there (%d x %d) "
                    "another way: passes there are drawn by the processor from now on\n", addr, st->tcw, t->w, t->h,
                    e->w, e->h);
            if (gpu_tg_bad_n < 8)
                gpu_tg_bad[gpu_tg_bad_n++] = addr;
            e->live = 0;
            return;
        }
        st->target = k + 1;
        st->target_ox = e->ox;
        return;
    }
}

static view_gpu_vertex *gpu_v;
static u32 gpu_v_n, gpu_v_cap;
/* recomp (section 151): flat_motion's: each 2D triangle's first vertex in gpu_v, then its five words */
static u32 *g2;
static u32 g2_n, g2_cap;
static view_gpu_state *gpu_st;
static u32 gpu_st_cap;
static view_gpu_draw *gpu_d;
static u32 gpu_d_n, gpu_d_cap;
static float *gpu_vol;
static u32 gpu_vol_n, gpu_vol_cap;
static view_gpu_volume *gpu_vols;
static u32 gpu_vols_cap;
static u32 *gpu_arena;
static u32 gpu_arena_top;
static view_gpu_range *gpu_dirty;
static u32 gpu_dirty_n, gpu_dirty_cap;
static int gpu_reset = 1;
static struct gpu_slot {
    u32 tcw, size_bits, stride, sum, at, cap;
    int valid;
} gpu_slots[TEX_SLOTS];

void view_host_gpu(void (*submit)(const view_gpu_frame *f))
{
    gpu_submit = submit;
    if (submit && !gpu_arena) {
        gpu_arena = malloc((size_t)VIEW_GPU_ARENA * sizeof(u32));
        if (!gpu_arena) {
            fprintf(stderr, "view: no memory\n");
            exit(1);
        }
    }
}

static u32 tex_texels(const tex *t)
{
    u32 n = 0;
    for (int l = 0; l < t->levels; l++)
        n += (u32)(t->w >> l) * (u32)(t->h >> l);
    return n;
}

/* the texture's place in the arena; 0xffffffff when the arena cannot take it this frame */
static u32 gpu_tex(const tex *t, int *full)
{
    struct gpu_slot *g = &gpu_slots[t - texc];
    u32 n = tex_texels(t);
    int copy = 0;
    if (!g->valid || g->cap < n) {
        if (gpu_arena_top + n > VIEW_GPU_ARENA) {
            *full = 1;
            return 0xffffffffu;
        }
        g->at = gpu_arena_top;
        g->cap = n;
        gpu_arena_top += n;
        g->valid = 1;
        copy = 1;
    }
    if (copy || g->tcw != t->tcw || g->size_bits != t->size_bits || g->stride != t->stride || g->sum != t->sum) {
        memcpy(gpu_arena + g->at, t->pix, (size_t)n * 4);
        GROW(gpu_dirty, gpu_dirty_cap, gpu_dirty_n + 1);
        if (gpu_dirty_n && gpu_dirty[gpu_dirty_n - 1].at + gpu_dirty[gpu_dirty_n - 1].n == g->at)
            gpu_dirty[gpu_dirty_n - 1].n += n;
        else
            gpu_dirty[gpu_dirty_n++] = (view_gpu_range){ g->at, n };
        g->tcw = t->tcw;
        g->size_bits = t->size_bits;
        g->stride = t->stride;
        g->sum = t->sum;
    }
    return g->at;
}

static inline u32 gpu_rgba(float r, float g, float b, float a)
{
/* recomp (section 95): to the nearest byte, not the one below */
#define B8(f) ((u32)((f) <= 0 ? 0 : (f) >= 255 ? 255 : (int)((f) + 0.5f)))
    return B8(r) | B8(g) << 8 | B8(b) << 16 | B8(a) << 24;
#undef B8
}

static float *gpu_mv;                   /* recomp (section 117): where each of gpu_v's vertices was (view.h) */
static u32 gpu_mv_cap;
static signed char *gpu_face;            /* recomp (section 144): each of gpu_v's triangles' (view.h) */
static u32 gpu_face_cap;
static float *gpu_scroll;               /* recomp (section 153): each of gpu_v's triangles' (view.h) */
static u32 gpu_scroll_cap;
static float *gpu_fade;                 /* recomp (section 153): each of gpu_st's states' (view.h, fade_from) */
static u32 gpu_fade_cap;
static int gpu_fade_any;
static float *gpu_mn;                   /* recomp (section 146): each of gpu_v's vertices' normal then (view.h) */
static u32 gpu_mn_cap;

static void gpu_tri(const scene *sc, const dtri *d, u32 list, float *zmax, u32 solid)
{
    const rstate *st = &sc->st[d->st];
    u32 depth = st->isp >> 29;
    if (!depth)
        return;
    /* recomp (section 106): a tri-linear filter's second pass comes at the first pass's own depth */
    if (list == 2 && (st->tsp >> 13 & 3) == 3 && (st->tsp >> 8 & 15) && st->t && st->t->levels > 1 && (st->tcw >> 27 & 7) != 4)
        depth |= 2;
    view_gpu_draw k = { gpu_v_n, 3, list, depth, list != 2 && !(st->isp >> 26 & 1), list == 2 ? st->tsp >> 29 : 1,
                        list == 2 ? st->tsp >> 26 & 7 : 0, list != 2 && (st->pcw >> 7 & 1), solid, d->mdl };
    view_gpu_draw *last = gpu_d_n ? &gpu_d[gpu_d_n - 1] : NULL;
    if (last && last->first + last->count == gpu_v_n && last->list == k.list && last->depth == k.depth &&
        last->zwrite == k.zwrite && last->src == k.src && last->dst == k.dst && last->shadow == k.shadow &&
        last->solid == k.solid && last->strip == k.strip) {
        last->count += 3;
    } else {
        GROW(gpu_d, gpu_d_cap, gpu_d_n + 1);
        gpu_d[gpu_d_n++] = k;
    }
    GROW(gpu_v, gpu_v_cap, gpu_v_n + 3);
    if (tw_live && !d->mdl) {           /* recomp (section 151): flat_motion's */
        GROW(g2, g2_cap, g2_n + 6);
        g2[g2_n++] = gpu_v_n;
        g2[g2_n++] = st->pcw;
        g2[g2_n++] = st->isp;
        g2[g2_n++] = st->tsp;
        g2[g2_n++] = st->tcw;
        g2[g2_n++] = list;
    }
    if (mo_live) {
        GROW(gpu_mv, gpu_mv_cap, (gpu_v_n + 3) * 3);
        GROW(gpu_face, gpu_face_cap, gpu_v_n / 3 + 1);
        gpu_face[gpu_v_n / 3] = (signed char)d->face;
        if (mo_scrolled) {              /* recomp (section 153) */
            GROW(gpu_scroll, gpu_scroll_cap, (gpu_v_n / 3 + 1) * 2);
            gpu_scroll[gpu_v_n / 3 * 2] = d->su;
            gpu_scroll[gpu_v_n / 3 * 2 + 1] = d->sv;
        }
        if (tw_live)
            GROW(gpu_mn, gpu_mn_cap, (gpu_v_n + 3) * 3);
    }
    for (int i = 0; i < 3; i++) {
        const rv *p = &d->v[i];
        if (mo_live) {
            /* recomp (section 117): where it was in the frame before (the wide picture's shift is in
             * this frame's pixels already, and goes into that frame's the same); its own place where
             * that is not known */
            float *q = &gpu_mv[gpu_v_n * 3];
            if (p->mw != 0) {
                q[0] = p->mx + (float)draw_ox * p->mw;
                q[1] = p->my;
                q[2] = p->mw;
            } else {
                float w = p->z > 1e-30f ? 1.0f / p->z : 1.0f;
                q[0] = p->x * w;
                q[1] = p->y * w;
                q[2] = w;
            }
            if (tw_live) {              /* recomp (section 146) */
                float *n = &gpu_mn[gpu_v_n * 3];
                n[0] = n[1] = n[2] = 0;
                if (d->gl && p->a < 4.0f)
                    oct_get(p->a, p->oa, n);
            }
        }
        view_gpu_vertex *o = &gpu_v[gpu_v_n++];
        o->x = p->x;
        o->y = p->y;
        o->z = p->z;
        o->u = p->u;
        o->v = p->v;
        o->state = d->st;
        o->lit = d->gl;
        if (d->gl) {                    /* recomp (section 67) */
            o->col = o->ofs = 0;
            o->n[0] = p->r; o->n[1] = p->g; o->n[2] = p->b;
            o->l[0] = p->or_; o->l[1] = p->og; o->l[2] = p->ob;
        } else {
            o->col = gpu_rgba(p->r, p->g, p->b, p->a);
            o->ofs = gpu_rgba(p->or_, p->og, p->ob, p->oa);
            o->n[0] = o->n[1] = o->n[2] = o->l[0] = o->l[1] = o->l[2] = 0;
            if (d->spr) {               /* recomp (section 104): the texture coordinates the sprite spans */
                o->n[0] = fminf(d->v[0].u, fminf(d->v[1].u, d->v[2].u));
                o->n[1] = fminf(d->v[0].v, fminf(d->v[1].v, d->v[2].v));
                o->n[2] = fmaxf(d->v[0].u, fmaxf(d->v[1].u, d->v[2].u));
                o->l[0] = fmaxf(d->v[0].v, fmaxf(d->v[1].v, d->v[2].v));
                o->l[1] = 1.0f;
            }
        }
        if (p->z > *zmax && p->z < 1e30f)
            *zmax = p->z;
    }
}

/* recomp (ray tracing, docs/design.md section 74): the scene as the strips made it, for the host to
 * trace rays through: every strip's triangles with their vertices through the vertex matrix and
 * their normals through the normal matrix, none of them left out by the near plane, the culling
 * or the screen's edges (strip_job's own walk of a strip, without those). */
static int rt_on;

void view_host_rt(int on)
{
    __atomic_store_n(&rt_on, on < 0 ? 0 : on > 2 ? 2 : on, __ATOMIC_RELAXED);
}

/* recomp (section 116): a strip record's fingerprint (view_rt_job.name) */
static u64 rt_name(const u8 *p, u32 n, u32 format)
{
    u64 h = 0x9E3779B97F4A7C15ull ^ (u64)n << 20 ^ format, w;
    u32 i = 0;
    for (; i + 8 <= n; i += 8) {
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 29;
    }
    w = 0;
    if (i < n)
        memcpy(&w, p + i, n - i);
    h = (h ^ w ^ (u64)(n - i) << 56) * 0xC4CEB9FE1A85EC53ull;
    return h ^ h >> 32;
}

/* recomp (motion vectors, docs/design.md section 117). A temporal upscaler (DLSS, FSR) wants to know
 * where each pixel's surface was in the frame before. The host makes that from where each vertex was,
 * and a vertex's place then is its strip record's vertices of that frame through that frame's matrix
 * and projection. So each strip record of a frame to the screen is looked up in the frame before:
 *   - by its vertices' fingerprint (rt_name: the same bytes, so a model the game only moves by its
 *     matrix: nearly all of a stage, and a fighter's rigid pieces). Where the frame before had the
 *     same model several times (a row of posts, two fighters of one kind), the one whose first vertex
 *     was nearest before the eye;
 *   - failing that (the game worked the vertices out anew: a fighter's skin), a record of the same
 *     make (as many vertices of the same format, the same material and texture) that no other record
 *     of this frame has taken, again the nearest; that one's vertices of then are kept for it.
 * A record found neither way gets nothing, and its vertices their own places of this frame: no
 * motion. The frame before is the one drawn before, eight vertical blanks back at most. */
static int mo_on;

void view_host_motion(int on)
{
    __atomic_store_n(&mo_on, on != 0, __ATOMIC_RELAXED);
}

typedef struct hjob {                   /* a strip record of the frame before */
    u64 name;                           /* its vertices' fingerprint */
    u32 key, count;                     /* its make's (motion_item), and its vertices */
    u32 voff;                           /* its vertices in mo_bytes; ~0: not kept (they were the frame before's own) */
    u32 next;                           /* 1 + the next of its bucket; 0: none */
    u16 size, format;
    u8 taken;
    float m[16], at[3];                 /* the vertex matrix and sx, cx, sy, cy; its first vertex before the eye */
    float n[9], env[2];                 /* recomp (section 146): its normal matrix, its environment offsets */
    u32 ls;                             /* and its light set, of mo_sets */
    u32 tsp, tcw, ptcw;                 /* recomp (section 153): its texture's words, and mjob's */
    u8 since, held;
} hjob;
/* recomp (section 146): the frame before's light sets, as view_gpu_frame.lights has them */
static float *mo_sets;
static u32 mo_sets_n, mo_sets_cap;

static u32 sets_fill(const scene *sc, float *sets)
{
    u32 n = 0;
    for (u32 i = 0; i < sc->ls_n; i++) {
        const lightset *s = &sc->ls[i];
        sets[n++] = s->amb[0]; sets[n++] = s->amb[1]; sets[n++] = s->amb[2];
        /* recomp (sections 93 and 98): 1 when what is over full goes into the offset color */
        sets[n++] = s->over ? 1.0f : 0.0f;
        for (int k = 0; k < 15; k++) {
            const light *l = &s->l[k];
            sets[n++] = l->col[0]; sets[n++] = l->col[1]; sets[n++] = l->col[2];
            sets[n++] = (float)((l->on ? 1 : 0) | (l->point ? 2 : 0) | (l->linear ? 4 : 0));
            sets[n++] = l->dir[0]; sets[n++] = l->dir[1]; sets[n++] = l->dir[2]; sets[n++] = l->ka;
            sets[n++] = l->pos[0]; sets[n++] = l->pos[1]; sets[n++] = l->pos[2]; sets[n++] = l->kb;
            sets[n++] = l->ck; sets[n++] = l->cb; sets[n++] = (float)l->dmode; sets[n++] = (float)l->route;
        }
    }
    return n;
}
#define MO_BUCKETS 4096u
static hjob *mo_hist;
static u32 mo_hist_n, mo_hist_cap, mo_head[MO_BUCKETS];
static u8 *mo_bytes;
static u32 mo_bytes_n, mo_bytes_cap;
static u32 mo_hist_frame, mo_from;      /* the frame before's vertical blank; the one this frame's places are of (0: none) */
static int mo_hist_have;
/* the scene's strip records: fingerprint, make, first vertex before the eye, found by fingerprint */
static u64 *mo_name;
static u32 *mo_key;
static float *mo_at;
static u8 *mo_same;
static u32 mo_name_cap, mo_key_cap, mo_at_cap, mo_same_cap, mo_use_cap, mo_found;

static void motion_item(int i, void *arg)
{
    const scene *sc = arg;
    const sjob *j = &sc->jobs[i];
    const u8 *p = sc->vcopy + j->voff;
    const rstate *st = &sc->st[j->st];
    mo_name[i] = rt_name(p, j->count * (u32)j->size, j->format);
    u32 make[8] = { j->count, j->size, j->format, j->base, j->offset, j->k, st->tsp, st->tcw };
    mo_key[i] = (u32)rt_name((const u8 *)make, sizeof make, 0);
    float *at = mo_at + 3 * (size_t)i;
    at[0] = at[1] = at[2] = 0;
    if (j->count && j->size >= 16) {
        const float *f = (const float *)(p + 4), *m = sc->xf[j->xf].m;
        at[0] = f[0] * m[0] + f[1] * m[3] + f[2] * m[6] + m[9];
        at[1] = f[0] * m[1] + f[1] * m[4] + f[2] * m[7] + m[10];
        at[2] = f[0] * m[2] + f[1] * m[5] + f[2] * m[8] + m[11];
    }
}

/* recomp (docs/design.md section 152): a record of many small pieces, each a strip of its own and all
 * as long (the leaves in the air of a stage: one triangle a leaf, 86 or 114 leaves a record). The game
 * does not keep a piece in its place among the record's: the leaf that is third now was another one
 * in the frame before, so by its place in the record a leaf's place of then was another leaf's, and
 * a picture between two frames had it there (a leaf of the other kind, from across the screen).
 * Here each piece of now gets the piece of then that is nearest to it and of its kind (the same
 * texture coordinates), the nearest pairs first. A piece with none near (farther than four times
 * what half the pieces moved, and than twice its own size) has no place of then: it is a new one,
 * and stands still.
 * now, was: the record's vertices of this frame and of the frame before. The answer is was, or the
 * pieces of was in the order of now (in mo_fix, which motion_begin made large enough) */
typedef struct mpiece {
    float n[3], w[3], d, ext;
    u32 pick, order;
    u8 taken;
} mpiece;
static u8 *mo_fix;
static u32 mo_fix_n, mo_fix_cap;
static mpiece *mo_pc;
static u32 mo_pc_cap;

static int mpiece_cmp(const void *a, const void *b)
{
    float x = mo_pc[*(const u32 *)a].d, y = mo_pc[*(const u32 *)b].d;
    return x < y ? -1 : x > y ? 1 : *(const u32 *)a < *(const u32 *)b ? -1 : 1;
}

/* how far piece k of now is from piece w of then, squared */
static float mpiece_d(u32 k, u32 w)
{
    const mpiece *a = &mo_pc[k], *b = &mo_pc[w];
    float x = a->n[0] - b->w[0], y = a->n[1] - b->w[1], z = a->n[2] - b->w[2];
    return x * x + y * y + z * z;
}

/* piece k of now and piece w of then have the same texture coordinates */
static int mpiece_kind(const u8 *now, const u8 *was, u32 k, u32 w, u32 len, u32 size, u32 uv_at)
{
    for (u32 i = 0; i < len; i++)
        if (memcmp(now + (size_t)(k * len + i) * size + uv_at, was + (size_t)(w * len + i) * size + uv_at, 8))
            return 0;
    return 1;
}

static const u8 *motion_pieces(const sjob *j, const u8 *now, const u8 *was)
{
    u32 size = j->size, count = j->count, len = 0;
    if (size < 16 || count < 6)
        return was;
    for (u32 i = 0; i < count && i < 8; i++)
        if (*(const u32 *)(now + (size_t)i * size) >> 31) {
            len = i + 1;
            break;
        }
    if (len < 3 || count % len || count / len < 2)
        return was;
    u32 g = count / len;
    for (u32 i = 0; i < count; i++) {
        u32 end = i % len == len - 1;
        if (*(const u32 *)(now + (size_t)i * size) >> 31 != end || *(const u32 *)(was + (size_t)i * size) >> 31 != end)
            return was;
    }
    /* pieces that lie apart only. A model's skin can be cut into strips all as long too (a fighter's
     * hand), and its pieces are not to be dealt out anew: the nearest piece of then is often the
     * neighbor's there, and the hand came apart. Its strips share their corners, loose pieces do not */
    if (g > 1024)
        return was;
    for (u32 a = 0; a < count; a++)
        for (u32 b = (a / len + 1) * len; b < count; b++)
            if (!memcmp(now + (size_t)a * size + 4, now + (size_t)b * size + 4, 12))
                return was;
    int has_uv = j->format >> 3 & 1;
    u32 uv_at = 16 + (j->format & 4 ? 16 : 0);
    if (has_uv && uv_at + 8 > size)
        has_uv = 0;
    GROW(mo_pc, mo_pc_cap, g + 1);
    u32 *order = (u32 *)(void *)(mo_fix + mo_fix_n);    /* (room that is this record's own, until it is filled) */
    for (u32 k = 0; k < g; k++) {
        mpiece *q = &mo_pc[k];
        memset(q, 0, sizeof *q);
        for (u32 i = 0; i < len; i++) {
            const float *a = (const float *)(now + (size_t)(k * len + i) * size + 4);
            const float *b = (const float *)(was + (size_t)(k * len + i) * size + 4);
            for (int c = 0; c < 3; c++) {
                q->n[c] += a[c] / (float)len;
                q->w[c] += b[c] / (float)len;
            }
        }
        for (u32 i = 0; i < len; i++) {
            const float *a = (const float *)(now + (size_t)(k * len + i) * size + 4);
            float dx = a[0] - q->n[0], dy = a[1] - q->n[1], dz = a[2] - q->n[2], e = dx * dx + dy * dy + dz * dz;
            if (e > q->ext)
                q->ext = e;
        }
    }
    int moved = 0;
    for (u32 k = 0; k < g; k++) {
        mpiece *q = &mo_pc[k];
        q->d = 1e30f;
        q->pick = ~0u;
        for (u32 w = 0; w < g; w++) {
            float d = mpiece_d(k, w);
            if (d < q->d && (!has_uv || mpiece_kind(now, was, k, w, len, size, uv_at))) {
                q->d = d;
                q->pick = w;
            }
        }
        if (q->pick != k)
            moved = 1;
    }
    if (!moved)
        return was;                     /* every piece is the nearest to its own place: the order held */
    if ((size_t)g * sizeof(u32) > (size_t)count * size)
        return was;
    for (u32 k = 0; k < g; k++)
        order[k] = k;
    qsort(order, g, sizeof *order, mpiece_cmp);
    float half = mo_pc[order[g / 2]].d;                 /* what half the pieces moved at most (squared) */
    for (u32 o = 0; o < g; o++)
        mo_pc[o].order = order[o];
    for (u32 o = 0; o < g; o++) {
        u32 k = mo_pc[o].order;
        mpiece *q = &mo_pc[k];
        float best = 1e30f;
        u32 pick = ~0u;
        for (u32 w = 0; w < g; w++) {
            if (mo_pc[w].taken)
                continue;
            float d = mpiece_d(k, w);
            if (d < best && (!has_uv || mpiece_kind(now, was, k, w, len, size, uv_at))) {
                best = d;
                pick = w;
            }
        }
        if (pick != ~0u && !(best <= 16.0f * half || best <= 4.0f * q->ext))
            pick = ~0u;
        q->pick = pick;
        if (pick != ~0u)
            mo_pc[pick].taken = 1;
    }
    u8 *out = mo_fix + mo_fix_n;
    for (u32 k = 0; k < g; k++) {
        u32 pick = mo_pc[k].pick;
        memcpy(out + (size_t)k * len * size, pick != ~0u ? was + (size_t)pick * len * size : now + (size_t)k * len * size,
               (size_t)len * size);
    }
    mo_fix_n += count * size;
    return out;
}

/* before a scene to the screen's strips are worked through: each strip record's place in the frame before */
/* recomp (docs/design.md section 153): a texture that scrolls (a waterfall). The game moves it by
 * writing every vertex's texture coordinates anew, each by the same amount (1/30 of the texture a
 * frame), while the vertices stand where they stood. Between two frames the texture is to be between
 * too. now, was: the record's vertices of this frame and of the frame before; tsp: its texture's
 * word. 1 and *su, *sv (what was added since the frame before): every vertex's coordinates moved by
 * the same amount. Where the texture repeats, the amount is the short way round (the game starts
 * again a whole texture back now and then). Not over 0.1 of the texture: a larger step is a picture
 * of several in one texture being changed for the next, which is not to slide across */
#define SCROLL_MOST 0.1f
static int motion_scroll(const sjob *j, u32 tsp, const u8 *now, const u8 *was, float *su, float *sv)
{
    u32 size = j->size, uv_at = 16 + (j->format & 4 ? 16 : 0);
    if (!(j->format >> 3 & 1) || uv_at + 8 > size || !j->count || j->env)
        return 0;
    float d[2] = { 0, 0 };
    for (u32 i = 0; i < j->count; i++) {
        const u8 *a = now + (size_t)i * size, *b = was + (size_t)i * size;
        if (memcmp(a + 4, b + 4, 12))
            return 0;
        for (int k = 0; k < 2; k++) {
            float e = *(const float *)(a + uv_at + 4 * k) - *(const float *)(b + uv_at + 4 * k);
            if (!(fabsf(e) < 64.0f))
                return 0;
            if (!i)
                d[k] = e;
            else if (fabsf(e - d[k]) > 1e-4f)
                return 0;
        }
    }
    for (int k = 0; k < 2; k++) {
        int clamp = tsp >> (16 - k) & 1, flip = tsp >> (18 - k) & 1;
        float period = flip ? 2.0f : 1.0f;
        if (!clamp)
            d[k] -= period * roundf(d[k] / period);
        if (fabsf(d[k]) > SCROLL_MOST)
            return 0;
    }
    if (fabsf(d[0]) < 1e-6f && fabsf(d[1]) < 1e-6f)
        return 0;
    *su = d[0];
    *sv = d[1];
    return 1;
}

/* recomp (docs/design.md section 153): a texture changed for another (a pond's surface: four pictures
 * of ripples, the next one every second frame, so the water moved 30 times a second under a scene
 * drawn between two frames). The record at this one's place in the frame before, with the same
 * vertices and a texture of the same kind elsewhere in texture memory, had the picture before. From
 * then the new picture comes in evenly over as many frames as the old one was shown (the game's own
 * step, which is how long the new one will be shown too), so each picture drawn has a little more of
 * it: with two frames a picture and two pictures drawn a frame, a quarter, a half, three quarters,
 * all. FADE_MOST: a picture shown longer than that is not one of a running sequence.
 * was: the record of the frame before at this one's place, or NULL. tween: the host draws pictures
 * between two frames */
#define FADE_MOST 8
static void motion_fade(scene *sc, u32 i, const hjob *was, int tween)
{
    const sjob *j = &sc->jobs[i];
    const rstate *st = &sc->st[j->st];
    mjob *u = &mo_use[i];
    u->ptcw = 0;
    u->since = u->held = 0;
    if (!was || was->name != mo_name[i] || was->count != j->count || was->size != j->size || was->format != j->format ||
        was->tsp != st->tsp || !st->textured)
        return;
    if (was->tcw == st->tcw) {
        u->ptcw = was->ptcw;
        u->held = was->held;
        u->since = was->since < 255 ? (u8)(was->since + 1) : 255;
    } else if (!((was->tcw ^ st->tcw) & ~0x1fffffu)) {  /* (the same kind of texture at another address) */
        u->ptcw = was->tcw;
        u->held = was->since < 255 ? (u8)(was->since + 1) : 255;
        u->since = 0;
    }
    if (!tween || !u->ptcw || u->held > FADE_MOST || u->since >= u->held || !st->t || st->target || st->wide_u ||
        j->st >= mo_st_n)
        return;
    const tex *w = tex_get(st->tsp, u->ptcw);
    if (!w || w->w != st->t->w || w->h != st->t->h || w->levels != st->t->levels)
        return;
    mo_st_was[j->st] = w;
    mo_st_fade[2 * j->st] = (float)u->since / (float)u->held;
    mo_st_fade[2 * j->st + 1] = (float)(u->since + 1) / (float)u->held;
    mo_fading = 1;
}

static void motion_begin(scene *sc)
{
    u32 n = sc->jobs_n;
    mo_scrolled = 0;
    mo_fading = 0;
    GROW(mo_st_was, mo_st_was_cap, sc->st_n + 1);
    GROW(mo_st_fade, mo_st_fade_cap, 2 * (sc->st_n + 1));
    mo_st_n = sc->st_n;
    memset(mo_st_was, 0, (size_t)mo_st_n * sizeof *mo_st_was);
    int tween = __atomic_load_n(&tw_on, __ATOMIC_RELAXED);
    {   /* section 152: room for every record's vertices of then, put in order (motion_pieces) */
        u32 all = 0;
        for (u32 i = 0; i < n; i++)
            all += sc->jobs[i].count * (u32)sc->jobs[i].size;
        GROW(mo_fix, mo_fix_cap, all + 8);
        mo_fix_n = 0;
    }
    GROW(mo_name, mo_name_cap, n + 1);
    GROW(mo_key, mo_key_cap, n + 1);
    GROW(mo_at, mo_at_cap, 3 * (n + 1));
    GROW(mo_same, mo_same_cap, n + 1);
    GROW(mo_use, mo_use_cap, n + 1);
    pool_run(motion_item, (int)n, sc);
    int have = mo_hist_have && machine_frame - mo_hist_frame <= 8u;
    mo_from = have ? mo_hist_frame : 0;
    mo_found = 0;
    for (u32 i = 0; i < mo_hist_n; i++)
        mo_hist[i].taken = 0;
    for (u32 i = 0; i < n; i++) {
        const sjob *j = &sc->jobs[i];
        const float *at = mo_at + 3 * (size_t)i;
        hjob *same = NULL, *other = NULL;
        float ds = 0, dn = 0;
        mo_use[i].m = NULL;
        mo_use[i].v = NULL;
        mo_use[i].su = mo_use[i].sv = 0;
        mo_same[i] = 0;
        for (u32 h = have ? mo_head[mo_key[i] % MO_BUCKETS] : 0; h; h = mo_hist[h - 1].next) {
            hjob *c = &mo_hist[h - 1];
            if (c->key != mo_key[i] || c->count != j->count || c->size != j->size || c->format != j->format)
                continue;
            float dx = c->at[0] - at[0], dy = c->at[1] - at[1], dz = c->at[2] - at[2], d = dx * dx + dy * dy + dz * dz;
            if (c->name == mo_name[i]) {
                if (!same || d < ds) {
                    same = c;
                    ds = d;
                }
            } else if (!c->taken && (!other || d < dn)) {
                other = c;
                dn = d;
            }
        }
        /* recomp (section 145): the same vertices are not always the same record. Banners wave alike, one
         * a step behind the other, so a banner's vertices of this frame were another banner's in the frame
         * before, 11 units away, and that one's place was taken for it (the banner jumped). A record of
         * the same make at under a quarter of that distance is the likelier one */
        if (same && other && dn * 16.0f < ds)
            same = NULL;
        /* recomp (section 152): a model drawn twice (a fighter's two hands are one model). With the
         * fists together and moving, the nearest first vertex of then was the other hand's, and a piece
         * of the hand was drawn between two frames by the other hand's matrix: the hand came apart. The
         * game sends its records in the same order frame after frame, so the record at this one's own
         * place in the frame before, when it has the same vertices, is the one.
         * Section 153: and whatever its make was then. A pond's surface is a record whose texture is the
         * next of four every second frame, so by its make it was not in the frame before at all, and a
         * picture between two frames had it at this frame's place under banks at their place between */
        if (have && i < mo_hist_n) {
            hjob *c = &mo_hist[i];
            if (c->name == mo_name[i] && c->count == j->count && c->size == j->size && c->format == j->format)
                same = c;
        }
        if (same) {
            mo_use[i].m = same->m;
            mo_same[i] = 1;
            mo_found++;
        } else if (other) {
            other->taken = 1;
            mo_use[i].m = other->m;
            mo_use[i].v = other->voff != ~0u ? mo_bytes + other->voff : NULL;
            if (mo_use[i].v && motion_scroll(j, sc->st[j->st].tsp, sc->vcopy + j->voff, mo_use[i].v, &mo_use[i].su,
                                             &mo_use[i].sv))
                mo_scrolled = 1;        /* section 153 */
            else if (mo_use[i].v)       /* section 152 */
                mo_use[i].v = motion_pieces(j, sc->vcopy + j->voff, mo_use[i].v);
            mo_found++;
        }
        motion_fade(sc, i, have && i < mo_hist_n ? &mo_hist[i] : NULL, tween);  /* section 153 */
        const hjob *was = same ? same : other;
        mo_use[i].nm = was ? was->n : NULL;     /* recomp (section 146) */
        mo_use[i].env_u = was ? was->env[0] : 0;
        mo_use[i].env_v = was ? was->env[1] : 0;
        mo_use[i].ls = was ? was->ls : 0;
    }
    mo_live = 1;
    tw_live = tween;
}

/* recomp (the water's mirror between two frames, docs/design.md section 156; view.h, cam_was): how the
 * stage stood before the eye in the frame before. A strip record that was in that frame with the same
 * projection gives its matrix of then times the inverse of its matrix of now; every record of something
 * that stands still in the stage gives the same twelve numbers, the camera's move, and a fighter's limb
 * gives its own. The move that the records with the most vertices agree on is the stage's. (Not the
 * water's own record's: the harbor's water does not move as its stage does.) Up to CAM_SORTS different
 * moves are told apart, which the stage's is among: its records come first. A stage is many records (the
 * Shrine: 360), a limb one or two: a move that under CAM_RECORDS records share is not taken for the
 * camera's (section 157: with fighters alone before a backdrop, a turning body was). 1, or 0 when none is
 * known */
#define CAM_SORTS 48
#define CAM_RECORDS 8
static int cam_was(const scene *sc, float out[12])
{
    float sort[CAM_SORTS][12];
    u32 votes[CAM_SORTS], recs[CAM_SORTS], n = 0, best = 0;
    for (u32 i = 0; i < sc->jobs_n; i++) {
        const sjob *j = &sc->jobs[i];
        const float *w = mo_use[i].m;
        if (!w || !j->count)
            continue;
        const xform *xf = &sc->xf[j->xf];
        const float *m = xf->m;
        if (w[12] != xf->sx || w[13] != xf->cx || w[14] != xf->sy || w[15] != xf->cy)
            continue;
        /* the inverse of now's three columns, by rows: inv[r][c] */
        double a = m[0], b = m[3], c = m[6], d = m[1], e = m[4], g = m[7], h = m[2], k = m[5], l = m[8];
        double det = a * (e * l - g * k) - b * (d * l - g * h) + c * (d * k - e * h);
        if (!(det > 1e-12 || det < -1e-12))
            continue;
        double inv[3][3] = { { (e * l - g * k) / det, (c * k - b * l) / det, (b * g - c * e) / det },
                             { (g * h - d * l) / det, (a * l - c * h) / det, (c * d - a * g) / det },
                             { (d * k - e * h) / det, (b * h - a * k) / det, (a * e - b * d) / det } };
        float t[12];
        int bad = 0;
        for (int col = 0; col < 3; col++)
            for (int row = 0; row < 3; row++)
                t[3 * col + row] = (float)(w[row] * inv[0][col] + w[3 + row] * inv[1][col] + w[6 + row] * inv[2][col]);
        for (int row = 0; row < 3; row++)
            t[9 + row] = w[9 + row] - (t[row] * m[9] + t[3 + row] * m[10] + t[6 + row] * m[11]);
        for (int x = 0; x < 12; x++)
            bad |= t[x] != t[x];
        if (bad)
            continue;
        u32 s = 0;
        for (; s < n; s++) {
            int same = 1;
            for (int x = 0; x < 12 && same; x++)
                same = fabsf(t[x] - sort[s][x]) <= (x < 9 ? 2e-4f : 5e-3f);
            if (same)
                break;
        }
        if (s == n) {
            if (n == CAM_SORTS)
                continue;
            memcpy(sort[n], t, sizeof t);
            recs[n] = 0;
            votes[n++] = 0;
        }
        votes[s] += j->count;
        recs[s]++;
        if (votes[s] > votes[best])
            best = s;
    }
    if (!n || recs[best] < CAM_RECORDS)
        return 0;
    memcpy(out, sort[best], 12 * sizeof(float));
    return 1;
}

/* after it was handed over: this scene is the frame before from now on */
static void motion_end(const scene *sc)
{
    u32 n = sc->jobs_n;
    mo_live = 0;
    tw_live = 0;
    GROW(mo_hist, mo_hist_cap, n + 1);
    memset(mo_head, 0, sizeof mo_head);
    mo_bytes_n = 0;
    for (u32 i = 0; i < n; i++) {
        const sjob *j = &sc->jobs[i];
        const xform *xf = &sc->xf[j->xf];
        hjob *h = &mo_hist[i];
        h->name = mo_name[i];
        h->key = mo_key[i];
        h->count = j->count;
        h->size = j->size;
        h->format = j->format;
        h->taken = 0;
        memcpy(h->m, xf->m, 12 * sizeof(float));
        h->m[12] = xf->sx;
        h->m[13] = xf->cx;
        h->m[14] = xf->sy;
        h->m[15] = xf->cy;
        memcpy(h->n, xf->n, sizeof h->n);       /* recomp (section 146) */
        h->env[0] = xf->env_u;
        h->env[1] = xf->env_v;
        h->ls = j->ls;
        h->tsp = sc->st[j->st].tsp;             /* recomp (section 153) */
        h->tcw = sc->st[j->st].tcw;
        h->ptcw = mo_use[i].ptcw;
        h->since = mo_use[i].since;
        h->held = mo_use[i].held;
        memcpy(h->at, mo_at + 3 * (size_t)i, sizeof h->at);
        h->voff = ~0u;
        if (!mo_same[i]) {              /* vertices that were not the frame before's: the next frame may ask for them */
            u32 bytes = j->count * (u32)j->size;
            GROW(mo_bytes, mo_bytes_cap, mo_bytes_n + bytes + 1);
            memcpy(mo_bytes + mo_bytes_n, sc->vcopy + j->voff, bytes);
            h->voff = mo_bytes_n;
            mo_bytes_n += bytes;
        }
        h->next = mo_head[h->key % MO_BUCKETS];
        mo_head[h->key % MO_BUCKETS] = i + 1;
    }
    GROW(mo_sets, mo_sets_cap, (sc->ls_n + 1) * VIEW_GPU_LIGHTSET_FLOATS);
    mo_sets_n = sets_fill(sc, mo_sets);
    mo_hist_n = n;
    mo_hist_frame = machine_frame;
    mo_hist_have = 1;
}

/* recomp (docs/design.md section 151): the shadows between two frames. The opaque list's volumes are
 * models' strips as the scene's are, so a volume's strip is looked up in the frame before as motion_begin
 * looks a scene's strip up (its vertices' fingerprint, or the nearest one with as many vertices), and
 * each corner's place then is worked out with that frame's matrix: vtri says which three vertices of the
 * strip the corner lies between and how. */
typedef struct hvol {
    u64 name;
    u32 pos, count;
    u8 taken;
    float m[16], at[3];
} hvol;
static hvol *vh;
static u32 vh_n, vh_cap, vh_frame;
static int vh_have;
static float *vh_pos;
static u32 vh_pos_cap;
static float *gpu_vmv;
static u32 gpu_vmv_cap, gpu_vol_found;

static void vol_motion(const scene *sc)
{
    static u64 *name;
    static float *at;
    static const float **use_m, **use_p;
    static u32 name_cap, at_cap, m_cap, p_cap;
    u32 n = sc->vr_n;
    GROW(name, name_cap, n + 1);
    GROW(at, at_cap, 3 * (n + 1));
    GROW(use_m, m_cap, n + 1);
    GROW(use_p, p_cap, n + 1);
    int have = vh_have && machine_frame - vh_frame <= 8u;
    for (u32 i = 0; i < vh_n; i++)
        vh[i].taken = 0;
    for (u32 i = 0; i < n; i++) {
        const vrec *r = &sc->vr[i];
        const float *f = sc->vpos + r->pos, *m = r->m;
        name[i] = rt_name((const u8 *)f, r->count * 3 * (u32)sizeof(float), 0);
        float *a = at + 3 * (size_t)i;
        a[0] = a[1] = a[2] = 0;
        if (r->count) {
            a[0] = f[0] * m[0] + f[1] * m[3] + f[2] * m[6] + m[9];
            a[1] = f[0] * m[1] + f[1] * m[4] + f[2] * m[7] + m[10];
            a[2] = f[0] * m[2] + f[1] * m[5] + f[2] * m[8] + m[11];
        }
        hvol *same = NULL, *other = NULL;
        float ds = 0, dn = 0;
        for (u32 h = 0; have && h < vh_n; h++) {
            hvol *c = &vh[h];
            if (c->count != r->count)
                continue;
            float dx = c->at[0] - a[0], dy = c->at[1] - a[1], dz = c->at[2] - a[2], d = dx * dx + dy * dy + dz * dz;
            if (c->name == name[i]) {
                if (!same || d < ds) {
                    same = c;
                    ds = d;
                }
            } else if (!c->taken && (!other || d < dn)) {
                other = c;
                dn = d;
            }
        }
        if (same && other && dn * 16.0f < ds)   /* (as motion_begin) */
            same = NULL;
        use_m[i] = use_p[i] = NULL;
        if (same) {
            use_m[i] = same->m;
            use_p[i] = f;
        } else if (other) {
            other->taken = 1;
            use_m[i] = other->m;
            use_p[i] = vh_pos + other->pos;
        }
    }
    /* the corners, in gpu_vol's own order */
    GROW(gpu_vmv, gpu_vmv_cap, gpu_vol_n + 9);
    gpu_vol_found = 0;
    u32 o = 0;
    for (u32 k = 0; k < sc->vols_n[0]; k++) {
        const vol *v = &sc->vols[0][k];
        const vtri *t = sc->vt[0] + v->first;
        float *q0 = gpu_vmv + o;
        int ok = v->n > 0;
        float lx = 1e9f, ly = 1e9f, hx = -1e9f, hy = -1e9f;
        for (u32 i = 0; ok && i < v->n; i++) {
            if (!t[i].rec || !use_m[t[i].rec - 1]) {
                ok = 0;
                break;
            }
            const vrec *r = &sc->vr[t[i].rec - 1];
            const float *pm = use_m[t[i].rec - 1], *pp = use_p[t[i].rec - 1];
            for (int c = 0; c < 3; c++) {
                float g[3] = { 0, 0, 0 };
                for (int j = 0; j < 3; j++) {
                    const float *s = pp + (size_t)t[i].vi[j] * 3;
                    float w = t[i].bw[c][j];
                    g[0] += s[0] * w;
                    g[1] += s[1] * w;
                    g[2] += s[2] * w;
                }
                float PX = g[0] * pm[0] + g[1] * pm[3] + g[2] * pm[6] + pm[9];
                float PY = g[0] * pm[1] + g[1] * pm[4] + g[2] * pm[7] + pm[10];
                float PZ = g[0] * pm[2] + g[1] * pm[5] + g[2] * pm[8] + pm[11];
                float *q = q0 + (i * 3 + (u32)c) * 3;
                q[0] = pm[13] * PZ + pm[12] * PX + (float)draw_ox * PZ;
                q[1] = pm[15] * PZ + pm[14] * PY;
                q[2] = PZ;
                float x = PZ > 0 ? q[0] / PZ : 0, y = PZ > 0 ? q[1] / PZ : 0;
                if (!(PZ >= r->near_z * 0.999f && x > -GUARD_FAR && x < GUARD_FAR && y > -GUARD_FAR && y < GUARD_FAR)) {
                    ok = 0;
                    break;
                }
                if (x < lx) lx = x;
                if (x > hx) hx = x;
                if (y < ly) ly = y;
                if (y > hy) hy = y;
            }
        }
        if (ok) {
            view_gpu_volume *g = &gpu_vols[k];
            lx = floorf(lx < -30000.0f ? -30000.0f : lx);
            ly = floorf(ly < -30000.0f ? -30000.0f : ly);
            hx = ceilf(hx > 30000.0f ? 30000.0f : hx);
            hy = ceilf(hy > 30000.0f ? 30000.0f : hy);
            if (lx < g->x0) g->x0 = lx;
            if (ly < g->y0) g->y0 = ly;
            if (hx > g->x1) g->x1 = hx;
            if (hy > g->y1) g->y1 = hy;
            gpu_vol_found++;
        } else {
            for (u32 i = 0; i < v->n * 3; i++) {
                const float *p = gpu_vol + o + i * 3;
                float w = p[2] > 1e-30f ? 1.0f / p[2] : 1.0f;
                q0[i * 3] = p[0] * w;
                q0[i * 3 + 1] = p[1] * w;
                q0[i * 3 + 2] = w;
            }
        }
        o += v->n * 9;
    }
    /* this scene is the frame before from now on */
    GROW(vh, vh_cap, n + 1);
    GROW(vh_pos, vh_pos_cap, sc->vpos_n + 1);
    memcpy(vh_pos, sc->vpos, (size_t)sc->vpos_n * sizeof(float));
    for (u32 i = 0; i < n; i++) {
        vh[i].name = name[i];
        vh[i].pos = sc->vr[i].pos;
        vh[i].count = sc->vr[i].count;
        vh[i].taken = 0;
        memcpy(vh[i].m, sc->vr[i].m, sizeof vh[i].m);
        memcpy(vh[i].at, at + 3 * (size_t)i, sizeof vh[i].at);
    }
    vh_n = n;
    vh_frame = machine_frame;
    vh_have = 1;
}

/* recomp (docs/design.md section 151): the 2D layer between two frames. A triangle sent to the chips
 * already transformed has no name, so it is found in the frame before by what it is drawn with: the
 * same four words of the chip, the same list, and
 *  1. the same texture coordinates: the nearest such triangle that no other took, each corner within
 *     FLAT_FAR pixels of where it is now (one that stood where it stands, with its colors, first; then
 *     one with its colors before one without);
 *  2. or the same place and texture coordinates that all moved alike, by FLAT_SCROLL texels at most
 *     (a pattern that scrolls across a polygon that stands still).
 * A triangle not found is drawn where it is, as before. */
#define FLAT_FAR 32.0f
#define FLAT_SCROLL 4.0f
#define FLAT_BUCKETS 2048u
typedef struct hflat {
    view_gpu_flat t;
    u32 w[5], k1, k2, n1, n2;
    u8 taken;
} hflat;
static hflat *fh, *fcur;
static u32 fh_n, fh_cap, fcur_cap, fh_frame, fh_h1[FLAT_BUCKETS], fh_h2[FLAT_BUCKETS];
static int fh_have;
static view_gpu_flat *gpu_flat;
static u32 gpu_flat_n, gpu_flat_cap, gpu_flat_found;

static int flat_differs(const view_gpu_flat *a, const view_gpu_flat *b)
{
    return memcmp(a->x, b->x, sizeof a->x + sizeof a->y + sizeof a->z + sizeof a->u + sizeof a->v) != 0 ||
           memcmp(a->col, b->col, sizeof a->col + sizeof a->ofs) != 0;
}

static void flat_take(hflat *c, const hflat *now, u32 at)
{
    c->taken = 1;
    gpu_flat_found++;
    if (!flat_differs(&c->t, &now->t))
        return;
    GROW(gpu_flat, gpu_flat_cap, gpu_flat_n + 1);
    gpu_flat[gpu_flat_n] = c->t;
    gpu_flat[gpu_flat_n++].at = at;
}

static void flat_motion(void)
{
    u32 n = g2_n / 6;
    GROW(fcur, fcur_cap, n + 1);
    int have = fh_have && machine_frame - fh_frame <= 8u;
    gpu_flat_n = gpu_flat_found = 0;
    for (u32 i = 0; i < fh_n; i++)
        fh[i].taken = 0;
    for (u32 i = 0; i < n; i++) {
        hflat *c = &fcur[i];
        const view_gpu_vertex *v = gpu_v + g2[i * 6];
        memset(c, 0, sizeof *c);
        for (int k = 0; k < 3; k++) {
            /* (-0 and 0 are one place) */
            c->t.x[k] = v[k].x + 0.0f;
            c->t.y[k] = v[k].y + 0.0f;
            c->t.z[k] = v[k].z;
            c->t.u[k] = v[k].u + 0.0f;
            c->t.v[k] = v[k].v + 0.0f;
            c->t.col[k] = v[k].col;
            c->t.ofs[k] = v[k].ofs;
        }
        memcpy(c->w, g2 + i * 6 + 1, sizeof c->w);
        u64 h = rt_name((const u8 *)c->w, sizeof c->w, 0);
        c->k1 = (u32)(h ^ rt_name((const u8 *)c->t.u, sizeof c->t.u + sizeof c->t.v, 1));
        c->k2 = (u32)(h ^ rt_name((const u8 *)c->t.x, sizeof c->t.x + sizeof c->t.y, 2));
    }
    /* 1, in two turns: what stands as it stood takes its own first */
    for (int turn = 0; have && turn < 2; turn++)
        for (u32 i = 0; i < n; i++) {
            hflat *c = &fcur[i], *best = NULL;
            float bd = 0;
            if (c->taken)
                continue;
            for (u32 h = fh_h1[c->k1 % FLAT_BUCKETS]; h; h = fh[h - 1].n1) {
                hflat *p = &fh[h - 1];
                if (p->taken || p->k1 != c->k1 || memcmp(p->w, c->w, sizeof c->w) ||
                    memcmp(p->t.u, c->t.u, sizeof c->t.u + sizeof c->t.v))
                    continue;
                float d = 0;
                int far_ = 0;
                for (int k = 0; k < 3; k++) {
                    float dx = p->t.x[k] - c->t.x[k], dy = p->t.y[k] - c->t.y[k];
                    d += dx * dx + dy * dy;
                    if (!(fabsf(dx) <= FLAT_FAR && fabsf(dy) <= FLAT_FAR))
                        far_ = 1;
                }
                int tint = memcmp(p->t.col, c->t.col, sizeof c->t.col + sizeof c->t.ofs) != 0;
                if (far_ || (turn == 0 && (d != 0 || tint)))
                    continue;
                if (tint)
                    d += 1e9f;
                if (!best || d < bd) {
                    best = p;
                    bd = d;
                }
            }
            if (best) {
                c->taken = 1;
                flat_take(best, c, g2[i * 6]);
            }
        }
    /* 2 */
    for (u32 i = 0; have && i < n; i++) {
        hflat *c = &fcur[i];
        if (c->taken)
            continue;
        float us = (float)(8u << (c->w[2] >> 3 & 7)), vs = (float)(8u << (c->w[2] & 7));
        for (u32 h = fh_h2[c->k2 % FLAT_BUCKETS]; h; h = fh[h - 1].n2) {
            hflat *p = &fh[h - 1];
            if (p->taken || p->k2 != c->k2 || memcmp(p->w, c->w, sizeof c->w) ||
                memcmp(p->t.x, c->t.x, sizeof c->t.x + sizeof c->t.y))
                continue;
            float du = c->t.u[0] - p->t.u[0], dv = c->t.v[0] - p->t.v[0];
            int alike = fabsf(du) * us <= FLAT_SCROLL && fabsf(dv) * vs <= FLAT_SCROLL;
            for (int k = 1; alike && k < 3; k++)
                alike = fabsf(c->t.u[k] - p->t.u[k] - du) * us < 0.01f && fabsf(c->t.v[k] - p->t.v[k] - dv) * vs < 0.01f;
            if (!alike)
                continue;
            c->taken = 1;
            flat_take(p, c, g2[i * 6]);
            break;
        }
    }
    /* this frame's are the frame before's from now on */
    hflat *sw = fh;
    u32 swc = fh_cap;
    fh = fcur;
    fh_cap = fcur_cap;
    fcur = sw;
    fcur_cap = swc;
    fh_n = n;
    memset(fh_h1, 0, sizeof fh_h1);
    memset(fh_h2, 0, sizeof fh_h2);
    for (u32 i = 0; i < n; i++) {
        fh[i].taken = 0;
        fh[i].n1 = fh_h1[fh[i].k1 % FLAT_BUCKETS];
        fh_h1[fh[i].k1 % FLAT_BUCKETS] = i + 1;
        fh[i].n2 = fh_h2[fh[i].k2 % FLAT_BUCKETS];
        fh_h2[fh[i].k2 % FLAT_BUCKETS] = i + 1;
    }
    fh_frame = machine_frame;
    fh_have = 1;
}

static void rt_export(const scene *sc, view_gpu_frame *f, int triangles)
{
    /* recomp (section 116): the strip records, their vertices as the game sent them (the scene's
     * own copy) and their matrices; no triangle is made here any more (view_rt_job_tris) */
    static view_rt_strip *strips;
    static view_rt_job *jobs;
    static view_rt_xf *xfs;
    static u32 strips_cap, jobs_cap, xfs_cap;
    GROW(strips, strips_cap, sc->jobs_n + 1);
    GROW(jobs, jobs_cap, sc->jobs_n + 1);
    GROW(xfs, xfs_cap, sc->xf_n + 1);
    for (u32 i = 0; i < sc->xf_n; i++) {
        memcpy(xfs[i].m, sc->xf[i].m, sizeof xfs[i].m);
        memcpy(xfs[i].n, sc->xf[i].n, sizeof xfs[i].n);
    }
    for (u32 ji = 0; ji < sc->jobs_n; ji++) {
        const sjob *j = &sc->jobs[ji];
        int bumped = j->format >> 8 & 1;
        view_rt_strip *s = &strips[ji];
        s->base[0] = (float)(j->base >> 16 & 255); s->base[1] = (float)(j->base >> 8 & 255);
        s->base[2] = (float)(j->base & 255); s->base[3] = (float)(j->base >> 24);
        s->spec[0] = (float)(j->offset >> 16 & 255); s->spec[1] = (float)(j->offset >> 8 & 255);
        s->spec[2] = (float)(j->offset & 255); s->spec[3] = (float)j->spec;
        s->lights = j->ls;
        s->state = j->st;
        s->flags = (j->unlit ? VIEW_RT_UNLIT : 0) | (j->env ? VIEW_RT_ENV : 0) | (bumped ? VIEW_RT_BUMPED : 0) | (u32)j->k << 4 |
                   (j->use_ofs ? VIEW_RT_OFFSET : 0) | (j->keep ? VIEW_RT_ONE_SIDED : 0) | (j->keep < 0 ? VIEW_RT_BACK : 0);
        s->pad = 0;
        view_rt_job *o = &jobs[ji];
        o->voff = j->voff;
        o->count = j->count;
        o->size = j->size;
        o->format = j->format;
        o->xf = j->xf;
        /* (a host that gets the triangles made here keeps nothing, and asks for no fingerprint) */
        /* (recomp, section 117: the motion vectors' look-up has made it already) */
        o->name = triangles ? 0 : mo_live ? mo_name[ji] : rt_name(sc->vcopy + j->voff, j->count * (u32)j->size, j->format);
    }
    f->rt_tris = NULL;
    f->nrt_tris = 0;
    f->rt_strips = strips;
    f->nrt_strips = sc->jobs_n;
    f->rt_jobs = jobs;
    f->rt_verts = sc->vcopy;
    f->nrt_verts = sc->vcopy_n;
    f->rt_xf = xfs;
    f->nrt_xf = sc->xf_n;
    f->rt_near = sc->jobs_n ? sc->xf[sc->jobs[0].xf].near_z : 0;
    if (triangles) {    /* for a host whose tracer keeps no meshes: every record's triangles, as ever */
        static view_rt_tri *tris;
        static u32 tris_cap;
        u32 most = 0, nt = 0;
        for (u32 ji = 0; ji < sc->jobs_n; ji++)
            most += jobs[ji].count;
        GROW(tris, tris_cap, most + 1);
        for (u32 ji = 0; ji < sc->jobs_n; ji++)
            nt += view_rt_job_tris(f, ji, 0, tris + nt);
        f->rt_tris = tris;
        f->nrt_tris = nt;
    }
}

/* recomp (section 116): view.h. The walk of a strip record's vertices that rt_export did for every
 * record of every frame: strip_job's own walk of a strip, without the near plane, the culling and
 * the screen's edges */
u32 view_rt_job_tris(const view_gpu_frame *f, u32 job, int model, view_rt_tri *out)
{
    if (job >= f->nrt_strips || !f->rt_jobs)
        return 0;
    const view_rt_job *j = &f->rt_jobs[job];
    if (j->xf >= f->nrt_xf || (u64)j->voff + (u64)j->count * j->size > f->nrt_verts)
        return 0;
    const u8 *p = f->rt_verts + j->voff;
    u32 format = j->format, nt = 0;
    int size = j->size;
    int has_uv = format >> 3 & 1, has_col = format >> 6 & 1, bumped = format >> 8 & 1;
    int uv_at = 16 + (format & 4 ? 16 : 0), col_at = uv_at + (has_uv ? 8 : 0);
    const float *m = f->rt_xf[j->xf].m, *nm = f->rt_xf[j->xf].n;
    int odd = 0, have = 0;
    view_rt_vertex first, before, prev;
    memset(&first, 0, sizeof first);
    before = prev = first;
    for (u32 i = 0; i < j->count; i++, p += size) {
        u32 ctl = *(const u32 *)p;
        const float *fp = (const float *)(p + 4);
        view_rt_vertex v;
        float nx = (float)(s8)ctl, ny = (float)(s8)(ctl >> 8), nzz = (float)(s8)(ctl >> 16);
        if (model) {
            v.p[0] = fp[0]; v.p[1] = fp[1]; v.p[2] = fp[2];
            v.n[0] = nx; v.n[1] = ny; v.n[2] = nzz;
        } else {
            v.p[0] = fp[0] * m[0] + fp[1] * m[3] + fp[2] * m[6] + m[9];
            v.p[1] = fp[0] * m[1] + fp[1] * m[4] + fp[2] * m[7] + m[10];
            v.p[2] = fp[0] * m[2] + fp[1] * m[5] + fp[2] * m[8] + m[11];
            float gx = nx * nm[0] + ny * nm[1] + nzz * nm[2];
            float gy = nx * nm[3] + ny * nm[4] + nzz * nm[5];
            float gz = nx * nm[6] + ny * nm[7] + nzz * nm[8];
            float len = sqrtf(gx * gx + gy * gy + gz * gz);
            if (len > 0) {
                gx /= len; gy /= len; gz /= len;
            }
            v.n[0] = gx; v.n[1] = gy; v.n[2] = gz;
        }
        v.uv[0] = has_uv ? *(const float *)(p + uv_at) : 0;
        v.uv[1] = has_uv ? *(const float *)(p + uv_at + 4) : 0;
        v.col = has_col && !bumped ? *(const u32 *)(p + col_at) : 0;
        v.ofs = v.col ? *(const u32 *)(p + col_at + 4) : 0;
        /* the strip's own order (strip_job): a strip's triangles turn alternately, and the
         * odd ones are handed over turned back, so that one strip turns one way */
        int code = ctl >> 29 & 3;
        if (have == 0) {
            first = prev = v;
            have = 1;
        } else if (have == 1) {
            before = prev;
            prev = v;
            have = 2;
        } else {
            if (code == 3)
                odd = 0;
            else if (code == 1)
                odd ^= 1;
            if (code) {
                view_rt_tri *t = &out[nt++];
                t->strip = job;
                t->v[0] = code == 2 ? first : before;
                t->v[1] = prev;
                t->v[2] = v;
                if (code != 2 && odd) {
                    view_rt_vertex w = t->v[0];
                    t->v[0] = t->v[1];
                    t->v[1] = w;
                }
            }
            if (code == 3)
                first = before;
            before = prev;
            prev = v;
        }
        if (ctl >> 31)
            have = 0;
    }
    return nt;
}

/* recomp (traced water): what the pass about to be drawn (tg is set) has behind everything, and
 * its fog, for the host's rays */
static void rt_mirror_note(void)
{
    bgplane bp;
    bg_plane(&bp);
    float k = (float)bp.fog / 256.0f;
    float fc[3] = { (float)(tg.fog_col >> 16 & 255), (float)(tg.fog_col >> 8 & 255), (float)(tg.fog_col & 255) };
    for (int c = 0; c < 3; c++) {
        rt_mirror_bg[c] = (bp.c0[c] * (1.0f - k) + fc[c] * k) / 255.0f;
        rt_mirror_fog[129 + c] = fc[c];
    }
    for (int i = 0; i < 129; i++)
        rt_mirror_fog[i] = (float)tg.fog_tab[i];
    rt_mirror_fog[132] = tg.fog_density;
    rt_mirror_fog[133] = tg.fog_on ? 1.0f : 0.0f;
}

static void gpu_export(scene *sc)
{
    view_gpu_frame f;
    memset(&f, 0, sizeof f);
    /* the states and their textures; a full arena starts again, once */
    GROW(gpu_st, gpu_st_cap, sc->st_n + 1);
    for (int pass = 0; pass < 2; pass++) {
        int full = 0;
        gpu_fade_any = 0;
        if (gpu_reset) {
            for (u32 i = 0; i < TEX_SLOTS; i++)
                gpu_slots[i].valid = 0;
            gpu_arena_top = 0;
            gpu_dirty_n = 0;
            f.arena_reset = 1;
            gpu_reset = 0;
        }
        for (u32 i = 0; i < sc->st_n; i++) {
            const rstate *r = &sc->st[i];
            view_gpu_state *o = &gpu_st[i];
            memset(o, 0, sizeof *o);
            o->pcw = r->pcw | (u32)r->cls << 8;     /* recomp (section 186): bits 8 and 9, which the chip leaves free */
            o->isp = r->isp;
            o->tsp = r->tsp;
            o->tcw = r->tcw;
            for (int k = 0; k < 4; k++)
                o->clip[k] = r->clip[k];
            if (r->target) {            /* recomp (section 78): the host's own picture, not the arena */
                /* recomp (traced water): the host's rays in its place (1), or the picture is there (2) */
                f.rt_mirror = gpu_tg[r->target - 1].mirror ? 1 : f.rt_mirror ? f.rt_mirror : 2;
                o->target = (u32)r->target;
                o->target_ox = (u32)r->target_ox;
                o->tex_w = (u32)r->t->w;
                o->tex_h = (u32)r->t->h;
                o->tex_levels = 1;
            } else if (r->t) {
                u32 at = gpu_tex(r->t, &full);
                if (at != 0xffffffffu) {
                    o->tex_at = at;
                    o->tex_w = (u32)r->t->w;
                    o->tex_h = (u32)r->t->h;
                    o->tex_levels = (u32)r->t->levels;
                    if (mo_live && tw_live && mo_fading && i < mo_st_n && mo_st_was[i]) {
                        /* recomp (section 153): mixed with the texture it had before (motion_fade) */
                        u32 was = gpu_tex(mo_st_was[i], &full);
                        if (was != 0xffffffffu) {
                            u32 q = (u32)(mo_st_fade[2 * i + 1] * 65535.0f + 0.5f);
                            GROW(gpu_fade, gpu_fade_cap, sc->st_n + 1);
                            if (!gpu_fade_any)
                                memset(gpu_fade, 0, (size_t)sc->st_n * sizeof *gpu_fade);
                            gpu_fade_any = 1;
                            gpu_fade[i] = mo_st_fade[2 * i];
                            o->tex_was = was;
                            o->fade = q < 1 ? 1 : q > 65535 ? 65535 : q;
                        }
                    }
                }
            }
        }
        if (!full || pass)
            break;
        gpu_reset = 1;
    }
    float zmax = 0;
    gpu_v_n = gpu_d_n = 0;
    g2_n = 0;
    /* recomp (section 73): which runs are a strip's (the 3D scene); the others came straight to the chips */
    static u8 *strips[2];
    static u32 strips_cap[2];
    for (u32 k = 0; k < 2; k++) {
        GROW(strips[k], strips_cap[k], sc->runs_n[k] + 1);
        memset(strips[k], 0, sc->runs_n[k] + 1);
    }
    for (u32 i = 0; i < sc->jobs_n; i++)
        if (sc->jobs[i].k < 2)
            strips[sc->jobs[i].k][sc->jobs[i].run] = 1;
    for (u32 k = 0; k < 2; k++)
        for (u32 r = 0; r < sc->runs_n[k]; r++) {
            const dtri *d = sc->tris[k] + sc->runs[k][r].first;
            for (u32 i = sc->runs[k][r].n; i; i--, d++)
                gpu_tri(sc, d, k, &zmax, strips[k][r]);
        }
    for (u32 i = 0; i < sc->order_n; i++)
        gpu_tri(sc, sc->tris[2] + sc->order[i], 2, &zmax, 0);
    /* the opaque list's volumes */
    gpu_vol_n = 0;
    GROW(gpu_vols, gpu_vols_cap, sc->vols_n[0] + 1);
    for (u32 n = 0; n < sc->vols_n[0]; n++) {
        const vol *v = &sc->vols[0][n];
        gpu_vols[n].first = gpu_vol_n / 3;
        gpu_vols[n].count = v->n * 3;
        gpu_vols[n].kind = v->kind;
        gpu_vols[n].x0 = v->x0;
        gpu_vols[n].y0 = v->y0;
        gpu_vols[n].x1 = v->x1;
        gpu_vols[n].y1 = v->y1;
        GROW(gpu_vol, gpu_vol_cap, gpu_vol_n + v->n * 9);
        for (u32 i = 0; i < v->n; i++) {
            const vtri *t = sc->vt[0] + v->first + i;
            for (int c = 0; c < 3; c++) {
                gpu_vol[gpu_vol_n++] = t->x[c];
                gpu_vol[gpu_vol_n++] = t->y[c];
                gpu_vol[gpu_vol_n++] = t->z[c];
                if (t->z[c] > zmax && t->z[c] < 1e30f)
                    zmax = t->z[c];
            }
        }
    }
    bgplane bp;
    bg_plane(&bp);
    f.frame = machine_frame;
    f.w = tg.w;
    f.h = tg.h;
    f.target = tg.to_texture ? gpu_tg_slot + 1 : 0;     /* recomp (section 78) */
    f.target_ox = tg.to_texture ? draw_ox : 0;
    f.zmax = zmax;
    if (sc->jobs_n) {                   /* recomp (section 73): the wide picture's shift is in the pixels already */
        const xform *xf = &sc->xf[sc->jobs[0].xf];
        f.proj[0] = xf->sx;
        f.proj[1] = xf->cx + (float)draw_ox;
        f.proj[2] = xf->sy;
        f.proj[3] = xf->cy;
    }
    f.alpha_ref = tg.alpha_ref;
    f.fog_on = tg.fog_on;
    f.fog_density = tg.fog_density;
    memcpy(f.fog_tab, tg.fog_tab, sizeof f.fog_tab);
    f.fog_col = tg.fog_col;
    f.fog_col_vert = tg.fog_col_vert;
    f.shadow_scale = tg.shadow_scale;
    memcpy(f.bg_c0, bp.c0, sizeof f.bg_c0);
    memcpy(f.bg_ga, bp.ga, sizeof f.bg_ga);
    memcpy(f.bg_gb, bp.gb, sizeof f.bg_gb);
    f.bg_x0 = bp.x0;
    f.bg_y0 = bp.y0;
    f.bg_fog = bp.fog;
    f.v = gpu_v;
    f.nv = gpu_v_n;
    f.st = gpu_st;
    f.nst = sc->st_n;
    f.draws = gpu_d;
    f.ndraws = gpu_d_n;
    f.vol_xyz = gpu_vol;
    f.nvol_xyz = gpu_vol_n / 3;
    f.vols = gpu_vols;
    f.nvols = sc->vols_n[0];
    f.translucent_volumes = sc->vols_n[1];
    int rt = tg.to_texture ? 0 : __atomic_load_n(&rt_on, __ATOMIC_RELAXED);    /* recomp (section 74; 116: 1 or 2) */
    if (sc->gl_on || rt) {              /* recomp (section 67): the strip records and the light sets */
        static float *sets;
        static u32 sets_cap;
        GROW(sets, sets_cap, (sc->ls_n + 1) * VIEW_GPU_LIGHTSET_FLOATS + VIEW_RT_FOG_FLOATS);
        u32 n = sets_fill(sc, sets);
        if (sc->gl_on) {
            f.lit = sc->gl_rec;
            f.nlit = sc->jobs_n * VIEW_GPU_LIT_FLOATS;
        }
        if (rt && f.rt_mirror && n) {   /* recomp (traced water): the pass's fog, after the light sets */
            f.rt_fog_at = n;
            memcpy(sets + n, rt_mirror_fog, sizeof rt_mirror_fog);
            n += VIEW_RT_FOG_FLOATS;
        }
        f.lights = sets;
        f.nlights = n;
    }
    if (rt)
        rt_export(sc, &f, rt == 1);
    if (mo_live) {                      /* recomp (section 117) */
        f.mv = gpu_mv;
        f.nmv = gpu_v_n;
        f.face = tw_live ? gpu_face : NULL;     /* section 144 */
        f.nface = tw_live ? gpu_v_n / 3 : 0;
        f.scroll = tw_live && mo_scrolled ? gpu_scroll : NULL;  /* section 153 */
        f.nscroll = tw_live && mo_scrolled ? gpu_v_n / 3 : 0;
        f.fade_from = gpu_fade_any ? gpu_fade : NULL;
        f.nfade_from = gpu_fade_any ? sc->st_n : 0;
        if (tw_live && sc->gl_on && gpu_v_n) {  /* section 146 */
            for (u32 i = 0; i < sc->jobs_n; i++)
                sc->tw_rec[(size_t)i * VIEW_GPU_WAS_FLOATS + 2] += (float)draw_ox;
            f.mn = gpu_mn;
            f.nmn = gpu_v_n;
            f.lit_was = sc->tw_rec;
            f.nlit_was = sc->jobs_n * VIEW_GPU_WAS_FLOATS;
            f.lights_was = mo_sets;
            f.nlights_was = mo_sets_n;
        }
        f.mv_from = mo_from;
        f.mv_jobs = sc->jobs_n;
        f.mv_found = mo_found;
        if (mo_live)                    /* recomp (sections 156 and 157) */
            f.cam_was_ok = cam_was(sc, f.cam_was);
        if (tw_live) {                  /* section 151 */
            vol_motion(sc);
            f.vol_mv = gpu_vmv;
            f.nvol_mv = gpu_vol_n / 3;
            f.vol_found = gpu_vol_found;
            flat_motion();
            f.flat = gpu_flat;
            f.nflat = gpu_flat_n;
            f.flat_seen = g2_n / 6;
            f.flat_found = gpu_flat_found;
        }
    }
    memcpy(f.rt_mirror_bg, rt_mirror_bg, sizeof f.rt_mirror_bg);    /* recomp (traced water) */
    /* recomp (traced water, docs/design.md section 159): the water's own plane. Its strips are a mesh the
     * game moves in waves, drawn with a matrix of its own, and the plane the waves move about is that
     * matrix's: its second column the way up, its fourth a point of it (the Shrine: up exactly, 2 under
     * the ring). The first strip of the frame that takes the reflection's picture gives it */
    f.rt_mirror_plane_ok = 0;
    for (u32 i = 0; f.rt_mirror && i < sc->jobs_n; i++) {
        const sjob *j = &sc->jobs[i];
        if (!sc->st[j->st].target || !j->count)
            continue;
        const float *m = sc->xf[j->xf].m;
        float l = sqrtf(m[3] * m[3] + m[4] * m[4] + m[5] * m[5]);
        if (!(l > 1e-6f))
            continue;
        for (int x = 0; x < 3; x++)
            f.rt_mirror_plane[x] = m[3 + x] / l;
        f.rt_mirror_plane[3] = (m[3] * m[9] + m[4] * m[10] + m[5] * m[11]) / l;
        f.rt_mirror_plane_ok = 1;
        break;
    }
    f.arena = gpu_arena;
    f.arena_texels = gpu_arena_top;
    f.dirty = gpu_dirty;
    f.ndirty = gpu_dirty_n;
    gpu_submit(&f);
    gpu_dirty_n = 0;
}

/* recomp: a triangle looks the same stretched sideways: it has no texture,
 * or v does not change along x (by half a texel at most across it) and
 * each row of the texels its coordinates cover is one colour */
static int tex_flat_across(const tex *t, const dtri *d)
{
    if (!t || !t->lv[0] || t->w <= 0 || t->h <= 0)
        return 1;
    const rv *p0 = &d->v[0], *p1 = &d->v[1], *p2 = &d->v[2];
    float det = (p1->x - p0->x) * (p2->y - p0->y) - (p2->x - p0->x) * (p1->y - p0->y);
    if (!(det > 1e-3f || det < -1e-3f))
        return 0;
    float dvdx = ((p1->v - p0->v) * (p2->y - p0->y) - (p2->v - p0->v) * (p1->y - p0->y)) / det;
    float lx = fminf(p0->x, fminf(p1->x, p2->x)), hx = fmaxf(p0->x, fmaxf(p1->x, p2->x));
    if (!(fabsf(dvdx) * (hx - lx) * (float)t->h <= 0.5f))
        return 0;
    float u0 = p0->u, u1 = u0, v0 = p0->v, v1 = v0;
    for (int j = 1; j < 3; j++) {
        u0 = fminf(u0, d->v[j].u);
        u1 = fmaxf(u1, d->v[j].u);
        v0 = fminf(v0, d->v[j].v);
        v1 = fmaxf(v1, d->v[j].v);
    }
    if (!(u0 > -1e4f && u1 < 1e4f && v0 > -1e4f && v1 < 1e4f))
        return 0;
    int w = t->w, h = t->h;
    int x0 = (int)floorf(u0 * (float)w), x1 = (int)ceilf(u1 * (float)w) - 1;
    int y0 = (int)floorf(v0 * (float)h), y1 = (int)ceilf(v1 * (float)h) - 1;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    if (x1 - x0 >= w) { x0 = 0; x1 = w - 1; }
    if (y1 - y0 >= h) { y0 = 0; y1 = h - 1; }
    for (int y = y0; y <= y1; y++) {
        const u32 *row = t->lv[0] + (size_t)((y % h + h) % h) * (size_t)w;
        u32 first = row[(x0 % w + w) % w];
        for (int x = x0 + 1; x <= x1; x++)
            if (row[(x % w + w) % w] != first)
                return 0;
    }
    return 1;
}

static inline void tri_box(const dtri *d, float *lx, float *hx, float *ly, float *hy)
{
    *lx = fminf(d->v[0].x, fminf(d->v[1].x, d->v[2].x));
    *hx = fmaxf(d->v[0].x, fmaxf(d->v[1].x, d->v[2].x));
    *ly = fminf(d->v[0].y, fminf(d->v[1].y, d->v[2].y));
    *hy = fmaxf(d->v[0].y, fmaxf(d->v[1].y, d->v[2].y));
}

/* recomp (sections 39 and 104): which 2D triangles go on to a wide picture's
 * sides. One that looks the same stretched sideways, lies along the top or
 * the bottom of the game's screen (or covers all of it), and reaches from
 * side to side: by itself, or as one half of a bar that the game sends as a
 * left and a right half (another of the same look, on the same lines,
 * reaches the other side, and the two meet). Those are the stage intros'
 * black bars, the fades and flashes, the Game Over card's bands: without
 * them the wide picture's sides would show what they are there to cover.
 * What lies across the middle of the screen is a page's own content (the
 * rankings table's lines and header) and stays in the 4:3 picture with the
 * rest of the 2D. */
static void edge_mark(scene *sc)
{
    GROW(sc->edge_go, sc->edge_go_cap, sc->edge_n + 1);
    for (u32 i = 0; i < sc->edge_n; i++) {
        const dtri *d = &sc->tris[sc->edge[i] >> 30][sc->edge[i] & 0x3fffffffu];
        float lx, hx, ly, hy;
        tri_box(d, &lx, &hx, &ly, &hy);
        sc->edge_go[i] = (ly <= 0 || hy >= VH) && tex_flat_across(sc->st[d->st].t, d);
        /* section 160: a translucent, textured picture laid over the whole screen and past it on every side (the
         * opening's burst of light behind a fighter's outline: 648 x 490) is light over the picture, not a
         * page's content: with the picture to the target's sides */
        if (!sc->edge_go[i] && sc->edge[i] >> 30 == 2 && sc->st[d->st].t && lx < 0 && hx > VW && ly < 0 && hy > VH)
            sc->edge_go[i] = 1;
    }
    for (u32 i = 0; i < sc->edge_n; i++) {
        const dtri *d = &sc->tris[sc->edge[i] >> 30][sc->edge[i] & 0x3fffffffu];
        float lx, hx, ly, hy;
        tri_box(d, &lx, &hx, &ly, &hy);
        if (!sc->edge_go[i] || (lx <= 0 && hx >= VW))
            continue;
        /* one side only: the other half? (No half is ever struck off here whose own other half is
         * still to be asked: the two find each other or neither does.) */
        int found = 0;
        for (u32 j = 0; j < sc->edge_n && !found; j++) {
            const dtri *e = &sc->tris[sc->edge[j] >> 30][sc->edge[j] & 0x3fffffffu];
            float elx, ehx, ely, ehy;
            if (j == i || !sc->edge_go[j] || e->st != d->st || memcmp(&e->v[0].r, &d->v[0].r, 4 * sizeof(float)) != 0)
                continue;
            tri_box(e, &elx, &ehx, &ely, &ehy);
            if (fabsf(ely - ly) > 0.5f || fabsf(ehy - hy) > 0.5f)
                continue;
            found = lx <= 0 ? ehx >= VW && fabsf(elx - hx) <= 0.5f : elx <= 0 && fabsf(ehx - lx) <= 0.5f;
        }
        if (!found)
            sc->edge_go[i] = 0;
    }
}

/* recomp: the wide screen. The scene was made for the game's 640 x 480;
 * every triangle, volume and clip rectangle moves right by ox, so the
 * game's screen lies in the middle of the wider target and what the
 * camera sees past its sides fills the rest. A clip rectangle that reaches
 * the game's left or right edge reaches the target's, and so do the 2D
 * triangles edge_mark names. A scene is drawn once (render_started marks
 * it unused), so nothing moves it back. */
static void scene_shift(scene *sc, int ox, int w0)
{
    float f = (float)ox;
    /* the 2D triangles that go on to the target's sides: their corners at
     * the screen's edges move out */
    if (w0 == VW) {
        edge_mark(sc);
        for (u32 i = 0; i < sc->edge_n; i++) {
            dtri *d = &sc->tris[sc->edge[i] >> 30][sc->edge[i] & 0x3fffffffu];
            if (!sc->edge_go[i])
                continue;
            for (int j = 0; j < 3; j++)
                d->v[j].x += d->v[j].x <= 0 ? -f : d->v[j].x >= VW ? f : 0.0f;
        }
    }
    for (int k = 0; k < 3; k++)
        for (u32 r = 0; r < sc->runs_n[k]; r++) {
            dtri *d = sc->tris[k] + sc->runs[k][r].first;
            for (u32 i = 0; i < sc->runs[k][r].n; i++, d++) {
                d->v[0].x += f;
                d->v[1].x += f;
                d->v[2].x += f;
            }
        }
    for (u32 i = 0; i < sc->st_n; i++) {
        s16 *c = sc->st[i].clip;
        if ((sc->st[i].pcw >> 16 & 3) < 2)
            continue;
        c[0] = (s16)(c[0] <= 0 ? c[0] : c[0] + ox);
        c[2] = (s16)(c[2] >= w0 - 1 ? c[2] + 2 * ox : c[2] + ox);
    }
    for (int w = 0; w < 2; w++) {
        for (u32 i = 0; i < sc->vt_n[w]; i++)
            for (int k = 0; k < 3; k++)
                sc->vt[w][i].x[k] += f;
        for (u32 i = 0; i < sc->vols_n[w]; i++) {
            sc->vols[w][i].x0 = (s16)(sc->vols[w][i].x0 + ox);
            sc->vols[w][i].x1 = (s16)(sc->vols[w][i].x1 + ox);
        }
    }
}

/* recomp: the host's wide screen: the pass to the screen is drawn `width`
 * pixels wide (640 to VIEW_W_MAX; 640, the game's own, is no wide screen) */
void view_host_wide(int width)
{
    int ox = width > VW ? (width - VW) / 2 : 0;
    __atomic_store_n(&wide_ox, ox > WIDE_MAX ? WIDE_MAX : ox, __ATOMIC_RELAXED);
}

void view_host_every(int n)
{
    __atomic_store_n(&host_every, n < 1 ? 1 : n > 4 ? 4 : n, __ATOMIC_RELAXED);
}

/* recomp: rollback's re-run frames (view.h) */
void view_rerun(int mode)
{
    if (mode == VIEW_RERUN)
        gen++;              /* the texture memory went back: the textures are summed again */
    rerun = mode;
}

/* recomp (section 65): the wide picture of a pass into a texture is kept */
static int gpu_lighting_on;             /* recomp (section 67): view_host_gpu_lighting */

void view_host_gpu_lighting(int on)
{
    __atomic_store_n(&gpu_lighting_on, on != 0, __ATOMIC_RELAXED);
}

static void wide_tex_keep(int own_w)
{
    struct wide_tex *e = NULL;
    int full_w = own_w + 2 * draw_ox;
    for (int i = 0; i < WIDE_TEX; i++)
        if (wide_tex[i].pix && wide_tex[i].addr == tg.addr)
            e = &wide_tex[i];
    for (int i = 0; !e && i < WIDE_TEX; i++)
        if (!wide_tex[i].pix)
            e = &wide_tex[i];
    if (!e) {
        e = &wide_tex[0];
        for (int i = 1; i < WIDE_TEX; i++)
            if (wide_tex[i].serial < e->serial)
                e = &wide_tex[i];
    }
    size_t n = (size_t)full_w * tg.h;
    if (e->cap < n) {
        u32 *q = realloc(e->pix, n * sizeof(u32));
        if (!q)
            return;
        e->pix = q;
        e->cap = n;
    }
    e->addr = tg.addr;
    e->w = own_w;
    e->h = tg.h;
    e->ox = draw_ox;
    e->seen = wide_screen_n;
    e->serial = ++wide_serial;
    for (int y = 0; y < tg.h; y++)
        memcpy(e->pix + (size_t)y * full_w, fb + y * FBW, (size_t)full_w * sizeof(u32));
}

/* recomp (section 65): a state of the screen pass whose texture a pass was drawn into for
 * this very picture: it is drawn with the wide picture instead. That one is twice the
 * texture's width (a cache slot of its own, so that the GPU path has a place for it): the
 * texture as decoded in its middle half, so that the game's part of the screen is what it
 * was, the columns drawn beyond on each side of it, and the outermost column on to the ends */
static void wide_tex_use(rstate *st, u32 screen)
{
    const tex *t = st->t;
    u32 addr = (st->tcw & 0x1fffffu) << 3;
    for (int k = 0; k < WIDE_TEX; k++) {
        const struct wide_tex *e = &wide_tex[k];
        if (!e->pix || e->addr != addr || e->seen != screen || e->w != t->w || e->h != t->h || t->levels != 1 ||
            e->ox > e->w / 2)
            continue;
        u32 size_bits = (st->tsp & 0x3f) | 0x100;
        u32 hsh = (st->tcw * 2654435761u ^ size_bits * 40503u) >> 16;
        tex *c = NULL;
        for (u32 i = 0; i < TEX_SLOTS; i++) {
            tex *q = &texc[(hsh + i) & (TEX_SLOTS - 1)];
            if (!q->used || (q->tcw == st->tcw && q->size_bits == size_bits)) {
                c = q;
                break;
            }
        }
        if (!c || (!c->used && tex_used >= TEX_SLOTS * 3 / 4))
            return;
        int w = e->w, h = e->h, ox = e->ox, full_w = w + 2 * ox, c0 = w / 2 - ox;
        if (!c->used) {
            c->pix = malloc((size_t)2 * w * h * sizeof(u32));
            if (!c->pix)
                return;
            c->lv[0] = c->pix;
            c->levels = 1;
            c->used = 1;
            c->tcw = st->tcw;
            c->size_bits = size_bits;
            c->stride = 0;
            c->w = 2 * w;
            c->h = h;
            c->sum = 0;
            tex_used++;
        }
        if (c->sum != e->serial) {
            for (int y = 0; y < h; y++) {
                u32 *d = c->pix + (size_t)y * 2 * w;
                const u32 *src = e->pix + (size_t)y * full_w;
                for (int x = 0; x < c0; x++)
                    d[x] = src[0] | 0xff000000u;
                for (int x = 0; x < ox; x++)
                    d[c0 + x] = src[x] | 0xff000000u;
                memcpy(d + w / 2, t->lv[0] + (size_t)y * w, (size_t)w * sizeof(u32));
                for (int x = 0; x < ox; x++)
                    d[w / 2 + w + x] = src[ox + w + x] | 0xff000000u;
                for (int x = w / 2 + w + ox; x < 2 * w; x++)
                    d[x] = src[full_w - 1] | 0xff000000u;
            }
            c->sum = e->serial;
        }
        c->checked = gen;
        st->t = c;
        st->wide_u = 1;
        return;
    }
}

static void scene_draw(scene *sc, int to_texture)
{
    u32 xc = view_core_reg(0, 0x68), yc = view_core_reg(0, 0x6c), sof = view_core_reg(0, 0x60);
    tg.w = (int)(xc >> 16 & 0x7ff) + 1;
    tg.h = (int)(yc >> 16 & 0x3ff) + 1;
    if (tg.w > PASS_W) tg.w = PASS_W;
    if (tg.h > FBH) tg.h = FBH;
    if (!to_texture && (tg.w > VW || tg.h > VH)) {
        tg.w = VW;
        tg.h = VH;
    }
    /* recomp: the wide screen, for a pass to the whole of the game's screen */
    int wide = __atomic_load_n(&wide_ox, __ATOMIC_RELAXED);
    keep_left = wide ? (float)-WIDE_MAX : 0.0f;
    draw_ox = !to_texture && tg.w == VW && tg.h == VH ? wide : 0;
    /* recomp (section 65): a pass into a texture, wider by the same share of its own width */
    if (to_texture && wide && tg.w * 2 <= FBW) {
        draw_ox = (wide * tg.w + VW / 2) / VW;
        if (draw_ox > tg.w / 2)
            draw_ox = tg.w / 2;
        if (draw_ox > WIDE_MAX)
            draw_ox = WIDE_MAX;
    }
    int own_w = tg.w;
    u32 screen = wide_screen_n;
    if (!to_texture)
        wide_screen_n++;
    tg.w += 2 * draw_ox;
    tg.to_texture = to_texture;
    tg.addr = sof & 0x00fffffcu;
    tg.stride = (view_core_reg(0, 0x4c) & 0x1ff) * 8;
    tg.pack = view_core_reg(0, 0x48) & 7;
    tg.alpha_ref = view_core_reg(0, 0x11c) & 0xff;
    /* fog: the density register is a mantissa (0x80 = 1) and a power of two
     * (fog_density_pack_float); each table register holds a step and the next */
    u32 dens = view_core_reg(0, 0xb8);
    tg.fog_density = (float)(dens >> 8 & 255) / 128.0f * powf(2.0f, (float)(s8)(dens & 255));
    tg.fog_on = 0;
    for (u32 i = 0; i < 128; i++) {
        u32 r = view_core_reg(0, 0x200 + 4 * i);
        tg.fog_tab[i] = r >> 8 & 255;
        tg.fog_tab[i + 1] = r & 255;
        tg.fog_on |= (r & 0xffff) != 0;
    }
    tg.fog_col = view_core_reg(0, 0xb0) & 0x00ffffffu;
    tg.fog_col_vert = view_core_reg(0, 0xb4) & 0x00ffffffu;
    /* shadows: bit 8 says a shadowed pixel is its colour times the low byte in 256ths
     * (pvr_shadow_scale_write); without it a polygon would have a second set of
     * parameters for its shadowed part, which this game never sends */
    u32 shad = view_core_reg(0, 0x74);
    tg.shadow_scale = shad & 0x100 ? (int)(shad & 0xff) : 256;
    if (scensus_on) {       /* recomp (section 99): the registers a frame is drawn by, each value once */
        static const u16 regs[] = { 0x74, 0x7c, 0x98, 0xbc, 0xc0, 0x11c, 0xe4, 0x18 };
        for (unsigned i = 0; i < sizeof regs / sizeof regs[0]; i++) {
            u32 v = view_core_reg(0, regs[i]);
            int k = 0;
            while (k < sreg_n && !(sreg[k].reg == regs[i] && sreg[k].value == v))
                k++;
            if (k == sreg_n && sreg_n < SREG_MAX) {
                sreg[k].reg = regs[i];
                sreg[k].value = v;
                sreg[k].n = 0;
                sreg_n++;
            }
            if (k < sreg_n)
                sreg[k].n++;
        }
    }

    tables_once();
    /* recomp (section 78): the host draws a pass into a texture too, when it is of the kind it takes */
    gpu_tg_slot = -1;
    if (to_texture && gpu_submit && __atomic_load_n(&gpu_passes_on, __ATOMIC_RELAXED)) {
        gpu_tg_slot = gpu_target_take(own_w, draw_ox);
        if (gpu_tg_slot >= 0)
            rt_mirror_note();           /* recomp (traced water): the host's rays may mirror over its picture */
    } else if (to_texture && gpu_submit && __atomic_load_n(&rt_mirror_on, __ATOMIC_RELAXED)) {
        /* recomp (traced water): the host's rays mirror the scene where this pass's picture would
         * go. The pass is not drawn at all; its place is noted as a pass the host draws is (the
         * states that use it get their target), and what it had behind everything */
        int slot = gpu_target_take(own_w, draw_ox);
        if (slot >= 0) {
            rt_mirror_note();
            gpu_tg[slot].mirror = 1;
            return;
        }
    }
    int gpu = gpu_submit && (!to_texture || gpu_tg_slot >= 0);     /* recomp (M6): the GPU path draws it */
    if (!gpu)
        target_clear();
    /* the textures as video memory has them now: a pass into a texture that the game
     * rendered after these lists were sent is in them, as it would be for the chip */
    for (u32 i = 0; i < sc->st_n; i++) {
        sc->st[i].t = sc->st[i].textured ? tex_get(sc->st[i].tsp, sc->st[i].tcw) : NULL;
        sc->st[i].wide_u = 0;
        sc->st[i].target = 0;
        if (gpu && sc->st[i].t)
            gpu_target_use(&sc->st[i], gpu_tg_slot);    /* recomp (section 78) */
        if (draw_ox && !to_texture && sc->st[i].t && !sc->st[i].target)
            wide_tex_use(&sc->st[i], screen);       /* recomp (section 65) */
    }
    /* recomp (section 67): lighting on the GPU, for a pass the GPU draws */
    sc->gl_on = gpu && __atomic_load_n(&gpu_lighting_on, __ATOMIC_RELAXED);
    if (sc->gl_on)
        GROW(sc->gl_rec, sc->gl_cap, (sc->jobs_n + 1) * VIEW_GPU_LIT_FLOATS);
    double t0 = now_seconds();
    /* recomp (section 117): a frame to the screen for the host says where its vertices were */
    int mo = gpu && !to_texture && __atomic_load_n(&mo_on, __ATOMIC_RELAXED);
    if (mo)
        motion_begin(sc);
    if (tw_live && sc->gl_on)           /* recomp (section 146) */
        GROW(sc->tw_rec, sc->tw_cap, (sc->jobs_n + 1) * VIEW_GPU_WAS_FLOATS);
    pool_run(strip_job_item, (int)sc->jobs_n, sc);
    /* the translucent list from the back to the front */
    sc->order_n = 0;
    int rising = 1;                     /* recomp: the numbers come in rising (order_sort) */
    for (u32 r = 0; r < sc->runs_n[2]; r++) {
        GROW(sc->order, sc->order_cap, sc->order_n + sc->runs[2][r].n);
        if (sc->order_n && sc->runs[2][r].n && sc->runs[2][r].first <= sc->order[sc->order_n - 1])
            rising = 0;
        for (u32 i = 0; i < sc->runs[2][r].n; i++)
            sc->order[sc->order_n++] = sc->runs[2][r].first + i;
    }
    if (sc->order_n > 1)
        order_sort(sc, rising);
    for (int k = 0; k < 3; k++)
        for (u32 r = 0; r < sc->runs_n[k]; r++)
            tri_count += sc->runs[k][r].n;
    if (draw_ox && !to_texture)         /* recomp (section 65): the wide picture's own coordinates */
        for (int k = 0; k < 3; k++)
            for (u32 r = 0; r < sc->runs_n[k]; r++) {
                dtri *d = sc->tris[k] + sc->runs[k][r].first;
                for (u32 i = 0; i < sc->runs[k][r].n; i++, d++)
                    if (sc->st[d->st].wide_u) {
                        for (int j = 0; j < 3; j++)
                            d->v[j].u = d->v[j].u * 0.5f + 0.25f;
                        d->su *= 0.5f;  /* section 153 */
                    }
            }
    if (draw_ox)
        scene_shift(sc, draw_ox, own_w);
    double t1 = now_seconds();
    if (gpu) {
        gpu_export(sc);
        if (mo)
            motion_end(sc);
        raster_seconds += now_seconds() - t1;
        tl_seconds += t1 - t0;
        return;
    }
    pool_run(band_item, BANDS, sc);
    raster_seconds += now_seconds() - t1;
    tl_seconds += t1 - t0;
    if (to_texture) {
        target_store(draw_ox);
        if (draw_ox)
            wide_tex_keep(own_w);       /* recomp (section 65) */
    }
}

/* "start render": the scene whose object lists the registers name is drawn */
static void render_started(void)
{
    double t0 = now_seconds();
    int to_texture = view_core_reg(0, 0x60) >> 24 & 1;
    scene *s = scene_of_render();
    int drawn = 0;
    if (s == cur)
        cur = NULL;
    /* recomp: no screen in a re-run frame; the scene may be the first run's (view_rerun) */
    if (s && s->capture && (to_texture || rerun == VIEW_LIVE)) {
        scene_draw(s, to_texture);
        drawn = 1;
    }
    if (s)
        s->used = 0;
    gen++;
    if (to_texture) {
        if (drawn) {
            target_pictures++;
            if (pic_request)
                pic_targets_drawn++;
        }
    } else {
        if (drawn && gpu_submit) {
            pictures++;                 /* recomp (M6): the host draws it */
        } else if (drawn) {
            if (marks)
                marks_draw();
            shown_w = tg.w;             /* recomp: VW, or the wide screen's */
            for (int y = 0; y < VH; y++) {
                const u32 *frow = fb + y * FBW;
                u8 *out = shown + (size_t)y * shown_w * 3;
                for (int x = 0; x < shown_w; x++) {
                    out[3 * x] = (u8)(frow[x] >> 16);
                    out[3 * x + 1] = (u8)(frow[x] >> 8);
                    out[3 * x + 2] = (u8)frow[x];
                }
            }
            shown_valid = 1;
            pictures++;
        }
        draw_seconds += now_seconds() - t0;
        if (drawn && pic_request && pic_path[0]) {
            /* a frame that uses a texture the game renders: the first one whose texture the view has drawn */
            if (pic_targets_seen && !pic_targets_drawn && pic_waited < 3)
                pic_waited++;
            else {
                if (!png_write(pic_path, shown, shown_w, VH))
                    png_written++;
                pic_request = 0;
            }
        }
        if (drawn && png_dir && s->regular) {
            char path[1200];
            snprintf(path, sizeof path, "%s/f%06u.png", png_dir, machine_frame);
            if (!png_write(path, shown, shown_w, VH))
                png_written++;
        }
        screen_renders++;
        t0 = now_seconds();
    }
    draw_seconds += now_seconds() - t0;
    if (tex_used >= TEX_SLOTS / 2)
        tex_flush();                    /* nothing holds a texture between two renders */
}

void view_list_segment(sh4 *c, u32 addr, u32 len)
{
    (void)c;
    if (!cur)
        return;
    double t0 = now_seconds();
    run_list(addr, len, 0);
    draw_seconds += now_seconds() - t0;
}

void view_reg_write(sh4 *c, int chip, u32 off, u32 v)
{
    (void)c;
    if (chip != 0)
        return;
    if (off == 0x014)
        render_started();
    else if ((off == 0x144 || off == 0x160) && v >> 31)
        lists_begin(off == 0x160);
}

/* once per vertical blank: the newest picture goes to the viewer, and the
 * run keeps the game's pace when asked to */
void view_frame(sh4 *c)
{
    (void)c;
    if (machine_frame < view_from)
        return;
    if (pipe_cmd && shown_valid && machine_frame % (u32)every == 0) {
        pipe_open();
        if (pipe_f && (fwrite(shown, 1, VW * VH * 3, pipe_f) != VW * VH * 3 || fflush(pipe_f))) {
            /* the viewer was closed: the run ends at this vertical blank */
            pclose(pipe_f);
            pipe_f = NULL;
            pipe_cmd = NULL;
            machine_interrupted = 1;
            fprintf(stderr, "view: the viewer has gone; stopping\n");
        } else
            pipe_frames++;
    }
    if (realtime) {
        static double due;
        double t = now_seconds();
        if (due == 0 || t - due > 0.25)
            due = t;
        due += 1.0 / 60;
        if (due > t) {
            struct timespec ts = { (time_t)(due - t), (long)(fmod(due - t, 1.0) * 1e9) };
            nanosleep(&ts, NULL);
        }
    }
}

/* ---- set-up ---- */

static void view_start(void)
{
    if (fb)
        return;
    fb = malloc((size_t)FBW * FBH * sizeof(u32));
    zb = malloc((size_t)FBW * FBH * sizeof(float));
    pfb = calloc((size_t)FBW, FBH);
    stn = calloc((size_t)FBW, FBH);
    shown = calloc((size_t)FBW * VH, 3);       /* recomp: room for the wide screen */
    if (!fb || !zb || !pfb || !stn || !shown) {
        fprintf(stderr, "view: no memory\n");
        exit(1);
    }
    png_tables();
    for (u32 i = 0; i < 1024; i++) {
        u32 r = 0;
        for (int k = 0; k < 10; k++)
            r |= (i >> k & 1) << (2 * k);
        tw_tab[i] = r;
    }
    view_on = 1;
}

int view_option(const char *a, const char *v)
{
    static char cmd[1600];
    if (!strcmp(a, "--view")) {
        if (!v) return -1;
        png_dir = v;
        return 2;
    }
    if (!strcmp(a, "--view-every")) {
        if (!v || atoi(v) < 1) return -1;
        every = atoi(v);
        return 2;
    }
    if (!strcmp(a, "--view-cmd")) {
        if (!v) return -1;
        pipe_cmd = v;
        return 2;
    }
    if (!strcmp(a, "--live")) {
        pipe_cmd = "live";
        return 1;
    }
    if (!strcmp(a, "--video")) {
        if (!v) return -1;
        snprintf(cmd, sizeof cmd, "video:%s", v);
        pipe_cmd = cmd;
        return 2;
    }
    if (!strcmp(a, "--view-from")) {
        if (!v) return -1;
        view_from = (u32)strtoul(v, NULL, 0);
        return 2;
    }
    if (!strcmp(a, "--view-threads")) {
        if (!v || atoi(v) < 1) return -1;
        threads_wanted = atoi(v);
        return 2;
    }
    if (!strcmp(a, "--view-marks")) {
        marks = 1;
        return 1;
    }
    if (!strcmp(a, "--realtime")) {
        realtime = 1;
        return 1;
    }
    return 0;
}

int view_init(void)
{
    static char cmd[2048];
    if (!png_dir && !pipe_cmd && !realtime)
        return 0;
    if (!every)
        every = !pipe_cmd ? 60 : !strcmp(pipe_cmd, "live") ? 2 : 1;
    pipe_fps = 60 / every > 0 ? 60 / every : 1;
    if (pipe_cmd && !strcmp(pipe_cmd, "live")) {
        snprintf(cmd, sizeof cmd, "ffplay -loglevel error -autoexit -f rawvideo -pixel_format rgb24 -video_size %dx%d "
                 "-framerate 60 -window_title vf4debug -i - >/dev/null", VW, VH);
        pipe_cmd = cmd;
    } else if (pipe_cmd && !strncmp(pipe_cmd, "video:", 6)) {
        char file[1600];
        snprintf(file, sizeof file, "%s", pipe_cmd + 6);
        snprintf(cmd, sizeof cmd, "ffmpeg -loglevel error -y -f rawvideo -pixel_format rgb24 -video_size %dx%d "
                 "-framerate %d -i - -c:v libx264 -preset veryfast -crf 23 -pix_fmt yuv420p '%s' >/dev/null", VW, VH,
                 pipe_fps, file);
        pipe_cmd = cmd;
    }
#ifdef _WIN32
    if (png_dir && _mkdir(png_dir) && errno != EEXIST) {       /* recomp: Windows */
#else
    if (png_dir && mkdir(png_dir, 0777) && errno != EEXIST) {
#endif
        perror(png_dir);
        return -1;
    }
    view_start();
    return 0;
}

/* recomp: the game window (runtime/host): every frame drawn, no files, no pipe */
void view_host_start(void)
{
    host_mode = 1;
    every = 1;
    view_start();
}

/* recomp: the newest picture (*w x VIEW_H, RGB: w is VIEW_W, or wider with
 * view_host_wide), or NULL before the first */
const u8 *view_host_picture(int *w)
{
    *w = shown_w;
    return shown_valid ? shown : NULL;
}

/* the script's "picture FILE": the next frame the game renders is drawn
 * and written there (on a stage with a pass into a texture, the frame
 * after it, when the view has drawn that texture too) */
void view_picture(const char *path)
{
    view_start();
    if (!every)
        every = 1;
    snprintf(pic_path, sizeof pic_path, "%s", path);
    pic_request = 1;
    pic_targets_seen = pic_targets_drawn = pic_waited = 0;
}

void view_close(void)
{
    if (pipe_f) {
        pclose(pipe_f);
        pipe_f = NULL;
    }
}

void view_stats(FILE *f)
{
    if (!fb)
        return;
    fprintf(f, "  view: %u frames rendered by the game, %u drawn (%.1f ms each: %.1f transform and light, %.1f "
            "rasterize; %llu triangles a frame), %u passes into textures drawn, %u PNG files, %u frames to the "
            "viewer, %u textures decoded\n", screen_renders, pictures, pictures ? draw_seconds * 1000 / pictures : 0.0,
            pictures ? tl_seconds * 1000 / pictures : 0.0, pictures ? raster_seconds * 1000 / pictures : 0.0,
            (unsigned long long)(pictures ? tri_count / pictures : 0), target_pictures, png_written, pipe_frames,
            tex_decodes);
}
