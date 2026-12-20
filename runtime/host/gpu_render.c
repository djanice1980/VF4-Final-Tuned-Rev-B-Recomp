/* The GPU renderer: see gpu_render.h.
 *
 * A frame is one render pass into a target of the scene's size times the
 * scale, with a depth and stencil buffer:
 *
 *   1. the background plane over the whole target (depth cleared to 0, the
 *      far end: z is 1/w and larger is nearer, as in view.c);
 *   2. the opaque and punch-through lists in their order, each batch with
 *      the depth compare of its polygons; they write stencil bit 0 when
 *      their polygons take shadows (view.c's per-pixel "pfb");
 *   3. the opaque list's modifier volumes, one at a time: the volume's
 *      triangles invert stencil bit 1 where they lie in front of what is
 *      drawn (an odd count is inside), then a rectangle over the volume
 *      moves that into bit 2 (an inclusion volume sets it, an exclusion
 *      volume clears it) and clears bit 1; then every pixel with bits 0 and
 *      2 is multiplied by the shadow scale (view.c's band_item);
 *   4. the translucent list from the back, blended.
 *
 * Depth is z times 1 / (the frame's largest z), so it fits 0..1 and the
 * compares are the rasterizer's. The texture texels live in one storage
 * buffer (view.c's arena); the triangles' states in another; the fragment
 * shader fetches and filters texels itself, by the rasterizer's rules.
 *
 * Not drawn: the translucent list's volumes (shadows on translucent
 * polygons); a frame that has them is counted (gpu_render_stats).
 *
 * With ambient occlusion on (gpu_render_occlusion, docs/design.md section
 * 73) the pass ends after step 3 and the depth buffer is read: one pass
 * works the occlusion out of it, one smooths it, and the pass that goes on
 * with step 4 first multiplies it into the picture where stencil bit 3
 * says the 3D scene is (the opaque and punch-through lists write that bit
 * for a model's strips, and clear it for what the game sends straight to
 * the chips: its 2D layer keeps its colors).
 *
 * With ray tracing on (gpu_render_raytracing, section 74) step 3 is left out, and after step 2
 * the frame's scene is traced on a device of the ray tracing's own (rt.h): its two pictures,
 * the light's ratio and the glass's reflections, come back through the processor's memory, and
 * a pass into a second color target copies the picture and, where stencil bit 3 is set, puts
 * them in (color * ratio * (1 - share) + mirrored color). Step 4 goes on there. Ambient
 * occlusion out of the depth buffer is left out then: the rays bring their own.
 *
 * Ray tracing quality (section 76) says how much is traced: at High every pixel of the picture,
 * as above. At Medium and Low the traced pictures are half the picture's size each way, and with
 * them comes how far each traced pixel's eye ray went. A pass that reads the depth buffer then
 * fills the picture in from them (rt_fill.frag: each pixel from the traced pixels around it that
 * lie about as deep), and the pass that goes on first puts the picture as it was back where
 * stencil bit 3 is not set.
 *
 * A pass into a texture (section 78: a stage's reflection in its water) comes from the machine
 * before the frame that uses it, and is kept for it (pend). It is drawn first, by steps 1 to 4
 * at one pixel a pixel, into a target picture of its own (t_pass), with buffers of its own; the
 * frame's states that name that picture take their texels from it (scene.frag). With ray tracing
 * wanted the machine's thread draws such passes itself, into texture memory, as it did before:
 * the ray tracing's device has the texel arena and not these pictures.
 */
#include "gpu_render.h"
#include "view.h"
#include "gpu_shaders.h"
/* recomp (docs/design.md section 103): the same shaders in DirectX's language, for a Direct3D 12
 * device (Windows only; each *.vert.hlsl and *.frag.hlsl is the twin of the shader it is named
 * after). SH(name): a shader both ways, for shader() */
#ifdef _WIN32
#include "dx_shaders.h"
#define SH(n) #n, spv_##n, sizeof spv_##n, dxil_##n##_hlsl, sizeof dxil_##n##_hlsl
#else
#define SH(n) #n, spv_##n, sizeof spv_##n, NULL, 0
#endif
#include "rt.h"
#include "vkshare.h"
#include "dxshare.h"
#include "dlss.h"
#include "fsr.h"
#include "crashlog.h"

#include <stddef.h>
#include <string.h>

#define ARENA_BYTES (VIEW_GPU_ARENA * 4u)

/* ---- what the machine's thread hands over ---- */

typedef struct packet {
    view_gpu_frame f;
    view_gpu_vertex *v;
    size_t v_cap;
    view_gpu_state *st;
    size_t st_cap;
    view_gpu_draw *d;
    size_t d_cap;
    float *vol;
    size_t vol_cap;
    view_gpu_volume *vols;
    size_t vols_cap;
    float *lit, *lights;    /* lighting on the GPU: the strip records and the light sets */
    size_t lit_cap, lights_cap;
    view_rt_tri *rt_t;      /* ray tracing: the scene's triangles, where the machine's thread made them */
    size_t rt_t_cap;
    view_rt_strip *rt_s;    /* its strip records, each with its vertices and matrices (section 116) */
    size_t rt_s_cap;
    view_rt_job *rt_j;
    size_t rt_j_cap;
    Uint8 *rt_v;
    size_t rt_v_cap;
    view_rt_xf *rt_x;
    size_t rt_x_cap;
    float *mv;          /* motion vectors (section 117): where each vertex was, three floats each */
    size_t mv_cap;
    signed char *face;  /* section 144: view_gpu_frame.face */
    size_t face_cap;
    float *scroll;      /* section 153: view_gpu_frame.scroll */
    size_t scroll_cap;
    float *fade;        /* section 153: view_gpu_frame.fade_from */
    size_t fade_cap;
    float *mn, *lit_was, *lights_was;   /* section 146: view_gpu_frame's */
    size_t mn_cap, lit_was_cap, lights_was_cap;
    float *vol_mv;      /* section 151: view_gpu_frame's */
    size_t vol_mv_cap;
    view_gpu_flat *flat;
    size_t flat_cap;
    Uint64 pts;         /* when it is to be shown, by the game's clock (0: as it comes) */
    size_t up_end;      /* the texel uploads up to here are this frame's and those before it */
    unsigned serial;    /* which of the machine's frames this is, counted from the start (section 176) */
    struct held *pass;  /* the passes into textures made for it (section 78), in their order: VIEW_GPU_TARGETS */
    int npass;
    int cut;            /* section 120: the picture before is no history for this one (cut_ask) */
} packet;

/* Section 120: is this frame a cut, one whose picture the frame before says nothing about? An upscaler that
 * gathers frames has to be told, or it smears the scene before into this one. Asked of the vectors (section
 * 117), of a frame with a 3D scene:
 *   - there was no frame before (mv_from 0);
 *   - under half of its strip records were in the frame before: another scene, or a scene where there was
 *     none (a record not found gives its vertices their own place, a vector of nothing, which would say
 *     "this stood still");
 *   - over half of the 3D scene's vertices moved more than an eighth of the picture's width since the frame
 *     before: the same models from another camera.
 *   - (section 157) the camera itself turned more than CUT_TURN in the one frame, or went further than
 *     CUT_TRAVEL (view.h, cam_was: the move the stage's strip records agree on). A cut to a camera near the
 *     old one moves under half of the vertices far (Lion's intro: 38 in 100, and a picture was drawn half
 *     way between the two cameras), but no camera of the game's turns a sixth of that in a frame.
 * Measured on the attract sequence (docs/design.md section 120): in 99 frames of 100 under a twentieth of
 * the vertices move that far, a kick or a throw moves up to three tenths, a camera's cut eight tenths and
 * more. The mean of the vectors is no measure: a few vertices near the eye's own plane were at places
 * thousands of pixels away in the frame before, in frames where nothing is cut.
 * A frame without a 3D scene is no cut: there is nothing in it an upscaler gathers. */
#define CUT_FOUND 0.5f          /* under this share of the strip records found: a cut */
#define CUT_FAR 0.125f          /* a vertex moved far: more than this of the picture's width */
#define CUT_FAR_SHARE 0.5f      /* over this share of the 3D vertices moved far: a cut */
#define CUT_TURN 0.15f          /* the camera turned more than this in a frame (radians): a cut */
#define CUT_TRAVEL 2.5f         /* or went further than this (the scene's units; a fighter is about 1.7 tall) */
#define CUT_SAID 48             /* the log names the first so many cuts */
/* and only after a frame in which it moved under CUT_CALM of those: a jump out of calm. A model that turns
 * fast before a still camera, alone in its scene (the attract sequence shows the fighters so), is the move its
 * records agree on, frame after frame, and no cut */
#define CUT_CALM 0.34f
#define CUT_MOVES 8
typedef struct cut_move {
    unsigned frame;     /* the vertical blank (0: none); written last, read first and again after */
    float turn, went;
} cut_move;
static cut_move cut_moves[CUT_MOVES];   /* the last frames' camera moves, by their vertical blank */
static unsigned stat_cut, stat_cut_gap, cut_said;   /* cuts among the frames drawn; those of them for a frame not drawn; said */
static int cut_last;
static unsigned cut_drawn_frame;        /* the vertical blank of the frame with vectors drawn last */
#define UP_SPAN_MAX 4                   /* section 165: frames dropped before these that vectors are stretched over */
static int up_reset, up_span_on = 1;    /* the upscaler drops what it gathered this picture; --dlss-span 0 for tests */
static float up_span = 1.0f;            /* the vectors times this for the upscaler */
static unsigned stat_up_span;           /* pictures whose vectors were stretched */

static const char *cut_why(const view_gpu_frame *f, Uint32 *n_out, Uint32 *far_out)
{
    const char *why = NULL;
    Uint32 n = 0, far_n = 0;
    if (!f->mv_from)
        why = "no frame before";
    else if ((float)f->mv_found < CUT_FOUND * (float)f->mv_jobs)
        why = "another scene";
    else {
        float lim = CUT_FAR * (float)f->w;
        lim *= lim;
        for (Uint32 d = 0; d < f->ndraws; d++) {
            if (!f->draws[d].strip)
                continue;
            Uint32 end = f->draws[d].first + f->draws[d].count;
            if (end > f->nv)
                end = f->nv;
            for (Uint32 i = f->draws[d].first; i < end; i++) {
                const float *q = &f->mv[i * 3];
                if (!(q[2] > 1e-30f))
                    continue;
                float dx = f->v[i].x - q[0] / q[2], dy = f->v[i].y - q[1] / q[2];
                float l2 = dx * dx + dy * dy;
                if (l2 != l2)           /* not a number: no word on this vertex */
                    continue;
                n++;
                far_n += l2 > lim;
            }
        }
        if (n && (float)far_n > CUT_FAR_SHARE * (float)n)
            why = "another camera";
        else if (f->cam_was_ok) {       /* section 157 */
            const float *m = f->cam_was;
            /* a turn's matrix has 1 + 2 cos(angle) on its diagonal */
            float c = (m[0] + m[4] + m[8] - 1.0f) * 0.5f;
            float went = SDL_sqrtf(m[9] * m[9] + m[10] * m[10] + m[11] * m[11]);
            float turn = SDL_acosf(SDL_clamp(c, -1.0f, 1.0f));
            /* the frame before's own move, when this frame's vectors point back to it and it is known */
            const cut_move *was = &cut_moves[f->mv_from % CUT_MOVES];
            unsigned was_frame = was->frame;
            float was_turn = was->turn, was_went = was->went;
            int calm = was_frame == f->mv_from && was->frame == was_frame && was_turn < CUT_CALM * CUT_TURN &&
                       was_went < CUT_CALM * CUT_TRAVEL;
            cut_move *now = &cut_moves[f->frame % CUT_MOVES];
            now->frame = 0;
            now->turn = turn;
            now->went = went;
            now->frame = f->frame;
            if (calm && (turn > CUT_TURN || went > CUT_TRAVEL))
                why = "the camera jumped";
        }
    }
    *n_out = n;
    *far_out = far_n;
    return why;
}

static int cut_ask(const view_gpu_frame *f)
{
    if (!f->mv_jobs)
        return 0;
    Uint32 n = 0, far_n = 0;
    const char *why = cut_why(f, &n, &far_n);
    if (!why)
        return 0;
    if (cut_said++ < CUT_SAID)
        SDL_Log("gpu_render: a cut at vertical blank %u (%s: %u of %u strip records found, %u of %u vertices moved far)%s",
                f->frame, why, f->mv_found, f->mv_jobs, far_n, n, cut_said == CUT_SAID ? "; no more of these are said" : "");
    return 1;
}

/* a pass into a texture as handed over, in memory of its own */
typedef struct held {
    view_gpu_frame f;
    view_gpu_vertex *v;
    size_t v_cap;
    view_gpu_state *st;
    size_t st_cap;
    view_gpu_draw *d;
    size_t d_cap;
    float *vol;
    size_t vol_cap;
    view_gpu_volume *vols;
    size_t vols_cap;
    float *lit, *lights;
    size_t lit_cap, lights_cap;
} held;

/* made once and kept: the machine's thread may hand a frame over while the
 * window's thread stops the renderer or starts it again (docs/design.md
 * section 53) */
static SDL_Mutex *lock;
static packet pk[4];
static held pk_pass[4][VIEW_GPU_TARGETS];
static held pend[VIEW_GPU_TARGETS];     /* the passes into textures since the last frame, for the next one */
static int npend;
static int pk_wait[2], pk_nwait;        /* the packets waiting to be drawn, oldest first (2 at most) */
static int pk_reading = -1;             /* the one the window draws */
static unsigned stat_submitted, stat_replaced;  /* frames from the machine; those replaced before they were drawn */
/* texel uploads waiting: [at, n, n texels] after one another */
static Uint32 *up;
static size_t up_n, up_cap;
/* the renderer has just started (again): the next frame sends the whole
 * arena, as the device's copy of it is new and empty */
static int up_all;
/* the uploads waiting begin with the whole arena (a device of the ray tracing's own waits for that) */
static int up_whole;
static unsigned stat_frames, stat_max_tris, stat_tvol_frames;

static int grow(void **p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap)
        return 0;
    size_t c = *cap ? *cap : 1024;
    while (c < need)
        c *= 2;
    void *n = SDL_realloc(*p, c * elem);
    if (!n)
        return -1;
    *p = n;
    *cap = c;
    return 0;
}
#define GROW(p, cap, need) grow((void **)&(p), &(cap), (need), sizeof *(p))

void gpu_render_submit(const view_gpu_frame *f)
{
    gpu_render_submit_at(f, 0);
}

/* a pass into a texture into memory of its own (the lock is held) */
static int hold(held *h, const view_gpu_frame *f)
{
    if (GROW(h->v, h->v_cap, f->nv) || GROW(h->st, h->st_cap, f->nst) || GROW(h->d, h->d_cap, f->ndraws) ||
        GROW(h->vol, h->vol_cap, (size_t)f->nvol_xyz * 3) || GROW(h->vols, h->vols_cap, f->nvols) ||
        GROW(h->lit, h->lit_cap, (size_t)f->nlit + 1) || GROW(h->lights, h->lights_cap, (size_t)f->nlights + 1))
        return -1;
    h->f = *f;
    SDL_memcpy(h->v, f->v, (size_t)f->nv * sizeof *h->v);
    SDL_memcpy(h->st, f->st, (size_t)f->nst * sizeof *h->st);
    SDL_memcpy(h->d, f->draws, (size_t)f->ndraws * sizeof *h->d);
    SDL_memcpy(h->vol, f->vol_xyz, (size_t)f->nvol_xyz * 3 * sizeof(float));
    SDL_memcpy(h->vols, f->vols, (size_t)f->nvols * sizeof *h->vols);
    if (f->nlit)
        SDL_memcpy(h->lit, f->lit, (size_t)f->nlit * sizeof(float));
    if (f->nlights)
        SDL_memcpy(h->lights, f->lights, (size_t)f->nlights * sizeof(float));
    h->f.v = h->v;
    h->f.st = h->st;
    h->f.draws = h->d;
    h->f.vol_xyz = h->vol;
    h->f.vols = h->vols;
    h->f.lit = h->lit;
    h->f.lights = h->lights;
    h->f.rt_tris = NULL;
    h->f.rt_strips = NULL;
    h->f.rt_jobs = NULL;
    h->f.rt_verts = NULL;
    h->f.rt_xf = NULL;
    h->f.nrt_tris = h->f.nrt_strips = h->f.nrt_verts = h->f.nrt_xf = 0;
    h->f.mv = NULL;
    h->f.nmv = 0;
    h->f.face = NULL;
    h->f.nface = 0;
    h->f.scroll = NULL;
    h->f.nscroll = 0;
    h->f.fade_from = NULL;
    h->f.nfade_from = 0;
    h->f.mn = h->f.lit_was = h->f.lights_was = NULL;
    h->f.vol_mv = NULL;         /* section 151 */
    h->f.flat = NULL;
    h->f.nvol_mv = h->f.nflat = 0;
    h->f.nmn = h->f.nlit_was = h->f.nlights_was = 0;
    h->f.dirty = NULL;
    h->f.ndirty = 0;
    h->f.arena = NULL;
    return 0;
}

void gpu_render_submit_at(const view_gpu_frame *f, Uint64 pts)
{
    SDL_LockMutex(lock);
    /* the texels first: every frame's, in order, whether it is drawn or not.
     * After a start, all of the arena that is in use */
    if (up_all && !GROW(up, up_cap, (size_t)f->arena_texels + 2)) {
        up_n = 0;
        if (f->arena_texels) {
            up[up_n++] = 0;
            up[up_n++] = f->arena_texels;
            SDL_memcpy(up + up_n, f->arena, (size_t)f->arena_texels * 4);
            up_n += f->arena_texels;
        }
        up_all = 0;
        up_whole = 1;
    }
    for (Uint32 i = 0; i < f->ndirty; i++) {
        Uint32 at = f->dirty[i].at, n = f->dirty[i].n;
        if (GROW(up, up_cap, up_n + 2 + n))
            break;
        up[up_n++] = at;
        up[up_n++] = n;
        SDL_memcpy(up + up_n, f->arena + at, (size_t)n * 4);
        up_n += n;
    }
    if (f->target) {
        /* a pass into a texture (section 78): kept for the frame that comes next and uses it. One
         * for the same picture that no frame came for goes; the order they came in stays */
        int k = 0;
        while (k < npend && pend[k].f.target != f->target)
            k++;
        if (k < npend) {
            held old = pend[k];
            for (int i = k; i + 1 < npend; i++)
                pend[i] = pend[i + 1];
            pend[--npend] = old;
        }
        if (npend < VIEW_GPU_TARGETS && !hold(&pend[npend], f))
            npend++;
        SDL_UnlockMutex(lock);
        return;
    }
    stat_submitted++;
    int w = 0;
    while (w == pk_reading || (pk_nwait > 0 && w == pk_wait[0]) || (pk_nwait > 1 && w == pk_wait[1]))
        w++;
    packet *p = &pk[w];
    if (GROW(p->v, p->v_cap, f->nv) || GROW(p->st, p->st_cap, f->nst) || GROW(p->d, p->d_cap, f->ndraws) ||
        GROW(p->vol, p->vol_cap, (size_t)f->nvol_xyz * 3) || GROW(p->vols, p->vols_cap, f->nvols) ||
        GROW(p->lit, p->lit_cap, (size_t)f->nlit + 1) || GROW(p->lights, p->lights_cap, (size_t)f->nlights + 1) ||
        GROW(p->rt_s, p->rt_s_cap, (size_t)f->nrt_strips + 1) || GROW(p->rt_t, p->rt_t_cap, (size_t)f->nrt_tris + 1) ||
        GROW(p->mv, p->mv_cap, (size_t)f->nmv * 3 + 1) || GROW(p->face, p->face_cap, (size_t)f->nface + 1) ||
        GROW(p->scroll, p->scroll_cap, (size_t)f->nscroll * 2 + 1) ||
        GROW(p->fade, p->fade_cap, (size_t)f->nfade_from + 1) ||
        GROW(p->mn, p->mn_cap, (size_t)f->nmn * 3 + 1) || GROW(p->lit_was, p->lit_was_cap, (size_t)f->nlit_was + 1) ||
        GROW(p->lights_was, p->lights_was_cap, (size_t)f->nlights_was + 1) ||
        GROW(p->vol_mv, p->vol_mv_cap, (size_t)f->nvol_mv * 3 + 1) || GROW(p->flat, p->flat_cap, (size_t)f->nflat + 1) ||
        (!f->rt_tris && (GROW(p->rt_j, p->rt_j_cap, (size_t)f->nrt_strips + 1) ||
                         GROW(p->rt_v, p->rt_v_cap, (size_t)f->nrt_verts + 1) || GROW(p->rt_x, p->rt_x_cap, (size_t)f->nrt_xf + 1)))) {
        SDL_UnlockMutex(lock);
        return;
    }
    p->f = *f;
    SDL_memcpy(p->v, f->v, (size_t)f->nv * sizeof *p->v);
    SDL_memcpy(p->st, f->st, (size_t)f->nst * sizeof *p->st);
    SDL_memcpy(p->d, f->draws, (size_t)f->ndraws * sizeof *p->d);
    SDL_memcpy(p->vol, f->vol_xyz, (size_t)f->nvol_xyz * 3 * sizeof(float));
    SDL_memcpy(p->vols, f->vols, (size_t)f->nvols * sizeof *p->vols);
    if (f->nlit)
        SDL_memcpy(p->lit, f->lit, (size_t)f->nlit * sizeof(float));
    if (f->nlights)
        SDL_memcpy(p->lights, f->lights, (size_t)f->nlights * sizeof(float));
    /* the scene for the rays: its strip records, and either the triangles the machine's thread made
     * of them (view_host_rt(1)) or the records' vertices and matrices (2; section 116) */
    p->f.rt_tris = NULL;
    p->f.rt_jobs = NULL;
    p->f.rt_verts = NULL;
    p->f.rt_xf = NULL;
    if (f->nrt_strips)
        SDL_memcpy(p->rt_s, f->rt_strips, (size_t)f->nrt_strips * sizeof *p->rt_s);
    if (f->rt_tris) {
        SDL_memcpy(p->rt_t, f->rt_tris, (size_t)f->nrt_tris * sizeof *p->rt_t);
        p->f.rt_tris = p->rt_t;
        p->f.nrt_verts = p->f.nrt_xf = 0;
    } else if (f->nrt_strips && f->rt_jobs) {
        SDL_memcpy(p->rt_j, f->rt_jobs, (size_t)f->nrt_strips * sizeof *p->rt_j);
        SDL_memcpy(p->rt_v, f->rt_verts, f->nrt_verts);
        SDL_memcpy(p->rt_x, f->rt_xf, (size_t)f->nrt_xf * sizeof *p->rt_x);
        p->f.rt_jobs = p->rt_j;
        p->f.rt_verts = p->rt_v;
        p->f.rt_xf = p->rt_x;
        p->f.nrt_tris = 0;
    } else {
        p->f.nrt_tris = p->f.nrt_strips = p->f.nrt_verts = p->f.nrt_xf = 0;
    }
    p->f.rt_strips = p->rt_s;
    if (f->fade_from && f->nfade_from == f->nst) {      /* section 153 */
        SDL_memcpy(p->fade, f->fade_from, (size_t)f->nfade_from * sizeof(float));
        p->f.fade_from = p->fade;
    } else {
        p->f.fade_from = NULL;
        p->f.nfade_from = 0;
    }
    if (f->mv && f->nmv == f->nv) {     /* section 117 */
        SDL_memcpy(p->mv, f->mv, (size_t)f->nmv * 3 * sizeof(float));
        p->f.mv = p->mv;
        p->cut = cut_ask(f);    /* section 120 */
        if (f->face && f->nface * 3 == f->nv) {         /* section 144 */
            SDL_memcpy(p->face, f->face, f->nface);
            p->f.face = p->face;
        } else {
            p->f.face = NULL;
            p->f.nface = 0;
        }
        if (f->scroll && f->nscroll * 3 == f->nv) {     /* section 153 */
            SDL_memcpy(p->scroll, f->scroll, (size_t)f->nscroll * 2 * sizeof(float));
            p->f.scroll = p->scroll;
        } else {
            p->f.scroll = NULL;
            p->f.nscroll = 0;
        }
    } else {
        p->f.mv = NULL;
        p->f.nmv = 0;
        p->f.face = NULL;
        p->f.nface = 0;
        p->f.scroll = NULL;
        p->f.nscroll = 0;
        p->cut = 0;
    }
    /* section 146: what lit the frame before */
    if (p->f.mv && f->mn && f->nmn == f->nv && f->lit_was && f->nlit_was / VIEW_GPU_WAS_FLOATS == f->nlit / VIEW_GPU_LIT_FLOATS) {
        SDL_memcpy(p->mn, f->mn, (size_t)f->nmn * 3 * sizeof(float));
        SDL_memcpy(p->lit_was, f->lit_was, (size_t)f->nlit_was * sizeof(float));
        if (f->nlights_was)
            SDL_memcpy(p->lights_was, f->lights_was, (size_t)f->nlights_was * sizeof(float));
        p->f.mn = p->mn;
        p->f.lit_was = p->lit_was;
        p->f.lights_was = p->lights_was;
    } else {
        p->f.mn = p->f.lit_was = p->f.lights_was = NULL;
        p->f.nmn = p->f.nlit_was = p->f.nlights_was = 0;
    }
    /* section 151: where the volumes' corners and the 2D layer's triangles were */
    if (p->f.mv && f->vol_mv && f->nvol_mv == f->nvol_xyz && f->nvol_mv) {
        SDL_memcpy(p->vol_mv, f->vol_mv, (size_t)f->nvol_mv * 3 * sizeof(float));
        p->f.vol_mv = p->vol_mv;
    } else {
        p->f.vol_mv = NULL;
        p->f.nvol_mv = 0;
    }
    if (p->f.mv && f->flat && f->nflat) {
        SDL_memcpy(p->flat, f->flat, (size_t)f->nflat * sizeof *p->flat);
        p->f.flat = p->flat;
    } else {
        p->f.flat = NULL;
        p->f.nflat = 0;
    }

    p->f.lit = p->lit;
    p->f.lights = p->lights;
    p->f.v = p->v;
    p->f.st = p->st;
    p->f.draws = p->d;
    p->f.vol_xyz = p->vol;
    p->f.vols = p->vols;
    p->f.dirty = NULL;
    p->f.ndirty = 0;
    p->f.arena = NULL;
    p->pts = pts;
    p->up_end = up_n;
    p->serial = stat_submitted;
    p->pass = pk_pass[w];
    for (int i = 0; i < npend; i++) {
        held t = p->pass[i];
        p->pass[i] = pend[i];
        pend[i] = t;
    }
    p->npass = npend;
    npend = 0;
    if (pk_nwait == 2) {        /* no room: the oldest waiting is never drawn */
        stat_replaced++;
        pk_wait[0] = pk_wait[1];
        pk_nwait = 1;
    }
    pk_wait[pk_nwait++] = w;
    SDL_UnlockMutex(lock);
}

int gpu_render_waiting(unsigned frame[2], Uint64 pts[2])
{
    if (!lock)
        return 0;
    SDL_LockMutex(lock);
    int n = pk_nwait;
    for (int i = 0; i < n; i++) {
        frame[i] = pk[pk_wait[i]].f.frame;
        pts[i] = pk[pk_wait[i]].pts;
    }
    SDL_UnlockMutex(lock);
    return n;
}

/* ---- the GPU's side ---- */

static SDL_GPUDevice *gpu;
static int scale = 1;
/* Section 184 (HDR highlights): the format of every picture the scene is drawn into. 8 bits as ever; 16-bit
 * floats when gpu_render_bright asked for them before gpu_render_init, so that what the game adds over full
 * white is kept: col_bright 1 then (the shaders' word to lift their two caps), col_bright_bit the same for
 * the fragment shader's p1.w */
static SDL_GPUTextureFormat col_format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
static int bright_want;
static float col_bright;
static Uint32 col_bright_bit;
static SDL_GPUShader *sh_scene_v, *sh_scene_f, *sh_vol_v, *sh_rect_v, *sh_bg_f, *sh_const_f;
static SDL_GPUTextureFormat ds_format;
static SDL_GPUGraphicsPipeline *pl_scene[3][8][2][64], *pl_layer[2][64], *pl_bg, *pl_vol, *pl_resolve, *pl_shadow;
static SDL_GPUBuffer *b_tex, *b_vert, *b_state, *b_vol, *b_lit, *b_lights;
static Uint32 b_vert_size, b_state_size, b_vol_size, b_lit_size, b_lights_size;
static SDL_GPUTransferBuffer *xfer;
static Uint32 xfer_size;
static SDL_GPUTexture *t_color, *t_ds;
static Uint32 t_w, t_h;
static unsigned last_frame;
static int have_picture;
/* ambient occlusion (section 73): asked for (the window's thread sets it and draws); what this
 * device can do; the targets as they were last made */
static int ao_want, ao_can, t_ao_made;
/* ray tracing (section 74): the backend asked for (NULL: off); the one started; its arena is
 * whole (it traces only then); the targets as they were last made (t_rt_made: 0 none, else the
 * traced picture's divisor) */
static const rt_backend *rt_want, *rt_run;
/* Ray tracing quality (section 76), low to high: rays a traced pixel for the light around,
 * towards each light and in a mirror; bounced light; the traced picture's size, the renderer's
 * over that number each way; and how far around the filter smooths, in traced pixels. Low and
 * Medium trace a quarter of the pixels, and a pass of the renderer's fills the picture in from
 * them by its own depth (rt_fill.frag). Medium's filter reaches 2 traced pixels, which are 4 of
 * the picture's: about High's 3, so a shadow's edge is about as soft. */
static const rt_quality rt_levels[3] = { { 1, 1, 1, 1, 2, 3 }, { 4, 4, 2, 1, 2, 2 }, { 4, 4, 2, 1, 1, 3 } };
static int rt_level = 1;        /* asked for: Medium, as the setting's default */
static int rt_said_level = -1, rt_said_w, rt_said_h;    /* what the log last said was traced */
static int rt_whole, rt_failed, t_rt_made;
static int rt_said_empty;       /* the log has its one line about a frame with nothing for the rays */
static int ds_sampled;          /* the depth buffer can be one a shader reads (ambient occlusion and the fill need it) */
static SDL_GPUShader *sh_copy_f, *sh_rt_apply_f, *sh_rt_fill_f;
static SDL_GPUGraphicsPipeline *pl_copy, *pl_rt_apply, *pl_rt_fill, *pl_copy_flat;
static SDL_GPUTexture *t_color2, *t_light, *t_refl, *t_reach, *t_final;
static SDL_GPUTransferBuffer *xfer_rt;
static Uint32 xfer_rt_size;
/* frames traced and their time, but for the first after each start, which holds one-off work (a
 * driver may compile its own shaders for the acceleration structures then): that one's time */
static unsigned stat_rt_frames;
static double stat_rt_ms, stat_rt_first_ms, stat_rt_last_ms;
static double stat_rt_call_ms;          /* of stat_rt_ms: in the backend's trace */
static const rt_backend *rt_timed;      /* the backend that traced last: its times are asked for after it stopped too */
static int rt_first;
/* One Vulkan device for the picture and the rays (section 114): this device as Vulkan knows it, where
 * vkshare.h's check passed (share_ok). The tracer runs on it (rt_on_share): the traced pictures'
 * textures are then made for it to write into (t_shared_made), each with its slot (-1: the texture is
 * SDL's alone, and that frame's results go through the processor's memory as on a device of the
 * tracer's own). t_remake: the targets are made anew whatever their size (a slot's image went) */
static vkshare_dev share;
/* section 173: the DirectX 12 renderer's device and queue (dxshare.h), where they were seen */
static int dx_ok;
static void *dx_dev, *dx_queue;
static SDL_GPUTexture *us_texture(SDL_GPUDevice *g, const SDL_GPUTextureCreateInfo *ti, int *slot);
static Uint64 us_image(int slot);
static int share_ok, share_tried, rt_on_share, t_shared_made, t_remake;
static int t_slot[3] = { -1, -1, -1 };  /* the light's, the reflections', the reach's */

/* Section 121: NVIDIA's upscaler (dlss.h) in the place section 119 left for one. Wanted with a folder for
 * its model (gpu_render_dlss); started once on the shared device (dl_on); with it the pictures it reads
 * (the drawn one, the ray traced one that takes its place, the vectors, their depth) and the one it writes
 * are textures whose images are known (vkshare.h), each with its slot. A frame is then sent in two parts:
 * the scene in a command buffer of the renderer's own (dl_own), then the upscaler's commands, then the rest
 * in the caller's */
enum { DL_COLOR, DL_COLOR2, DL_MOTION, DL_DEPTH, DL_OUT, DL_ENC, DL_SLOTS };
static char dl_models[1024], dl_data[1024];
static int dl_want, dl_tried, dl_on, t_dl_made, t_dlo_made;
/* Section 128: whose upscaler: 0 NVIDIA's (dlss.h), 1 AMD's (fsr.h). The two have the same calls; the one
 * asked for when the first frame comes is the run's (us_kind), whatever is asked for later */
static int dl_kind, us_kind;
static const char *us_name(void) { return us_kind ? "AMD's upscaler (FSR)" : "NVIDIA's upscaler (DLSS Super Resolution)"; }
static int us_start(const vkshare_dev *d, const char *m, const char *data, char *why, size_t n)
{
    return us_kind ? fsr_start(d, m, data, why, n) : dlss_start(d, m, data, why, n);
}
static int us_ready(void) { return us_kind ? fsr_ready() : dlss_ready(); }
static void us_forget(void) { if (us_kind) fsr_forget(); else dlss_forget(); }
static void us_stop(void) { fsr_stop(); dlss_stop(); }
static int shader_dxil;
/* section 173: a picture the upscaler works on, and what is behind it: by the renderer's device */
static SDL_GPUTexture *us_texture(SDL_GPUDevice *g, const SDL_GPUTextureCreateInfo *ti, int *slot)
{
    return shader_dxil ? dxshare_texture(g, ti, slot) : vkshare_texture(g, ti, slot);
}
static Uint64 us_image(int slot)
{
    return shader_dxil ? dxshare_image(slot) : vkshare_image(slot);
}
static int dl_slot[DL_SLOTS] = { -1, -1, -1, -1, -1, -1 };
static SDL_GPUTexture *t_dlss, *t_enc;
static SDL_GPUCommandBuffer *dl_own;
static unsigned stat_dl_frames, stat_dl_plain;
static float dl_mv_test = 1.0f;         /* a test's: the vectors' scale times this (gpu_render_dlss_mv) */
/* Section 122: while the upscaler runs, what it works on is switched on by the renderer itself (dl_forced):
 * the vectors, the sequence of shifts, and a draw size (half the shown one, unless one is asked for already).
 * What was asked for before is kept and put back when the upscaler is not wanted or cannot run any more, so a
 * player who chose it on a PC where it cannot run gets the picture as without. A frame that comes without
 * vectors while it runs (the first after the switch) is drawn as without, too (dl_skip) */
static int dl_level;            /* section 125: 0 performance, 1 balanced, 2 quality */
static float dl_ratio = 0.5f;   /* and that level's draw size, of the shown one */
static int dl_forced, dl_skip, dl_save_mo, dl_save_jit, dl_save_up;
static float dl_save_ratio;
static unsigned stat_share_frames, stat_share_lost;     /* frames traced into the textures; times a slot's image went */
/* passes into textures (section 78): asked for (gpu_render_passes: on, but for a test); each
 * target picture with its depth buffer, as last made; a texture to bind where there is none; the
 * buffers a pass's triangles and states go through, apart from the frame's */
static int pass_want = 1;
static int flat_want, flat_now;     /* section 132: flat water asked for (any thread); what the view was last told */
static SDL_GPUTexture *t_pass[VIEW_GPU_TARGETS], *t_pass_ds[VIEW_GPU_TARGETS], *t_none;
static Uint32 t_pass_w[VIEW_GPU_TARGETS], t_pass_h[VIEW_GPU_TARGETS];
static Uint8 t_pass_new[VIEW_GPU_TARGETS];      /* just made: nothing is known of what it holds */
/* traced water in the picture's place (section 81): a black picture of t_pass's size, which the
 * water of a traced frame is drawn over (mirror_under) */
static SDL_GPUTexture *t_under[VIEW_GPU_TARGETS];
static Uint32 t_under_w[VIEW_GPU_TARGETS], t_under_h[VIEW_GPU_TARGETS];
static SDL_GPUBuffer *bp_vert, *bp_state, *bp_vol, *bp_lit, *bp_lights;
static Uint32 bp_vert_size, bp_state_size, bp_vol_size, bp_lit_size, bp_lights_size;
static SDL_GPUTransferBuffer *xfer_p;
static Uint32 xfer_p_size;
static unsigned stat_passes, stat_pass_stale;
static void passes_follow(void);
static SDL_GPUShader *sh_ao_f, *sh_ao_blur_f, *sh_ao_apply_f;
static SDL_GPUGraphicsPipeline *pl_ao, *pl_ao_blur, *pl_ao_apply;
static SDL_GPUTexture *t_ao, *t_ao_smooth;
static SDL_GPUSampler *smp_texel;

/* Section 170: every fragment shader that samples declares FS_SAMPLERS samplers, and every bind fills them all
 * (the ones a shader does not read with t_none). SDL's Direct3D 12 renderer copies a pipeline's whole sampler
 * table into a heap of 2048 at each draw whose table changed, and takes a new heap only when the old one is
 * full to the last entry before the copy: a table whose size does not divide 2048 is, sooner or later, copied
 * across the heap's end. Six samplers (section 166's two more) did that in a frame with many draws, and the
 * Windows game fell over on DirectX 12. With one size that divides 2048 for every table the heap is always
 * left exactly full. Direct3D 12 only: with Vulkan nothing overruns, and SDL numbers a shader's storage buffers
 * after its samplers there, so a wider table would move the buffers the compiled shaders name. */
#define FS_SAMPLERS 8
static int shader_dxil;
static void fs_bind(SDL_GPURenderPass *rp, const SDL_GPUTextureSamplerBinding *b, int n)
{
    SDL_GPUTextureSamplerBinding all[FS_SAMPLERS];
    for (int i = 0; i < FS_SAMPLERS; i++) {
        if (i < n)
            all[i] = b[i];
        else {
            all[i].texture = t_none;
            all[i].sampler = smp_texel;
        }
    }
    SDL_BindGPUFragmentSamplers(rp, 0, all, shader_dxil ? FS_SAMPLERS : (Uint32)n);
}
#define AO_RADIUS 0.45f         /* in the scene's units: a fighter is about 1.7 tall */
#define AO_STRENGTH 1.0f

/* Motion vectors (section 117): asked for (0 off, 1 on, 2 on and the picture handed on is theirs, for a
 * test); what this device can do; the target as it was last made (0 none, 1 the numbers, 2 a test's
 * picture). After a frame's lists the solid 3D scene is drawn once more, into t_motion: each pixel
 * whose depth is the triangle's gets how far its point has come since the frame before, in the game's
 * pixels (red and green; blue 1 where one was written) */
static int mo_want, mo_can, t_mo_made;
static SDL_GPUShader *sh_mo_v, *sh_mo_f;
static SDL_GPUGraphicsPipeline *pl_motion[2];   /* into the numbers' format; into the picture's */
/* Section 152: ray tracing with a picture between two frames. A frame is traced once, as it is, and each of
 * its pictures takes the traced light from there: for a picture short of the frame, the vectors' pass is
 * drawn once more (pl_ahead, into t_ahead) with each vertex's place in the frame itself (b_ahead) where the
 * place in the frame before goes for an upscaler, so a pixel knows where its point is in the traced
 * pictures (rt_apply.frag, rt_fill.frag). rt_traced_*: the frame the traced pictures hold, and their size */
static SDL_GPUGraphicsPipeline *pl_ahead;
static SDL_GPUTexture *t_ahead;
static SDL_GPUBuffer *b_ahead;
static Uint32 b_ahead_size;
static int t_ahead_made, rt_traced_ok;
static unsigned rt_traced_frame;
static Uint32 rt_traced_w, rt_traced_h;
static Uint64 stat_ahead, stat_rt_again;
static int tween_rays_on = 1;           /* a test's switch (--tween-rays 0: the traced light from each pixel's own place) */
/* a test's switch (--tween-mirror 0: what the water mirrors from where its surface is, as before section 156) */
static int tween_mirror_on = 1;
static Uint64 stat_mirror_cam;          /* pictures between frames drawn with the camera's move known */
static SDL_GPUBuffer *b_mv;
static Uint32 b_mv_size;
static SDL_GPUTexture *t_motion;
/* Section 118. The motion vectors' pass has a second target, t_mdepth: each pixel's depth by a scale
 * that is the same every frame (MO_DEPTH_NEAR over its distance before the eye: 1 at the nearest the
 * game draws, 0 where nothing of the 3D scene is), for an upscaler to lay against the frame before's.
 * And the jitter: how far the 3D scene is shifted on the target this frame, in the target's pixels
 * (jit_mode 0 none, 1 a sequence of JIT_PHASES places within a pixel, 2 jit_fixed every frame, for a
 * test); jit_last: the frame last drawn's */
static SDL_GPUTexture *t_mdepth;
#define MO_DEPTH_FORMAT SDL_GPU_TEXTUREFORMAT_R32_FLOAT
#define MO_DEPTH_NEAR 0.05f
#define JIT_PHASES 16
static int jit_mode;
static float jit_fixed[2], jit_last[2];
static unsigned jit_n;
static unsigned stat_mo_frames, stat_mo_first;  /* frames with vectors; those of them with no frame before */
static Uint64 stat_mo_jobs, stat_mo_found;      /* their strip records; those found in the frame before */
#define MO_FORMAT SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
#define MO_SHOW_STEPS 8.0f      /* a test's picture: steps of 255 a pixel of motion, 128 none */

/* Section 119. The picture drawn at a size of its own and brought to the size it is shown at, with the
 * 2D layer drawn after that, at the shown size: what an upscaler needs around it. up_want: asked for
 * (gpu_render_upscale); up_ratio: the drawn picture's width over the shown one's. Here the bringing up
 * is a plain one (upscale.frag: each pixel between the smaller picture's four texels), which is where
 * an upscaler's work goes.
 *
 * Which triangles are the 2D layer over the 3D scene (over_tri: a byte a triangle, by its first vertex
 * over 3): not a model's strips, and nearer than everything of the 3D scene where they lie. "Where
 * they lie" is by cells of OVER_CELL of the game's pixels: near3 holds the nearest the 3D scene comes
 * in each (a 3D triangle's plane at the cell, no nearer than its nearest corner; all the cells its
 * corners span), and a 2D triangle is over when its farthest corner is no farther than that in every
 * cell its corners span. The game's own order by depth is kept that way: 2D that lies behind or among
 * the 3D (a backdrop, a spark behind a fighter) stays the scene's and is drawn with it. The frame as
 * a whole would not do: in a fight a piece of the floor cut off at the near plane is nearer than the
 * life bars, elsewhere on the screen. over_n: a draw's triangles that are over */
#define OVER_CELL 8
static int up_want, up_can;
static float up_ratio = 1.0f;
static SDL_GPUShader *sh_up_f;
static SDL_GPUGraphicsPipeline *pl_up;
static SDL_GPUSampler *smp_linear;
static SDL_GPUTexture *t_out, *t_ods;           /* the shown size's picture, and a depth buffer for the 2D layer */
static Uint32 t_ow, t_oh, fin_w, fin_h;         /* their size; the size of the picture last handed on */
static Uint8 *over_tri;
static Uint32 *over_n;
static float *near3;
static size_t over_tri_cap, over_n_cap, near3_cap;
static unsigned stat_up_frames;                 /* frames drawn this way */
static Uint64 stat_over, stat_under;            /* over those with a 3D scene: 2D triangles over it; the others */

static void over_sort(const view_gpu_frame *f)
{
    int gw = ((int)f->w + OVER_CELL - 1) / OVER_CELL, gh = ((int)f->h + OVER_CELL - 1) / OVER_CELL;
    size_t cells = (size_t)gw * (size_t)gh;
    if (gw < 1 || gh < 1 || GROW(over_tri, over_tri_cap, (size_t)f->nv / 3 + 1) || GROW(over_n, over_n_cap, (size_t)f->ndraws + 1) ||
        GROW(near3, near3_cap, cells))
        return;
    SDL_memset(over_tri, 0, (size_t)f->nv / 3 + 1);
    SDL_memset(near3, 0, cells * sizeof *near3);
    const float inv = 1.0f / (float)OVER_CELL, half = 0.5f * (float)OVER_CELL + 1.0f;   /* (a pixel more: the shift) */
    int have3 = 0;
    for (int kind = 1; kind >= 0; kind--)       /* the 3D scene's triangles first, then the 2D against them */
        for (Uint32 i = 0; i < f->ndraws; i++) {
            const view_gpu_draw *d = &f->draws[i];
            if ((d->strip != 0) != kind)
                continue;
            if (!kind)
                over_n[i] = 0;
            for (Uint32 k = d->first; k + 2 < d->first + d->count && k + 2 < f->nv; k += 3) {
                const view_gpu_vertex *v = &f->v[k];
                float x0 = v[0].x, x1 = x0, y0 = v[0].y, y1 = y0, zn = v[0].z, zf = zn;
                for (int c = 1; c < 3; c++) {
                    x0 = SDL_min(x0, v[c].x);
                    x1 = SDL_max(x1, v[c].x);
                    y0 = SDL_min(y0, v[c].y);
                    y1 = SDL_max(y1, v[c].y);
                    zn = SDL_max(zn, v[c].z);
                    zf = SDL_min(zf, v[c].z);
                }
                /* (corners that are not numbers: no comparison with them holds, and the triangle is left out) */
                if (!(x1 - x0 >= 0 && y1 - y0 >= 0 && zn - zf >= 0 && x1 - x0 < 1e9f && y1 - y0 < 1e9f))
                    continue;
                if (x1 < -1 || y1 < -1 || x0 > (float)f->w + 1 || y0 > (float)f->h + 1) {
                    if (!kind) {                /* off the picture: nothing of it is seen, and it can go with either */
                        over_tri[k / 3] = 1;
                        over_n[i]++;
                    }
                    continue;
                }
                int cx0 = (int)SDL_floorf((SDL_max(x0, 0.0f) - 1.0f) * inv), cx1 = (int)SDL_floorf((SDL_min(x1, (float)f->w) + 1.0f) * inv);
                int cy0 = (int)SDL_floorf((SDL_max(y0, 0.0f) - 1.0f) * inv), cy1 = (int)SDL_floorf((SDL_min(y1, (float)f->h) + 1.0f) * inv);
                cx0 = SDL_clamp(cx0, 0, gw - 1);
                cx1 = SDL_clamp(cx1, 0, gw - 1);
                cy0 = SDL_clamp(cy0, 0, gh - 1);
                cy1 = SDL_clamp(cy1, 0, gh - 1);
                if (kind) {
                    have3 = 1;
                    /* z is a plane over the picture (1 over the distance is): its slope from the corners */
                    float ax = v[1].x - v[0].x, ay = v[1].y - v[0].y, bx = v[2].x - v[0].x, by = v[2].y - v[0].y;
                    float det = ax * by - bx * ay, ga = 0, gb = 0;
                    int plane = det > 1e-6f || det < -1e-6f;
                    if (plane) {
                        ga = ((v[1].z - v[0].z) * by - (v[2].z - v[0].z) * ay) / det;
                        gb = ((v[2].z - v[0].z) * ax - (v[1].z - v[0].z) * bx) / det;
                    }
                    float reach = (SDL_fabsf(ga) + SDL_fabsf(gb)) * half;
                    for (int cy = cy0; cy <= cy1; cy++)
                        for (int cx = cx0; cx <= cx1; cx++) {
                            float z = zn;
                            if (plane) {
                                z = v[0].z + ga * (((float)cx + 0.5f) * (float)OVER_CELL - v[0].x) +
                                    gb * (((float)cy + 0.5f) * (float)OVER_CELL - v[0].y) + reach;
                                z = z > zn ? zn : z < zf ? zf : z;
                            }
                            float *n = &near3[(size_t)cy * (size_t)gw + (size_t)cx];
                            if (z > *n)
                                *n = z;
                        }
                } else {
                    int over = 1;
                    for (int cy = cy0; over && cy <= cy1; cy++)
                        for (int cx = cx0; cx <= cx1; cx++)
                            if (!(zf >= near3[(size_t)cy * (size_t)gw + (size_t)cx])) {
                                over = 0;
                                break;
                            }
                    over_tri[k / 3] = (Uint8)over;
                    over_n[i] += (Uint32)over;
                    if (have3) {
                        stat_over += (Uint64)over;
                        stat_under += (Uint64)!over;
                    }
                }
            }
        }
}

static int shader_dxil;         /* the device takes no SPIR-V: Direct3D 12, and the shaders go to it as DXIL */

/* Section 189: each shader's name is kept beside it, and each pipeline is named in the log before the driver
 * builds it. A driver that stops inside that build (issue 9: a 2018 one, in its own code) leaves the name of the
 * pipeline it stopped on as the log's last line of this kind. */
static struct { SDL_GPUShader *sh; const char *name; } sh_names[40];
static int sh_names_n, pipelines_made;

static const char *shader_name(SDL_GPUShader *sh)
{
    for (int i = 0; i < sh_names_n; i++)
        if (sh_names[i].sh == sh)
            return sh_names[i].name;
    return "?";
}

static void pipeline_say(SDL_GPUShader *vs, SDL_GPUShader *fs, int line)
{
    SDL_Log("gpu_render: pipeline %d (line %d): %s + %s", ++pipelines_made, line, shader_name(vs), shader_name(fs));
}

/* Section 190, the driver test (--driver-test): every shader and every graphics pipeline the renderer has
 * is handed to the driver as the renderer starts, whatever the settings ask for, each through crashlog_try,
 * so a driver that faults on one is told and the next is tried. Then the list is written and the game
 * ends: after a fault caught that way the driver is not one to draw with. */
static void (*drv_done)(void);
static int drv_test, drv_shaders, drv_pipelines, drv_crashed, drv_refused, drv_skipped;
static char drv_list[700];
static SDL_AtomicInt drv_step;
static char drv_now[160];

void gpu_render_driver_test(void (*done)(void))
{
    drv_done = done;
    drv_test = done != NULL;
}

static int SDLCALL drv_watch(void *arg)
{
    (void)arg;
    int last = -1, still = 0;
    for (;;) {
        SDL_Delay(1000);
        int s = SDL_GetAtomicInt(&drv_step);
        still = s == last ? still + 1 : 0;
        last = s;
        if (still >= 30) {
            SDL_Log("driver test: no answer for 30 seconds at %s: the test ends here", drv_now);
            if (drv_done)
                drv_done();
        }
    }
    return 0;
}

typedef struct { int pipeline; const void *ci; void *out; } drv_call;

static void drv_fn(void *arg)
{
    drv_call *c = arg;
    c->out = c->pipeline ? (void *)SDL_CreateGPUGraphicsPipeline(gpu, c->ci) : (void *)SDL_CreateGPUShader(gpu, c->ci);
}

/* a shader (pipeline 0) or a graphics pipeline made; in the driver test, through the catch */
static void *drv_make(int pipeline, const void *ci, const char *what)
{
    if (!drv_test)
        return pipeline ? (void *)SDL_CreateGPUGraphicsPipeline(gpu, ci) : (void *)SDL_CreateGPUShader(gpu, ci);
    static int watched;
    if (!watched) {
        watched = 1;
        SDL_Thread *t = SDL_CreateThread(drv_watch, "driver test", NULL);
        if (t)
            SDL_DetachThread(t);
    }
    drv_call c = { pipeline, ci, NULL };
    char where[320];
    SDL_strlcpy(drv_now, what, sizeof drv_now);
    SDL_AddAtomicInt(&drv_step, 1);
    *(pipeline ? &drv_pipelines : &drv_shaders) += 1;
    unsigned code = crashlog_try(drv_fn, &c, where, sizeof where);
    SDL_AddAtomicInt(&drv_step, 1);
    if (code) {
        drv_crashed++;
        SDL_Log("driver test: %s: THE DRIVER CRASHED (exception 0x%08X at %s)", what, code, where);
        size_t n = SDL_strlen(drv_list);
        SDL_snprintf(drv_list + n, sizeof drv_list - n, "%s%s", n ? "; " : "", what);
        return NULL;
    }
    if (!c.out) {
        drv_refused++;
        SDL_Log("driver test: %s: refused: %s", what, SDL_GetError());
    } else {
        SDL_Log("driver test: %s: made", what);
    }
    return c.out;
}

static SDL_GPUShader *shader(const char *name, const unsigned char *spv, size_t spv_n, const unsigned char *dxil,
                             size_t dxil_n, SDL_GPUShaderStage stage, Uint32 storage, Uint32 uniforms,
                             Uint32 samplers)
{
    SDL_GPUShaderCreateInfo ci;
    SDL_zero(ci);
    ci.code = shader_dxil ? dxil : spv;
    ci.code_size = shader_dxil ? dxil_n : spv_n;
    ci.entrypoint = "main";
    ci.format = shader_dxil ? SDL_GPU_SHADERFORMAT_DXIL : SDL_GPU_SHADERFORMAT_SPIRV;
    ci.stage = stage;
    ci.num_samplers = samplers && shader_dxil ? FS_SAMPLERS : samplers;      /* section 170 (fs_bind) */
    ci.num_storage_buffers = storage;
    ci.num_uniform_buffers = uniforms;
    char what[96];
    SDL_snprintf(what, sizeof what, "shader %s", name);
    SDL_GPUShader *sh = drv_make(0, &ci, what);
    if (sh) {
        int i = 0;
        while (i < sh_names_n && sh_names[i].sh != sh)
            i++;
        if (i < (int)SDL_arraysize(sh_names)) {
            sh_names[i].sh = sh;
            sh_names[i].name = name;
            if (i == sh_names_n)
                sh_names_n++;
        }
    }
    return sh;
}

static SDL_GPUBlendFactor blend_of(Uint32 f, int src)
{
    switch (f) {
    case 0: return SDL_GPU_BLENDFACTOR_ZERO;
    case 1: return SDL_GPU_BLENDFACTOR_ONE;
    case 2: return src ? SDL_GPU_BLENDFACTOR_DST_COLOR : SDL_GPU_BLENDFACTOR_SRC_COLOR;   /* the other's color */
    case 3: return src ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
    case 4: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case 5: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case 6: return SDL_GPU_BLENDFACTOR_ONE;     /* the frame's own alpha: opaque, as view.c keeps it */
    default: return SDL_GPU_BLENDFACTOR_ZERO;
    }
}

static SDL_GPUCompareOp compare_of(Uint32 depth)
{
    static const SDL_GPUCompareOp ops[8] = {
        SDL_GPU_COMPAREOP_NEVER, SDL_GPU_COMPAREOP_LESS, SDL_GPU_COMPAREOP_EQUAL, SDL_GPU_COMPAREOP_LESS_OR_EQUAL,
        SDL_GPU_COMPAREOP_GREATER, SDL_GPU_COMPAREOP_NOT_EQUAL, SDL_GPU_COMPAREOP_GREATER_OR_EQUAL, SDL_GPU_COMPAREOP_ALWAYS,
    };
    return ops[depth & 7];
}

typedef struct pipe_desc {
    SDL_GPUShader *vs, *fs;
    int scene_input, vol_input;
    int blend;
    SDL_GPUBlendFactor src, dst;
    int color_off;
    int depth_test, depth_write;
    SDL_GPUCompareOp depth_op;
    int stencil;
    SDL_GPUCompareOp st_op;
    SDL_GPUStencilOp st_pass, st_depth_fail;
    Uint8 st_cmask, st_wmask;
    int occlusion_target;       /* one channel of 8 bits and no depth: the occlusion's own targets */
    int no_depth;               /* the picture's format and no depth: a pass that reads the depth buffer */
    int motion_input;           /* section 117: a vertex's place from the scene's buffer, where it was from a second */
    int motion_target;          /* the target is the motion vectors' own format */
} pipe_desc;

static SDL_GPUGraphicsPipeline *pipeline_at(const pipe_desc *p, int line)
{
    SDL_GPUGraphicsPipelineCreateInfo ci;
    SDL_zero(ci);
    ci.vertex_shader = p->vs;
    ci.fragment_shader = p->fs;
    SDL_GPUVertexBufferDescription vb, vb2[2];
    SDL_zero(vb);
    SDL_GPUVertexAttribute va[8];
    SDL_zero(va);
    if (p->motion_input) {
        SDL_zeroa(vb2);
        vb2[0].slot = 0;
        vb2[0].pitch = sizeof(view_gpu_vertex);
        vb2[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        vb2[1].slot = 1;
        vb2[1].pitch = 3 * sizeof(float);
        vb2[1].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        va[0] = (SDL_GPUVertexAttribute){ 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
        va[1] = (SDL_GPUVertexAttribute){ 1, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
        ci.vertex_input_state.vertex_buffer_descriptions = vb2;
        ci.vertex_input_state.num_vertex_buffers = 2;
        ci.vertex_input_state.vertex_attributes = va;
        ci.vertex_input_state.num_vertex_attributes = 2;
    } else if (p->scene_input) {
        vb.pitch = sizeof(view_gpu_vertex);
        va[0] = (SDL_GPUVertexAttribute){ 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
        va[1] = (SDL_GPUVertexAttribute){ 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 12 };
        va[2] = (SDL_GPUVertexAttribute){ 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 20 };
        va[3] = (SDL_GPUVertexAttribute){ 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 24 };
        va[4] = (SDL_GPUVertexAttribute){ 4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, 28 };
        va[5] = (SDL_GPUVertexAttribute){ 5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 32 };     /* n, l, lit */
        va[6] = (SDL_GPUVertexAttribute){ 6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 44 };
        va[7] = (SDL_GPUVertexAttribute){ 7, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, 56 };
        ci.vertex_input_state.num_vertex_attributes = 8;
    } else if (p->vol_input) {
        vb.pitch = 3 * sizeof(float);
        va[0] = (SDL_GPUVertexAttribute){ 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0 };
        ci.vertex_input_state.num_vertex_attributes = 1;
    }
    if (p->scene_input || p->vol_input) {
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        ci.vertex_input_state.vertex_buffer_descriptions = &vb;
        ci.vertex_input_state.num_vertex_buffers = 1;
        ci.vertex_input_state.vertex_attributes = va;
    }
    ci.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    ci.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    ci.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    ci.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    ci.depth_stencil_state.enable_depth_test = p->depth_test;
    ci.depth_stencil_state.enable_depth_write = p->depth_write;
    ci.depth_stencil_state.compare_op = p->depth_test ? p->depth_op : SDL_GPU_COMPAREOP_ALWAYS;
    if (p->stencil) {
        SDL_GPUStencilOpState so = { SDL_GPU_STENCILOP_KEEP, p->st_pass, p->st_depth_fail, p->st_op };
        ci.depth_stencil_state.enable_stencil_test = true;
        ci.depth_stencil_state.front_stencil_state = so;
        ci.depth_stencil_state.back_stencil_state = so;
        ci.depth_stencil_state.compare_mask = p->st_cmask;
        ci.depth_stencil_state.write_mask = p->st_wmask;
    }
    SDL_GPUColorTargetDescription ct;
    SDL_zero(ct);
    ct.format = p->occlusion_target ? SDL_GPU_TEXTUREFORMAT_R8_UNORM : p->motion_target ? MO_FORMAT : col_format;
    if (p->blend) {
        ct.blend_state.enable_blend = true;
        ct.blend_state.src_color_blendfactor = ct.blend_state.src_alpha_blendfactor = p->src;
        ct.blend_state.dst_color_blendfactor = ct.blend_state.dst_alpha_blendfactor = p->dst;
        ct.blend_state.color_blend_op = ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        /* section 184: a float picture's alpha is not held to 1 as an 8-bit one's is, and a blend that reads
         * the picture's alpha would see that. Said once, so that it is known whether the game has such */
        static int said;
        if (col_bright != 0.0f && !said &&
            (p->src == SDL_GPU_BLENDFACTOR_DST_ALPHA || p->src == SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA ||
             p->dst == SDL_GPU_BLENDFACTOR_DST_ALPHA || p->dst == SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA)) {
            said = 1;
            SDL_Log("gpu_render: HDR highlights: a blend reads the picture's alpha (source %d, destination %d)", (int)p->src,
                    (int)p->dst);
        }
    }
    if (p->color_off) {
        ct.blend_state.enable_color_write_mask = true;
        ct.blend_state.color_write_mask = 0;
    }
    SDL_GPUColorTargetDescription ct2[2];
    ci.target_info.color_target_descriptions = &ct;
    ci.target_info.num_color_targets = 1;
    if (p->motion_target == 1) {        /* section 118: the vectors, and the depth beside them (2: the vectors alone) */
        SDL_zeroa(ct2);
        ct2[0] = ct;
        ct2[1].format = MO_DEPTH_FORMAT;
        ci.target_info.color_target_descriptions = ct2;
        ci.target_info.num_color_targets = 2;
    }
    if (!p->occlusion_target && !p->no_depth) {
        ci.target_info.depth_stencil_format = ds_format;
        ci.target_info.has_depth_stencil_target = true;
    }
    if (drv_test && (!p->vs || !p->fs)) {
        drv_skipped++;
        SDL_Log("driver test: a pipeline (line %d) not tried: a shader of it was not made", line);
        return NULL;
    }
    pipeline_say(p->vs, p->fs, line);
    char what[160];
    SDL_snprintf(what, sizeof what, "pipeline %d (%s + %s)", pipelines_made, shader_name(p->vs), shader_name(p->fs));
    return drv_make(1, &ci, what);
}
#define pipeline(p) pipeline_at((p), __LINE__)

/* Section 166: the translucent list by layers (scene.frag has the passes). */
static SDL_AtomicInt px_asked = { GPU_RENDER_LAYERS };
static SDL_GPUTexture *t_peel[2];       /* a layer's depth buffer, and the layer's before it */
static int t_peel_made;
static unsigned stat_px_frames;

void gpu_render_pixel_sort(int layers)
{
    SDL_SetAtomicInt(&px_asked, layers < 0 ? 0 : layers > GPU_RENDER_LAYERS_MAX ? GPU_RENDER_LAYERS_MAX : layers);
}

unsigned gpu_render_pixel_sorted(void)
{
    return stat_px_frames;
}

/* a translucent draw's pipeline in a layer's two passes: 1 the layer is looked for (the farthest piece wins,
 * nothing is drawn), 2 it is drawn (what lies at the layer's depth, blended as the draw says) */
static SDL_GPUGraphicsPipeline *layer_pipeline(const view_gpu_draw *d, int var)
{
    Uint32 blend = var == 2 ? (d->src & 7) * 8 + (d->dst & 7) : 0;
    SDL_GPUGraphicsPipeline **slot = &pl_layer[var - 1][blend];
    if (!*slot) {
        pipe_desc p;
        SDL_zero(p);
        p.vs = sh_scene_v;
        p.fs = sh_scene_f;
        p.scene_input = 1;
        p.depth_test = 1;
        if (var == 1) {
            p.depth_op = SDL_GPU_COMPAREOP_LESS;
            p.depth_write = 1;
            p.color_off = 1;
        } else {
            p.depth_op = SDL_GPU_COMPAREOP_EQUAL;
            p.blend = 1;
            p.src = blend_of(d->src, 1);
            p.dst = blend_of(d->dst, 0);
        }
        *slot = pipeline(&p);
        if (!*slot)
            SDL_Log("gpu_render: pipeline (a layer's pass %d, blend %u): %s", var, blend, SDL_GetError());
    }
    return *slot;
}

static SDL_GPUGraphicsPipeline *scene_pipeline(const view_gpu_draw *d)
{
    Uint32 list = d->list > 2 ? 2 : d->list, blend = list == 2 ? (d->src & 7) * 8 + (d->dst & 7) : 0;
    SDL_GPUGraphicsPipeline **slot = &pl_scene[list][d->depth & 7][list != 2 && d->zwrite][blend];
    if (!*slot) {
        pipe_desc p;
        SDL_zero(p);
        p.vs = sh_scene_v;
        p.fs = sh_scene_f;
        p.scene_input = 1;
        p.depth_test = 1;
        p.depth_op = compare_of(d->depth);
        p.depth_write = list != 2 && d->zwrite;
        if (list == 2) {
            p.blend = 1;
            p.src = blend_of(d->src, 1);
            p.dst = blend_of(d->dst, 0);
        } else {
            /* bit 0: the polygon on top takes shadows; bit 3: it is of the 3D scene (the reference is the draw's) */
            p.stencil = 1;
            p.st_op = SDL_GPU_COMPAREOP_ALWAYS;
            p.st_pass = SDL_GPU_STENCILOP_REPLACE;
            p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
            p.st_wmask = 9;
            p.st_cmask = 0;
        }
        *slot = pipeline(&p);
        if (!*slot)
            SDL_Log("gpu_render: pipeline (list %u, depth %u, blend %u): %s", list, d->depth, blend, SDL_GetError());
    }
    return *slot;
}

void gpu_render_bright(int on)
{
    bright_want = on != 0;
}

int gpu_render_bright_now(void)
{
    return col_bright != 0.0f;
}

/* Section 190: the ambient occlusion's three shaders and pipelines, made when the setting first asks for
 * them and not as the renderer starts: a start hands the driver nothing the settings do not use. (Issue 9:
 * a driver from 2018 faults on ssao_frag, with the setting off.) Without them: as with the setting off. */
static void ao_make(void)
{
    pipe_desc p;
    sh_ao_f = shader(SH(ssao_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 1);
    sh_ao_blur_f = shader(SH(ssao_blur_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0, 2);
    sh_ao_apply_f = shader(SH(ssao_apply_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0, 1);
    if (sh_ao_f && sh_ao_blur_f && sh_ao_apply_f && smp_texel) {
        SDL_zero(p);
        p.vs = sh_rect_v;
        p.fs = sh_ao_f;
        p.occlusion_target = 1;
        pl_ao = pipeline(&p);
        p.fs = sh_ao_blur_f;
        pl_ao_blur = pipeline(&p);
        /* where bit 3 is set: the color times the occlusion */
        SDL_zero(p);
        p.vs = sh_rect_v;
        p.fs = sh_ao_apply_f;
        p.blend = 1;
        p.src = SDL_GPU_BLENDFACTOR_ZERO;
        p.dst = SDL_GPU_BLENDFACTOR_SRC_COLOR;
        p.stencil = 1;
        p.st_op = SDL_GPU_COMPAREOP_EQUAL;
        p.st_pass = SDL_GPU_STENCILOP_KEEP;
        p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
        p.st_cmask = 8;
        p.st_wmask = 0;
        pl_ao_apply = pipeline(&p);
    }
    if (!pl_ao || !pl_ao_blur || !pl_ao_apply) {
        SDL_Log("gpu_render: no ambient occlusion on this device: %s", SDL_GetError());
        ao_can = 0;
    }
}

int gpu_render_init(SDL_GPUDevice *dev, int scale_)
{
    gpu = dev;
    scale = scale_ < 1 ? 1 : scale_ > 4 ? 4 : scale_;
    {   /* section 184 */
        int fl = bright_want && SDL_GPUTextureSupportsFormat(dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                                              SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        col_format = fl ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        col_bright = fl ? 1.0f : 0.0f;
        col_bright_bit = fl ? 256u : 0u;
        dlss_float(fl);
        fsr_float(fl);
    }
    if (!lock && !(lock = SDL_CreateMutex()))
        return -1;
    /* what came before is for a device gone: the arena again, whole, and no frame until the next */
    SDL_LockMutex(lock);
    up_n = 0;
    up_all = 1;
    pk_nwait = 0;
    npend = 0;
    SDL_UnlockMutex(lock);
    /* recomp (section 103): a Vulkan device takes the shaders as SPIR-V; a Direct3D 12 device as
     * DXIL, which only the Windows build carries */
    SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(gpu);
    shader_dxil = !(formats & SDL_GPU_SHADERFORMAT_SPIRV);
#ifdef _WIN32
    if (shader_dxil && !(formats & SDL_GPU_SHADERFORMAT_DXIL))
        return SDL_SetError("the GPU device takes neither SPIR-V nor DXIL"), -1;
#else
    if (shader_dxil)
        return SDL_SetError("the GPU device takes no SPIR-V (it is not Vulkan)"), -1;
#endif
    /* one device for the picture and the rays (section 114; the Windows game's Vulkan device too, section
     * 126): is this one to be had as Vulkan knows it? */
    char why[200];
    share_ok = 0;
    dx_ok = 0;
    if (shader_dxil) {
        /* section 173: SDL's Direct3D 12 device and queue, for an upscaler's commands */
        char dwhy[200];
        dx_ok = dxshare_open(&dx_dev, &dx_queue, dwhy, sizeof dwhy);
        if (dx_ok)
            SDL_Log("gpu_render: SDL's Direct3D 12 device and queue were seen as they were made: an upscaler and the ray "
                    "tracing can run on them");
        else
            SDL_Log("gpu_render: SDL's Direct3D 12 device is not known to the game (%s): no upscaler", dwhy);
        SDL_snprintf(why, sizeof why, "SDL's Direct3D 12 device is not known to the game");
    } else {
        /* section 193: the Vulkan device is looked at when the ray tracing or an upscaler first asks for
         * it (share_look), not here: a start with neither sends the driver no command of our own */
        SDL_Log("gpu_render: whether this device can be the ray tracing's or an upscaler's too is looked at when "
                "one of them is first asked for");
    }
    share_tried = 0;
    rt_on_share = t_shared_made = t_remake = 0;
    t_slot[0] = t_slot[1] = t_slot[2] = -1;
    ds_format = SDL_GPUTextureSupportsFormat(gpu, SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, SDL_GPU_TEXTURETYPE_2D,
                                             SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                    ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT : SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
    sh_scene_v = shader(SH(scene_vert), SDL_GPU_SHADERSTAGE_VERTEX, 2, 1, 0);
    sh_scene_f = shader(SH(scene_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1, VIEW_GPU_TARGETS + 2);
    sh_vol_v = shader(SH(volume_vert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 0);
    sh_rect_v = shader(SH(rect_vert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 0);
    sh_bg_f = shader(SH(background_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 0);
    sh_const_f = shader(SH(constant_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 0);
    if (!drv_test && (!sh_scene_v || !sh_scene_f || !sh_vol_v || !sh_rect_v || !sh_bg_f || !sh_const_f))
        return -1;
    pipe_desc p;
    SDL_zero(p);
    p.vs = sh_rect_v;
    p.fs = sh_bg_f;
    pl_bg = pipeline(&p);
    /* a volume's triangles: bit 1 inverted where they are in front */
    SDL_zero(p);
    p.vs = sh_vol_v;
    p.fs = sh_const_f;
    p.vol_input = 1;
    p.color_off = 1;
    p.depth_test = 1;
    p.depth_op = SDL_GPU_COMPAREOP_GREATER;
    p.stencil = 1;
    p.st_op = SDL_GPU_COMPAREOP_ALWAYS;
    p.st_pass = SDL_GPU_STENCILOP_INVERT;
    p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
    p.st_wmask = 2;
    pl_vol = pipeline(&p);
    /* where bit 1 is set: bits 1 and 2 become the reference's (4: inside a shadow, 0: not) */
    SDL_zero(p);
    p.vs = sh_rect_v;
    p.fs = sh_const_f;
    p.color_off = 1;
    p.stencil = 1;
    p.st_op = SDL_GPU_COMPAREOP_NOT_EQUAL;
    p.st_pass = SDL_GPU_STENCILOP_REPLACE;
    p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
    p.st_cmask = 2;
    p.st_wmask = 6;
    pl_resolve = pipeline(&p);
    /* where bits 0 and 2 are set: the color times the scale */
    SDL_zero(p);
    p.vs = sh_rect_v;
    p.fs = sh_const_f;
    p.blend = 1;
    p.src = SDL_GPU_BLENDFACTOR_ZERO;
    p.dst = SDL_GPU_BLENDFACTOR_SRC_COLOR;
    p.stencil = 1;
    p.st_op = SDL_GPU_COMPAREOP_EQUAL;
    p.st_pass = SDL_GPU_STENCILOP_KEEP;
    p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
    p.st_cmask = 5;
    p.st_wmask = 0;
    pl_shadow = pipeline(&p);
    if (!drv_test && (!pl_bg || !pl_vol || !pl_resolve || !pl_shadow))
        return -1;
    /* Ambient occlusion: the depth buffer must be one a shader can read, and there must be a
     * target of one channel. A device without them draws as with the setting off. */
    ds_sampled = SDL_GPUTextureSupportsFormat(gpu, ds_format, SDL_GPU_TEXTURETYPE_2D,
                                              SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    ao_can = ds_sampled &&
             SDL_GPUTextureSupportsFormat(gpu, SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTURETYPE_2D,
                                          SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    /* ray tracing's two passes over the picture: the copy into the second color target, and the
     * traced light where bit 3 is set (they need the sampler, as the ambient occlusion does) */
    if (!smp_texel) {
        SDL_GPUSamplerCreateInfo si;
        SDL_zero(si);
        si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        smp_texel = SDL_CreateGPUSampler(gpu, &si);
    }
    sh_copy_f = shader(SH(copy_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0, 1);
    sh_rt_apply_f = shader(SH(rt_apply_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 5);
    if (sh_copy_f && sh_rt_apply_f && smp_texel) {
        SDL_zero(p);
        p.vs = sh_rect_v;
        p.fs = sh_copy_f;
        pl_copy = pipeline(&p);
        p.fs = sh_rt_apply_f;
        p.stencil = 1;
        p.st_op = SDL_GPU_COMPAREOP_EQUAL;
        p.st_pass = SDL_GPU_STENCILOP_KEEP;
        p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
        p.st_cmask = 8;
        p.st_wmask = 0;
        pl_rt_apply = pipeline(&p);
        /* A traced picture smaller than the renderer's (section 76): a pass without the depth
         * buffer as its target, which reads it, fills the traced light in over the whole picture;
         * then the picture as it was comes back where bit 3 is not set (the copy, with the
         * stencil's reference 0). */
        p.fs = sh_copy_f;
        pl_copy_flat = pipeline(&p);
        sh_rt_fill_f = shader(SH(rt_fill_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 6);
        if (sh_rt_fill_f) {
            SDL_zero(p);
            p.vs = sh_rect_v;
            p.fs = sh_rt_fill_f;
            p.no_depth = 1;
            pl_rt_fill = pipeline(&p);
        }
    }
    /* motion vectors (section 117): the depth buffer read, and a target of floats */
    mo_can = ds_sampled && SDL_GPUTextureSupportsFormat(gpu, MO_FORMAT, SDL_GPU_TEXTURETYPE_2D,
                                                        SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER) &&
             SDL_GPUTextureSupportsFormat(gpu, MO_DEPTH_FORMAT, SDL_GPU_TEXTURETYPE_2D,
                                          SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (mo_can) {
        sh_mo_v = shader(SH(motion_vert), SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 0);
        sh_mo_f = shader(SH(motion_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 1);
        if (sh_mo_v && sh_mo_f) {
            SDL_zero(p);
            p.vs = sh_mo_v;
            p.fs = sh_mo_f;
            p.motion_input = 1;
            p.no_depth = 1;
            p.motion_target = 1;
            pl_motion[0] = pipeline(&p);
            p.motion_target = 0;
            pl_motion[1] = pipeline(&p);
            p.motion_target = 2;        /* section 152 */
            pl_ahead = pipeline(&p);
        }
        if (!pl_motion[0] || !pl_motion[1]) {
            SDL_Log("gpu_render: no motion vectors on this device: %s", SDL_GetError());
            mo_can = 0;
        }
    }
    /* section 119: the picture brought to the shown size (a sampler between the texels, a pass with no depth) */
    {
        SDL_GPUSamplerCreateInfo li;
        SDL_zero(li);
        li.min_filter = li.mag_filter = SDL_GPU_FILTER_LINEAR;
        li.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        li.address_mode_u = li.address_mode_v = li.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        smp_linear = SDL_CreateGPUSampler(gpu, &li);
        sh_up_f = shader(SH(upscale_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 1);
        if (sh_up_f && smp_linear) {
            SDL_zero(p);
            p.vs = sh_rect_v;
            p.fs = sh_up_f;
            p.no_depth = 1;
            pl_up = pipeline(&p);
        }
        up_can = pl_up != NULL;
        if (!up_can)
            SDL_Log("gpu_render: no picture drawn smaller than shown on this device: %s", SDL_GetError());
    }
    /* the ambient occlusion's own are made when it is asked for (ao_make, section 190) */
    if (ao_want && ao_can)
        ao_make();
    if (drv_test) {
        /* what a run makes later: the ambient occlusion's, the scene's own (an opaque draw, a blended one,
         * a layer's first pass) and the HDR pass */
        if (ao_can && !pl_ao)
            ao_make();
        SDL_zero(p);
        p.vs = sh_scene_v;
        p.fs = sh_scene_f;
        p.scene_input = 1;
        p.depth_test = 1;
        p.depth_op = SDL_GPU_COMPAREOP_GREATER;
        p.depth_write = 1;
        p.stencil = 1;
        p.st_op = SDL_GPU_COMPAREOP_ALWAYS;
        p.st_pass = SDL_GPU_STENCILOP_REPLACE;
        p.st_depth_fail = SDL_GPU_STENCILOP_KEEP;
        p.st_wmask = 9;
        (void)pipeline(&p);
        p.stencil = 0;
        p.st_wmask = 0;
        p.depth_write = 0;
        p.blend = 1;
        p.src = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        p.dst = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        (void)pipeline(&p);
        p.blend = 0;
        p.depth_op = SDL_GPU_COMPAREOP_LESS;
        p.depth_write = 1;
        p.color_off = 1;
        (void)pipeline(&p);
        SDL_GPUShader *sh_test_hdr = shader(SH(hdr_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 1);
        SDL_zero(p);
        p.vs = sh_rect_v;
        p.fs = sh_test_hdr;
        p.no_depth = 1;
        (void)pipeline(&p);
        SDL_Log("driver test: done: %d shaders and %d pipelines handed to the driver; it crashed on %d, refused %d; "
                "%d pipelines not tried for a shader that was not made",
                drv_shaders, drv_pipelines, drv_crashed, drv_refused, drv_skipped);
        if (drv_crashed)
            SDL_Log("driver test: the driver crashed on: %s", drv_list);
        else
            SDL_Log("driver test: the driver took everything it was handed");
        drv_done();
        return -1;
    }
    SDL_GPUBufferCreateInfo bi;
    SDL_zero(bi);
    bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    bi.size = ARENA_BYTES;
    b_tex = SDL_CreateGPUBuffer(gpu, &bi);
    if (!b_tex)
        return -1;
    /* the scene's shader reads four target pictures (section 78): this one stands where there is none */
    SDL_GPUTextureCreateInfo ni;
    SDL_zero(ni);
    ni.type = SDL_GPU_TEXTURETYPE_2D;
    ni.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ni.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ni.width = ni.height = 1;
    ni.layer_count_or_depth = 1;
    ni.num_levels = 1;
    t_none = SDL_CreateGPUTexture(gpu, &ni);
    if (!t_none || !smp_texel)
        return -1;
    passes_follow();
    return 0;
}

static int buffer_room(SDL_GPUBuffer **b, Uint32 *size, Uint32 need, SDL_GPUBufferUsageFlags usage)
{
    if (need <= *size && *b)
        return 0;
    Uint32 s = *size ? *size : 65536;
    while (s < need)
        s *= 2;
    if (*b)
        SDL_ReleaseGPUBuffer(gpu, *b);
    SDL_GPUBufferCreateInfo bi;
    SDL_zero(bi);
    bi.usage = usage;
    bi.size = s;
    *b = SDL_CreateGPUBuffer(gpu, &bi);
    *size = *b ? s : 0;
    return *b ? 0 : -1;
}

/* ao: the depth buffer is one a shader can read, and the occlusion's two targets are there. rt: 0,
 * or the traced picture's divisor: the second color target and the traced pictures' textures
 * (w / rt x h / rt, rounded up) are there, and past 1 the depth buffer is one a shader can read */
/* section 119: the shown size's picture and the 2D layer's depth buffer. 0, or -1 */
static int out_targets(Uint32 w, Uint32 h, int dl)
{
    if (t_out && t_ods && w == t_ow && h == t_oh && dl == t_dlo_made)
        return 0;
    if (t_dlo_made || t_dl_made)
        us_forget();          /* (its views of the images that go now) */
    if (t_dlss)
        SDL_ReleaseGPUTexture(gpu, t_dlss);
    t_dlss = NULL;
    dl_slot[DL_OUT] = -1;
    if (t_out)
        SDL_ReleaseGPUTexture(gpu, t_out);
    if (t_ods)
        SDL_ReleaseGPUTexture(gpu, t_ods);
    SDL_GPUTextureCreateInfo ti;
    SDL_zero(ti);
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = col_format;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    t_out = SDL_CreateGPUTexture(gpu, &ti);
    ti.format = ds_format;
    ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    t_ods = SDL_CreateGPUTexture(gpu, &ti);
    if (dl) {
        /* section 121: the upscaler's own picture, which it writes and the renderer only samples (a texture
         * whose image the game writes is never a pass's target: vkshare.h) */
        ti.format = col_format;         /* (section 184: a float one for a float picture, folded) */
        ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
        t_dlss = us_texture(gpu, &ti, &dl_slot[DL_OUT]);
    }
    t_dlo_made = dl;
    t_ow = w;
    t_oh = h;
    return t_out && t_ods && (!dl || t_dlss) ? 0 : -1;
}

/* gpu_render.h (section 121) */
void gpu_render_dlss(const char *models, const char *data, int level)
{
    static const float ratio[3] = { 0.5f, 0.58f, 2.0f / 3.0f };
    dl_level = level < 0 ? 0 : level > 2 ? 2 : level;
    dl_ratio = ratio[dl_level];
    dl_want = models && models[0];
    SDL_strlcpy(dl_models, models ? models : "", sizeof dl_models);
    SDL_strlcpy(dl_data, data ? data : "", sizeof dl_data);
}

void gpu_render_upscaler_kind(int kind)
{
    dl_kind = kind == 1;
}

const char *gpu_render_upscaler_name(void)
{
    static char name[128];
    if (us_kind)
        SDL_snprintf(name, sizeof name, "AMD's %s", fsr_which()[0] ? fsr_which() : "FSR");
    else
        SDL_snprintf(name, sizeof name, "NVIDIA's DLSS Super Resolution");
    return name;
}

void gpu_render_dlss_span(int on)
{
    up_span_on = on;
}

unsigned gpu_render_dlss_spans(void)
{
    return stat_up_span;
}

void gpu_render_dlss_mv(float times)
{
    dl_mv_test = times;
}

void gpu_render_dlss_stats(unsigned *frames, unsigned *plain, unsigned *made)
{
    unsigned n;
    if (us_kind)
        fsr_counts(&n, made);
    else
        dlss_counts(&n, made);
    *frames = stat_dl_frames;
    *plain = stat_dl_plain;
}

void gpu_render_dlss_chip(double *mean, double *most, unsigned *frames)
{
    if (us_kind)
        fsr_chip_ms(mean, most, frames);
    else
        dlss_chip_ms(mean, most, frames);
}

void gpu_render_upscale(int on, float ratio)
{
    up_want = on != 0;
    up_ratio = ratio < 0.25f ? 0.25f : ratio > 1.0f ? 1.0f : ratio;
}

/* gpu_render.h: the draw size in use, as a share of the shown one (the upscaler may have set it) */
float gpu_render_upscale_ratio(void)
{
    return up_want ? up_ratio : 1.0f;
}

void gpu_render_upscale_stats(unsigned *frames, Uint64 *over, Uint64 *under)
{
    *frames = stat_up_frames;
    *over = stat_over;
    *under = stat_under;
}

static int targets(Uint32 w, Uint32 h, int ao, int rt, int mo, int dl, int ah, int px)
{
    if (t_color && w == t_w && h == t_h && ao == t_ao_made && rt == t_rt_made && mo == t_mo_made && dl == t_dl_made && !t_remake &&
        ah == t_ahead_made && px == t_peel_made &&
        (!rt || t_shared_made == rt_on_share))
        return 0;
    t_remake = 0;
    if (t_dl_made || t_dlo_made)
        us_forget();          /* (section 121: its views of the images that go now) */
    dl_slot[DL_ENC] = dl_slot[DL_COLOR] = dl_slot[DL_COLOR2] = dl_slot[DL_MOTION] = dl_slot[DL_DEPTH] = -1;
    /* section 121: with the upscaler, a picture it reads is a texture whose image is known */
#define DL_TEXTURE(which) (dl ? us_texture(gpu, &ti, &dl_slot[which]) : SDL_CreateGPUTexture(gpu, &ti))
    if (t_motion)
        SDL_ReleaseGPUTexture(gpu, t_motion);
    if (t_mdepth)
        SDL_ReleaseGPUTexture(gpu, t_mdepth);
    t_motion = t_mdepth = NULL;
    t_slot[0] = t_slot[1] = t_slot[2] = -1;     /* (the old textures' slots empty when SDL destroys their images) */
    SDL_GPUTexture **more[] = { &t_color2, &t_light, &t_refl, &t_reach };
    for (int i = 0; i < 4; i++) {
        if (*more[i])
            SDL_ReleaseGPUTexture(gpu, *more[i]);
        *more[i] = NULL;
    }
    t_final = NULL;
    if (t_ahead)
        SDL_ReleaseGPUTexture(gpu, t_ahead);
    t_ahead = NULL;
    rt_traced_ok = 0;           /* (the traced pictures go with their textures) */
    if (t_color)
        SDL_ReleaseGPUTexture(gpu, t_color);
    if (t_ds)
        SDL_ReleaseGPUTexture(gpu, t_ds);
    if (t_ao)
        SDL_ReleaseGPUTexture(gpu, t_ao);
    if (t_ao_smooth)
        SDL_ReleaseGPUTexture(gpu, t_ao_smooth);
    t_ao = t_ao_smooth = NULL;
    SDL_GPUTextureCreateInfo ti;
    SDL_zero(ti);
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = col_format;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    t_color = DL_TEXTURE(DL_COLOR);
    if (t_enc)
        SDL_ReleaseGPUTexture(gpu, t_enc);
    /* section 184: the picture folded for an upscaler (upscale.frag), which takes it in the scene's place */
    t_enc = dl && col_bright != 0.0f ? us_texture(gpu, &ti, &dl_slot[DL_ENC]) : NULL;
    ti.format = ds_format;
    ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | (ao || rt > 1 || mo || ah || px ? SDL_GPU_TEXTUREUSAGE_SAMPLER : 0);
    t_ds = SDL_CreateGPUTexture(gpu, &ti);
    for (int i = 0; i < 2; i++) {       /* section 166 */
        if (t_peel[i])
            SDL_ReleaseGPUTexture(gpu, t_peel[i]);
        t_peel[i] = px ? SDL_CreateGPUTexture(gpu, &ti) : NULL;
    }
    t_peel_made = px && t_peel[0] && t_peel[1];
    if (mo) {           /* section 117: the vectors as numbers, or as a picture for a test */
        ti.format = mo >= 2 ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : MO_FORMAT;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        t_motion = mo == 1 ? DL_TEXTURE(DL_MOTION) : SDL_CreateGPUTexture(gpu, &ti);
        if (mo == 1) {
            ti.format = MO_DEPTH_FORMAT;
            t_mdepth = DL_TEXTURE(DL_DEPTH);
        }
    }
    if (ah) {           /* section 152 */
        ti.format = MO_FORMAT;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        t_ahead = SDL_CreateGPUTexture(gpu, &ti);
    }
    t_ahead_made = ah;
    if (ao) {
        ti.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        t_ao = SDL_CreateGPUTexture(gpu, &ti);
        t_ao_smooth = SDL_CreateGPUTexture(gpu, &ti);
    }
    if (rt) {
        ti.format = col_format;         /* (section 184: the traced light times the color may be over white) */
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        t_color2 = DL_TEXTURE(DL_COLOR2);
        /* (what a mirror shows is the tracer's own bytes whatever the scene's format: section 184, a float
         * image there had the tracer copy 4 bytes a pixel into 8, past the end of its buffer) */
        ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = (w + (Uint32)rt - 1) / (Uint32)rt;
        ti.height = (h + (Uint32)rt - 1) / (Uint32)rt;
        /* the traced pictures: with the tracer on this device, textures whose images it writes itself
         * (vkshare.h; a slot that could not be had leaves a texture of SDL's alone) */
        t_refl = rt_on_share ? us_texture(gpu, &ti, &t_slot[1]) : SDL_CreateGPUTexture(gpu, &ti);
        ti.format = SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
        t_light = rt_on_share ? us_texture(gpu, &ti, &t_slot[0]) : SDL_CreateGPUTexture(gpu, &ti);
        if (rt > 1 || ah) {     /* section 156: two floats, and for a picture between two frames at every size */
            ti.format = SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
            t_reach = rt_on_share ? us_texture(gpu, &ti, &t_slot[2]) : SDL_CreateGPUTexture(gpu, &ti);
        }
    }
#undef DL_TEXTURE
    t_shared_made = rt_on_share;
    t_dl_made = dl;
    t_w = w;
    t_h = h;
    t_ao_made = ao;
    t_rt_made = rt;
    t_mo_made = mo;
    return t_color && t_ds && (!ao || (t_ao && t_ao_smooth)) && (!rt || (t_color2 && t_light && t_refl)) && (!rt || !(rt > 1 || ah) || t_reach) &&
           (!mo || t_motion) && (mo != 1 || t_mdepth) ? 0 : -1;
}

/* gpu_render.h (a test's): the tracer on a device of its own even where the renderer's could be had */
static int rt_own_test;
void gpu_render_rt_own_device(int on)
{
    rt_own_test = on != 0;
}

void gpu_render_raytracing(const rt_backend *backend, int quality)
{
    rt_level = quality < 0 ? 0 : quality > 2 ? 2 : quality;
    if (backend == rt_want)
        return;
    rt_want = backend;
    rt_failed = 0;
    /* (section 116: a tracer that keeps meshes gets the strip records alone; any other the triangles too) */
    view_host_rt(!backend ? 0 : backend->keeps && rt_keep_on() ? 2 : 1);
    view_host_rt_mirror(0);     /* traced water: on again with the first frame the new one traces */
    passes_follow();
}

void gpu_render_passes(int on)
{
    pass_want = on;
    passes_follow();
}

void gpu_render_pass_stats(unsigned *passes, unsigned *stale)
{
    *passes = stat_passes;
    *stale = stat_pass_stale;
}

double gpu_render_rt_last_ms(void)
{
    return stat_rt_last_ms;
}

void gpu_render_rt_stats(unsigned *frames, double *ms, double *first_ms)
{
    *frames = stat_rt_frames;
    *ms = stat_rt_frames ? stat_rt_ms / stat_rt_frames : 0;
    *first_ms = stat_rt_first_ms;
}

void gpu_render_rt_times(char *buf, size_t n)
{
    buf[0] = 0;
    if (!stat_rt_frames)
        return;
    double call = stat_rt_call_ms / stat_rt_frames, all = stat_rt_ms / stat_rt_frames;
    char t[480] = "";
    if (rt_timed && rt_timed->times)
        rt_timed->times(t, sizeof t);
    if (stat_share_frames) {    /* section 114: the tracer on the renderer's device */
        unsigned moved, gone;
        vkshare_counts(&moved, &gone);
        SDL_snprintf(buf, n, "%.2f ms of a frame's %.2f in the tracer's call, the rest on the graphics chip after it%s%s; %u "
                     "frames' results went straight into the renderer's textures (SDL moved one to a new image %u times, one "
                     "lost its image %u times)", call, all, t[0] ? "; " : "", t, stat_share_frames, moved, stat_share_lost);
        return;
    }
    SDL_snprintf(buf, n, "%.2f ms of a frame's %.2f in the tracer's call, %.2f copying its results for the renderer%s%s",
                 call, all, all - call, t[0] ? "; " : "", t);
}

/* Section 193: the renderer's Vulkan device looked at once, the first time the ray tracing or an
 * upscaler is to start (vkshare.h's check: commands of our own on SDL's queue). Not at the renderer's
 * start: an old driver (AMD's 2.0.20 of 2018, issue 9) showed no picture in a window made fullscreen
 * once the check had run, and with neither of the two on nothing uses its answer. */
static void share_look(const char *who)
{
    if (share_tried || shader_dxil)
        return;
    share_tried = 1;
    char why[200];
    share_ok = vkshare_open(gpu, &share, why, sizeof why);
    if (share_ok)
        SDL_Log("gpu_render: this device can be the ray tracing's too: the pass-through found it and a write of our own "
                "reached a texture of SDL's (%s; looked at for %s)",
                share.rays ? "made with ray queries" : "this graphics chip has no ray queries", who);
    else
        SDL_Log("gpu_render: the ray tracing gets a device of its own (%s; looked at for %s)", why, who);
}

/* the ray tracing's device follows the wish: started on the renderer's GPU, stopped when it is no
 * longer wanted. Started, it first waits for the whole texel arena (asked for here). */
static void rt_follow(void)
{
    if (rt_run && rt_run != rt_want) {
        rt_run->stop();
        rt_run = NULL;
    }
    if (!rt_want || rt_run || rt_failed)
        return;
    const char *name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(gpu), SDL_PROP_GPU_DEVICE_NAME_STRING, NULL);
    int can = pl_copy && pl_rt_apply &&
              SDL_GPUTextureSupportsFormat(gpu, ds_format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
    /* on this device where it can be had (section 114); else, or should that fail, on one of the tracer's own */
    rt_on_share = 0;
    /* (section 177: a Direct3D 12 device has the same place: its device and queue as dxshare.h saw them,
     * and the DirectX tracer asks the device itself whether it traces) */
    vkshare_dev dxs;
    SDL_zero(dxs);
    dxs.device = dx_dev;
    dxs.queue = dx_queue;
    dxs.rays = 1;
    if (can && !rt_own_test && rt_want->start_on && rt_want->trace_into)
        share_look("the ray tracing");
    const vkshare_dev *on =shader_dxil ? (dx_ok ? &dxs : NULL) : share_ok && share.rays ? &share : NULL;
    if (rt_own_test)
        on = NULL;
    if (can && on && rt_want->start_on && rt_want->trace_into) {
        if (rt_want->start_on(on) == 0)
            rt_on_share = 1;
        else
            SDL_Log("gpu_render: ray tracing (%s) did not start on the renderer's device (%s); on one of its own, then",
                    rt_want->name, SDL_GetError());
    }
    if (!can || (!rt_on_share && rt_want->start(name))) {
        SDL_Log("gpu_render: no ray tracing (%s): %s", rt_want->name, SDL_GetError());
        rt_failed = 1;
        return;
    }
    SDL_Log("gpu_render: ray tracing (%s) started%s; the picture is drawn on %s", rt_want->name,
            rt_on_share ? " on the renderer's own device (its light stays on the graphics chip)" : "", name ? name : "the GPU");
    rt_run = rt_want;
    rt_whole = 0;
    rt_first = 1;
    rt_traced_ok = 0;
    SDL_LockMutex(lock);
    up_all = 1;
    SDL_UnlockMutex(lock);
}

void gpu_render_occlusion(int on)
{
    ao_want = on;
}

/* gpu_render.h (section 144, a test's): the 3D scene of every picture drawn where it stood between the
 * frame before (0) and this frame (1, the default: nothing is done). Each vertex of a model's strips
 * that has a place in the frame before (view_gpu_frame.mv) is put on the line between the two places
 * as they lie before the eye (x w, y w and w are linear there), so a triangle keeps its perspective.
 * A frame that is a cut by the upscalers' rule, or has no frame before it, is drawn as it is. Only the
 * picture's own passes get the places: the vectors' pass, the ray tracing and the shadow volumes do
 * not, so this is to be looked at with those off. */
static float tween_t = 1.0f;
/* section 145: a frame drawn twice, halfway and then as it is. tw_hold: the packet whose second draw is
 * due (pk_reading stays its, so no frame is copied into it); tween_use: this draw's t; tween_did: this
 * draw moved the scene; tween_kind: what the last call of gpu_render_frame drew */
static int tw_pace, tw_hold = -1, tween_did, tween_kind;
static float tween_use = 1.0f;
/* Section 147: where between the two frames the picture drawn before this one had this frame's scene (0:
 * that picture was the frame before's own). A frame's second draw is not its first picture: what an
 * upscaler gathered last is the halfway picture, so the vectors point back to the halfway places and
 * nothing is a cut */
static float tween_prev;
static unsigned stat_tw_mv;
/* Section 149: the pace at any screen rate. tw_step: how much of a frame of the game one refresh of the
 * screen is (1/2 at 120 Hz, 5/12 at 144, 1/4 at 240); tw_pos: where between the frame before and the frame
 * in hand the last picture had the scene (1: the frame as it is); tw_last: the same for the mv of the next
 * picture. Each call of gpu_render_frame goes on by tw_step: under 1, the frame in hand again at that
 * place; at 1, as it is; past 1, the next frame at what is over (or, while none waits, the one in hand as
 * it is). So the pictures are tw_step apart in the game's time whatever the rate. A place this near 1 is 1 */
#define TW_NEAR 0.02f
static float tw_step = 0.5f, tw_pos = 1.0f, tw_last = 1.0f;

/* ---- HDR (docs/design.md section 182): the window's finished picture into an HDR swapchain ----
 * src is the picture as an SDR window would get it (8 bits, w x h, the window's own size); target the
 * swapchain's texture of format fmt. white: the nits full white is shown at; pq: the swapchain is HDR10
 * (else scRGB). The pipeline is made for the format the first time and again when it changes. 0: it
 * could not be made (the caller shows the picture the plain way) */
static SDL_GPUShader *sh_hdr_f;
static SDL_GPUGraphicsPipeline *pl_hdr;
static SDL_GPUTextureFormat pl_hdr_fmt;

static void hdr_free(void)
{
    if (pl_hdr)
        SDL_ReleaseGPUGraphicsPipeline(gpu, pl_hdr);
    if (sh_hdr_f)
        SDL_ReleaseGPUShader(gpu, sh_hdr_f);
    pl_hdr = NULL;
    sh_hdr_f = NULL;
}

static float boost_k[4], boost_hole[4];        /* section 186, below */
static int boost_menu;
static int boost_on(void);

int gpu_render_hdr(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *src, SDL_GPUTexture *target, SDL_GPUTextureFormat fmt,
                   Uint32 w, Uint32 h, float white, int pq, float peak)
{
    if (!gpu || !sh_rect_v || !smp_texel || !src || !target)
        return 0;
    if (!sh_hdr_f)
        sh_hdr_f = shader(SH(hdr_frag), SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1, 1);
    if (!sh_hdr_f)
        return 0;
    if (!pl_hdr || pl_hdr_fmt != fmt) {
        if (pl_hdr)
            SDL_ReleaseGPUGraphicsPipeline(gpu, pl_hdr);
        SDL_GPUGraphicsPipelineCreateInfo ci;
        SDL_GPUColorTargetDescription ct;
        SDL_zero(ci);
        SDL_zero(ct);
        ct.format = fmt;
        ci.vertex_shader = sh_rect_v;
        ci.fragment_shader = sh_hdr_f;
        ci.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        ci.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        ci.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        ci.target_info.color_target_descriptions = &ct;
        ci.target_info.num_color_targets = 1;
        pipeline_say(ci.vertex_shader, ci.fragment_shader, __LINE__);
        pl_hdr = SDL_CreateGPUGraphicsPipeline(gpu, &ci);
        pl_hdr_fmt = fmt;
        if (!pl_hdr)
            return 0;
    }
    SDL_GPUColorTargetInfo t;
    SDL_zero(t);
    t.texture = target;
    t.load_op = SDL_GPU_LOADOP_DONT_CARE;
    t.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &t, 1, NULL);
    if (!rp)
        return 0;
    float vu[8] = { 0, 0, (float)w, (float)h, (float)w, (float)h, 0, 0 }, fu[12] = { white, pq ? 1.0f : 0.0f, peak, boost_on() ? 1.0f : 0.0f, boost_hole[0], boost_hole[1], boost_hole[2],
                                                                               boost_hole[3], boost_menu ? boost_k[3] : 0.0f, 0, 0, 0 };
    SDL_GPUTextureSamplerBinding b = { src, smp_texel };
    SDL_BindGPUGraphicsPipeline(rp, pl_hdr);
    SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
    SDL_PushGPUFragmentUniformData(cmd, 0, fu, sizeof fu);
    fs_bind(rp, &b, 1);
    SDL_DrawGPUPrimitives(rp, 6, 1, 0, 0);
    SDL_EndGPURenderPass(rp);
    return 1;
}

void gpu_render_tween_step(float step)
{
    tw_step = step < 0.05f ? 0.05f : step > 4.0f ? 4.0f : step;     /* (over 1: section 181) */
}

int gpu_render_tween_ready(void)
{
    if (!lock)
        return 0;
    SDL_LockMutex(lock);
    int r = pk_nwait > 0 || (tw_hold >= 0 && tw_pos + tw_step <= 1.0f + TW_NEAR);
    SDL_UnlockMutex(lock);
    return r;
}

float gpu_render_tween_at(void)
{
    return tween_kind ? tween_use : 1.0f;
}
static unsigned stat_tw_half, stat_tw_full, stat_tw_whole;
static unsigned stat_tw_frames, stat_tw_cut;
static Uint64 stat_tw_moved, stat_tw_verts, stat_tw_scroll, stat_tw_fade;    /* (the last two: section 153) */

void gpu_render_tween(float t)
{
    tween_t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    view_host_tween(tween_t < 1.0f || tw_pace);
}

/* gpu_render.h (section 145) */
void gpu_render_tween_pace(int on)
{
    tw_pace = on != 0;
    view_host_tween(tween_t < 1.0f || tw_pace);
    view_host_motion(mo_want != 0 || tw_pace);     /* section 148: it needs the places of the frame before */
}

int gpu_render_tween_last(void)
{
    return tween_kind;
}

void gpu_render_tween_pace_stats(unsigned *half, unsigned *full, unsigned *whole, unsigned *mv)
{
    if (mv)
        *mv = stat_tw_mv;
    *half = stat_tw_half;
    *full = stat_tw_full;
    *whole = stat_tw_whole;
}

/* Section 151: the shadows and the 2D layer between two frames as well. tween_vol_on, tween_flat_on: a
 * test's switches (--tween-shadows 0, --tween-2d 0: as before, they move with the game's frames) */
static int tween_vol_on = 1, tween_flat_on = 1, tween_fade_on = 1;   /* (the last: section 153, --tween-fade 0) */
static Uint64 stat_tv_pics, stat_tv_vols, stat_tv_found, stat_tf_pics, stat_tf_seen, stat_tf_found, stat_tf_moved;

void gpu_render_tween_parts(int shadows, int layer)
{
    tween_vol_on = shadows != 0;
    tween_flat_on = layer != 0;
}

void gpu_render_tween_parts_stats(Uint64 *vol_pics, Uint64 *vols, Uint64 *vols_found, Uint64 *flat_pics, Uint64 *seen,
                                  Uint64 *found, Uint64 *moved)
{
    *vol_pics = stat_tv_pics;
    *vols = stat_tv_vols;
    *vols_found = stat_tv_found;
    *flat_pics = stat_tf_pics;
    *seen = stat_tf_seen;
    *found = stat_tf_found;
    *moved = stat_tf_moved;
}

/* gpu_render.h (section 152) */
int gpu_render_tween_rays(void)
{
    return pl_ahead != NULL;
}

void gpu_render_tween_rays_test(int on)
{
    tween_rays_on = on != 0;
}

void gpu_render_tween_rays_stats(Uint64 *again, Uint64 *ahead)
{
    *again = stat_rt_again;
    *ahead = stat_ahead;
}

/* gpu_render.h (section 156) */
void gpu_render_tween_mirror_test(int on)
{
    tween_mirror_on = on != 0;
}

Uint64 gpu_render_tween_mirror_stats(void)
{
    return stat_mirror_cam;
}

/* gpu_render.h (section 153) */
Uint64 gpu_render_tween_scroll_stats(void)
{
    return stat_tw_scroll;
}

Uint64 gpu_render_tween_fade_stats(void)
{
    return stat_tw_fade;
}

void gpu_render_tween_fade_test(int on)
{
    tween_fade_on = on != 0;
}

/* a color between two, byte by byte */
static Uint32 tween_col(Uint32 was, Uint32 now, float t)
{
    if (was == now)
        return now;
    Uint32 o = 0;
    for (int s = 0; s < 32; s += 8) {
        float a = (float)(was >> s & 255), b = (float)(now >> s & 255);
        o |= (Uint32)(a + (b - a) * t + 0.5f) << s;
    }
    return o;
}

/* the 2D layer's triangles that the frame before had elsewhere or otherwise: between the two (in v, the
 * renderer's own copy of the frame's vertices) */
static void tween_flat(const view_gpu_frame *f, view_gpu_vertex *v, float t)
{
    stat_tf_pics++;
    stat_tf_seen += f->flat_seen;
    stat_tf_found += f->flat_found;
    for (Uint32 i = 0; i < f->nflat; i++) {
        const view_gpu_flat *w = &f->flat[i];
        if (w->at + 3 > f->nv)
            continue;
        view_gpu_vertex *p = v + w->at;
        for (int k = 0; k < 3; k++) {
            float u = w->u[k] + (p[k].u - w->u[k]) * t, tv = w->v[k] + (p[k].v - w->v[k]) * t;
            if (!p[k].lit && p[k].l[1] == 1.0f) {       /* a sprite's corner: the span it holds its texels to goes along */
                p[k].n[0] += u - p[k].u;
                p[k].n[2] += u - p[k].u;
                p[k].n[1] += tv - p[k].v;
                p[k].l[0] += tv - p[k].v;
            }
            p[k].x = w->x[k] + (p[k].x - w->x[k]) * t;
            p[k].y = w->y[k] + (p[k].y - w->y[k]) * t;
            p[k].z = w->z[k] + (p[k].z - w->z[k]) * t;
            p[k].u = u;
            p[k].v = tv;
            p[k].col = tween_col(w->col[k], p[k].col, t);
            p[k].ofs = tween_col(w->ofs[k], p[k].ofs, t);
        }
        stat_tf_moved++;
    }
}

/* the volumes' corners between their two places (out: nvol_xyz corners, the frame's own to begin with) */
static void tween_vol(const view_gpu_frame *f, float *out, float t)
{
    stat_tv_pics++;
    stat_tv_vols += f->nvols;
    stat_tv_found += f->vol_found;
    for (Uint32 i = 0; i < f->nvol_xyz; i++) {
        const float *q = &f->vol_mv[i * 3];
        float *p = &out[i * 3];
        if (!(q[2] > 1e-30f) || !(p[2] > 1e-30f))
            continue;
        float w = 1.0f / p[2];
        float hx = q[0] + (p[0] * w - q[0]) * t, hy = q[1] + (p[1] * w - q[1]) * t, hw = q[2] + (w - q[2]) * t;
        if (!(hw > 1e-30f) || hx != hx || hy != hy)
            continue;
        p[0] = hx / hw;
        p[1] = hy / hw;
        p[2] = 1.0f / hw;
    }
}

/* where between the frame before (0) and this one (1) this draw puts the scene; 1: as it is */
static float tween_ask(const view_gpu_frame *f)
{
    float t = tween_use;
    Uint32 n = 0, far_n = 0;
    if (!f->mv || f->nmv != f->nv || t >= 1.0f)
        return 1.0f;
    if (!f->mv_jobs) {
        /* no 3D scene: section 151: a page whose 2D layer moved is drawn between the two as well; one
         * where nothing did is drawn once, as it is */
        if (!tween_flat_on || !f->nflat)
            return 1.0f;
        stat_tw_frames++;
        tween_did = 1;
        return t;
    }
    if (cut_why(f, &n, &far_n)) {
        stat_tw_cut++;
        return 1.0f;
    }
    stat_tw_frames++;
    tween_did = 1;
    return t;
}

/* Section 146: the scene between two frames is lit as it stood between them. The vertex shader lights a
 * vertex from its normal, the point it is lit at, and its strip record's light set (scene.vert), all of
 * this frame; left so, a picture drawn at the frame before's places still had this frame's light on it
 * (section 145's table). With what lit the frame before (view.h: mn, lit_was, lights_was) each of the
 * three is put between its two values, as the places are. Nothing in the shaders changes.
 * A light set is shared by many strip records, and a record's set of then is whichever that frame gave
 * it, so a set between is made for each pair (this frame's set, that frame's set) that some record has,
 * after this frame's sets, and the record is sent there. tw_pair: those pairs; tw_rec: each record's
 * pair, or -1 (not known then, or its two sets are the same floats). */
#define TW_PAIRS 256
static Uint32 tw_pair[TW_PAIRS][2], tw_npair, tw_base;
static int *tw_rec;
static size_t tw_rec_cap;
static Uint64 stat_tl_verts, stat_tl_sets, stat_tl_frames;
static int tween_light_on = 1;

void gpu_render_tween_light(int on)
{
    tween_light_on = on != 0;
}

/* the floats the sets between need after f's own nlights; 0: nothing of the lights is between */
static Uint32 tween_light_room(const view_gpu_frame *f, float t)
{
    tw_npair = 0;
    if (t >= 1.0f || !f->mn || !f->lit_was || !f->nlit || !tween_light_on)
        return 0;
    Uint32 nrec = f->nlit / VIEW_GPU_LIT_FLOATS;
    if (GROW(tw_rec, tw_rec_cap, (size_t)nrec + 1))
        return 0;
    tw_base = (f->nlights + VIEW_GPU_LIGHTSET_FLOATS - 1) / VIEW_GPU_LIGHTSET_FLOATS;
    Uint32 now_sets = (f->rt_fog_at ? f->rt_fog_at : f->nlights) / VIEW_GPU_LIGHTSET_FLOATS;
    Uint32 was_sets = f->nlights_was / VIEW_GPU_LIGHTSET_FLOATS;
    for (Uint32 r = 0; r < nrec; r++) {
        const float *rec = &f->lit[r * VIEW_GPU_LIT_FLOATS], *was = &f->lit_was[r * VIEW_GPU_WAS_FLOATS];
        tw_rec[r] = -1;
        if (was[0] == 0.0f || !(rec[8] >= 0.0f) || !(was[5] >= 0.0f))
            continue;
        Uint32 a = (Uint32)rec[8], b = (Uint32)was[5], k = 0;
        if (a >= now_sets || b >= was_sets)
            continue;
        if (!SDL_memcmp(&f->lights[a * VIEW_GPU_LIGHTSET_FLOATS], &f->lights_was[b * VIEW_GPU_LIGHTSET_FLOATS],
                        VIEW_GPU_LIGHTSET_FLOATS * sizeof(float)))
            continue;
        while (k < tw_npair && (tw_pair[k][0] != a || tw_pair[k][1] != b))
            k++;
        if (k == tw_npair) {
            if (tw_npair == TW_PAIRS)
                continue;
            tw_pair[k][0] = a;
            tw_pair[k][1] = b;
            tw_npair++;
        }
        tw_rec[r] = (int)k;
    }
    stat_tl_frames++;
    return (tw_base + tw_npair) * VIEW_GPU_LIGHTSET_FLOATS - f->nlights;
}

static void tween_set(float *o, const float *now, const float *was, float t)
{
    const float *pick = t < 0.5f ? was : now;
    for (int i = 0; i < 3; i++)
        o[i] = was[i] + (now[i] - was[i]) * t;
    o[3] = pick[3];
    for (int k = 0; k < 15; k++) {
        const float *n = now + 4 + k * 16, *w = was + 4 + k * 16;
        float *d = o + 4 + k * 16;
        Uint32 fn = (Uint32)n[3], fw = (Uint32)w[3];
        float cn = 1.0f, cw = 1.0f;
        if (fn != fw && ((fn ^ fw) & 1u) && !(fn & fw & 1u)) {
            /* a light that came on or went off between the two: its own numbers, its color from or to nothing */
            if (fn & 1u) {
                w = n;
                cw = 0.0f;
            } else {
                n = w;
                cn = 0.0f;
            }
        } else if (fn != fw || n[14] != w[14] || n[15] != w[15]) {
            SDL_memcpy(d, pick + 4 + k * 16, 16 * sizeof(float));      /* another kind of light: no place between */
            continue;
        }
        for (int i = 0; i < 16; i++)
            d[i] = w[i] + (n[i] - w[i]) * t;
        for (int i = 0; i < 3; i++)
            d[i] = w[i] * cw + (n[i] * cn - w[i] * cw) * t;
        d[3] = n[3];
        d[14] = n[14];
        d[15] = n[15];
        /* its direction keeps its length (two directions' middle is shorter) */
        float len = SDL_sqrtf(d[4] * d[4] + d[5] * d[5] + d[6] * d[6]);
        float ln = SDL_sqrtf(n[4] * n[4] + n[5] * n[5] + n[6] * n[6]), lw = SDL_sqrtf(w[4] * w[4] + w[5] * w[5] + w[6] * w[6]);
        if (len > 1e-12f) {
            float s = (lw + (ln - lw) * t) / len;
            d[4] *= s;
            d[5] *= s;
            d[6] *= s;
        }
    }
}

/* v, lit, lights: the frame's as they are sent (lights has tween_light_room's room after f's own) */
static void tween_light(const view_gpu_frame *f, view_gpu_vertex *v, float *lit, float *lights, float t)
{
    if (t >= 1.0f || !f->mn || !f->lit_was || !f->nlit)
        return;
    Uint32 nrec = f->nlit / VIEW_GPU_LIT_FLOATS;
    for (Uint32 i = f->nlights; i < tw_base * VIEW_GPU_LIGHTSET_FLOATS; i++)
        lights[i] = 0.0f;
    for (Uint32 k = 0; k < tw_npair; k++)
        tween_set(&lights[(tw_base + k) * VIEW_GPU_LIGHTSET_FLOATS], &f->lights[tw_pair[k][0] * VIEW_GPU_LIGHTSET_FLOATS],
                  &f->lights_was[tw_pair[k][1] * VIEW_GPU_LIGHTSET_FLOATS], t);
    stat_tl_sets += tw_npair;
    for (Uint32 r = 0; r < nrec; r++)
        if (tw_rec[r] >= 0)
            lit[r * VIEW_GPU_LIT_FLOATS + 8] = (float)(tw_base + (Uint32)tw_rec[r]);
    for (Uint32 d = 0; d < f->ndraws; d++) {
        if (!f->draws[d].strip)
            continue;
        Uint32 first = f->draws[d].first, end = first + f->draws[d].count;
        if (end > f->nv)
            end = f->nv;
        for (Uint32 i = first; i < end; i++) {
            if (!v[i].lit || v[i].lit > nrec)
                continue;
            const float *was = &f->lit_was[(v[i].lit - 1) * VIEW_GPU_WAS_FLOATS], *q = &f->mv[i * 3], *pn = &f->mn[i * 3];
            if (was[0] == 0.0f || was[1] == 0.0f || was[3] == 0.0f)
                continue;
            /* the point it was lit at, from where it was on the screen (view.h, lit_was) */
            float pl[3] = { (q[0] - was[2] * q[2]) / was[1], (q[1] - was[4] * q[2]) / was[3], q[2] };
            for (int k = 0; k < 3; k++)
                v[i].l[k] = pl[k] + (v[i].l[k] - pl[k]) * t;
            if (pn[0] != 0.0f || pn[1] != 0.0f || pn[2] != 0.0f) {
                float n[3], len;
                if (was[6] != 0.0f) {   /* texture coordinates from the normal: between the two as well */
                    float pu = (pn[0] + 1.0f) * 0.5f + was[7], pv = (pn[1] + 1.0f) * 0.5f + was[8];
                    v[i].u = pu + (v[i].u - pu) * t;
                    v[i].v = pv + (v[i].v - pv) * t;
                }
                for (int k = 0; k < 3; k++)
                    n[k] = pn[k] + (v[i].n[k] - pn[k]) * t;
                len = SDL_sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (len > 1e-6f && (v[i].n[0] != 0.0f || v[i].n[1] != 0.0f || v[i].n[2] != 0.0f))
                    for (int k = 0; k < 3; k++)
                        v[i].n[k] = n[k] / len;
            }
            stat_tl_verts++;
        }
    }
}

void gpu_render_tween_light_stats(Uint64 *frames, Uint64 *sets, Uint64 *verts)
{
    *frames = stat_tl_frames;
    *sets = stat_tl_sets;
    *verts = stat_tl_verts;
}

static void tween_apply(const view_gpu_frame *f, view_gpu_vertex *v, float t)
{
    if (!f->mv || f->nmv != f->nv)
        return;
    int faces = f->face && f->nface * 3 == f->nv;
    if (t >= 1.0f && !faces)
        return;
    /* section 153: a texture the game scrolls (a waterfall) is between its two frames' too: what the
     * game added to a triangle's texture coordinates since the frame before, less the part still to come */
    if (t < 1.0f && f->scroll && f->nscroll * 3 == f->nv)
        for (Uint32 k = 0; k < f->nscroll; k++) {
            const float *s = &f->scroll[k * 2];
            if (s[0] == 0 && s[1] == 0)
                continue;
            for (Uint32 i = k * 3; i < k * 3 + 3; i++) {
                v[i].u -= (1.0f - t) * s[0];
                v[i].v -= (1.0f - t) * s[1];
            }
            stat_tw_scroll++;
        }
    for (Uint32 d = 0; d < f->ndraws; d++) {
        if (!f->draws[d].strip)
            continue;
        Uint32 first = f->draws[d].first, end = first + f->draws[d].count;
        if (end > f->nv)
            end = f->nv;
        for (Uint32 i = first; t < 1.0f && i < end; i++) {
            const float *q = &f->mv[i * 3];
            stat_tw_verts++;
            if (!(q[2] > 1e-30f) || !(v[i].z > 1e-30f))
                continue;
            float w = 1.0f / v[i].z;
            float hx = q[0] + (v[i].x * w - q[0]) * t, hy = q[1] + (v[i].y * w - q[1]) * t, hw = q[2] + (w - q[2]) * t;
            if (!(hw > 1e-30f) || hx != hx || hy != hy)
                continue;
            v[i].x = hx / hw;
            v[i].y = hy / hw;
            v[i].z = 1.0f / hw;
            stat_tw_moved++;
        }
        /* the triangles the board draws one way round only (view.h, view_gpu_frame.face): by the places
         * they are drawn at. One left out becomes a point */
        for (Uint32 i = first - first % 3; faces && i + 2 < end; i += 3) {
            int face = f->face[i / 3];
            if (!face)
                continue;
            float a = (v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) - (v[i + 2].x - v[i].x) * (v[i + 1].y - v[i].y);
            if (a * (float)face > 0)
                continue;
            v[i + 1].x = v[i + 2].x = v[i].x;
            v[i + 1].y = v[i + 2].y = v[i].y;
            v[i + 1].z = v[i + 2].z = v[i].z;
        }
    }
}

void gpu_render_tween_stats(unsigned *frames, unsigned *cuts, Uint64 *verts, Uint64 *moved)
{
    *frames = stat_tw_frames;
    *cuts = stat_tw_cut;
    *verts = stat_tw_verts;
    *moved = stat_tw_moved;
}

/* gpu_render.h (section 117) */
void gpu_render_motion(int mode)
{
    mo_want = mode < 0 ? 0 : mode > 3 ? 3 : mode;
    view_host_motion(mo_want != 0 || tw_pace);
}

/* gpu_render.h (section 118) */
void gpu_render_jitter(int mode, float x, float y)
{
    jit_fixed[0] = x;
    jit_fixed[1] = y;
    jit_mode = mode < 0 ? 0 : mode > 2 ? 2 : mode;
}

void gpu_render_jitter_last(float *x, float *y)
{
    *x = jit_last[0];
    *y = jit_last[1];
}

/* gpu_render.h (section 120) */
int gpu_render_cut_last(unsigned *cuts, unsigned *gaps)
{
    if (cuts)
        *cuts = stat_cut;
    if (gaps)
        *gaps = stat_cut_gap;
    return cut_last;
}

void gpu_render_motion_stats(unsigned *frames, Uint64 *jobs, Uint64 *found, unsigned *first)
{
    *frames = stat_mo_frames;
    *jobs = stat_mo_jobs;
    *found = stat_mo_found;
    *first = stat_mo_first;
}

typedef struct { float rect[4], screen[4]; } rect_u;

static void rect(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *rp, float x0, float y0, float x1, float y1,
                 const view_gpu_frame *f)
{
    rect_u u = { { x0, y0, x1, y1 }, { (float)f->w, (float)f->h, 0, 0 } };
    SDL_PushGPUVertexUniformData(cmd, 0, &u, sizeof u);
    SDL_DrawGPUPrimitives(rp, 6, 1, 0, 0);
}

/* ---- a scene's lists, for a frame and for a pass into a texture ---- */

typedef struct scene_fu {
    float p0[4];
    Uint32 p1[4];
    Uint32 fog[132];
    float p2[4];                /* section 186 */
} scene_fu;

/* Section 186 (HDR boost): full white's light, in whites, for the 2D layer, the stage, the fighters and the
 * menu (1 or less: as it is), and where the menu leaves the game's picture bare (hole: x0, y0, x1, y1 in the
 * window's pixels; menu 0: no menu is shown). In use only with float pictures (section 184) */
static float boost_k[4], boost_hole[4];
static int boost_menu;
void gpu_render_boost(float hud, float stage, float fighters, float menu)
{
    boost_k[0] = hud;
    boost_k[1] = stage;
    boost_k[2] = fighters;
    boost_k[3] = menu;
}

void gpu_render_boost_menu(int shown, int x0, int y0, int x1, int y1)
{
    boost_menu = shown;
    boost_hole[0] = (float)x0;
    boost_hole[1] = (float)y0;
    boost_hole[2] = (float)x1;
    boost_hole[3] = (float)y1;
}

static int boost_on(void)
{
    return col_bright != 0.0f && (boost_k[0] > 1.0f || boost_k[1] > 1.0f || boost_k[2] > 1.0f || boost_k[3] > 1.0f);
}

typedef struct scene_bufs {
    SDL_GPUBuffer *vert, *state, *vol, *lit, *lights;
    SDL_GPUTextureSamplerBinding pass[VIEW_GPU_TARGETS + 2];    /* the target pictures its states may name; section
                                                             * 166: the solid scene's depth, the layer's before */
    float scale;                        /* the target's pixels a pixel of the scene */
    int var;                            /* section 166: 1, 2: a layer's pass of the translucent list */
} scene_bufs;

static void scene_fu_set(scene_fu *fu, const view_gpu_frame *f, float scale_)
{
    SDL_zerop(fu);
    fu->p0[0] = scale_;
    fu->p0[1] = (float)f->alpha_ref;
    fu->p0[2] = f->fog_density;
    fu->p1[0] = (Uint32)f->fog_on;
    fu->p1[1] = f->fog_col;
    fu->p1[2] = f->fog_col_vert;
    fu->p1[3] = col_bright_bit;         /* section 184 (the layers' passes put their number beside it) */
    SDL_memcpy(fu->fog, f->fog_tab, sizeof f->fog_tab);
}

/* 1. the background plane */
static void scene_background(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *rp, const view_gpu_frame *f, float scale_)
{
    SDL_BindGPUGraphicsPipeline(rp, pl_bg);
    float bg[16] = { f->bg_c0[0], f->bg_c0[1], f->bg_c0[2], scale_, f->bg_ga[0], f->bg_ga[1], f->bg_ga[2], f->bg_x0,
                     f->bg_gb[0], f->bg_gb[1], f->bg_gb[2], f->bg_y0, (float)(f->fog_col >> 16 & 255),
                     (float)(f->fog_col >> 8 & 255), (float)(f->fog_col & 255), (float)f->bg_fog };
    SDL_PushGPUFragmentUniformData(cmd, 0, bg, sizeof bg);
    rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
}

/* 2. the opaque and punch-through lists (phase 0), or 4. the translucent list (phase 1) */
static void scene_lists(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *rp, const view_gpu_frame *f, int phase,
                        const scene_bufs *b, scene_fu *fu, const float vu[8], int part)
{
    /* (section 118: vu's second four are the 3D scene's shift, which a draw of the 2D layer does not take)
     * Section 119, part: 0 every draw; 1 the scene of a picture brought up afterwards: all but the 2D
     * triangles over the 3D (over_sort), and all of it shifted, the 2D that stays too (the upscaler takes
     * the shift out of everything it is given); 2 those 2D triangles alone, not shifted */
    float flat[8] = { vu[0], vu[1], vu[2], vu[3], 0, 0, 0, 0 };
    int jit_pushed = -1;
    SDL_GPUBuffer *storage[2] = { b->state, b_tex };
    SDL_GPUBuffer *vstorage[2] = { b->lit, b->lights };     /* the vertex shader's: lighting on the GPU */
    SDL_GPUBufferBinding vbind = { b->vert, 0 };
    int list_pushed = -1;
    SDL_GPUGraphicsPipeline *bound = NULL;
    for (Uint32 i = 0; i < f->ndraws; i++) {
        const view_gpu_draw *d = &f->draws[i];
        if ((d->list == 2) != phase)
            continue;
        Uint32 tris = d->count / 3, mine = part == 0 || d->strip ? (part == 2 ? 0 : tris) : part == 2 ? over_n[i] : tris - over_n[i];
        if (!mine)
            continue;
        SDL_GPUGraphicsPipeline *pl = b->var ? layer_pipeline(d, b->var) : scene_pipeline(d);
        if (!pl)
            continue;
        if (pl != bound) {
            SDL_BindGPUGraphicsPipeline(rp, pl);
            SDL_BindGPUVertexBuffers(rp, 0, &vbind, 1);
            fs_bind(rp, b->pass, VIEW_GPU_TARGETS + 2);
            SDL_BindGPUFragmentStorageBuffers(rp, 0, storage, 2);
            SDL_BindGPUVertexStorageBuffers(rp, 0, vstorage, 2);
            bound = pl;
            jit_pushed = -1;
        }
        int shifted = part == 1 || (part == 0 && d->strip != 0);
        if (shifted != jit_pushed) {
            jit_pushed = shifted;
            SDL_PushGPUVertexUniformData(cmd, 0, jit_pushed ? vu : flat, 8 * sizeof(float));
        }
        if ((int)d->list != list_pushed) {
            fu->p0[3] = (float)d->list;
            SDL_PushGPUFragmentUniformData(cmd, 0, fu, sizeof *fu);
            list_pushed = (int)d->list;
        }
        if (d->list != 2)
            SDL_SetGPUStencilReference(rp, (Uint8)((d->shadow ? 1 : 0) | (d->solid ? 8 : 0)));
        if (mine == tris) {
            SDL_DrawGPUPrimitives(rp, d->count, 1, d->first, 0);
            continue;
        }
        /* some of the draw's triangles: each run of them, in their order */
        const Uint8 *o = over_tri + d->first / 3, want = part == 2;
        for (Uint32 t = 0; t < tris;) {
            if (o[t] != want) {
                t++;
                continue;
            }
            Uint32 e = t + 1;
            while (e < tris && o[e] == want)
                e++;
            SDL_DrawGPUPrimitives(rp, (e - t) * 3, 1, d->first + t * 3, 0);
            t = e;
        }
    }
}

/* 3. the opaque list's volumes, then the shadow */
static void scene_shadows(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *rp, const view_gpu_frame *f, const scene_bufs *b,
                          const float vu[8])
{
    SDL_GPUBufferBinding volbind = { b->vol, 0 };
    float zero[4] = { 0, 0, 0, 0 };
    for (Uint32 n = 0; n < f->nvols; n++) {
        const view_gpu_volume *v = &f->vols[n];
        if (!v->count)
            continue;
        SDL_BindGPUGraphicsPipeline(rp, pl_vol);
        SDL_BindGPUVertexBuffers(rp, 0, &volbind, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, vu, 8 * sizeof(float));
        SDL_PushGPUFragmentUniformData(cmd, 0, zero, sizeof zero);
        SDL_DrawGPUPrimitives(rp, v->count, 1, v->first, 0);
        SDL_BindGPUGraphicsPipeline(rp, pl_resolve);
        SDL_SetGPUStencilReference(rp, v->kind == 1 ? 4 : 0);
        float x0 = v->x0 < 0 ? 0 : v->x0, y0 = v->y0 < 0 ? 0 : v->y0;
        float x1 = v->x1 + 1 > (float)f->w ? (float)f->w : v->x1 + 1, y1 = v->y1 + 1 > (float)f->h ? (float)f->h : v->y1 + 1;
        if (x1 > x0 && y1 > y0)
            rect(cmd, rp, x0, y0, x1, y1, f);
    }
    SDL_BindGPUGraphicsPipeline(rp, pl_shadow);
    SDL_SetGPUStencilReference(rp, 5);
    float s = (float)f->shadow_scale / 256.0f, col[4] = { s, s, s, 1 };
    SDL_PushGPUFragmentUniformData(cmd, 0, col, sizeof col);
    rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
}

/* ---- passes into textures (section 78) ---- */

/* Traced water (docs/design.md section 81; through DirectX 12 too since section 101): with ray
 * tracing, the scene mirrored by rays on the polygons the game gives its reflection pass's
 * picture to. 1: in that picture's
 * place, and the pass is not drawn at all (view_host_rt_mirror); 2: over that picture, by the
 * angle's share, and the pass is drawn here as without ray tracing. Which of the two is the
 * stage's matter (gpu_render_water, any thread); the window's thread takes it up with a frame. */
static SDL_AtomicInt water_asked;
static int water_mode = 2;

void gpu_render_water(int mode, int over_percent)
{
    SDL_SetAtomicInt(&water_asked, mode == 1 ? 1 : 2);
    rt_scene_water_over(over_percent);
}

/* the machine's thread hands them over when they are wanted, the device can, and no ray tracing
 * is wanted (its device has the arena's texels, not these pictures; with the water traced over
 * the picture it needs none: rt_light.comp, water_seen) */
static void passes_follow(void)
{
    /* (section 132: nor for flat water: the pass is not made at all then) */
    view_host_gpu_passes(gpu && t_none && pass_want && !flat_want && (!rt_want || water_mode == 2));
}

/* A state names a target picture: it is there, at the size the state's texture says? If not (the
 * pass never came: a frame of the machine's that was never drawn, a renderer just started), the
 * state is drawn without a texture this once. states: the copy that goes to the GPU. drawn: bit k
 * set: picture k was drawn for this frame. Returns how many states took a picture not drawn for it */
static unsigned pass_states(view_gpu_state *states, Uint32 n, unsigned drawn, int self)
{
    unsigned stale = 0;
    for (Uint32 i = 0; i < n; i++) {
        view_gpu_state *s = &states[i];
        if (!s->target)
            continue;
        Uint32 k = s->target - 1;
        if (k >= VIEW_GPU_TARGETS || (int)k == self || !t_pass[k] || t_pass_w[k] != s->tex_w + 2 * s->target_ox ||
            t_pass_h[k] != s->tex_h) {
            s->target = s->target_ox = 0;
            s->tex_w = 0;
            stale++;
        } else if (!(drawn >> k & 1)) {
            stale++;
        }
    }
    return stale;
}

/* under: the pictures whose black twin stands in (mirror_under) */
static void scene_pass_pictures(scene_bufs *b, int self, unsigned under)
{
    for (int k = 0; k < VIEW_GPU_TARGETS; k++) {
        b->pass[k].texture = (under >> k & 1) && t_under[k] ? t_under[k] : t_pass[k] && k != self ? t_pass[k] : t_none;
        b->pass[k].sampler = smp_texel;
    }
    for (int k = VIEW_GPU_TARGETS; k < VIEW_GPU_TARGETS + 2; k++) {
        b->pass[k].texture = t_none;
        b->pass[k].sampler = smp_texel;
    }
    b->var = 0;
}

/* target picture k at w x h, made (again) when it is not there at that size. Returns its bit, or
 * 0: none */
static unsigned pass_room(int k, Uint32 w, Uint32 h)
{
    if (k < 0 || k >= VIEW_GPU_TARGETS || w < 1 || h < 1 || w > 4096 || h > 4096)
        return 0;
    if (!t_pass[k] || t_pass_w[k] != w || t_pass_h[k] != h) {
        if (t_pass[k])
            SDL_ReleaseGPUTexture(gpu, t_pass[k]);
        if (t_pass_ds[k])
            SDL_ReleaseGPUTexture(gpu, t_pass_ds[k]);
        SDL_GPUTextureCreateInfo ti;
        SDL_zero(ti);
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = col_format;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = w;
        ti.height = h;
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        t_pass[k] = SDL_CreateGPUTexture(gpu, &ti);
        ti.format = ds_format;
        ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
        t_pass_ds[k] = SDL_CreateGPUTexture(gpu, &ti);
        t_pass_w[k] = w;
        t_pass_h[k] = h;
        t_pass_new[k] = 1;
        if (!t_pass[k] || !t_pass_ds[k]) {
            if (t_pass[k])
                SDL_ReleaseGPUTexture(gpu, t_pass[k]);
            if (t_pass_ds[k])
                SDL_ReleaseGPUTexture(gpu, t_pass_ds[k]);
            t_pass[k] = t_pass_ds[k] = NULL;
            t_pass_w[k] = t_pass_h[k] = 0;
            return 0;
        }
    }
    return 1u << k;
}

/* the target picture a pass into a texture is drawn into. Returns its bit, or 0: none */
static unsigned pass_picture(const view_gpu_frame *f)
{
    return pass_room(f->target - 1, f->w > 0 ? (Uint32)f->w : 0, f->h > 0 ? (Uint32)f->h : 0);
}

/* Traced water in the picture's place (section 81). The game's reflection pass is not drawn any
 * more, and its target picture keeps what the last pass left. That showed under the mirror
 * wherever the mirror's share is not whole (along a waterline, where the traced pixels around a
 * picture pixel are part water and part bank), and what it showed depended on how many passes
 * had been drawn before the mirror took over. So the water of a traced frame is drawn over black
 * instead: nothing of the game's picture is under the mirror. The game's picture itself is left
 * alone: the frames that still come without a pass after ray tracing is switched off show it.
 *
 * mirror_named: the pictures the frame's states name that no pass was drawn into for it.
 * mirror_rooms: before the states are checked, those are made where there is none (a state whose
 * picture is not there is drawn without a texture, which would be the polygon's bare color).
 * mirror_under: for a frame that was traced, their black twins made and cleared where needed, and
 * a picture that was just made cleared too; returns the pictures to draw the twin for. */
static unsigned mirror_named(const view_gpu_frame *f, unsigned drawn)
{
    unsigned named = 0;
    for (Uint32 i = 0; i < f->nst; i++)
        if (f->st[i].target && f->st[i].target <= VIEW_GPU_TARGETS)
            named |= 1u << (f->st[i].target - 1);
    return named & ~drawn;
}

static void mirror_rooms(const view_gpu_frame *f, unsigned drawn)
{
    unsigned named = mirror_named(f, drawn);
    for (Uint32 i = 0; i < f->nst && named; i++) {
        const view_gpu_state *st = &f->st[i];
        if (st->target && st->target <= VIEW_GPU_TARGETS && (named >> (st->target - 1) & 1)) {
            pass_room((int)st->target - 1, st->tex_w + 2 * st->target_ox, st->tex_h);
            named &= ~(1u << (st->target - 1));
        }
    }
}

/* Section 132: flat water (Background detail low): the reflection pass is not drawn, as for a mirror in
 * the picture's place, and the water's picture is one plain color, the pass's own background color (a gray
 * where the game gives none; times the polygon's own color, as its picture would be): a twin of that color where the traced frame's is black. flat_want: asked
 * (any thread); t_under_flat[k]: twin k holds the plain color (else black) */
static int t_under_flat[VIEW_GPU_TARGETS];
static float t_under_rgb[VIEW_GPU_TARGETS][3];

void gpu_render_flat_water(int on)
{
    flat_want = on != 0;
}

static int clear_to(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *t, const float *rgb)
{
    SDL_GPUColorTargetInfo ct;
    SDL_zero(ct);
    ct.texture = t;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = (SDL_FColor){ rgb[0], rgb[1], rgb[2], 1 };
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1, NULL);
    if (!rp)
        return -1;
    SDL_EndGPURenderPass(rp);
    return 0;
}

static int clear_black(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *t)
{
    SDL_GPUColorTargetInfo ct;
    SDL_zero(ct);
    ct.texture = t;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = (SDL_FColor){ 0, 0, 0, 1 };
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1, NULL);
    if (!rp)
        return -1;
    SDL_EndGPURenderPass(rp);
    return 0;
}

static unsigned mirror_under(SDL_GPUCommandBuffer *cmd, const view_gpu_frame *f, unsigned drawn, int traced, int flat)
{
    /* (the pass's own background color, what the game's picture holds where nothing is reflected; a mid gray
     * for every stage was tried, and the maintainer chose this one) */
    float plain[3] = { f->rt_mirror_bg[0], f->rt_mirror_bg[1], f->rt_mirror_bg[2] };
    if (!(plain[0] + plain[1] + plain[2] > 0.02f))
        plain[0] = plain[1] = plain[2] = 0.5f;      /* no color of the game's: a flat gray */
    unsigned named = mirror_named(f, drawn), under = 0;
    for (int k = 0; k < VIEW_GPU_TARGETS; k++) {
        if (!(named >> k & 1) || !t_pass[k])
            continue;
        if (t_pass_new[k] && clear_black(cmd, t_pass[k]) == 0)
            t_pass_new[k] = 0;
        if (!traced && !flat)
            continue;
        if (!t_under[k] || t_under_w[k] != t_pass_w[k] || t_under_h[k] != t_pass_h[k]) {
            if (t_under[k])
                SDL_ReleaseGPUTexture(gpu, t_under[k]);
            SDL_GPUTextureCreateInfo ti;
            SDL_zero(ti);
            ti.type = SDL_GPU_TEXTURETYPE_2D;
            ti.format = col_format;
            ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            ti.width = t_pass_w[k];
            ti.height = t_pass_h[k];
            ti.layer_count_or_depth = 1;
            ti.num_levels = 1;
            t_under[k] = SDL_CreateGPUTexture(gpu, &ti);
            t_under_w[k] = t_pass_w[k];
            t_under_h[k] = t_pass_h[k];
            if (t_under[k] && clear_black(cmd, t_under[k])) {
                SDL_ReleaseGPUTexture(gpu, t_under[k]);
                t_under[k] = NULL;
            }
            t_under_flat[k] = 0;
        }
        /* what the twin holds follows the frame: black under a traced mirror, the plain color for flat water */
        int want_flat = !traced && flat;
        if (t_under[k] && (want_flat != t_under_flat[k] ||
                           (want_flat && memcmp(plain, t_under_rgb[k], sizeof plain)))) {
            static const float black[3] = { 0, 0, 0 };
            if (clear_to(cmd, t_under[k], want_flat ? plain : black) == 0) {
                t_under_flat[k] = want_flat;
                memcpy(t_under_rgb[k], plain, sizeof plain);
            }
        }
        if (t_under[k])
            under |= 1u << k;
    }
    return under;
}

/* one pass into a texture: into its target picture, at one pixel a pixel. drawn: the pictures
 * drawn for this frame before it. Returns its picture's bit, or 0 */
static unsigned draw_pass(SDL_GPUCommandBuffer *cmd, const held *h, unsigned drawn)
{
    const view_gpu_frame *f = &h->f;
    int k = f->target - 1;
    if (!pass_picture(f))
        return 0;
    Uint32 vb = f->nv * (Uint32)sizeof(view_gpu_vertex), sb = f->nst * (Uint32)sizeof(view_gpu_state);
    Uint32 volb = f->nvol_xyz * 3 * (Uint32)sizeof(float);
    Uint32 litb = f->nlit * (Uint32)sizeof(float), lsb = f->nlights * (Uint32)sizeof(float);
    Uint32 need = vb + sb + volb + litb + lsb + 256;
    if (need > xfer_p_size) {
        if (xfer_p)
            SDL_ReleaseGPUTransferBuffer(gpu, xfer_p);
        xfer_p_size = 1u << 20;
        while (xfer_p_size < need)
            xfer_p_size *= 2;
        SDL_GPUTransferBufferCreateInfo ti;
        SDL_zero(ti);
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = xfer_p_size;
        xfer_p = SDL_CreateGPUTransferBuffer(gpu, &ti);
        if (!xfer_p)
            xfer_p_size = 0;
    }
    Uint8 *m = xfer_p ? SDL_MapGPUTransferBuffer(gpu, xfer_p, true) : NULL;
    if (!m || buffer_room(&bp_vert, &bp_vert_size, vb + 16, SDL_GPU_BUFFERUSAGE_VERTEX) ||
        buffer_room(&bp_state, &bp_state_size, sb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        buffer_room(&bp_vol, &bp_vol_size, volb + 16, SDL_GPU_BUFFERUSAGE_VERTEX) ||
        buffer_room(&bp_lit, &bp_lit_size, litb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        buffer_room(&bp_lights, &bp_lights_size, lsb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ)) {
        if (m)
            SDL_UnmapGPUTransferBuffer(gpu, xfer_p);
        return 0;
    }
    Uint32 o_s = vb, o_vol = o_s + sb, o_lit = o_vol + volb, o_ls = o_lit + litb;
    SDL_memcpy(m, f->v, vb);
    SDL_memcpy(m + o_s, f->st, sb);
    pass_states((view_gpu_state *)(void *)(m + o_s), f->nst, drawn, k);
    SDL_memcpy(m + o_vol, f->vol_xyz, volb);
    if (litb)
        SDL_memcpy(m + o_lit, f->lit, litb);
    if (lsb)
        SDL_memcpy(m + o_ls, f->lights, lsb);
    SDL_UnmapGPUTransferBuffer(gpu, xfer_p);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    const struct { SDL_GPUBuffer *b; Uint32 at, n; } parts[5] = {
        { bp_vert, 0, vb }, { bp_state, o_s, sb }, { bp_vol, o_vol, volb }, { bp_lit, o_lit, litb }, { bp_lights, o_ls, lsb } };
    for (int i = 0; i < 5; i++)
        if (parts[i].n) {
            SDL_GPUTransferBufferLocation src = { xfer_p, parts[i].at };
            SDL_GPUBufferRegion dst = { parts[i].b, 0, parts[i].n };
            SDL_UploadToGPUBuffer(cp, &src, &dst, true);
        }
    SDL_EndGPUCopyPass(cp);

    SDL_GPUColorTargetInfo ct;
    SDL_zero(ct);
    ct.texture = t_pass[k];
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = (SDL_FColor){ 0, 0, 0, 1 };
    SDL_GPUDepthStencilTargetInfo dt;
    SDL_zero(dt);
    dt.texture = t_pass_ds[k];
    dt.clear_depth = 0;
    dt.load_op = SDL_GPU_LOADOP_CLEAR;
    dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
    dt.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
    dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    dt.clear_stencil = 0;
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
    float zs = f->zmax > 0 ? 1.0f / (f->zmax * 1.0001f) : 1.0f;
    float vu[8] = { (float)f->w, (float)f->h, zs, col_bright, 0, 0, 0, 0 };
    scene_bufs b = { bp_vert, bp_state, bp_vol, bp_lit, bp_lights, { { NULL, NULL } }, 1.0f, 0 };
    scene_pass_pictures(&b, k, 0);
    scene_fu fu;
    scene_fu_set(&fu, f, 1.0f);
    scene_background(cmd, rp, f, 1.0f);
    scene_lists(cmd, rp, f, 0, &b, &fu, vu, 0);
    if (f->nvols && f->shadow_scale < 256)
        scene_shadows(cmd, rp, f, &b, vu);
    scene_lists(cmd, rp, f, 1, &b, &fu, vu, 0);
    SDL_EndGPURenderPass(rp);
    stat_passes++;
    t_pass_new[k] = 0;
    return 1u << k;
}

/* Kept meshes are a wish (section 116): a frame that fails with them on is drawn without traced light, and
 * from the next on every triangle is sent every frame, as before them. SDL's error has the reason */
static void rt_keep_fell(void)
{
    SDL_Log("gpu_render: ray tracing with meshes kept on the graphics card failed (%s): every triangle is sent every "
            "frame from now on", SDL_GetError());
    rt_keep_set(0);
    view_host_rt(1);
}

/* the triangles of a frame's strip records as the eye sees them (section 116; view_rt_job_tris), in the
 * window's thread's own room: good until the next call. *n: how many (NULL with 0: no room) */
static const view_rt_tri *rt_triangles(const view_gpu_frame *f, Uint32 *n)
{
    static view_rt_tri *room;
    static size_t room_cap;
    size_t most = 0;
    *n = 0;
    for (Uint32 i = 0; i < f->nrt_strips; i++)
        most += f->rt_jobs[i].count;
    if (GROW(room, room_cap, most + 1))
        return NULL;
    Uint32 nt = 0;
    for (Uint32 i = 0; i < f->nrt_strips; i++)
        nt += view_rt_job_tris(f, i, 0, room + nt);
    *n = nt;
    return room;
}

static void draw(SDL_GPUCommandBuffer *cmd, SDL_GPUCommandBuffer *late, const packet *pkt)
{
    const view_gpu_frame *f = &pkt->f;
    rt_follow();
    /* (the tracer on this device has not waited for its last frame, which reads what the texels below
     * overwrite: waited for here, not under the lock) */
    if (rt_run && rt_on_share && rt_run->settle)
        rt_run->settle();
    /* everything to the GPU: the texels that changed up to this frame (those of frames still
     * waiting stay for their turn), the triangles, the states, the volumes */
    SDL_LockMutex(lock);
    size_t up_take = pkt->up_end < up_n ? pkt->up_end : up_n;
    size_t up_bytes = up_take * 4;
    Uint32 vb = f->nv * (Uint32)sizeof(view_gpu_vertex), sb = f->nst * (Uint32)sizeof(view_gpu_state);
    Uint32 volb = f->nvol_xyz * 3 * (Uint32)sizeof(float);
    /* sections 144 and 146: where between the two frames this draw is, and the light sets it adds */
    float tw_t = tween_ask(f);
    Uint32 ls_own = f->nlights * (Uint32)sizeof(float);
    Uint32 litb = f->nlit * (Uint32)sizeof(float), lsb = ls_own + tween_light_room(f, tw_t) * (Uint32)sizeof(float);
    /* motion vectors (section 117): wanted, the device can, and the frame says where its vertices were */
    int mo = mo_can && f->mv && f->nmv == f->nv && f->nv ? mo_want : 0;
    Uint32 mvb = mo ? f->nmv * 3 * (Uint32)sizeof(float) : 0;
    /* section 152: a picture short of its frame, with ray tracing: each vertex's place in the frame itself */
    Uint32 ahb = rt_run && pl_ahead && tw_t < 1.0f && f->nv ? f->nv * 3 * (Uint32)sizeof(float) : 0;
    Uint32 need = (Uint32)up_bytes + vb + sb + volb + litb + lsb + mvb + ahb + 256;
    if (need > xfer_size) {
        if (xfer)
            SDL_ReleaseGPUTransferBuffer(gpu, xfer);
        xfer_size = 1u << 20;
        while (xfer_size < need)
            xfer_size *= 2;
        SDL_GPUTransferBufferCreateInfo ti;
        SDL_zero(ti);
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = xfer_size;
        xfer = SDL_CreateGPUTransferBuffer(gpu, &ti);
        if (!xfer)
            xfer_size = 0;
    }
    Uint8 *m = xfer ? SDL_MapGPUTransferBuffer(gpu, xfer, true) : NULL;
    if (!m || buffer_room(&b_vert, &b_vert_size, vb + 16, SDL_GPU_BUFFERUSAGE_VERTEX) ||
        buffer_room(&b_state, &b_state_size, sb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        buffer_room(&b_vol, &b_vol_size, volb + 16, SDL_GPU_BUFFERUSAGE_VERTEX) ||
        buffer_room(&b_lit, &b_lit_size, litb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        buffer_room(&b_lights, &b_lights_size, lsb + 64, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        (mvb && buffer_room(&b_mv, &b_mv_size, mvb + 16, SDL_GPU_BUFFERUSAGE_VERTEX)) ||
        (ahb && buffer_room(&b_ahead, &b_ahead_size, ahb + 16, SDL_GPU_BUFFERUSAGE_VERTEX))) {
        if (m)
            SDL_UnmapGPUTransferBuffer(gpu, xfer);
        SDL_UnlockMutex(lock);
        return;
    }
    SDL_memcpy(m, up, up_bytes);
    /* where each upload's texels are in the transfer buffer, taken while the list is ours */
    static Uint32 *regs;
    static size_t regs_cap;
    size_t nregs = 0;
    for (size_t i = 0; i < up_take; i += 2 + up[i + 1]) {
        if (GROW(regs, regs_cap, nregs + 3))
            break;
        regs[nregs++] = up[i];
        regs[nregs++] = up[i + 1];
        regs[nregs++] = (Uint32)((i + 2) * 4);
        if (rt_run)
            rt_run->texels(up[i], up[i + 1], up + i + 2);
    }
    if (up_take && up_whole) {
        up_whole = 0;
        if (rt_run)
            rt_whole = 1;
    }
    SDL_memmove(up, up + up_take, (up_n - up_take) * 4);
    up_n -= up_take;
    for (int i = 0; i < pk_nwait; i++)
        pk[pk_wait[i]].up_end = pk[pk_wait[i]].up_end > up_take ? pk[pk_wait[i]].up_end - up_take : 0;
    SDL_UnlockMutex(lock);
    Uint32 o_v = (Uint32)up_bytes, o_s = o_v + vb, o_vol = o_s + sb, o_lit = o_vol + volb, o_ls = o_lit + litb;
    Uint32 o_mv = o_ls + lsb, o_ah = o_mv + mvb;
    if (ahb) {
        float *a = (float *)(void *)(m + o_ah);
        for (Uint32 i = 0; i < f->nv; i++) {
            const view_gpu_vertex *p = &f->v[i];        /* (as the vectors' "was": x w, y w, w) */
            float w = p->z > 1e-30f ? 1.0f / p->z : 0.0f;
            a[i * 3] = p->x * w;
            a[i * 3 + 1] = p->y * w;
            a[i * 3 + 2] = w;
        }
    }
    if (mvb)
        SDL_memcpy(m + o_mv, f->mv, mvb);
    if (mvb && tween_prev != 0.0f) {
        /* section 147: where each vertex of the 3D scene was in the picture before, which had it between
         * the frame before's place and this frame's (as tween_apply put it there). Section 149: under 0
         * when that picture was the frame before short of its own place: as far again before the frame
         * before's place, on the same line */
        float *mv = (float *)(void *)(m + o_mv);
        for (Uint32 d = 0; d < f->ndraws; d++) {
            if (!f->draws[d].strip)
                continue;
            Uint32 end = f->draws[d].first + f->draws[d].count;
            if (end > f->nv)
                end = f->nv;
            for (Uint32 i = f->draws[d].first; i < end; i++) {
                const float *q = &f->mv[i * 3];        /* (read from the frame, not from the mapped memory) */
                float *o = &mv[i * 3];
                const view_gpu_vertex *p = &f->v[i];
                if (!(q[2] > 1e-30f) || !(p->z > 1e-30f))
                    continue;
                float w = 1.0f / p->z;
                float hx = q[0] + (p->x * w - q[0]) * tween_prev, hy = q[1] + (p->y * w - q[1]) * tween_prev;
                float hw = q[2] + (w - q[2]) * tween_prev;
                if (!(hw > 1e-30f) || hx != hx || hy != hy)
                    continue;
                o[0] = hx;
                o[1] = hy;
                o[2] = hw;
            }
        }
        stat_tw_mv++;
    }
    /* Section 148: the vertices a picture between two frames moves are moved in memory of the renderer's
     * own and copied over whole. tween_apply and tween_light read each vertex they change, and memory
     * mapped for an upload is made to be written: read back from, it took Direct3D 12 some 100 ms a
     * picture (30,000 vertices), where Vulkan's took no time to speak of */
    static view_gpu_vertex *tw_v;
    static size_t tw_v_cap;
    view_gpu_vertex *tv = NULL;
    if (vb && f->mv && f->nmv == f->nv && (tw_t < 1.0f || f->face) && !GROW(tw_v, tw_v_cap, (size_t)f->nv + 1)) {
        tv = tw_v;
        SDL_memcpy(tv, f->v, vb);
        tween_apply(f, tv, tw_t);
        if (tw_t < 1.0f && tween_flat_on && f->flat && f->nflat)     /* section 151 */
            tween_flat(f, tv, tw_t);
    } else {
        SDL_memcpy(m + o_v, f->v, vb);
    }
    SDL_memcpy(m + o_s, f->st, sb);
    /* Section 153: a texture changed for another (a pond's ripples) is mixed with the one before it. The
     * frame's states have the new one's share at the frame; a picture short of it has the share that far
     * from the frame before's */
    if (f->fade_from && f->nfade_from == f->nst)
        for (Uint32 i = 0; i < f->nst; i++) {
            Uint32 w = f->st[i].fade;
            if (!w)
                continue;
            float a1 = (float)w / 65535.0f, a0 = f->fade_from[i], a = tween_fade_on ? a0 + (a1 - a0) * tw_t : 1.0f;
            Uint32 q = (Uint32)(a * 65535.0f + 0.5f);
            q = q < 1 ? 1 : q > 65535 ? 65535 : q;
            SDL_memcpy(m + o_s + (size_t)i * sizeof(view_gpu_state) + offsetof(view_gpu_state, fade), &q, sizeof q);
            stat_tw_fade++;
        }
    /* the target pictures this frame's passes into textures are drawn into below (section 78): made
     * here, where the frame's states that name one are checked against them */
    unsigned pass_bits = 0;
    for (int i = 0; i < pkt->npass; i++)
        pass_bits |= pass_picture(&pkt->pass[i].f);
    if (f->rt_mirror == 1)
        mirror_rooms(f, pass_bits);
    if (pass_states((view_gpu_state *)(void *)(m + o_s), f->nst, pass_bits, -1) && f->rt_mirror != 1)
        stat_pass_stale++;      /* (traced water: the rays draw over those polygons) */
    /* section 151: the volumes' corners between their two places, worked out in memory of the renderer's
     * own as the vertices are (section 148) */
    static float *tw_vol;
    static size_t tw_vol_cap;
    if (volb && tw_t < 1.0f && tween_vol_on && f->vol_mv && f->nvol_mv == f->nvol_xyz &&
        !GROW(tw_vol, tw_vol_cap, (size_t)f->nvol_xyz * 3 + 1)) {
        SDL_memcpy(tw_vol, f->vol_xyz, volb);
        tween_vol(f, tw_vol, tw_t);
        SDL_memcpy(m + o_vol, tw_vol, volb);
    } else {
        SDL_memcpy(m + o_vol, f->vol_xyz, volb);
    }
    if (litb)
        SDL_memcpy(m + o_lit, f->lit, litb);
    if (ls_own)
        SDL_memcpy(m + o_ls, f->lights, ls_own);
    if (tv) {
        /* (tween_light only writes to the strip records and the light sets) */
        if (tween_light_on)
            tween_light(f, tv, (float *)(void *)(m + o_lit), (float *)(void *)(m + o_ls), tw_t);
        SDL_memcpy(m + o_v, tv, vb);
    }
    SDL_UnmapGPUTransferBuffer(gpu, xfer);

    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cmd);
    for (size_t i = 0; i < nregs; i += 3) {
        Uint32 at = regs[i], n = regs[i + 1];
        if ((size_t)at + n > VIEW_GPU_ARENA)
            continue;
        SDL_GPUTransferBufferLocation src = { xfer, regs[i + 2] };
        SDL_GPUBufferRegion dst = { b_tex, at * 4, n * 4 };
        SDL_UploadToGPUBuffer(cp, &src, &dst, false);
    }
    if (vb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_v };
        SDL_GPUBufferRegion dst = { b_vert, 0, vb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (sb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_s };
        SDL_GPUBufferRegion dst = { b_state, 0, sb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (volb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_vol };
        SDL_GPUBufferRegion dst = { b_vol, 0, volb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (litb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_lit };
        SDL_GPUBufferRegion dst = { b_lit, 0, litb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (lsb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_ls };
        SDL_GPUBufferRegion dst = { b_lights, 0, lsb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (mvb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_mv };
        SDL_GPUBufferRegion dst = { b_mv, 0, mvb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    if (ahb) {
        SDL_GPUTransferBufferLocation src = { xfer, o_ah };
        SDL_GPUBufferRegion dst = { b_ahead, 0, ahb };
        SDL_UploadToGPUBuffer(cp, &src, &dst, true);
    }
    SDL_EndGPUCopyPass(cp);

    /* the passes into textures made for this frame (section 78), before anything of the frame's is drawn */
    unsigned pass_done = 0;
    for (int i = 0; i < pkt->npass; i++)
        pass_done |= draw_pass(cmd, &pkt->pass[i], pass_done);

    /* ambient occlusion: asked for, the device can, and the frame has a 3D scene whose projection is known */
    if (ao_want && ao_can && !pl_ao)
        ao_make();
    int ao = ao_want && ao_can && f->proj[0] != 0 && f->proj[2] != 0;
    Uint32 tw = (Uint32)f->w * (Uint32)scale, th = (Uint32)f->h * (Uint32)scale;
    /* Section 119: the picture drawn at a size of its own (tw, th from here on), brought to the shown
     * size (ow, oh) after everything, and the 2D layer over the 3D drawn onto that. ds: the drawn
     * picture's pixels a pixel of the game's */
    const Uint32 ow = tw, oh = th;
    /* section 121: the upscaler takes the plain one's place where it is started, the vectors with their
     * depth are drawn, and the frame can be sent in two parts (late: the caller's command buffer) */
    const int dl = up_want && up_can && !dl_skip && dl_on && us_ready() && mo == 1 && late != cmd;
    int up = up_want && up_can && !dl_skip && out_targets(ow, oh, dl) == 0;
    if (up) {
        tw = (Uint32)((float)ow * up_ratio + 0.5f);
        th = (Uint32)((float)oh * up_ratio + 0.5f);
        tw = tw < 1 ? 1 : tw > ow ? ow : tw;
        th = th < 1 ? 1 : th > oh ? oh : th;
        over_sort(f);
    }
    const float ds = (float)tw / (float)f->w;
    /* Ray tracing quality: the traced picture's size. A smaller one needs the depth buffer read
     * (the fill); a device that cannot traces every pixel, with the level's rays. */
    const rt_quality *rq = &rt_levels[rt_level];
    Uint32 rdiv = rt_run ? (Uint32)rq->div : 0;
    if (rdiv > 1 && !(ds_sampled && pl_rt_fill && pl_copy_flat))
        rdiv = 1;
    Uint32 rw = rdiv ? (tw + rdiv - 1) / rdiv : 0, rh = rdiv ? (th + rdiv - 1) / rdiv : 0;
    const int ah = rdiv && pl_ahead && (tw_pace || tween_t < 1.0f);
    /* the rays' lengths are wanted: to fill a smaller traced picture in, and (section 156) for the water's
     * mirror in a picture between two frames */
    const int reach_want = rdiv > 1 || ah;
    /* The traced pictures' textures the tracer writes itself (section 114): each has its image still.
     * SDL moving one is followed (vkshare.h); one gone is not foreseen, and the targets are made anew */
    if (rdiv && t_shared_made && rdiv == (Uint32)t_rt_made)
        for (int i = 0; i < (reach_want ? 3 : 2); i++)
            if (t_slot[i] >= 0 && !us_image(t_slot[i])) {
                t_remake = 1;
                if (!stat_share_lost++)
                    SDL_Log("gpu_render: a traced picture's texture lost its image (vertical blank %u): the targets are "
                            "made anew; said once", f->frame);
            }
    /* section 166: the layers need the depth as numbers a shader reads back exactly */
    int px = SDL_GetAtomicInt(&px_asked);
    if (!ds_sampled || ds_format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT)
        px = 0;
    if (targets(tw, th, ao_want && ao_can, (int)rdiv, mo, dl && up, ah, px != 0))
        return;
    /* into: this frame's traced pictures go straight into the textures (the tracer is on this device and
     * each texture has its image) */
    Uint64 img[3] = { 0, 0, 0 };
    int into = rdiv && rt_on_share && t_shared_made && rt_run && rt_run->trace_into;
    /* the scene's triangles for the rays, made here from the strip records the machine's thread handed over
     * (section 116): fr is the frame with them */
    view_gpu_frame ft;
    const view_gpu_frame *fr = f;
    Uint64 rt_t0 = SDL_GetTicksNS();
    if (rt_run && rt_whole && !f->rt_tris && f->rt_jobs && f->nrt_strips && f->proj[0] != 0 && f->proj[2] != 0 &&
        !(rt_run->keeps && rt_keep_on())) {
        /* (a frame made for a tracer that keeps meshes, and the one that runs does not: seen when the two change) */
        ft = *f;
        ft.rt_tris = rt_triangles(f, &ft.nrt_tris);
        fr = &ft;
    }
    int rt_some = fr->rt_tris ? fr->nrt_tris != 0 : fr->rt_jobs && fr->nrt_strips;   /* something for the rays */
    for (int i = 0; into && i < (reach_want ? 3 : 2); i++)
        if (!(img[i] = us_image(t_slot[i])))
            into = 0;
    /* ray tracing: the frame's scene traced now. On a device of the tracer's own its pictures are uploaded;
     * on this one they are written into the textures */
    int rt = 0;
    /* section 152: this frame was traced for a picture of it drawn before (one short of it): the traced
     * pictures are in the textures still */
    const int again = rt_run && rt_traced_ok && rt_traced_frame == f->frame && rt_traced_w == rw && rt_traced_h == rh;
    if (again) {
        rt = 1;
        stat_rt_again++;
    } else if (into && rt_whole && rt_some && f->proj[0] != 0 && f->proj[2] != 0) {
        Uint64 t0 = rt_t0;
        if (rt_level != rt_said_level || (int)rw != rt_said_w || (int)rh != rt_said_h) {
            static const char *const names[3] = { "low", "medium", "high" };
            SDL_Log("gpu_render: ray tracing quality %s: %u x %u traced for a picture %u x %u%s", names[rt_level], rw, rh, tw, th,
                    rdiv != (Uint32)rq->div ? " (every pixel: this GPU's depth buffer cannot be read for less)" : "");
            rt_said_level = rt_level;
            rt_said_w = (int)rw;
            rt_said_h = (int)rh;
        }
        /* a traced frame's time here: the call, and what the graphics chip then works on it, which the
         * call does not wait for: known a frame late, so the frame before's stands for this one's */
        double chip = 0;
        int traced = rt_run->trace_into(fr, (int)rw, (int)rh, rq, img[0], img[1], reach_want ? img[2] : 0, &chip);
        rt_timed = rt_run;
        if (traced == 0) {
            rt = 1;
            stat_share_frames++;
            double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
            stat_rt_last_ms = ms + chip;
            if (rt_first) {
                rt_first = 0;
                stat_rt_first_ms = ms;
            } else {
                stat_rt_frames++;
                stat_rt_ms += ms + chip;
                stat_rt_call_ms += ms;
            }
        } else if (traced < 0 && !rt_failed && rt_run->keeps && rt_keep_on()) {
            rt_keep_fell();
        } else if (traced < 0 && !rt_failed) {
            SDL_Log("gpu_render: ray tracing stopped: %s", SDL_GetError());
            rt_failed = 1;      /* the wish stays; this run draws without */
        } else if (traced > 0 && !rt_said_empty) {
            SDL_Log("gpu_render: a frame with nothing for the rays (vertical blank %u, %u triangles): drawn without traced "
                    "light; said once", f->frame, fr->nrt_tris);
            rt_said_empty = 1;
        }
    } else if (rt_run && rt_whole && rt_some && f->proj[0] != 0 && f->proj[2] != 0) {
        const Uint32 *light = NULL, *refl = NULL;
        const float *reach = NULL;
        Uint64 t0 = rt_t0;
        Uint32 bytes = rw * rh * 4, parts = reach_want ? 4 : 2;     /* the lengths: two floats a pixel */
        if (xfer_rt_size < parts * bytes) {
            if (xfer_rt)
                SDL_ReleaseGPUTransferBuffer(gpu, xfer_rt);
            SDL_GPUTransferBufferCreateInfo xi;
            SDL_zero(xi);
            xi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            xi.size = parts * bytes;
            xfer_rt = SDL_CreateGPUTransferBuffer(gpu, &xi);
            xfer_rt_size = xfer_rt ? parts * bytes : 0;
        }
        Uint8 *xm = xfer_rt ? SDL_MapGPUTransferBuffer(gpu, xfer_rt, true) : NULL;
        if (rt_level != rt_said_level || (int)rw != rt_said_w || (int)rh != rt_said_h) {
            static const char *const names[3] = { "low", "medium", "high" };
            SDL_Log("gpu_render: ray tracing quality %s: %u x %u traced for a picture %u x %u%s", names[rt_level], rw, rh, tw, th,
                    rdiv != (Uint32)rq->div ? " (every pixel: this GPU's depth buffer cannot be read for less)" : "");
            rt_said_level = rt_level;
            rt_said_w = (int)rw;
            rt_said_h = (int)rh;
        }
        /* 1: nothing in this frame for the rays, which is no fault (section 108): the first frame of
         * a scene comes with vertices that are not numbers, and stopping for that stopped ray
         * tracing for the rest of the run. The frame is drawn as one with no 3D is */
        Uint64 tc0 = SDL_GetTicksNS();
        int traced = xm ? rt_run->trace(fr, (int)rw, (int)rh, rq, &light, &refl, reach_want ? &reach : NULL) : 1;
        Uint64 tc1 = SDL_GetTicksNS();
        rt_timed = rt_run;
        if (traced == 0) {
            SDL_memcpy(xm, light, bytes);
            SDL_memcpy(xm + bytes, refl, bytes);
            if (reach)
                SDL_memcpy(xm + 2 * bytes, reach, 2 * bytes);
            rt = 1;
        } else if (traced < 0 && !rt_failed && rt_run->keeps && rt_keep_on()) {
            rt_keep_fell();
        } else if (traced < 0 && !rt_failed) {
            SDL_Log("gpu_render: ray tracing stopped: %s", SDL_GetError());
            rt_failed = 1;      /* the wish stays; this run draws without */
        } else if (traced > 0 && xm && !rt_said_empty) {
            SDL_Log("gpu_render: a frame with nothing for the rays (vertical blank %u, %u triangles): drawn without traced "
                    "light; said once", f->frame, fr->nrt_tris);
            rt_said_empty = 1;
        }
        if (xm)
            SDL_UnmapGPUTransferBuffer(gpu, xfer_rt);
        if (rt) {
            SDL_GPUCopyPass *rcp = SDL_BeginGPUCopyPass(cmd);
            SDL_GPUTextureTransferInfo src = { xfer_rt, 0, rw, rh };
            SDL_GPUTextureRegion dst = { t_light, 0, 0, 0, 0, 0, rw, rh, 1 };
            SDL_UploadToGPUTexture(rcp, &src, &dst, true);
            src.offset = bytes;
            dst.texture = t_refl;
            SDL_UploadToGPUTexture(rcp, &src, &dst, true);
            if (reach_want) {
                src.offset = 2 * bytes;
                dst.texture = t_reach;
                SDL_UploadToGPUTexture(rcp, &src, &dst, true);
            }
            SDL_EndGPUCopyPass(rcp);
            double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
            stat_rt_last_ms = ms;
            if (rt_first) {
                rt_first = 0;
                stat_rt_first_ms = ms;
            } else {
                stat_rt_frames++;
                stat_rt_ms += ms;
                stat_rt_call_ms += (double)(tc1 - tc0) / 1e6;
            }
        }
    }
    if (rt && !again) {
        rt_traced_ok = 1;
        rt_traced_frame = f->frame;
        rt_traced_w = rw;
        rt_traced_h = rh;
    } else if (!rt) {
        rt_traced_ok = 0;
    }
    if (rt_failed && rt_run) {
        rt_run->stop();
        rt_run = NULL;
    }
    /* traced water: while frames are traced (both tracers' shaders mirror: rt_light.comp and its
     * twin rt_light.hlsl), the machine's thread draws no reflection pass and marks the water for
     * the rays instead */
    int asked = SDL_GetAtomicInt(&water_asked);
    if (asked && asked != water_mode) {
        water_mode = asked;
        passes_follow();
    }
    int flat = flat_want && pass_want;      /* section 132 */
    if (flat != flat_now) {
        flat_now = flat;
        passes_follow();
    }
    view_host_rt_mirror((water_mode == 1 && rt && pass_want) || flat);
    unsigned under = f->rt_mirror == 1 ? mirror_under(cmd, f, pass_done, rt, flat) : 0;
    if (rt)
        ao = 0;
    SDL_GPUColorTargetInfo ct;
    SDL_zero(ct);
    ct.texture = t_color;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = (SDL_FColor){ 0, 0, 0, 1 };
    SDL_GPUDepthStencilTargetInfo dt;
    SDL_zero(dt);
    dt.texture = t_ds;
    dt.clear_depth = 0;
    dt.load_op = SDL_GPU_LOADOP_CLEAR;
    if (!t_peel_made)
        px = 0;
    dt.store_op = ao || rt || mo || px ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    dt.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
    dt.stencil_store_op = ao || rt ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    dt.clear_stencil = 0;
    /* (section 117: the motion vectors' pass reads the depth after everything; section 175: the layers of
     * the translucent list read it after the traced light or the occlusion, so the pass that goes on
     * after either keeps it too: a driver may really drop what it was told it need not keep) */
    const SDL_GPUStoreOp ds_after = mo ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    const SDL_GPUStoreOp ds_mid = mo || px ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
    float zs = f->zmax > 0 ? 1.0f / (f->zmax * 1.0001f) : 1.0f;
    /* (section 118: and this frame's shift of the 3D scene, and the projection that goes with it) */
    float vu[8] = { (float)f->w, (float)f->h, zs, col_bright, f->jitter[0], f->jitter[1], 0, 0 };
    const float jproj[4] = { f->proj[0], f->proj[1] + f->jitter[0], f->proj[2], f->proj[3] + f->jitter[1] };

    /* 1. the background plane */
    scene_background(cmd, rp, f, ds);

    /* the scene's uniforms, its buffers, and the target pictures its states may name */
    scene_fu fu;
    scene_fu_set(&fu, f, ds);
    if (boost_on()) {           /* section 186: the frame's own scene, not a pass into a texture */
        fu.p2[0] = boost_k[0];
        fu.p2[1] = boost_k[1];
        fu.p2[2] = boost_k[2];
        fu.p2[3] = 1.0f;
    }
    scene_bufs sb_ = { b_vert, b_state, b_vol, b_lit, b_lights, { { NULL, NULL } }, ds, 0 };
    scene_pass_pictures(&sb_, -1, under);

    /* 2. opaque and punch-through; 4. translucent (after the volumes) */
    int px_any = 0;
    for (Uint32 i = 0; px && i < f->ndraws && px_any < 2; i++)
        if (f->draws[i].list == 2)              /* (two triangles at least: one has no order) */
            px_any += f->draws[i].count >= 6 ? 2 : 1;
    for (int phase = 0; phase < 2; phase++) {
        if (phase == 1 && px_any >= 2) {
            /* Section 166: the translucent list by layers from the back. A layer: the farthest piece at each
             * pixel that is nearer than the layer before, found in a depth buffer of the layer's own, then
             * every piece at that depth drawn, blended, in the list's order. After the last layer, what is
             * nearer than it in the triangles' order, as the whole list was drawn before. */
            SDL_EndGPURenderPass(rp);
            SDL_GPUColorTargetInfo lc = ct;
            lc.load_op = SDL_GPU_LOADOP_LOAD;
            lc.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPUDepthStencilTargetInfo ld;
            SDL_zero(ld);
            ld.clear_depth = 1;
            ld.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            ld.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            ld.store_op = SDL_GPU_STOREOP_STORE;
            for (int k = 0; k < px; k++) {
                ld.texture = t_peel[k & 1];
                ld.load_op = SDL_GPU_LOADOP_CLEAR;
                rp = SDL_BeginGPURenderPass(cmd, &lc, 1, &ld);
                sb_.pass[VIEW_GPU_TARGETS].texture = t_ds;
                sb_.pass[VIEW_GPU_TARGETS + 1].texture = k ? t_peel[(k - 1) & 1] : t_none;
                sb_.var = 1;
                fu.p1[3] = 1u | (k ? 0u : 16u) | col_bright_bit;
                scene_lists(cmd, rp, f, 1, &sb_, &fu, vu, up ? 1 : 0);
                SDL_EndGPURenderPass(rp);
                ld.load_op = SDL_GPU_LOADOP_LOAD;
                rp = SDL_BeginGPURenderPass(cmd, &lc, 1, &ld);
                sb_.pass[VIEW_GPU_TARGETS + 1].texture = t_none;
                sb_.var = 2;
                fu.p1[3] = 2u | col_bright_bit;
                scene_lists(cmd, rp, f, 1, &sb_, &fu, vu, up ? 1 : 0);
                SDL_EndGPURenderPass(rp);
            }
            dt.load_op = SDL_GPU_LOADOP_LOAD;
            dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            dt.store_op = ds_after;
            dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            rp = SDL_BeginGPURenderPass(cmd, &lc, 1, &dt);
            sb_.pass[VIEW_GPU_TARGETS].texture = t_none;
            sb_.pass[VIEW_GPU_TARGETS + 1].texture = t_peel[(px - 1) & 1];
            sb_.var = 0;
            fu.p1[3] = 3u | col_bright_bit;
            stat_px_frames++;
        }
        scene_lists(cmd, rp, f, phase, &sb_, &fu, vu, up ? 1 : 0);
        if (phase == 0 && f->nvols && f->shadow_scale < 256 && !rt)
            scene_shadows(cmd, rp, f, &sb_, vu);        /* 3. the opaque list's volumes, then the shadow */
        if (phase == 0 && rt) {
            /* The traced light (section 74), where the ambient occlusion would go in: into the
             * second color target the picture as it is, then, where bit 3 is set, the picture
             * times the light's ratio with the reflections; the translucent list goes on there. */
            SDL_EndGPURenderPass(rp);
            /* Section 152: a picture short of its frame. The traced pictures are the frame's own, so the
             * solid 3D scene is drawn once more as the vectors' pass draws it, with each vertex's place in
             * the frame itself: a pixel then knows where its point is in the traced pictures */
            int ahead = ahb && t_ahead && tw_t < 1.0f && tween_rays_on;
            if (ahead) {
                SDL_GPUColorTargetInfo at;
                SDL_zero(at);
                at.texture = t_ahead;
                at.load_op = SDL_GPU_LOADOP_CLEAR;
                at.store_op = SDL_GPU_STOREOP_STORE;
                at.clear_color = (SDL_FColor){ 0, 0, 1, 1 };
                rp = SDL_BeginGPURenderPass(cmd, &at, 1, NULL);
                SDL_BindGPUGraphicsPipeline(rp, pl_ahead);
                SDL_GPUBufferBinding two[2] = { { b_vert, 0 }, { b_ahead, 0 } };
                SDL_BindGPUVertexBuffers(rp, 0, two, 2);
                SDL_GPUTextureSamplerBinding depth = { t_ds, smp_texel };
                fs_bind(rp, &depth, 1);
                SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
                float mu[4] = { zs, 0.0f, MO_DEPTH_NEAR, 1.0f };
                SDL_PushGPUFragmentUniformData(cmd, 0, mu, sizeof mu);
                for (Uint32 i = 0; i < f->ndraws; i++)
                    if (f->draws[i].list != 2 && f->draws[i].solid)
                        SDL_DrawGPUPrimitives(rp, f->draws[i].count, 1, f->draws[i].first, 0);
                SDL_EndGPURenderPass(rp);
                stat_ahead++;
            }
            /* Section 156: what the water mirrors, in such a picture: where a point before the frame's eye
             * is before this picture's, which stands between the frame before (view.h, cam_was) and the
             * frame as the vertices do: by tw_t of the way */
            float cam[12] = { 0 };
            const int cam_ok = ahead && f->cam_was_ok && t_reach && tween_mirror_on;
            if (cam_ok) {
                for (int r = 0; r < 3; r++) {
                    for (int c = 0; c < 3; c++)
                        cam[4 * r + c] = (1.0f - tw_t) * f->cam_was[3 * c + r] + (r == c ? tw_t : 0.0f);
                    cam[4 * r + 3] = (1.0f - tw_t) * f->cam_was[9 + r];
                }
                stat_mirror_cam++;
            }
            ct.texture = t_color2;
            ct.load_op = SDL_GPU_LOADOP_DONT_CARE;
            dt.load_op = SDL_GPU_LOADOP_LOAD;
            dt.stencil_load_op = SDL_GPU_LOADOP_LOAD;
            dt.store_op = ds_mid;
            dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            SDL_GPUTextureSamplerBinding five[6] = { { t_color, smp_texel }, { t_light, smp_texel }, { t_refl, smp_texel },
                                                     { t_reach, smp_texel }, { t_ds, smp_texel },
                                                     { ahead ? t_ahead : t_color, smp_texel } };
            if (rdiv > 1) {
                /* A traced picture smaller than this one (section 76). The depth buffer is read,
                 * so it is no target of the first pass: the traced light filled in over the whole
                 * picture (rt_fill.frag). The pass that goes on then puts the picture as it was
                 * back where bit 3 is not set. */
                rp = SDL_BeginGPURenderPass(cmd, &ct, 1, NULL);
                SDL_BindGPUGraphicsPipeline(rp, pl_rt_fill);
                fs_bind(rp, five, 6);
                float fu[24] = { jproj[0], jproj[1], jproj[2], jproj[3], ds, zs, (float)rw / (float)tw,
                                 (float)rh / (float)th, ahead ? 1.0f : 0.0f, cam_ok ? 1.0f : 0.0f, 0, 0 };
                SDL_memcpy(fu + 12, cam, sizeof cam);
                SDL_PushGPUFragmentUniformData(cmd, 0, fu, sizeof fu);
                rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
                SDL_EndGPURenderPass(rp);
                ct.load_op = SDL_GPU_LOADOP_LOAD;
                rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
                SDL_BindGPUGraphicsPipeline(rp, pl_copy_flat);
                SDL_SetGPUStencilReference(rp, 0);
                fs_bind(rp, five, 1);
                rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
            } else {
                rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
                SDL_BindGPUGraphicsPipeline(rp, pl_copy);
                fs_bind(rp, five, 1);
                rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
                SDL_BindGPUGraphicsPipeline(rp, pl_rt_apply);
                SDL_SetGPUStencilReference(rp, 8);
                SDL_GPUTextureSamplerBinding four[5] = { five[0], five[1], five[2], five[5],
                                                         { cam_ok ? t_reach : t_color, smp_texel } };
                fs_bind(rp, four, 5);
                float au[20] = { ahead ? ds : 0.0f, cam_ok ? 1.0f : 0.0f, 0, 0, jproj[0], jproj[1], jproj[2], jproj[3] };
                SDL_memcpy(au + 8, cam, sizeof cam);
                SDL_PushGPUFragmentUniformData(cmd, 0, au, sizeof au);
                rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
            }
        }
        if (phase == 0 && ao) {
            /* The ambient occlusion (section 73), between the solid lists and the translucent one.
             * The pass ends so that the depth buffer can be read: the occlusion out of it, then
             * smoothed; the pass that goes on multiplies it into the picture where bit 3 is set. */
            SDL_EndGPURenderPass(rp);
            SDL_GPUColorTargetInfo at;
            SDL_zero(at);
            at.texture = t_ao;
            at.load_op = SDL_GPU_LOADOP_DONT_CARE;
            at.store_op = SDL_GPU_STOREOP_STORE;
            rp = SDL_BeginGPURenderPass(cmd, &at, 1, NULL);
            SDL_BindGPUGraphicsPipeline(rp, pl_ao);
            SDL_GPUTextureSamplerBinding depth = { t_ds, smp_texel };
            fs_bind(rp, &depth, 1);
            float au[8] = { jproj[0], jproj[1], jproj[2], jproj[3], ds, zs, AO_RADIUS, AO_STRENGTH };
            SDL_PushGPUFragmentUniformData(cmd, 0, au, sizeof au);
            rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
            SDL_EndGPURenderPass(rp);
            at.texture = t_ao_smooth;
            rp = SDL_BeginGPURenderPass(cmd, &at, 1, NULL);
            SDL_BindGPUGraphicsPipeline(rp, pl_ao_blur);
            SDL_GPUTextureSamplerBinding two[2] = { { t_ao, smp_texel }, { t_ds, smp_texel } };
            fs_bind(rp, two, 2);
            rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
            SDL_EndGPURenderPass(rp);
            ct.load_op = SDL_GPU_LOADOP_LOAD;
            dt.load_op = SDL_GPU_LOADOP_LOAD;
            dt.stencil_load_op = SDL_GPU_LOADOP_LOAD;
            dt.store_op = ds_mid;
            dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            rp = SDL_BeginGPURenderPass(cmd, &ct, 1, &dt);
            SDL_BindGPUGraphicsPipeline(rp, pl_ao_apply);
            SDL_SetGPUStencilReference(rp, 8);
            SDL_GPUTextureSamplerBinding smooth = { t_ao_smooth, smp_texel };
            fs_bind(rp, &smooth, 1);
            rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
        }
    }
    SDL_EndGPURenderPass(rp);
    t_final = rt ? t_color2 : t_color;
    if (mo && t_motion) {
        /* Motion vectors (section 117): the solid lists' 3D scene once more, with where each vertex was.
         * The depth buffer is read, not drawn into: a pixel takes the triangle whose depth it holds */
        SDL_GPUColorTargetInfo mt[2];
        SDL_zeroa(mt);
        mt[0].texture = t_motion;
        mt[0].load_op = SDL_GPU_LOADOP_CLEAR;
        mt[0].store_op = SDL_GPU_STOREOP_STORE;
        if (mo == 2)
            mt[0].clear_color = (SDL_FColor){ 128.0f / 255.0f, 128.0f / 255.0f, 0, 1 };
        if (mo == 3)
            mt[0].clear_color = (SDL_FColor){ 0, 0, 0, 1 };
        mt[1] = mt[0];                  /* section 118: the depth beside them (a test's picture has the one target) */
        mt[1].texture = t_mdepth;
        mt[1].clear_color = (SDL_FColor){ 0, 0, 0, 0 };
        rp = SDL_BeginGPURenderPass(cmd, mt, mo == 1 ? 2 : 1, NULL);
        SDL_BindGPUGraphicsPipeline(rp, pl_motion[mo >= 2]);
        SDL_GPUBufferBinding two[2] = { { b_vert, 0 }, { b_mv, 0 } };
        SDL_BindGPUVertexBuffers(rp, 0, two, 2);
        SDL_GPUTextureSamplerBinding depth = { t_ds, smp_texel };
        fs_bind(rp, &depth, 1);
        SDL_PushGPUVertexUniformData(cmd, 0, vu, sizeof vu);
        float mu[4] = { zs, mo == 2 ? MO_SHOW_STEPS : mo == 3 ? -1.0f : 0.0f, MO_DEPTH_NEAR, 0 };
        SDL_PushGPUFragmentUniformData(cmd, 0, mu, sizeof mu);
        for (Uint32 i = 0; i < f->ndraws; i++)
            if (f->draws[i].list != 2 && f->draws[i].solid)
                SDL_DrawGPUPrimitives(rp, f->draws[i].count, 1, f->draws[i].first, 0);
        SDL_EndGPURenderPass(rp);
        if (mo >= 2)
            t_final = t_motion;
        /* Section 120: a cut by what the frame holds (cut_ask), or because the frame its vectors point
         * back to was never drawn here (a frame dropped between: whoever gathers pictures has not the one
         * these vectors speak of). A frame without a 3D scene is none */
        int gap = f->mv_jobs && f->mv_from && f->mv_from != cut_drawn_frame;
        cut_last = pkt->cut || gap;
        if (tween_prev > 0.0f && cut_drawn_frame == f->frame)   /* section 147: this frame's second picture */
            cut_last = gap = 0;
        /* Section 165: a few frames dropped are no cut to an upscaler. Its pictures are of the frame
         * drawn last, some frames further back than these vectors speak of, so they are stretched by
         * that many frames (a straight line through the dropped ones) and what it gathered is kept.
         * Dropping it at every such frame, on a PC that does not keep up, showed a raw picture many
         * times a second between the gathered ones */
        up_reset = cut_last;
        up_span = 1.0f;
        if (gap && !pkt->cut && up_span_on && cut_drawn_frame && f->frame > f->mv_from) {
            unsigned own = f->frame - f->mv_from, back = f->frame - cut_drawn_frame;
            if (back > own && back <= UP_SPAN_MAX * own) {
                up_span = (float)back / (float)own;
                up_reset = 0;
                stat_up_span++;
            }
        }
        cut_drawn_frame = f->frame;
        stat_cut += (unsigned)cut_last;
        stat_cut_gap += (unsigned)(gap && !pkt->cut);
        stat_mo_frames++;
        stat_mo_jobs += f->mv_jobs;
        stat_mo_found += f->mv_found;
        if (!f->mv_from)
            stat_mo_first++;
    }
    fin_w = tw;
    fin_h = th;
    if (up) {
        /* Section 119: the picture as drawn, onto the shown size's target (here an upscaler's work goes);
         * then the 2D layer over the 3D, at that size, by the lists' order and with a depth buffer of
         * its own (those triangles are nearer than what is under them: over_sort) */
        SDL_GPUColorTargetInfo ot;
        SDL_zero(ot);
        ot.texture = t_out;
        ot.load_op = SDL_GPU_LOADOP_DONT_CARE;
        ot.store_op = SDL_GPU_STOREOP_STORE;
        /* Section 121: the upscaler's turn. What was drawn so far is sent (the renderer's own command
         * buffer), the upscaler's commands follow it on the queue and write its picture, and the rest of
         * the frame goes into the caller's command buffer: that picture, copied pixel for pixel onto the
         * shown size's target in the plain one's place. A frame it cannot do is brought up the plain way */
        SDL_GPUTexture *shown = t_final;
        int fold = 0;
        if (cmd != late) {
            /* section 184: a float picture has colors over white and the upscaler takes 0 to 1: it is given
             * the picture folded (upscale.frag), and its own is unfolded as it is copied below */
            fold = dl && col_bright != 0.0f && t_enc;
            if (fold) {
                SDL_GPUColorTargetInfo et;
                SDL_zero(et);
                et.texture = t_enc;
                et.load_op = SDL_GPU_LOADOP_DONT_CARE;
                et.store_op = SDL_GPU_STOREOP_STORE;
                rp = SDL_BeginGPURenderPass(cmd, &et, 1, NULL);
                SDL_BindGPUGraphicsPipeline(rp, pl_up);
                SDL_GPUTextureSamplerBinding ef = { t_final, smp_texel };
                fs_bind(rp, &ef, 1);
                float eu[4] = { 1.0f / (float)tw, 1.0f / (float)th, 1.0f, 0 };
                SDL_PushGPUFragmentUniformData(cmd, 0, eu, sizeof eu);
                rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
                SDL_EndGPURenderPass(rp);
            }
            Uint64 ic = !dl ? 0 : fold ? us_image(dl_slot[DL_ENC]) : us_image(dl_slot[t_final == t_color2 ? DL_COLOR2 : DL_COLOR]), im = dl ? us_image(dl_slot[DL_MOTION]) : 0,
                   id = dl ? us_image(dl_slot[DL_DEPTH]) : 0, io = dl ? us_image(dl_slot[DL_OUT]) : 0;
            SDL_SubmitGPUCommandBuffer(cmd);
            dl_own = NULL;
            cmd = late;
            char why[160] = "";
            if (dl && (us_kind ? fsr_frame : dlss_frame)(ic, id, im, io, tw, th, ow, oh, dl_level, f->jitter[0] * ds, f->jitter[1] * ds, ds * dl_mv_test * up_span, ds * dl_mv_test * up_span, up_reset, why,
                                 sizeof why)) {
                shown = t_dlss;
                stat_dl_frames++;
            } else {
                if (dl && !stat_dl_plain)
                    SDL_Log("gpu_render: the upscaler did not take a frame (vertical blank %u: %s): brought up the plain way%s",
                            f->frame, why, us_ready() ? "; said once" : ", and so from here on");
                stat_dl_plain++;
            }
        }
        rp = SDL_BeginGPURenderPass(cmd, &ot, 1, NULL);
        SDL_BindGPUGraphicsPipeline(rp, pl_up);
        SDL_GPUTextureSamplerBinding from = { shown, shown == t_dlss ? smp_texel : smp_linear };
        fs_bind(rp, &from, 1);
        float uu[4] = { 1.0f / (float)ow, 1.0f / (float)oh, fold && shown == t_dlss ? 2.0f : 0.0f, 0 };
        SDL_PushGPUFragmentUniformData(cmd, 0, uu, sizeof uu);
        rect(cmd, rp, 0, 0, (float)f->w, (float)f->h, f);
        SDL_EndGPURenderPass(rp);
        ot.load_op = SDL_GPU_LOADOP_LOAD;
        SDL_GPUDepthStencilTargetInfo od;
        SDL_zero(od);
        od.texture = t_ods;
        od.clear_depth = 0;
        od.load_op = SDL_GPU_LOADOP_CLEAR;
        od.store_op = SDL_GPU_STOREOP_DONT_CARE;
        od.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
        od.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        rp = SDL_BeginGPURenderPass(cmd, &ot, 1, &od);
        const float os = (float)ow / (float)f->w;
        scene_fu ofu;
        scene_fu_set(&ofu, f, os);
        scene_bufs ob = sb_;
        ob.scale = os;
        scene_lists(cmd, rp, f, 0, &ob, &ofu, vu, 2);
        scene_lists(cmd, rp, f, 1, &ob, &ofu, vu, 2);
        SDL_EndGPURenderPass(rp);
        t_final = t_out;
        fin_w = ow;
        fin_h = oh;
        stat_up_frames++;
    }
    have_picture = 1;
    last_frame = f->frame;
    stat_frames++;
    if (f->nv / 3 > stat_max_tris)
        stat_max_tris = f->nv / 3;
    if (f->translucent_volumes)
        stat_tvol_frames++;
}

/* Section 122, before a frame is drawn: the upscaler started once, on the shared device; what it works on
 * switched on while it runs and put back when it does not; and whether this frame can go through it */
static void dl_settle(const view_gpu_frame *f)
{
    if (dl_want && !dl_tried) {
        char why[240];
        dl_tried = 1;
        us_kind = dl_kind;
        if (shader_dxil) {
            /* sections 173 and 174: the upscalers on SDL's Direct3D 12 device */
            if (!dx_ok)
                SDL_snprintf(why, sizeof why, "SDL's Direct3D 12 device is not known to the game");
            dl_on = dx_ok && (us_kind ? fsr_start_dx(dx_dev, dx_queue, dl_models, why, sizeof why)
                                       : dlss_start_dx(dx_dev, dx_queue, dl_models, dl_data, why, sizeof why));
        } else {
            share_look("the upscaler");
            if (!share_ok)
                SDL_snprintf(why, sizeof why, "the renderer's device is not shared: the pass-through is not in place");
            dl_on = share_ok && us_start(&share, dl_models, dl_data, why, sizeof why);
        }
        if (dl_on)
            SDL_Log("gpu_render: %s started on the renderer's device; its %s from %s", us_name(), us_kind ? "libraries" : "model", dl_models);
        else
            SDL_Log("gpu_render: no upscaler of %s (%s): the picture is drawn as without", us_kind ? "AMD's" : "NVIDIA's", why);
    }
    /* (the other maker's asked for after this run's started: neither runs; at the game's next start it does) */
    static int said_other;
    if (dl_want && dl_tried && dl_kind != us_kind && !said_other) {
        said_other = 1;
        SDL_Log("gpu_render: %s is asked for now, and this run started with the other maker's: it is used from the "
                "game's next start; until then the picture is drawn as without", dl_kind ? "AMD's upscaler" : "NVIDIA's upscaler");
    }
    int run = dl_want && dl_on && us_ready() && dl_kind == us_kind;
    if (run && !dl_forced) {
        dl_save_mo = mo_want;
        dl_save_jit = jit_mode;
        dl_save_up = up_want;
        dl_save_ratio = up_ratio;
        if (mo_want != 1)
            gpu_render_motion(1);
        jit_mode = 1;
        if (!up_want) {
            up_want = 1;
            up_ratio = dl_ratio;
        }
        dl_forced = 1;
    } else if (run && !dl_save_up && up_ratio != dl_ratio) {
        up_ratio = dl_ratio;        /* another level while it runs */
    } else if (!run && dl_forced) {
        gpu_render_motion(dl_save_mo);
        jit_mode = dl_save_jit;
        up_want = dl_save_up;
        up_ratio = dl_save_ratio;
        dl_forced = 0;
    }
    dl_skip = dl_forced && !(f->mv && f->nmv == f->nv && f->nv);
}

SDL_GPUTexture *gpu_render_frame(SDL_GPUCommandBuffer *cmd, Uint32 *w, Uint32 *h, unsigned *frame, unsigned upto)
{
    SDL_LockMutex(lock);
    int r = -1, got = -1, second = 0;
    float t_now = tw_pace ? 1.0f : tween_t, t_prev = 0.0f;
    for (int i = 0; i < pk_nwait; i++)
        if (pk[pk_wait[i]].f.frame <= upto)
            got = i;
    /* sections 145 and 149: the pace. A frame in hand (drawn short of its place by the call before) is
     * drawn again a step on, whatever waits; a newer frame is taken when the step goes past it */
    if (tw_pace) {
        tw_pos += tw_step;
        if (tw_hold >= 0 && (tw_pos <= 1.0f + TW_NEAR || got < 0)) {
            second = 1;
            got = -1;
            r = tw_hold;
            t_now = tw_pos < 1.0f - TW_NEAR ? tw_pos : 1.0f;
            t_prev = tw_last;
        } else if (got >= 0) {
            /* (tw_pos is 1 where no frame is in hand: what is over is the step.) Section 181: a step can be
             * longer than a frame now. Past the next frame's own place too, with two waiting, the newest is
             * taken at what is over that; with one, the place stops at that frame as it is */
            t_now = tw_pos - 1.0f;
            if (t_now > 1.0f + TW_NEAR && got > 0)
                t_now -= 1.0f;
            if (!(t_now < 1.0f - TW_NEAR))
                t_now = 1.0f;
            if (t_now < 0.05f)
                t_now = 0.05f;
            t_prev = tw_hold >= 0 ? tw_last - 1.0f : 0.0f;
            tw_hold = -1;
        }
        tw_pos = t_now;
    }
    tween_kind = 0;
    if (got >= 0) {
        stat_replaced += (unsigned)got;         /* the ones before it are passed over */
        r = pk_reading = pk_wait[got];
        for (int i = got + 1; i < pk_nwait; i++)
            pk_wait[i - got - 1] = pk_wait[i];
        pk_nwait -= got + 1;
    }
    SDL_UnlockMutex(lock);
    if (r >= 0) {
        /* section 118: this frame's shift of the 3D scene, in the target's pixels: none, the next of a
         * sequence's places within a pixel of the picture (Halton's, bases 2 and 3), or a test's own */
        float j[2] = { 0, 0 };
        if (jit_mode == 1) {
            /* section 176: the place follows the machine's count of frames, so a frame passed over undrawn does
             * not move every later frame's place (a run is then the same picture each time); with pictures
             * in between (tw_pace) a frame is drawn more than once, each time at the next place */
            unsigned n = (tw_pace ? jit_n++ : (jit_n = pk[r].serial + 1u) - 1u) % JIT_PHASES + 1;
            float a = 0, b = 0, fa = 0.5f, fb = 1.0f / 3.0f;
            for (unsigned k = n; k; k /= 2, fa *= 0.5f)
                a += fa * (float)(k % 2);
            for (unsigned k = n; k; k /= 3, fb /= 3.0f)
                b += fb * (float)(k % 3);
            j[0] = (a - 0.5f);
            j[1] = (b - 0.5f);
        } else if (jit_mode == 2) {
            j[0] = jit_fixed[0];
            j[1] = jit_fixed[1];
        }
        /* (section 119: the places are within a pixel of the picture as drawn, which can be smaller than the one shown) */
        /* sections 121 and 122: the upscaler, and whether this frame goes through it (one that does not is
         * not shifted) */
        dl_settle(&pk[r].f);
        if (dl_skip)
            j[0] = j[1] = 0;
        const float dsc = (float)scale * (up_want && up_can && !dl_skip ? up_ratio : 1.0f);
        pk[r].f.jitter[0] = (jit_last[0] = j[0]) / dsc;
        pk[r].f.jitter[1] = (jit_last[1] = j[1]) / dsc;
        /* with it, the frame's first part goes into a command buffer of the renderer's own, sent before
         * the upscaler's commands (draw); what is left of one draw did not send is sent here */
        dl_own = dl_on && us_ready() && up_want && up_can && !dl_skip && mo_want == 1 ? SDL_AcquireGPUCommandBuffer(gpu) : NULL;
        tween_use = t_now;
        tween_prev = t_prev;
        tween_did = 0;
        draw(dl_own ? dl_own : cmd, cmd, &pk[r]);
        if (dl_own) {
            SDL_SubmitGPUCommandBuffer(dl_own);
            dl_own = NULL;
        }
        SDL_LockMutex(lock);
        if (tw_pace && tween_did && t_now < 1.0f) {
            tw_hold = r;                /* (pk_reading stays r) */
            pk[r].up_end = 0;           /* its texels are uploaded: the next draw of it takes none */
            tw_last = t_now;
            stat_tw_half++;
            tween_kind = 1;
        } else {
            tw_hold = -1;
            pk_reading = -1;
            tw_pos = tw_last = 1.0f;    /* (a cut and a frame with no 3D scene are drawn as they are too) */
            tween_kind = second ? 2 : 3;
            if (second)
                stat_tw_full++;
            else if (tw_pace)
                stat_tw_whole++;
        }
        SDL_UnlockMutex(lock);
    }
    *w = fin_w;
    *h = fin_h;
    *frame = last_frame;
    return have_picture ? t_final : NULL;
}

void gpu_render_counts(unsigned *submitted, unsigned *replaced)
{
    SDL_LockMutex(lock);
    *submitted = stat_submitted;
    *replaced = stat_replaced;
    SDL_UnlockMutex(lock);
}

void gpu_render_stats(unsigned *frames, unsigned *max_tris, unsigned *tvol)
{
    *frames = stat_frames;
    *max_tris = stat_max_tris;
    *tvol = stat_tvol_frames;
}

void gpu_render_quit(void)
{
    if (!gpu)
        return;
    /* section 121: the upscaler's own things first (its views of the textures released below). NGX is
     * started once a run: a renderer started again draws without it */
    us_stop();
    if (t_dlss)
        SDL_ReleaseGPUTexture(gpu, t_dlss);
    t_dlss = NULL;
    dl_on = t_dl_made = t_dlo_made = 0;
    for (int i = 0; i < DL_SLOTS; i++)
        dl_slot[i] = -1;
    for (int a = 0; a < 2; a++)             /* section 166 */
        for (int d = 0; d < 64; d++) {
            if (pl_layer[a][d])
                SDL_ReleaseGPUGraphicsPipeline(gpu, pl_layer[a][d]);
            pl_layer[a][d] = NULL;
        }
    for (int i = 0; i < 2; i++) {
        if (t_peel[i])
            SDL_ReleaseGPUTexture(gpu, t_peel[i]);
        t_peel[i] = NULL;
    }
    t_peel_made = 0;
    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 8; b++)
            for (int c = 0; c < 2; c++)
                for (int d = 0; d < 64; d++)
                    if (pl_scene[a][b][c][d])
                        SDL_ReleaseGPUGraphicsPipeline(gpu, pl_scene[a][b][c][d]);
    SDL_GPUGraphicsPipeline *pls[] = { pl_bg, pl_vol, pl_resolve, pl_shadow, pl_ao, pl_ao_blur, pl_ao_apply, pl_copy, pl_rt_apply,
                                       pl_rt_fill, pl_copy_flat };
    hdr_free();
    for (int i = 0; i < 11; i++)
        if (pls[i])
            SDL_ReleaseGPUGraphicsPipeline(gpu, pls[i]);
    SDL_GPUShader *shs[] = { sh_scene_v, sh_scene_f, sh_vol_v, sh_rect_v, sh_bg_f, sh_const_f, sh_ao_f, sh_ao_blur_f,
                             sh_ao_apply_f, sh_copy_f, sh_rt_apply_f, sh_rt_fill_f };
    for (int i = 0; i < 12; i++)
        if (shs[i])
            SDL_ReleaseGPUShader(gpu, shs[i]);
    SDL_GPUBuffer *bs[] = { b_tex, b_vert, b_state, b_vol, b_lit, b_lights };
    for (int i = 0; i < 6; i++)         /* was 4: the two of lighting on the GPU were never released */
        if (bs[i])
            SDL_ReleaseGPUBuffer(gpu, bs[i]);
    if (xfer)
        SDL_ReleaseGPUTransferBuffer(gpu, xfer);
    if (t_color)
        SDL_ReleaseGPUTexture(gpu, t_color);
    if (t_ds)
        SDL_ReleaseGPUTexture(gpu, t_ds);
    if (t_ao)
        SDL_ReleaseGPUTexture(gpu, t_ao);
    if (t_ao_smooth)
        SDL_ReleaseGPUTexture(gpu, t_ao_smooth);
    if (smp_texel)
        SDL_ReleaseGPUSampler(gpu, smp_texel);
    /* the passes into textures: the machine's thread draws them itself until a renderer is there again */
    view_host_gpu_passes(0);
    view_host_rt_mirror(0);
    for (int k = 0; k < VIEW_GPU_TARGETS; k++) {
        if (t_pass[k])
            SDL_ReleaseGPUTexture(gpu, t_pass[k]);
        if (t_pass_ds[k])
            SDL_ReleaseGPUTexture(gpu, t_pass_ds[k]);
        t_pass[k] = t_pass_ds[k] = NULL;
        t_pass_w[k] = t_pass_h[k] = 0;
        if (t_under[k])
            SDL_ReleaseGPUTexture(gpu, t_under[k]);
        t_under[k] = NULL;
        t_under_w[k] = t_under_h[k] = 0;
    }
    if (t_none)
        SDL_ReleaseGPUTexture(gpu, t_none);
    t_none = NULL;
    /* motion vectors (section 117; the wish stays) */
    for (int i = 0; i < 2; i++) {
        if (pl_motion[i])
            SDL_ReleaseGPUGraphicsPipeline(gpu, pl_motion[i]);
        pl_motion[i] = NULL;
    }
    if (pl_ahead)
        SDL_ReleaseGPUGraphicsPipeline(gpu, pl_ahead);
    if (t_ahead)
        SDL_ReleaseGPUTexture(gpu, t_ahead);
    if (b_ahead)
        SDL_ReleaseGPUBuffer(gpu, b_ahead);
    pl_ahead = NULL;
    t_ahead = NULL;
    b_ahead = NULL;
    b_ahead_size = 0;
    t_ahead_made = rt_traced_ok = 0;
    if (sh_mo_v)
        SDL_ReleaseGPUShader(gpu, sh_mo_v);
    if (sh_mo_f)
        SDL_ReleaseGPUShader(gpu, sh_mo_f);
    if (b_mv)
        SDL_ReleaseGPUBuffer(gpu, b_mv);
    if (t_motion)
        SDL_ReleaseGPUTexture(gpu, t_motion);
    if (t_mdepth)
        SDL_ReleaseGPUTexture(gpu, t_mdepth);
    /* section 119 (the wish stays) */
    if (pl_up)
        SDL_ReleaseGPUGraphicsPipeline(gpu, pl_up);
    if (sh_up_f)
        SDL_ReleaseGPUShader(gpu, sh_up_f);
    if (smp_linear)
        SDL_ReleaseGPUSampler(gpu, smp_linear);
    if (t_out)
        SDL_ReleaseGPUTexture(gpu, t_out);
    if (t_ods)
        SDL_ReleaseGPUTexture(gpu, t_ods);
    pl_up = NULL;
    sh_up_f = NULL;
    smp_linear = NULL;
    t_out = t_ods = NULL;
    t_ow = t_oh = fin_w = fin_h = 0;
    up_can = 0;
    sh_mo_v = sh_mo_f = NULL;
    b_mv = NULL;
    t_motion = t_mdepth = NULL;
    b_mv_size = 0;
    mo_can = t_mo_made = 0;
    SDL_GPUBuffer *pbs[] = { bp_vert, bp_state, bp_vol, bp_lit, bp_lights };
    for (int i = 0; i < 5; i++)
        if (pbs[i])
            SDL_ReleaseGPUBuffer(gpu, pbs[i]);
    bp_vert = bp_state = bp_vol = bp_lit = bp_lights = NULL;
    bp_vert_size = bp_state_size = bp_vol_size = bp_lit_size = bp_lights_size = 0;
    if (xfer_p)
        SDL_ReleaseGPUTransferBuffer(gpu, xfer_p);
    xfer_p = NULL;
    xfer_p_size = 0;
    pl_ao = pl_ao_blur = pl_ao_apply = NULL;
    sh_ao_f = sh_ao_blur_f = sh_ao_apply_f = NULL;
    t_ao = t_ao_smooth = NULL;
    smp_texel = NULL;
    ao_can = t_ao_made = 0;
    /* the ray tracing's device goes with the renderer's (the wish stays: the next start takes it up) */
    if (rt_run)
        rt_run->stop();
    rt_run = NULL;
    rt_failed = rt_whole = t_rt_made = ds_sampled = 0;
    rt_said_level = -1;
    SDL_GPUTexture *more[] = { t_color2, t_light, t_refl, t_reach, t_enc };
    for (int i = 0; i < 5; i++)
        if (more[i])
            SDL_ReleaseGPUTexture(gpu, more[i]);
    t_color2 = t_light = t_refl = t_reach = t_final = t_enc = NULL;
    t_slot[0] = t_slot[1] = t_slot[2] = -1;
    share_ok = share_tried = rt_on_share = t_shared_made = t_remake = 0;
    if (xfer_rt)
        SDL_ReleaseGPUTransferBuffer(gpu, xfer_rt);
    xfer_rt = NULL;
    xfer_rt_size = 0;
    pl_copy = pl_rt_apply = pl_rt_fill = pl_copy_flat = NULL;
    sh_copy_f = sh_rt_apply_f = sh_rt_fill_f = NULL;
    /* all of it gone, for a start again on this device or another (the
     * lock, the frames handed over and the counts stay) */
    SDL_zeroa(pl_scene);
    pl_bg = pl_vol = pl_resolve = pl_shadow = NULL;
    sh_scene_v = sh_scene_f = sh_vol_v = sh_rect_v = sh_bg_f = sh_const_f = NULL;
    b_tex = b_vert = b_state = b_vol = b_lit = b_lights = NULL;
    b_vert_size = b_state_size = b_vol_size = b_lit_size = b_lights_size = 0;
    xfer = NULL;
    xfer_size = 0;
    t_color = t_ds = NULL;
    t_w = t_h = 0;
    have_picture = 0;
    gpu = NULL;
}
