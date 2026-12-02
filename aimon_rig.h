/*
 * aimon_rig.h - 2D skeletal rig runtime for Aimon (docs/RIG.md).
 *
 * Loads an AIRG v1 binary (bones, slots, skinned meshes, clips), evaluates clips with crossfades,
 * procedural layers (breath, look-at, noise, springs) and rasterizes premultiplied BGRA, the same
 * pixel format as tm_motion_paint. Plain C99/gnu11, no platform headers. malloc only in
 * aimon_rig_load; state init, play, step and render allocate nothing.
 *
 * Typical use:
 *   AimonRig *rig = aimon_rig_load(data, len);          // NULL on any malformed input
 *   AimonRigState st; aimon_rig_state_init(&st, rig, seed);
 *   aimon_rig_play(&st, rig, aimon_rig_clip_index(rig, "idle"), 0.25f);
 *   every frame: aimon_rig_step(rig, &st, dt, &in); aimon_rig_render(rig, &st, px, w, h, scale, 0);
 * One AimonRig is read-only after load and can serve any number of states (pets).
 *
 * Render cost and limits: aimon_rig_render uses about 90 KB of stack scratch (bands of 16 rows by up
 * to 512 columns of edge-pixel accumulators, per-attachment vertex and triangle tables), so call it
 * from a thread with at least 256 KB of stack. Time grows with the number of triangles and the
 * pixels they cover; tiny triangles cost the most (every pixel on a triangle edge is supersampled).
 * On 32-bit x86 the renderer is compiled for SSE2 regardless of the project's flags (GCC only).
 */
#ifndef AIMON_RIG_H
#define AIMON_RIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIMON_RIG_MAX_BONES 64
#define AIMON_RIG_MAX_SLOTS 48
#define AIMON_RIG_MAX_VERTS 1024      /* per attachment; larger meshes are rejected by the loader */
#define AIMON_RIG_MAX_TRIS 4096       /* per attachment, likewise */
#define AIMON_RIG_BREATH_DEFAULT 0.012f

typedef struct AimonRig AimonRig;     /* opaque, immutable after load */

/* Per-frame host input. look_x/look_y in -1..1 (y down, like the screen). */
typedef struct {
    float look_x, look_y;
    float breath;                     /* amplitude; AIMON_RIG_BREATH_DEFAULT; 0 turns it off */
} AimonRigInput;

/* Local transform of one bone: translate(x,y) * rotate(rot deg, clockwise on screen) * scale(sx,sy). */
typedef struct { float x, y, rot, sx, sy; } AimonRigXf;

/* 2x3 affine: x' = a*x + c*y + tx, y' = b*x + d*y + ty. */
typedef struct { float a, b, c, d, tx, ty; } AimonRigMat;

/* A complete pose: local transform per bone and active attachment per slot (-1 hidden). */
typedef struct {
    AimonRigXf bone[AIMON_RIG_MAX_BONES];
    int16_t att[AIMON_RIG_MAX_SLOTS];
    float root_tx, root_ty;           /* clip root tracks: moves the whole drawing */
} AimonRigPose;

/* Per-pet state. Public so hosts can embed it by value; treat the fields as read-only except
 * through the functions, apart from `finished` and `time` which hosts may read. */
typedef struct {
    int clip;                         /* current clip, -1 = rest pose */
    float time;                       /* seconds into the clip */
    int finished;                     /* non-loop clip reached its end */
    float blend_t, blend_total;       /* crossfade progress / length; total 0 = not blending */
    AimonRigPose prev;                /* snapshot taken by play(): the pose being faded out */
    AimonRigPose base;                /* clip sample (blended): input to the procedural layers */
    AimonRigPose pose;                /* final pose */
    AimonRigMat world[AIMON_RIG_MAX_BONES];   /* final world transforms, parent first */
    float spring_ang[AIMON_RIG_MAX_BONES];    /* spring: extra local rotation, deg */
    float spring_vel[AIMON_RIG_MAX_BONES];    /* spring: deg/s */
    float spring_pwa[AIMON_RIG_MAX_BONES];    /* parent world angle seen last step, deg */
    int spring_ready;                 /* spring_pwa valid (false until the first step) */
    float look_x, look_y, look_vx, look_vy;   /* critically damped look follow */
    float breath_t;                   /* breath phase clock, wraps at the 4 s period */
    float noise_t;                    /* noise clock, lattice units (0.3 per second) */
    uint32_t seed;
} AimonRigState;

/* Load. Validates every count, index and bound against len; NULL on any bad input. The data is
 * copied, so the caller's buffer may be freed afterwards. */
AimonRig *aimon_rig_load(const void *data, size_t len);
void aimon_rig_free(AimonRig *rig);

/* Introspection (for tools and hosts). Names are NUL-terminated; out-of-range indices give NULL/0/-1. */
void aimon_rig_canvas(const AimonRig *rig, int *w, int *h, float *pivot_x, float *pivot_y);
int aimon_rig_bone_count(const AimonRig *rig);
const char *aimon_rig_bone_name(const AimonRig *rig, int i);
int aimon_rig_slot_count(const AimonRig *rig);
const char *aimon_rig_slot_name(const AimonRig *rig, int i);
int aimon_rig_attachment_count(const AimonRig *rig);
const char *aimon_rig_attachment_name(const AimonRig *rig, int i);
int aimon_rig_clip_count(const AimonRig *rig);
const char *aimon_rig_clip_name(const AimonRig *rig, int i);
int aimon_rig_clip_loops(const AimonRig *rig, int clip);
int aimon_rig_clip_index(const AimonRig *rig, const char *name);   /* -1 when absent */
float aimon_rig_clip_duration(const AimonRig *rig, int clip);      /* 0 when invalid */

/* Rest pose, no clip, and an evaluated world transform so render works before the first step. */
void aimon_rig_state_init(AimonRigState *st, const AimonRig *rig, uint32_t seed);

/* Switch clip, crossfading from the current evaluated pose (an in-progress blend included) over
 * blend_s seconds with a smoothstep weight. Attachments switch once the weight passes 0.5.
 * clip < 0 or out of range fades to the rest pose. */
void aimon_rig_play(AimonRigState *st, const AimonRig *rig, int clip, float blend_s);

/* Advance dt_s seconds (any dt up to ~0.1 s is stable) and evaluate the final pose.
 * `in` may be NULL: look 0,0 and the default breath. */
void aimon_rig_step(const AimonRig *rig, AimonRigState *st, float dt_s, const AimonRigInput *in);

/* Clear bgra (w*h*4, premultiplied) to transparent and draw every slot's active attachment.
 * Canvas px -> output px by `scale` around (0,0); mirror flips horizontally around canvas_w/2. */
void aimon_rig_render(const AimonRig *rig, const AimonRigState *st, uint8_t *bgra, int w, int h,
                      float scale, int mirror);

#ifdef __cplusplus
}
#endif
#endif
