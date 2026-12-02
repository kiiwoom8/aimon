/*
 * aimon_rig.c - 2D skeletal rig runtime (see aimon_rig.h and docs/RIG.md).
 *
 * Layout of this file:
 *   1. loaded-rig structures and the bounds-checked binary reader / loader.
 *   2. clip sampling (linear, Catmull-Rom Hermite, step; loop clips wrap).
 *   3. state: play, crossfade, procedural layers (breath, look, noise, springs), world transforms.
 *   4. renderer: linear blend skinning, textured triangles, 4x4 coverage on edge pixels, banded.
 */
#include "aimon_rig.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NAME_LEN 24
#define MAX_DIM 16384
#define PI_F 3.14159265f

#if defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE
#endif

/* ---------- 1. loaded structures and loader ---------- */

typedef struct {
    char name[NAME_LEN + 1];
    int parent;
    AimonRigXf rest;
    float spring_k, spring_d;
    AimonRigMat inv_bind;           /* inverse of the rest world transform */
} RigBone;

typedef struct {
    char name[NAME_LEN + 1];
    int def_att;
} RigSlot;

typedef struct {
    float x, y, u, v;
    int b0, b1;
    float w0, w1;
} RigVert;

typedef struct {
    char name[NAME_LEN + 1];
    int slot;
    uint32_t nv, nt;
    RigVert *verts;
    uint16_t *idx;                  /* nt*3 */
} RigAtt;

typedef struct { float t, v; uint32_t interp; } RigKey;

typedef struct {
    int kind, target;
    uint32_t nkeys;
    RigKey *keys;
} RigTrack;

typedef struct {
    char name[NAME_LEN + 1];
    float duration;
    int loop;
    uint32_t ntracks;
    RigTrack *tracks;
} RigClip;

struct AimonRig {
    int canvas_w, canvas_h;
    float pivot_x, pivot_y;
    int atlas_w, atlas_h;
    uint8_t *atlas;                 /* premultiplied BGRA */
    int nbones, nslots, natts, nclips;
    RigBone *bones;
    RigSlot *slots;
    RigAtt *atts;
    RigClip *clips;
    int i_chest, i_spine, i_head, i_eyes, i_tail1;   /* procedural targets by name, -1 when absent */
};

/* Reader: any overrun sets bad and returns zeros, so the loader checks once per record. */
typedef struct { const uint8_t *p; size_t len, pos; int bad; } Rd;

static size_t rd_left(const Rd *r) { return r->bad ? 0 : r->len - r->pos; }

static const uint8_t *rd_take(Rd *r, size_t n)
{
    const uint8_t *q;
    if (r->bad || n > r->len - r->pos) { r->bad = 1; return NULL; }
    q = r->p + r->pos;
    r->pos += n;
    return q;
}

static uint32_t rd_u32(Rd *r)
{
    const uint8_t *q = rd_take(r, 4);
    if (!q) return 0;
    return (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24;
}

static int32_t rd_i32(Rd *r) { return (int32_t)rd_u32(r); }

static float rd_f32(Rd *r)
{
    uint32_t u = rd_u32(r);
    float f;
    memcpy(&f, &u, 4);
    if (!isfinite(f)) { r->bad = 1; return 0; }
    return f;
}

static unsigned rd_u8(Rd *r)
{
    const uint8_t *q = rd_take(r, 1);
    return q ? q[0] : 0;
}

static unsigned rd_u16(Rd *r)
{
    const uint8_t *q = rd_take(r, 2);
    return q ? (unsigned)q[0] | (unsigned)q[1] << 8 : 0;
}

static void rd_name(Rd *r, char *dst)
{
    const uint8_t *q = rd_take(r, NAME_LEN);
    if (!q) { dst[0] = 0; return; }
    memcpy(dst, q, NAME_LEN);
    dst[NAME_LEN] = 0;
}

/* Count read from the file: reject it before allocating when count*rec cannot fit in what is left. */
static int rd_count(Rd *r, uint32_t *n, size_t rec, uint32_t cap)
{
    *n = rd_u32(r);
    if (r->bad || *n > cap) return 0;
    if (rec && (uint64_t)*n * rec > rd_left(r)) return 0;
    return 1;
}

static AimonRigMat mat_mul(const AimonRigMat *p, const AimonRigMat *l)
{
    AimonRigMat o;
    o.a = p->a * l->a + p->c * l->b;
    o.b = p->b * l->a + p->d * l->b;
    o.c = p->a * l->c + p->c * l->d;
    o.d = p->b * l->c + p->d * l->d;
    o.tx = p->a * l->tx + p->c * l->ty + p->tx;
    o.ty = p->b * l->tx + p->d * l->ty + p->ty;
    return o;
}

/* translate(x,y) * rotate(rot + extra) * scale(sx,sy) */
static AimonRigMat xf_mat(const AimonRigXf *x, float extra_rot)
{
    float r = (x->rot + extra_rot) * (PI_F / 180.0f);
    float c = cosf(r), s = sinf(r);
    AimonRigMat m;
    m.a = c * x->sx; m.b = s * x->sx;
    m.c = -s * x->sy; m.d = c * x->sy;
    m.tx = x->x; m.ty = x->y;
    return m;
}

static int mat_inv(const AimonRigMat *m, AimonRigMat *o)
{
    float det = m->a * m->d - m->b * m->c;
    if (!(fabsf(det) > 1e-9f)) return 0;
    o->a = m->d / det; o->b = -m->b / det;
    o->c = -m->c / det; o->d = m->a / det;
    o->tx = -(o->a * m->tx + o->c * m->ty);
    o->ty = -(o->b * m->tx + o->d * m->ty);
    return 1;
}

void aimon_rig_free(AimonRig *rig)
{
    int i;
    uint32_t j;
    if (!rig) return;
    for (i = 0; i < rig->natts; i++) { free(rig->atts[i].verts); free(rig->atts[i].idx); }
    for (i = 0; i < rig->nclips; i++) {
        for (j = 0; j < rig->clips[i].ntracks; j++) free(rig->clips[i].tracks[j].keys);
        free(rig->clips[i].tracks);
    }
    free(rig->bones); free(rig->slots); free(rig->atts); free(rig->clips); free(rig->atlas);
    free(rig);
}

static int find_bone(const AimonRig *rig, const char *name)
{
    int i;
    for (i = 0; i < rig->nbones; i++) if (!strcmp(rig->bones[i].name, name)) return i;
    return -1;
}

static int load_atts(AimonRig *rig, Rd *r)
{
    uint32_t n, i, j;
    if (!rd_count(r, &n, 32, 4096)) return 0;
    rig->atts = (RigAtt *)calloc(n ? n : 1, sizeof(RigAtt));
    if (!rig->atts) return 0;
    rig->natts = (int)n;                      /* set first so free releases partial work */
    for (i = 0; i < n; i++) {
        RigAtt *a = &rig->atts[i];
        int32_t slot;
        rd_name(r, a->name);
        slot = rd_i32(r);
        if (r->bad || slot < 0 || slot >= rig->nslots) return 0;
        a->slot = slot;
        if (!rd_count(r, &a->nv, 32, AIMON_RIG_MAX_VERTS) || a->nv == 0) return 0;
        a->verts = (RigVert *)malloc(a->nv * sizeof(RigVert));
        if (!a->verts) return 0;
        for (j = 0; j < a->nv; j++) {
            RigVert *v = &a->verts[j];
            int32_t b0, b1;
            v->x = rd_f32(r); v->y = rd_f32(r); v->u = rd_f32(r); v->v = rd_f32(r);
            b0 = rd_i32(r); b1 = rd_i32(r);
            v->w0 = rd_f32(r); v->w1 = rd_f32(r);
            if (r->bad || b0 < 0 || b0 >= rig->nbones || b1 < -1 || b1 >= rig->nbones) return 0;
            if (b1 < 0) { v->w0 = 1.0f; v->w1 = 0.0f; }
            v->b0 = b0; v->b1 = b1;
        }
        if (!rd_count(r, &a->nt, 6, AIMON_RIG_MAX_TRIS)) return 0;
        a->idx = (uint16_t *)malloc((a->nt ? a->nt : 1) * 3 * sizeof(uint16_t));
        if (!a->idx) return 0;
        for (j = 0; j < a->nt * 3; j++) {
            unsigned k = rd_u16(r);
            if (r->bad || k >= a->nv) return 0;
            a->idx[j] = (uint16_t)k;
        }
    }
    return !r->bad;
}

static int load_clips(AimonRig *rig, Rd *r)
{
    uint32_t n, i, j, k;
    if (!rd_count(r, &n, 36, 4096)) return 0;
    rig->clips = (RigClip *)calloc(n ? n : 1, sizeof(RigClip));
    if (!rig->clips) return 0;
    rig->nclips = (int)n;
    for (i = 0; i < n; i++) {
        RigClip *c = &rig->clips[i];
        uint32_t loop, ntracks;
        rd_name(r, c->name);
        c->duration = rd_f32(r);
        loop = rd_u32(r);
        if (r->bad || c->duration < 0 || loop > 1) return 0;
        c->loop = (int)loop;
        if (!rd_count(r, &ntracks, 12, 65535)) return 0;
        c->tracks = (RigTrack *)calloc(ntracks ? ntracks : 1, sizeof(RigTrack));
        if (!c->tracks) return 0;
        c->ntracks = ntracks;                 /* set after the alloc so free sees a valid array */
        for (j = 0; j < ntracks; j++) {
            RigTrack *t = &c->tracks[j];
            unsigned kind = rd_u8(r);
            float lastt = 0;
            rd_take(r, 3);
            t->target = rd_i32(r);
            if (r->bad || kind > 7) return 0;
            t->kind = (int)kind;
            if (kind <= 4 && (t->target < 0 || t->target >= rig->nbones)) return 0;
            if (kind == 5 && (t->target < 0 || t->target >= rig->nslots)) return 0;
            if (!rd_count(r, &t->nkeys, 12, 1u << 20)) { t->nkeys = 0; return 0; }
            t->keys = (RigKey *)malloc((t->nkeys ? t->nkeys : 1) * sizeof(RigKey));
            if (!t->keys) { t->nkeys = 0; return 0; }
            for (k = 0; k < t->nkeys; k++) {
                RigKey *key = &t->keys[k];
                key->t = rd_f32(r); key->v = rd_f32(r); key->interp = rd_u32(r);
                if (r->bad || key->interp > 2 || key->t < lastt) return 0;
                lastt = key->t;
                if (kind == 5) {      /* attachment index: -1 or one that belongs to the slot */
                    int a = (int)floorf(key->v + 0.5f);
                    if (a < -1 || a >= rig->natts) return 0;
                    if (a >= 0 && rig->atts[a].slot != t->target) return 0;
                    key->v = (float)a;
                }
            }
        }
    }
    return 1;
}

AimonRig *aimon_rig_load(const void *data, size_t len)
{
    Rd rd, *r = &rd;
    AimonRig *rig;
    uint32_t n, i, aw, ah;
    uint64_t atlas_bytes;
    const uint8_t *q;

    if (!data || len < 8) return NULL;
    rd.p = (const uint8_t *)data; rd.len = len; rd.pos = 0; rd.bad = 0;
    q = rd_take(r, 4);
    if (!q || memcmp(q, "AIRG", 4)) return NULL;
    if (rd_u32(r) != 1) return NULL;
    rig = (AimonRig *)calloc(1, sizeof(AimonRig));
    if (!rig) return NULL;

    n = rd_u32(r); i = rd_u32(r);
    if (r->bad || n < 1 || i < 1 || n > MAX_DIM || i > MAX_DIM) goto fail;
    rig->canvas_w = (int)n; rig->canvas_h = (int)i;
    rig->pivot_x = rd_f32(r); rig->pivot_y = rd_f32(r);
    aw = rd_u32(r); ah = rd_u32(r);
    if (r->bad || aw < 1 || ah < 1 || aw > MAX_DIM || ah > MAX_DIM) goto fail;
    atlas_bytes = (uint64_t)aw * ah * 4;
    if (atlas_bytes > rd_left(r)) goto fail;
    rig->atlas_w = (int)aw; rig->atlas_h = (int)ah;
    rig->atlas = (uint8_t *)malloc((size_t)atlas_bytes);
    if (!rig->atlas) goto fail;
    memcpy(rig->atlas, rd_take(r, (size_t)atlas_bytes), (size_t)atlas_bytes);

    /* bones */
    if (!rd_count(r, &n, 56, AIMON_RIG_MAX_BONES)) goto fail;
    rig->bones = (RigBone *)calloc(n ? n : 1, sizeof(RigBone));
    if (!rig->bones) goto fail;
    rig->nbones = (int)n;
    {
        AimonRigMat rest_world[AIMON_RIG_MAX_BONES];
        for (i = 0; i < n; i++) {
            RigBone *b = &rig->bones[i];
            AimonRigMat m;
            rd_name(r, b->name);
            b->parent = rd_i32(r);
            b->rest.x = rd_f32(r); b->rest.y = rd_f32(r); b->rest.rot = rd_f32(r);
            b->rest.sx = rd_f32(r); b->rest.sy = rd_f32(r);
            b->spring_k = rd_f32(r); b->spring_d = rd_f32(r);
            if (r->bad || b->parent < -1 || b->parent >= (int)i) goto fail;
            if (b->spring_k < 0 || b->spring_d < 0) goto fail;
            m = xf_mat(&b->rest, 0);
            rest_world[i] = b->parent >= 0 ? mat_mul(&rest_world[b->parent], &m) : m;
            if (!mat_inv(&rest_world[i], &b->inv_bind)) goto fail;   /* zero scale: cannot skin */
        }
    }

    /* slots */
    if (!rd_count(r, &n, 28, AIMON_RIG_MAX_SLOTS)) goto fail;
    rig->slots = (RigSlot *)calloc(n ? n : 1, sizeof(RigSlot));
    if (!rig->slots) goto fail;
    rig->nslots = (int)n;
    for (i = 0; i < n; i++) {
        rd_name(r, rig->slots[i].name);
        rig->slots[i].def_att = rd_i32(r);
        if (r->bad) goto fail;
    }

    if (!load_atts(rig, r)) goto fail;
    for (i = 0; i < (uint32_t)rig->nslots; i++) {   /* defaults need the attachment table */
        int d = rig->slots[i].def_att;
        if (d < -1 || d >= rig->natts) goto fail;
        if (d >= 0 && rig->atts[d].slot != (int)i) goto fail;
    }
    if (!load_clips(rig, r)) goto fail;

    rig->i_chest = find_bone(rig, "chest"); rig->i_spine = find_bone(rig, "spine");
    rig->i_head = find_bone(rig, "head"); rig->i_eyes = find_bone(rig, "eyes");
    rig->i_tail1 = find_bone(rig, "tail1");
    return rig;
fail:
    aimon_rig_free(rig);
    return NULL;
}

/* ---------- introspection ---------- */

void aimon_rig_canvas(const AimonRig *rig, int *w, int *h, float *px, float *py)
{
    if (w) *w = rig->canvas_w;
    if (h) *h = rig->canvas_h;
    if (px) *px = rig->pivot_x;
    if (py) *py = rig->pivot_y;
}
int aimon_rig_bone_count(const AimonRig *rig) { return rig->nbones; }
const char *aimon_rig_bone_name(const AimonRig *rig, int i)
{ return i >= 0 && i < rig->nbones ? rig->bones[i].name : NULL; }
int aimon_rig_slot_count(const AimonRig *rig) { return rig->nslots; }
const char *aimon_rig_slot_name(const AimonRig *rig, int i)
{ return i >= 0 && i < rig->nslots ? rig->slots[i].name : NULL; }
int aimon_rig_attachment_count(const AimonRig *rig) { return rig->natts; }
const char *aimon_rig_attachment_name(const AimonRig *rig, int i)
{ return i >= 0 && i < rig->natts ? rig->atts[i].name : NULL; }
int aimon_rig_clip_count(const AimonRig *rig) { return rig->nclips; }
const char *aimon_rig_clip_name(const AimonRig *rig, int i)
{ return i >= 0 && i < rig->nclips ? rig->clips[i].name : NULL; }
int aimon_rig_clip_loops(const AimonRig *rig, int c)
{ return c >= 0 && c < rig->nclips ? rig->clips[c].loop : 0; }
float aimon_rig_clip_duration(const AimonRig *rig, int c)
{ return c >= 0 && c < rig->nclips ? rig->clips[c].duration : 0.0f; }

int aimon_rig_clip_index(const AimonRig *rig, const char *name)
{
    int i;
    if (!name) return -1;
    for (i = 0; i < rig->nclips; i++) if (!strcmp(rig->clips[i].name, name)) return i;
    return -1;
}

/* ---------- 2. clip sampling ---------- */

/* Key i of a track in an index space that continues past both ends: looping clips repeat the keys
 * every `dur` seconds, others clamp to the first/last key. */
static void key_at(const RigTrack *tr, int ne, int loop, float dur, int i, float *t, float *v)
{
    if (loop) {
        int w = i >= 0 ? i / ne : -((-i + ne - 1) / ne);
        int k = i - w * ne;
        *t = tr->keys[k].t + (float)w * dur;
        *v = tr->keys[k].v;
    } else {
        if (i < 0) i = 0;
        if (i > ne - 1) i = ne - 1;
        *t = tr->keys[i].t;
        *v = tr->keys[i].v;
    }
}

static float track_sample(const RigTrack *tr, int loop, float dur, float time)
{
    int n = (int)tr->nkeys, ne = n, k;
    float t = time, t0, v0, t1, v1, h, s;
    uint32_t interp;
    if (n == 0) return 0.0f;
    /* a last key sitting on the loop point duplicates the first one; drop it from the cycle */
    if (loop && n >= 2 && tr->keys[n - 1].t >= dur - 1e-5f) ne = n - 1;
    if (ne == 1) return tr->keys[0].v;
    if (loop) {
        if (dur <= 0) return tr->keys[0].v;
        if (t < tr->keys[0].t) t += dur;        /* before the first key: the wrap segment */
    } else {
        if (t <= tr->keys[0].t) return tr->keys[0].v;
        if (t >= tr->keys[n - 1].t) return tr->keys[n - 1].v;
    }
    k = 0;
    while (k < ne - 1 && t >= tr->keys[k + 1].t) k++;
    key_at(tr, ne, loop, dur, k, &t0, &v0);
    key_at(tr, ne, loop, dur, k + 1, &t1, &v1);
    interp = tr->keys[k].interp;
    h = t1 - t0;
    if (interp == 2 || h <= 1e-9f) return v0;
    s = (t - t0) / h;
    if (interp == 0) return v0 + (v1 - v0) * s;
    {   /* cubic Hermite, Catmull-Rom tangents through the neighbouring keys */
        float tm, vm, tp, vp, m0, m1, s2 = s * s, s3 = s2 * s;
        key_at(tr, ne, loop, dur, k - 1, &tm, &vm);
        key_at(tr, ne, loop, dur, k + 2, &tp, &vp);
        m0 = t1 - tm > 1e-9f ? (v1 - vm) / (t1 - tm) : 0.0f;
        m1 = tp - t0 > 1e-9f ? (vp - v0) / (tp - t0) : 0.0f;
        return (2 * s3 - 3 * s2 + 1) * v0 + (s3 - 2 * s2 + s) * h * m0 +
               (-2 * s3 + 3 * s2) * v1 + (s3 - s2) * h * m1;
    }
}

/* Attachment tracks are always step: the last key at or before `time`. */
static int att_sample(const RigTrack *tr, int loop, float time, int def)
{
    int k, found = -1;
    for (k = 0; k < (int)tr->nkeys; k++) if (tr->keys[k].t <= time) found = k;
    if (found < 0) {
        if (loop && tr->nkeys) found = (int)tr->nkeys - 1;
        else return def;
    }
    return (int)tr->keys[found].v;
}

static void rest_pose(const AimonRig *rig, AimonRigPose *p)
{
    int i;
    for (i = 0; i < rig->nbones; i++) p->bone[i] = rig->bones[i].rest;
    for (i = 0; i < rig->nslots; i++) p->att[i] = (int16_t)rig->slots[i].def_att;
    p->root_tx = p->root_ty = 0;
}

/* Clip offsets applied on top of the rest pose. clip < 0 gives the rest pose. */
static void clip_pose(const AimonRig *rig, int clip, float time, AimonRigPose *p)
{
    const RigClip *c;
    uint32_t j;
    rest_pose(rig, p);
    if (clip < 0 || clip >= rig->nclips) return;
    c = &rig->clips[clip];
    for (j = 0; j < c->ntracks; j++) {
        const RigTrack *tr = &c->tracks[j];
        float v;
        if (tr->kind == 5) {
            p->att[tr->target] = (int16_t)att_sample(tr, c->loop, time, p->att[tr->target]);
            continue;
        }
        v = track_sample(tr, c->loop, c->duration, time);
        switch (tr->kind) {
        case 0: p->bone[tr->target].rot += v; break;
        case 1: p->bone[tr->target].x += v; break;
        case 2: p->bone[tr->target].y += v; break;
        case 3: p->bone[tr->target].sx *= v; break;
        case 4: p->bone[tr->target].sy *= v; break;
        case 6: p->root_tx += v; break;
        default: p->root_ty += v; break;
        }
    }
}

/* ---------- 3. state ---------- */

static float smooth01(float s)
{
    if (s <= 0) return 0.0f;
    if (s >= 1) return 1.0f;
    return s * s * (3.0f - 2.0f * s);
}

static float lerpf(float a, float b, float w) { return a + (b - a) * w; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void pose_blend(const AimonRig *rig, const AimonRigPose *a, const AimonRigPose *b, float w,
                       AimonRigPose *o)
{
    int i;
    for (i = 0; i < rig->nbones; i++) {
        o->bone[i].x = lerpf(a->bone[i].x, b->bone[i].x, w);
        o->bone[i].y = lerpf(a->bone[i].y, b->bone[i].y, w);
        o->bone[i].rot = lerpf(a->bone[i].rot, b->bone[i].rot, w);
        o->bone[i].sx = lerpf(a->bone[i].sx, b->bone[i].sx, w);
        o->bone[i].sy = lerpf(a->bone[i].sy, b->bone[i].sy, w);
    }
    for (i = 0; i < rig->nslots; i++) o->att[i] = w > 0.5f ? b->att[i] : a->att[i];
    o->root_tx = lerpf(a->root_tx, b->root_tx, w);
    o->root_ty = lerpf(a->root_ty, b->root_ty, w);
}

void aimon_rig_state_init(AimonRigState *st, const AimonRig *rig, uint32_t seed)
{
    memset(st, 0, sizeof *st);
    st->clip = -1;
    st->seed = seed;
    rest_pose(rig, &st->base);
    st->prev = st->base;
    aimon_rig_step(rig, st, 0.0f, NULL);
}

void aimon_rig_play(AimonRigState *st, const AimonRig *rig, int clip, float blend_s)
{
    if (clip < 0 || clip >= rig->nclips) clip = -1;
    st->prev = st->base;                         /* the pose as last evaluated, blend included */
    st->clip = clip;
    st->time = 0;
    st->finished = 0;
    st->blend_t = 0;
    st->blend_total = blend_s > 1e-4f ? blend_s : 0.0f;
}

/* Smooth 1D value noise in -1..1 on an integer lattice hashed from seed and channel. */
static float lattice(uint32_t seed, int ch, int i)
{
    uint32_t h = seed ^ ((uint32_t)(ch + 1) * 0x9E3779B1u);
    h ^= (uint32_t)i * 0x85EBCA6Bu;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return (float)(h & 0xFFFFFF) / 8388607.5f - 1.0f;
}

static float vnoise(uint32_t seed, int ch, float x)
{
    float fl = floorf(x), f = x - fl;
    int i = (int)fl;
    f = f * f * (3.0f - 2.0f * f);
    return lerpf(lattice(seed, ch, i), lattice(seed, ch, i + 1), f);
}

/* Critically damped follow toward target, w = 1/time constant, integrated in substeps. */
static void follow(float *x, float *vel, float target, float w, float dt)
{
    int n = (int)ceilf(dt * 240.0f), s;
    float h;
    if (n < 1) return;
    h = dt / (float)n;
    for (s = 0; s < n; s++) {
        float acc = w * w * (target - *x) - 2.0f * w * *vel;
        *vel += acc * h;
        *x += *vel * h;
    }
}

/* Procedural layers on top of the blended clip pose, written into st->pose. */
static void pose_procedural(const AimonRig *rig, AimonRigState *st, float dt, const AimonRigInput *in)
{
    AimonRigPose *p = &st->pose;
    AimonRigInput def;
    float bs, lx, ly, rot;
    if (!in) { def.look_x = def.look_y = 0; def.breath = AIMON_RIG_BREATH_DEFAULT; in = &def; }

    /* breath: chest and spine, y slightly more than x */
    bs = sinf(2.0f * PI_F * 0.25f * st->breath_t) * in->breath;
    if (rig->i_chest >= 0) { p->bone[rig->i_chest].sx *= 1.0f + 0.7f * bs; p->bone[rig->i_chest].sy *= 1.0f + bs; }
    if (rig->i_spine >= 0) { p->bone[rig->i_spine].sx *= 1.0f + 0.7f * bs; p->bone[rig->i_spine].sy *= 1.0f + bs; }

    /* look-at: smoothed target (time constant 0.25 s); head turns up to 8 deg, eyes slide up to 1.5 px */
    lx = clampf(in->look_x, -1.0f, 1.0f);
    ly = clampf(in->look_y, -1.0f, 1.0f);
    follow(&st->look_x, &st->look_vx, lx, 4.0f, dt);
    follow(&st->look_y, &st->look_vy, ly, 4.0f, dt);
    rot = 8.0f * clampf(0.8f * st->look_x + 0.4f * st->look_y, -1.0f, 1.0f);
    if (rig->i_head >= 0) p->bone[rig->i_head].rot += rot;
    if (rig->i_eyes >= 0) p->bone[rig->i_eyes].x += 1.5f * clampf(st->look_x, -1.0f, 1.0f);

    /* noise: slow wander so two loops never look identical */
    if (rig->i_head >= 0) p->bone[rig->i_head].rot += 1.2f * vnoise(st->seed, 0, st->noise_t);
    if (rig->i_tail1 >= 0) p->bone[rig->i_tail1].rot += 2.0f * vnoise(st->seed, 1, st->noise_t);
}

static float wrap180(float a)
{
    while (a > 180.0f) a -= 360.0f;
    while (a < -180.0f) a += 360.0f;
    return a;
}

/* World transforms parent-first. A sprung bone keeps its world angle when the parent turns (the
 * lag: theta -= parent's angle change), then theta relaxes by theta'' = -k theta - d theta',
 * clamped to +-25 deg, and is added to the bone's local rotation. */
static void pose_world(const AimonRig *rig, AimonRigState *st, float dt)
{
    int i, s, n = (int)ceilf(dt * 240.0f);
    float h = n > 0 ? dt / (float)n : 0.0f;
    for (i = 0; i < rig->nbones; i++) {
        const RigBone *b = &rig->bones[i];
        AimonRigXf xf = st->pose.bone[i];
        AimonRigMat m;
        float extra = 0.0f;
        if (b->parent < 0) { xf.x += st->pose.root_tx; xf.y += st->pose.root_ty; }
        else if (b->spring_k > 0.0f) {
            const AimonRigMat *pw = &st->world[b->parent];
            float pwa = atan2f(pw->b, pw->a) * (180.0f / PI_F);
            float ang = st->spring_ang[i], vel = st->spring_vel[i];
            if (st->spring_ready) ang -= wrap180(pwa - st->spring_pwa[i]);
            st->spring_pwa[i] = pwa;
            for (s = 0; s < n; s++) {
                vel += (-b->spring_k * ang - b->spring_d * vel) * h;
                ang += vel * h;
            }
            if (ang > 25.0f) { ang = 25.0f; if (vel > 0) vel = 0; }
            if (ang < -25.0f) { ang = -25.0f; if (vel < 0) vel = 0; }
            st->spring_ang[i] = ang; st->spring_vel[i] = vel;
            extra = ang;
        }
        m = xf_mat(&xf, extra);
        st->world[i] = b->parent >= 0 ? mat_mul(&st->world[b->parent], &m) : m;
    }
    st->spring_ready = 1;
}

void aimon_rig_step(const AimonRig *rig, AimonRigState *st, float dt, const AimonRigInput *in)
{
    AimonRigPose cp;
    if (!(dt > 0.0f)) dt = 0.0f;                 /* also catches NaN */

    if (st->clip >= 0 && st->clip < rig->nclips) {
        const RigClip *c = &rig->clips[st->clip];
        st->time += dt;
        if (c->loop) st->time = c->duration > 0 ? fmodf(st->time, c->duration) : 0.0f;
        else if (st->time >= c->duration) { st->time = c->duration; st->finished = 1; }
    }
    clip_pose(rig, st->clip, st->time, &cp);
    if (st->blend_total > 0.0f) {
        float w;
        st->blend_t += dt;
        if (st->blend_t >= st->blend_total) st->blend_total = 0.0f;
        w = st->blend_total > 0.0f ? smooth01(st->blend_t / st->blend_total) : 1.0f;
        pose_blend(rig, &st->prev, &cp, w, &st->base);
    } else {
        st->base = cp;
    }

    st->breath_t = fmodf(st->breath_t + dt, 4.0f);
    st->noise_t += dt * 0.3f;
    st->pose = st->base;
    pose_procedural(rig, st, dt, in);
    pose_world(rig, st, dt);
}

/* The renderer is float-heavy: on 32-bit x86 GCC defaults to x87, which is about 1.5x slower here, so
 * this section asks for SSE2 (every x86 CPU since 2003; x86-64 and ARM builds need nothing). */
#if defined(__GNUC__) && !defined(__clang__) && defined(__i386__) && !defined(__SSE2__)
#pragma GCC push_options
#pragma GCC target("sse2,fpmath=sse")
#endif
/* ---------- 4. renderer ---------- */

/* Each attachment is drawn in bands of BAND_H pixel rows and up to CHUNK columns. Pixels a triangle
 * covers completely (the bulk of any mesh) are blended straight into the output: all 16 samples are
 * its own, so no other triangle of the mesh touches them. Pixels an edge crosses are accumulated
 * in integer 1/16-coverage units over the whole band and blended once at the band's end, so two
 * triangles sharing an edge never double-blend. Stack scratch only. */
#define BAND_H 16
#define CHUNK 512

typedef struct {
    uint8_t *dst;
    int w, by0, cx0, cx1;
    uint32_t *acc;                               /* BAND_H * CHUNK * 2 packed lanes, zero between bands */
    int rlo[BAND_H], rhi[BAND_H];                /* touched accumulator columns per band row */
} Band;

/* round(x / 255) for 0 <= x <= 65025 */
static inline int div255(int x) { x += 128; return (x + (x >> 8)) >> 8; }

/* Premultiplied "over" of colour c (BGRA 0..255) onto d. */
static inline void put_over(uint8_t *d, const int c[4])
{
    int a = c[3], k;
    if (a == 0) return;
    if (a == 255) { for (k = 0; k < 4; k++) d[k] = (uint8_t)c[k]; return; }
    for (k = 0; k < 4; k++) d[k] = (uint8_t)(c[k] + div255(d[k] * (255 - a)));
}

/* Bilinear sample of the premultiplied BGRA atlas (texel centres at +0.5, clamped at the border). */
static void sample_clamped(const AimonRig *rig, float u, float v, int c[4])
{
    int aw = rig->atlas_w, ah = rig->atlas_h, x0, y0, x1, y1, wx, wy, k;
    long gx, gy;
    const uint8_t *p, *q;
    gx = (long)((u - 0.5f) * 256.0f);                  /* 24.8 texel position; NaN/huge land at an end */
    gy = (long)((v - 0.5f) * 256.0f);
    if (gx < 0) gx = 0;
    if (gx > ((long)(aw - 1) << 8)) gx = (long)(aw - 1) << 8;
    if (gy < 0) gy = 0;
    if (gy > ((long)(ah - 1) << 8)) gy = (long)(ah - 1) << 8;
    x0 = (int)(gx >> 8); y0 = (int)(gy >> 8);
    wx = (int)(gx & 255); wy = (int)(gy & 255);
    x1 = x0 + 1 < aw ? x0 + 1 : x0;
    y1 = y0 + 1 < ah ? y0 + 1 : y0;
    p = rig->atlas + ((size_t)y0 * aw) * 4; q = rig->atlas + ((size_t)y1 * aw) * 4;
    for (k = 0; k < 4; k++) {
        int t = p[x0 * 4 + k] * (256 - wx) + p[x1 * 4 + k] * wx;
        int b = q[x0 * 4 + k] * (256 - wx) + q[x1 * 4 + k] * wx;
        c[k] = (t * (256 - wy) + b * wy + 32768) >> 16;
    }
}

/* Bilinear sample for edge pixels. The horizontal pass runs two colour channels per 32-bit word
 * (16-bit lanes, exact: 8-bit texels times weights summing to 256), the vertical pass is done per
 * lane. *e holds B and R, *o holds G and A, each lane 0..255. */
static inline void sample_lanes(const AimonRig *rig, float u, float v, uint32_t *e, uint32_t *o)
{
    const uint32_t M = 0x00FF00FFu;
    int aw = rig->atlas_w, ah = rig->atlas_h, mx = (aw - 1) << 8, my = (ah - 1) << 8, x0, y0, x1, y1;
    long gx = (long)(u * 256.0f - 128.0f), gy = (long)(v * 256.0f - 128.0f);
    uint32_t wx, wy, p00, p10, p01, p11, t, b;
    const uint8_t *p;
    if (gx < 0) gx = 0;
    if (gx > mx) gx = mx;
    if (gy < 0) gy = 0;
    if (gy > my) gy = my;
    x0 = (int)(gx >> 8); y0 = (int)(gy >> 8);
    wx = (uint32_t)(gx & 255); wy = (uint32_t)(gy & 255);
    x1 = x0 + (x0 < aw - 1); y1 = y0 + (y0 < ah - 1);
    p = rig->atlas;
    memcpy(&p00, p + ((size_t)y0 * aw + x0) * 4, 4); memcpy(&p10, p + ((size_t)y0 * aw + x1) * 4, 4);
    memcpy(&p01, p + ((size_t)y1 * aw + x0) * 4, 4); memcpy(&p11, p + ((size_t)y1 * aw + x1) * 4, 4);
    t = (p00 & M) * (256 - wx) + (p10 & M) * wx;
    b = (p01 & M) * (256 - wx) + (p11 & M) * wx;
    *e = ((((t & 0xFFFFu) * (256 - wy) + (b & 0xFFFFu) * wy + 32768) >> 16) & 0xFFu) |
         (((((t >> 16) * (256 - wy) + (b >> 16) * wy + 32768) >> 16) & 0xFFu) << 16);
    t = ((p00 >> 8) & M) * (256 - wx) + ((p10 >> 8) & M) * wx;
    b = ((p01 >> 8) & M) * (256 - wx) + ((p11 >> 8) & M) * wx;
    *o = ((((t & 0xFFFFu) * (256 - wy) + (b & 0xFFFFu) * wy + 32768) >> 16) & 0xFFu) |
         (((((t >> 16) * (256 - wy) + (b >> 16) * wy + 32768) >> 16) & 0xFFu) << 16);
}

/* Blend a run of fully covered pixels a..b of one row. (u,v) is the atlas position at the centre
 * of pixel a; it advances by (dudx,dvdx) per pixel. Runs that stay inside the atlas take a 16.16
 * fixed-point bilinear path; fully transparent texel quads are skipped. */
static void span_full(const AimonRig *rig, uint8_t *row, int a, int b, float u, float v,
                      float dudx, float dvdx)
{
    int aw = rig->atlas_w, ah = rig->atlas_h, px, c[4];
    float ue = u + dudx * (float)(b - a), ve = v + dvdx * (float)(b - a);
    uint8_t *d = row + a * 4;
    if (fabsf(u) < 30000.0f && fabsf(v) < 30000.0f && fabsf(ue) < 30000.0f && fabsf(ve) < 30000.0f) {
        int ufp = (int)(long)(u * 65536.0f) - 32768, vfp = (int)(long)(v * 65536.0f) - 32768;
        int du = (int)(long)(dudx * 65536.0f), dv = (int)(long)(dvdx * 65536.0f);
        int ufe = ufp + du * (b - a), vfe = vfp + dv * (b - a);
        int umax = ((aw - 1) << 16) - 4096, vmax = ((ah - 1) << 16) - 4096;
        if (ufp >= 4096 && ufe >= 4096 && ufp <= umax && ufe <= umax &&
            vfp >= 4096 && vfe >= 4096 && vfp <= vmax && vfe <= vmax) {
            const uint8_t *at = rig->atlas;
            for (px = a; px <= b; px++, d += 4, ufp += du, vfp += dv) {
                int ix = ufp >> 16, iy = vfp >> 16, wx = (ufp >> 8) & 255, wy = (vfp >> 8) & 255;
                const uint8_t *p = at + ((size_t)iy * aw + ix) * 4;
                const uint32_t M = 0x00FF00FFu;
                uint32_t p00, p10, p01, p11, t, bt;
                memcpy(&p00, p, 4); memcpy(&p10, p + 4, 4);
                memcpy(&p01, p + (size_t)aw * 4, 4); memcpy(&p11, p + (size_t)aw * 4 + 4, 4);
                if (!((p00 | p10 | p01 | p11) >> 24)) continue;      /* transparent quad */
                /* horizontal pass on two channels per word (exact), vertical pass per lane */
                t = (p00 & M) * (uint32_t)(256 - wx) + (p10 & M) * (uint32_t)wx;
                bt = (p01 & M) * (uint32_t)(256 - wx) + (p11 & M) * (uint32_t)wx;
                c[0] = (int)(((t & 0xFFFFu) * (uint32_t)(256 - wy) + (bt & 0xFFFFu) * (uint32_t)wy + 32768) >> 16);
                c[2] = (int)(((t >> 16) * (uint32_t)(256 - wy) + (bt >> 16) * (uint32_t)wy + 32768) >> 16);
                t = ((p00 >> 8) & M) * (uint32_t)(256 - wx) + ((p10 >> 8) & M) * (uint32_t)wx;
                bt = ((p01 >> 8) & M) * (uint32_t)(256 - wx) + ((p11 >> 8) & M) * (uint32_t)wx;
                c[1] = (int)(((t & 0xFFFFu) * (uint32_t)(256 - wy) + (bt & 0xFFFFu) * (uint32_t)wy + 32768) >> 16);
                c[3] = (int)(((t >> 16) * (uint32_t)(256 - wy) + (bt >> 16) * (uint32_t)wy + 32768) >> 16);
                put_over(d, c);
            }
            return;
        }
    }
    for (px = a; px <= b; px++, d += 4, u += dudx, v += dvdx) {
        sample_clamped(rig, u, v, c);
        put_over(d, c);
    }
}

/* A triangle edge with its endpoints ordered by y (ay < by). Two triangles sharing an edge build
 * identical Edge records, so they get identical crossings below. */
typedef struct { float ay, by, ax, dx, inv_dy; } Edge;

static int edge_make(Edge *e, float ax, float ay, float bx, float by)
{
    if (ay == by) return 0;                                    /* horizontal: never crossed */
    if (ay > by) { float tx = ax, ty = ay; ax = bx; ay = by; bx = tx; by = ty; }
    e->ay = ay; e->by = by; e->ax = ax; e->dx = bx - ax; e->inv_dy = 1.0f / (by - ay);
    return 1;
}

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* ceil(t) for |t| <= 1000 */
static inline int ceil_small(float t) { return (int)(((long)(t * 65536.0f) + 65535) >> 16); }

#define SUBROWS (BAND_H * 4)

/* Sub-row crossings of one edge in the current band. Sub-row s is the horizontal line
 * y = by0 + (s + 0.5) / 4. The edge crosses it for s0 <= s < s1 (half-open on y, so a triangle
 * above and one below a shared edge split the sub-rows exactly), at x = Xa + (s - sa) * step in
 * 16.16 px. Everything is derived from the Edge record and the band only, never from the
 * triangle, and runs through this one non-inlined body, so the two triangles on an edge compute
 * bit-identical x (x87 extended precision could otherwise differ between call sites). Crossings
 * for sub-rows slo..shi-1 are appended to xv[s][0..1], counts in xn[s]. */
static NOINLINE void edge_fill(const Edge *e, float by0, int slo, int shi, int32_t xv[SUBROWS][2],
                               uint8_t xn[SUBROWS])
{
    float t0 = clampf((e->ay - by0) * 4.0f - 0.5f, -1000.0f, 1000.0f);
    float t1 = clampf((e->by - by0) * 4.0f - 0.5f, -1000.0f, 1000.0f);
    int s0 = ceil_small(t0), s1 = ceil_small(t1), lo = imax(s0, slo), hi = imin(s1, shi);
    int sa, s;
    float slope;
    long long step, acc;
    int32_t xa;
    if (lo >= hi) return;
    sa = imax(s0, 0);
    slope = e->dx * e->inv_dy * 0.25f;                         /* px per sub-row */
    xa = (int32_t)(long)(clampf(e->ax + ((by0 + ((float)sa + 0.5f) * 0.25f) - e->ay) * (slope * 4.0f),
                                -16000.0f, 16000.0f) * 65536.0f);
    if (slope > 100.0f || slope < -100.0f) {                   /* near-horizontal: no fixed-point step */
        for (s = lo; s < hi; s++) {
            float x = e->ax + ((by0 + ((float)s + 0.5f) * 0.25f) - e->ay) * (slope * 4.0f);
            if (xn[s] < 2) xv[s][xn[s]++] = (int32_t)(long)(clampf(x, -16000.0f, 16000.0f) * 65536.0f);
        }
        return;
    }
    step = (long)(slope * 16777216.0f);                        /* 24 fractional bits */
    acc = (long long)(lo - sa) * step;
    for (s = lo; s < hi; s++, acc += step) {
        long long x = (long long)xa + (acc >> 8);
        if (xn[s] >= 2) continue;
        xv[s][xn[s]++] = (int32_t)(x < -1048576000LL ? -1048576000LL : x > 1048576000LL ? 1048576000LL : x);
    }
}

/* Sample column n (sample centre (n + 0.5) / 4 px) of the first sample at or right of x (16.16) */
static inline int sample_col(int32_t x) { return (x + 8191) >> 14; }

static const float inv_cnt[17] = {
    0.0f, 1.0f / 1, 1.0f / 2, 1.0f / 3, 1.0f / 4, 1.0f / 5, 1.0f / 6, 1.0f / 7, 1.0f / 8,
    1.0f / 9, 1.0f / 10, 1.0f / 11, 1.0f / 12, 1.0f / 13, 1.0f / 14, 1.0f / 15, 1.0f / 16 };

/* One triangle, pixel rows ya..yb (inside the current band), columns bd->cx0..cx1-1. */
static void tri_band(const AimonRig *rig, Band *bd, const float *pa, const float *pb, const float *pc,
                     const RigVert *va, const RigVert *vb, const RigVert *vc, int ya, int yb)
{
    float x1 = pb[0] - pa[0], y1 = pb[1] - pa[1], x2 = pc[0] - pa[0], y2 = pc[1] - pa[1];
    float det = x1 * y2 - x2 * y1, inv, dudx, dudy, dvdx, dvdy;
    float du1 = vb->u - va->u, du2 = vc->u - va->u, dv1 = vb->v - va->v, dv2 = vc->v - va->v;
    Edge edges_buf[3];
    int32_t xv[SUBROWS][2];
    uint8_t xn[SUBROWS];
    int nedges, y, j;
    if (fabsf(det) < 1e-12f) return;
    inv = 1.0f / det;
    dudx = (du1 * y2 - du2 * y1) * inv; dudy = (du2 * x1 - du1 * x2) * inv;
    dvdx = (dv1 * y2 - dv2 * y1) * inv; dvdy = (dv2 * x1 - dv1 * x2) * inv;

    nedges = 0;
    if (edge_make(&edges_buf[nedges], pa[0], pa[1], pb[0], pb[1])) nedges++;
    if (edge_make(&edges_buf[nedges], pb[0], pb[1], pc[0], pc[1])) nedges++;
    if (edge_make(&edges_buf[nedges], pc[0], pc[1], pa[0], pa[1])) nedges++;
    if (nedges < 2) return;
    {   /* rows the triangle reaches inside this band */
        float lo = pa[1] < pb[1] ? pa[1] : pb[1], hi = pa[1] > pb[1] ? pa[1] : pb[1];
        if (pc[1] < lo) lo = pc[1];
        if (pc[1] > hi) hi = pc[1];
        if (lo > (float)ya) ya = imax(ya, (int)lo);
        if (hi < (float)(yb + 1)) yb = imin(yb, (int)hi);
        if (ya > yb) return;
    }
    memset(xn, 0, (size_t)(yb - bd->by0 + 1) * 4);
    for (j = 0; j < nedges; j++)
        edge_fill(&edges_buf[j], (float)bd->by0, (ya - bd->by0) * 4, (yb - bd->by0 + 1) * 4, xv, xn);
    for (y = ya; y <= yb; y++) {
        int nl[4], nr[4], rows = 0, minl = 1 << 30, maxr = -(1 << 30), maxl = -(1 << 30), minr = 1 << 30;
        int p0, p1, full0, full1, px, rr;
        float ur, vr;
        uint32_t *acrow;
        uint8_t *row;
        for (j = 0; j < 4; j++) {
            int s = (y - bd->by0) * 4 + j, lo, hi;
            nl[j] = nr[j] = 0;                                 /* empty sub-row */
            if (xn[s] != 2) continue;
            lo = sample_col(xv[s][0] < xv[s][1] ? xv[s][0] : xv[s][1]);
            hi = sample_col(xv[s][0] < xv[s][1] ? xv[s][1] : xv[s][0]);
            if (lo >= hi) continue;
            nl[j] = lo; nr[j] = hi;
            rows++;
            minl = imin(minl, lo); maxr = imax(maxr, hi);
            maxl = imax(maxl, lo); minr = imin(minr, hi);
        }
        if (!rows) continue;
        p0 = imax(minl >> 2, bd->cx0);
        p1 = imin((maxr - 1) >> 2, bd->cx1 - 1);
        if (p0 > p1) continue;
        /* pixel px is fully covered when every sub-row spans samples 4px .. 4px+3 */
        full0 = rows == 4 ? (maxl + 3) >> 2 : 1 << 30;
        full1 = (minr >> 2) - 1;
        row = bd->dst + (size_t)y * bd->w * 4;
        rr = y - bd->by0;
        acrow = bd->acc + rr * CHUNK * 2;
        /* atlas position at x = 0 on this row: u(x, y + fy) = ur + dudx * x + dudy * fy */
        ur = va->u + dudx * (0.0f - pa[0]) + dudy * ((float)y - pa[1]);
        vr = va->v + dvdx * (0.0f - pa[0]) + dvdy * ((float)y - pa[1]);

        for (px = p0; px <= p1;) {
            float fx, fy;
            int cnt = 0, sumn = 0, sumj = 0;
            uint32_t *ac, le, lo;
            if (px >= full0 && px <= full1) {
                int e = imin(full1, p1);
                float cxp = (float)px + 0.5f, cyp = (float)y + 0.5f;
                span_full(rig, row, px, e, va->u + dudx * (cxp - pa[0]) + dudy * (cyp - pa[1]),
                          va->v + dvdx * (cxp - pa[0]) + dvdy * (cyp - pa[1]), dudx, dvdx);
                px = e + 1;
                continue;
            }
            {   /* covered samples in this pixel: per sub-row a run of samples [a, b) in 0..3 */
                int base = px * 4;
                for (j = 0; j < 4; j++) {
                    int a = imax(nl[j] - base, 0), b = imin(nr[j] - base, 4), c16 = imax(b - a, 0);
                    cnt += c16;
                    sumn += ((a + b - 1) * c16) >> 1;          /* sum of sample offsets 0..3 */
                    sumj += c16 * (2 * j + 1);
                }
            }
            if (!cnt) { px++; continue; }
            /* centroid of the covered samples, so edge pixels never sample outside the triangle */
            fx = (float)px + ((float)sumn * inv_cnt[cnt] + 0.5f) * 0.25f;
            fy = (float)sumj * inv_cnt[cnt] * 0.125f;
            sample_lanes(rig, ur + dudx * fx + dudy * fy, vr + dvdx * fx + dvdy * fy, &le, &lo);
            ac = acrow + (px - bd->cx0) * 2;
            ac[0] += le * (uint32_t)cnt;
            ac[1] += lo * (uint32_t)cnt;
            if (px < bd->rlo[rr]) bd->rlo[rr] = px;
            if (px > bd->rhi[rr]) bd->rhi[rr] = px;
            px++;
        }
    }
}

/* Blend the accumulated edge pixels of the band once and clear them. Lanes are in 1/16 units. */
static void band_flush(Band *bd, int rows)
{
    int r, px, k;
    for (r = 0; r < rows; r++) {
        uint8_t *row = bd->dst + (size_t)(bd->by0 + r) * bd->w * 4;
        for (px = bd->rlo[r]; px <= bd->rhi[r]; px++) {
            uint32_t *q = bd->acc + (r * CHUNK + (px - bd->cx0)) * 2;
            uint8_t *d = row + px * 4;
            int c[4], a = (int)(q[1] >> 16);
            if (a <= 0) { q[0] = q[1] = 0; continue; }
            c[0] = (int)(q[0] & 0xFFFF); c[2] = (int)(q[0] >> 16);        /* B, R */
            c[1] = (int)(q[1] & 0xFFFF); c[3] = a;                         /* G, A */
            q[0] = q[1] = 0;
            if (a > 4080) {                       /* overlapping triangles in one mesh: clamp */
                for (k = 0; k < 4; k++) c[k] = c[k] * 4080 / a;
                a = 4080;
            }
            for (k = 0; k < 4; k++) {
                int o = (c[k] + d[k] * (4080 - a) / 255 + 8) >> 4;
                d[k] = (uint8_t)(o > 255 ? 255 : o);
            }
        }
        bd->rlo[r] = 1 << 30; bd->rhi[r] = -1;
    }
}

/* GCC on 32-bit Windows assumes a 16-byte aligned stack at entry, which threads started by the
 * host need not provide; the SSE code in here would fault on it, so realign on entry. */
#if defined(__GNUC__) && defined(__i386__)
__attribute__((force_align_arg_pointer))
#endif
void aimon_rig_render(const AimonRig *rig, const AimonRigState *st, uint8_t *bgra, int w, int h,
                      float scale, int mirror)
{
    AimonRigMat skin[AIMON_RIG_MAX_BONES];
    float pos[AIMON_RIG_MAX_VERTS * 2];
    uint16_t tb0[AIMON_RIG_MAX_TRIS], tb1[AIMON_RIG_MAX_TRIS];   /* band range per triangle */
    uint32_t acc[BAND_H * CHUNK * 2];
    Band bd;
    int i, s;
    if (!bgra || w <= 0 || h <= 0) return;
    memset(bgra, 0, (size_t)w * h * 4);
    memset(acc, 0, sizeof acc);
    bd.dst = bgra; bd.w = w; bd.acc = acc;
    for (i = 0; i < rig->nbones; i++) skin[i] = mat_mul(&st->world[i], &rig->bones[i].inv_bind);

    for (s = 0; s < rig->nslots; s++) {
        int ai = st->pose.att[s], y0, y1, bx0, bx1, nbands, band, cx, multi;
        const RigAtt *a;
        uint32_t j;
        float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
        if (ai < 0 || ai >= rig->natts) continue;
        a = &rig->atts[ai];

        /* linear blend skinning of the rest vertices, then canvas -> output px */
        for (j = 0; j < a->nv; j++) {
            const RigVert *v = &a->verts[j];
            const AimonRigMat *m0 = &skin[v->b0];
            float x = v->w0 * (m0->a * v->x + m0->c * v->y + m0->tx);
            float yv = v->w0 * (m0->b * v->x + m0->d * v->y + m0->ty);
            if (v->b1 >= 0) {
                const AimonRigMat *m1 = &skin[v->b1];
                x += v->w1 * (m1->a * v->x + m1->c * v->y + m1->tx);
                yv += v->w1 * (m1->b * v->x + m1->d * v->y + m1->ty);
            }
            if (mirror) x = (float)rig->canvas_w - x;
            x *= scale; yv *= scale;
            if (!(x > -1.0e7f)) x = -1.0e7f;           /* NaN / absurd positions stay far off-canvas */
            if (x > 1.0e7f) x = 1.0e7f;
            if (!(yv > -1.0e7f)) yv = -1.0e7f;
            if (yv > 1.0e7f) yv = 1.0e7f;
            pos[j * 2] = x; pos[j * 2 + 1] = yv;
            if (x < minx) minx = x;
            if (x > maxx) maxx = x;
            if (yv < miny) miny = yv;
            if (yv > maxy) maxy = yv;
        }
        if (!(maxx > 0.0f && maxy > 0.0f && minx < (float)w && miny < (float)h)) continue;
        y0 = (int)floorf(miny); y1 = (int)floorf(maxy);
        bx0 = (int)floorf(minx); bx1 = (int)floorf(maxx);
        if (y0 < 0) y0 = 0;
        if (y1 > h - 1) y1 = h - 1;
        if (bx0 < 0) bx0 = 0;
        if (bx1 > w - 1) bx1 = w - 1;
        nbands = (y1 - y0) / BAND_H + 1;
        multi = bx1 - bx0 >= CHUNK;

        /* the band range of every triangle, so a band only visits the triangles that reach it */
        for (j = 0; j < a->nt; j++) {
            const float *pa = &pos[a->idx[j * 3] * 2], *pb = &pos[a->idx[j * 3 + 1] * 2];
            const float *pc = &pos[a->idx[j * 3 + 2] * 2];
            float lo = pa[1] < pb[1] ? pa[1] : pb[1], hi = pa[1] > pb[1] ? pa[1] : pb[1];
            int t0, t1;
            if (pc[1] < lo) lo = pc[1];
            if (pc[1] > hi) hi = pc[1];
            if (hi < (float)y0 || lo >= (float)(y1 + 1)) { tb0[j] = 1; tb1[j] = 0; continue; }
            t0 = (int)floorf(lo); t1 = (int)floorf(hi);
            if (t0 < y0) t0 = y0;
            if (t1 > y1) t1 = y1;
            tb0[j] = (uint16_t)((t0 - y0) / BAND_H); tb1[j] = (uint16_t)((t1 - y0) / BAND_H);
        }

        for (cx = bx0; cx <= bx1; cx += CHUNK) {
            bd.cx0 = cx; bd.cx1 = imin(cx + CHUNK, bx1 + 1);
            for (band = 0; band < nbands; band++) {
                int ya = y0 + band * BAND_H, yb = imin(ya + BAND_H - 1, y1), r;
                bd.by0 = ya;
                for (r = 0; r < BAND_H; r++) { bd.rlo[r] = 1 << 30; bd.rhi[r] = -1; }
                for (j = 0; j < a->nt; j++) {
                    int i0, i1, i2;
                    const float *pa, *pb, *pc;
                    if (band < tb0[j] || band > tb1[j]) continue;
                    i0 = a->idx[j * 3]; i1 = a->idx[j * 3 + 1]; i2 = a->idx[j * 3 + 2];
                    pa = &pos[i0 * 2]; pb = &pos[i1 * 2]; pc = &pos[i2 * 2];
                    if (multi) {            /* skip triangles right or left of this column chunk */
                        float lo = pa[0] < pb[0] ? pa[0] : pb[0], hi = pa[0] > pb[0] ? pa[0] : pb[0];
                        if (pc[0] < lo) lo = pc[0];
                        if (pc[0] > hi) hi = pc[0];
                        if (hi < (float)bd.cx0 || lo >= (float)bd.cx1) continue;
                    }
                    tri_band(rig, &bd, pa, pb, pc, &a->verts[i0], &a->verts[i1], &a->verts[i2], ya, yb);
                }
                band_flush(&bd, yb - ya + 1);
            }
        }
    }
}

#if defined(__GNUC__) && !defined(__clang__) && defined(__i386__) && !defined(__SSE2__)
#pragma GCC pop_options
#endif
