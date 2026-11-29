/* Meshes kept on the card: a frame's plan (rt.h; docs/design.md section 116). Nothing of any graphics
 * API: which strip records are kept, the pools their triangles lie in as the model has them, what the
 * frame needs of each (its matrices, its strip record, what it is to the rays), and the triangles of
 * every other record as the eye sees them.
 *
 * A record is known by its fingerprint (view.h: its vertices' bytes, their count, the format). One that
 * a frame shortly before had too is kept from then on: what the game does not work out anew each frame
 * (most of a stage, and the fighters' rigid pieces) is found so within two frames, and what it does work
 * out anew never has the same fingerprint twice and goes the old way. A record is kept once whatever
 * else the frame holds: what the game leaves out of a frame (it draws what the eye can see) changes
 * nothing in the pools. Kept records stay until the pools are full; then everything is dropped and
 * found again. */
#include "rt.h"
#include "view.h"

#include <string.h>

enum { E_NONE, E_SEEN, E_KEPT, E_NEVER };
typedef struct entry {
    Uint64 name;
    Uint32 bytes;               /* its vertices' */
    Uint16 size, format;
    Uint32 seen;                /* the plan it was last in */
    Uint32 first, ntri;         /* kept: in the pools */
    Uint8 state;                /* E_SEEN: not kept (yet); E_NEVER: not to be kept (no triangle, or triangles with
                                 * and without colors of their own, which are two kinds to the rays) */
} entry;

#define SLOTS 32768u            /* a power of two */
#define NEW_TRIS 16384u         /* triangles newly kept in one frame, about: a stage comes in over a few frames */
#define SEEN_FOR 8u             /* plans a record that is not kept is remembered for */
#define DROP_APART 300u         /* plans between two drops of everything at least */

static SDL_AtomicInt wish;
static entry *table;
static Uint32 used, now, kfill, last_drop;
static int drop_next, full;
static float *kpos;
static rt_mtri *ktri;
static view_rt_tri *flat, *tmp;
static size_t flat_cap, tmp_cap;
static rt_inst *insts;
static rt_keep_use *uses;
static float *pts;
static size_t pts_cap;
static unsigned stat_frames, stat_kept, stat_drops;
static double stat_share;

void rt_keep_set(int on)
{
    SDL_SetAtomicInt(&wish, on != 0);
}

int rt_keep_on(void)
{
    return SDL_GetAtomicInt(&wish);
}

void rt_keep_drop(void)
{
    drop_next = 1;
}

static Uint32 fail_at;

void rt_keep_fail_at(unsigned plan)
{
    fail_at = plan;
}

void rt_keep_stats(unsigned *frames, double *kept_share, unsigned *records, unsigned *drops)
{
    *frames = stat_frames;
    *kept_share = stat_frames ? stat_share / stat_frames : 0;
    *records = stat_kept;
    *drops = stat_drops;
}

static int room_for(void **p, size_t *cap, size_t need, size_t size)
{
    if (need <= *cap)
        return 0;
    size_t c = *cap ? *cap : 4096;
    while (c < need)
        c *= 2;
    void *n = SDL_realloc(*p, c * size);
    if (!n)
        return -1;
    *p = n;
    *cap = c;
    return 0;
}

static entry *find(const view_rt_job *j)
{
    Uint32 bytes = j->count * (Uint32)j->size;
    for (Uint32 i = (Uint32)(j->name ^ j->name >> 32) & (SLOTS - 1);; i = (i + 1) & (SLOTS - 1)) {
        entry *e = &table[i];
        if (e->state == E_NONE) {
            if (used >= SLOTS - 2)
                return NULL;
            e->name = j->name;
            e->bytes = bytes;
            e->size = j->size;
            e->format = j->format;
            e->state = E_SEEN;
            e->seen = 0;
            used++;
            return e;
        }
        if (e->name == j->name && e->bytes == bytes && e->size == j->size && e->format == j->format)
            return e;
    }
}

/* the records that are neither kept nor seen of late are forgotten: what the game works out anew each
 * frame leaves one behind a frame */
static void sweep(void)
{
    static entry *old;
    if (!old && !(old = SDL_malloc(SLOTS * sizeof *old)))
        return;
    memcpy(old, table, SLOTS * sizeof *old);
    memset(table, 0, SLOTS * sizeof *table);
    used = 0;
    for (Uint32 k = 0; k < SLOTS; k++) {
        const entry *e = &old[k];
        if (e->state == E_NONE || (e->state != E_KEPT && now - e->seen > SEEN_FOR))
            continue;
        for (Uint32 i = (Uint32)(e->name ^ e->name >> 32) & (SLOTS - 1);; i = (i + 1) & (SLOTS - 1))
            if (table[i].state == E_NONE) {
                table[i] = *e;
                used++;
                break;
            }
    }
}

/* Record ji is kept from now on if it can be: its triangles as the model has them into the pools. cols:
 * what it was taken to be to the rays went by its format: do its vertices have colors of their own.
 * 1: kept */
static int keep(const view_gpu_frame *f, Uint32 ji, int cols, entry *e, Uint32 *budget)
{
    const view_rt_job *j = &f->rt_jobs[ji];
    if (room_for((void **)&tmp, &tmp_cap, (size_t)j->count + 1, sizeof *tmp))
        return 0;
    Uint32 n = view_rt_job_tris(f, ji, 1, tmp), k = 0;
    for (Uint32 i = 0; i < n; i++) {
        const view_rt_tri *t = &tmp[i];
        const float *a = t->v[0].p, *b = t->v[1].p, *c = t->v[2].p;
        float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
        float nx = e1[1] * e2[2] - e1[2] * e2[1], ny = e1[2] * e2[0] - e1[0] * e2[2], nz = e1[0] * e2[1] - e1[1] * e2[0];
        if (!(nx * nx + ny * ny + nz * nz > 1e-24f))
            continue;       /* a zero triangle: nothing to the rays (rt_scene.c's rule, in the model's space here) */
        if (((t->v[0].col | t->v[1].col | t->v[2].col) != 0) != cols) {
            e->state = E_NEVER;     /* two kinds to the rays in one record: the old way, from now on */
            return 0;
        }
        tmp[k++] = *t;
    }
    if (!k) {
        e->state = E_NEVER;
        return 0;
    }
    if (k > *budget && *budget != NEW_TRIS)
        return 0;           /* another frame's */
    if (kfill + k > RT_KEEP_TRIS) {
        full = 1;
        return 0;
    }
    for (Uint32 i = 0; i < k; i++) {
        const view_rt_tri *t = &tmp[i];
        float *p = kpos + (size_t)(kfill + i) * 9;
        rt_mtri *o = &ktri[kfill + i];
        for (int c = 0; c < 3; c++) {
            const view_rt_vertex *v = &t->v[c];
            memcpy(p + c * 3, v->p, 3 * sizeof(float));
            o->n[c] = (Uint32)(Uint8)(Sint8)v->n[0] | (Uint32)(Uint8)(Sint8)v->n[1] << 8 | (Uint32)(Uint8)(Sint8)v->n[2] << 16;
            o->col[c] = v->col;
            o->uv[c * 2] = v->uv[0];
            o->uv[c * 2 + 1] = v->uv[1];
        }
        o->ofs = t->v[0].ofs;
    }
    e->state = E_KEPT;
    e->first = kfill;
    e->ntri = k;
    kfill += k;
    *budget = k > *budget ? 0 : *budget - k;
    stat_kept++;
    return 1;
}

int rt_keep_plan(const view_gpu_frame *f, rt_plan *pl)
{
    SDL_zerop(pl);
    if (!table) {
        table = SDL_calloc(SLOTS, sizeof *table);
        kpos = SDL_malloc((size_t)RT_KEEP_TRIS * 9 * sizeof *kpos);
        ktri = SDL_malloc((size_t)RT_KEEP_TRIS * sizeof *ktri);
        insts = SDL_malloc(RT_KEEP_RECS * sizeof *insts);
        uses = SDL_malloc(RT_KEEP_RECS * sizeof *uses);
        if (!table || !kpos || !ktri || !insts || !uses) {
            SDL_free(table);
            table = NULL;       /* (the others are asked for again with it) */
            return SDL_SetError("ray tracing: no memory for the kept meshes"), -1;
        }
    }
    now++;
    if (fail_at && now == fail_at)
        return SDL_SetError("ray tracing: a fault a test asked for, in a frame's plan"), -1;
    if (full && now - last_drop >= DROP_APART)
        drop_next = 1;          /* the pools are full: everything is dropped, and what is in use is found again */
    if (drop_next) {
        memset(table, 0, SLOTS * sizeof *table);
        used = kfill = 0;
        drop_next = full = 0;
        last_drop = now;
        pl->flush = 1;
        stat_drops++;
    } else if (used > SLOTS / 2 || !(now & 255)) {
        sweep();
    }
    size_t most = 0;
    for (Uint32 i = 0; i < f->nrt_strips; i++)
        most += f->rt_jobs[i].count;
    if (room_for((void **)&flat, &flat_cap, most + 1, sizeof *flat))
        return SDL_SetError("ray tracing: no memory for a frame's triangles"), -1;
    Uint32 nflat = 0, ninst = 0, npts = 0, budget = NEW_TRIS, new_first = kfill;
    size_t all = 0, kept = 0;
    for (Uint32 ji = 0; ji < f->nrt_strips; ji++) {
        const view_rt_job *j = &f->rt_jobs[ji];
        if (!j->count || j->xf >= f->nrt_xf)
            continue;
        /* what it is to the rays, by its format: do its vertices have colors of their own */
        int cols = (j->format >> 6 & 1) && !(j->format >> 8 & 1);
        Uint32 fl;
        int g = rt_scene_class(f, ji, cols, &fl);
        if (g < 0)
            continue;           /* not in the rays' way whatever its triangles: a blend that only adds light */
        entry *e = find(j);
        Uint32 before = e ? e->seen : 0;
        if (e)
            e->seen = now;
        /* (the water's plane is worked out from its triangles: the old way) */
        int may = e && !(fl & RT_TRI_MIRROR);
        if (may && e->state == E_SEEN && before && before != now && now - before <= SEEN_FOR && !full)
            keep(f, ji, cols, e, &budget);
        if (may && e->state == E_KEPT && ninst < RT_KEEP_RECS) {
            const float *m = f->rt_xf[j->xf].m, *nm = f->rt_xf[j->xf].n;
            rt_inst *in = &insts[ninst];
            /* a corner goes through the vertex matrix, and x and z are turned round into the game's view
             * space (rt_scene_fill does the same to the triangles the old way) */
            for (int c = 0; c < 4; c++) {
                in->m[0][c] = -m[c * 3];
                in->m[1][c] = m[c * 3 + 1];
                in->m[2][c] = -m[c * 3 + 2];
            }
            for (int r = 0; r < 3; r++) {
                in->n[r][0] = nm[r * 3];
                in->n[r][1] = nm[r * 3 + 1];
                in->n[r][2] = nm[r * 3 + 2];
                in->n[r][3] = 0;
            }
            in->base = e->first;
            in->job = ji;
            in->flags = fl;
            in->kind = 1;
            uses[ninst].ntri = e->ntri;
            uses[ninst].group = (Uint8)g;
            ninst++;
            kept += e->ntri;
            all += e->ntri;
            if (g < 2) {
                /* a fighter's: its corners as the eye sees them, for the fighters' box (the same sums in
                 * the same order as view_rt_job_tris and rt_scene_fill make for the old way) */
                if (room_for((void **)&pts, &pts_cap, (size_t)npts + (size_t)e->ntri * 3 + 1, 3 * sizeof *pts))
                    return SDL_SetError("ray tracing: no memory for the fighters' corners"), -1;
                const float *fp = kpos + (size_t)e->first * 9;
                for (Uint32 c = 0; c < e->ntri * 3; c++, fp += 3) {
                    float x = fp[0] * m[0] + fp[1] * m[3] + fp[2] * m[6] + m[9];
                    float y = fp[0] * m[1] + fp[1] * m[4] + fp[2] * m[7] + m[10];
                    float z = fp[0] * m[2] + fp[1] * m[5] + fp[2] * m[8] + m[11];
                    float *q = pts + (size_t)npts++ * 3;
                    q[0] = -x;
                    q[1] = y;
                    q[2] = -z;
                }
            }
            continue;
        }
        Uint32 n = view_rt_job_tris(f, ji, 0, flat + nflat);
        nflat += n;
        all += n;
    }
    pl->flat = flat;
    pl->nflat = nflat;
    pl->insts = insts;
    pl->uses = uses;
    pl->ninst = ninst;
    pl->new_first = new_first;
    pl->new_ntri = kfill - new_first;
    pl->kpos = kpos;
    pl->ktri = ktri;
    pl->pts = pts;
    pl->npts = npts;
    stat_frames++;
    if (all)
        stat_share += (double)kept / (double)all;
    return 0;
}
