#ifndef SECRETARY_MOTION_H
#define SECRETARY_MOTION_H

#include "tailmon_core.h"

/* A motion segment in the VTM3 pack, as the Windows paint code expects it. It
 * is structurally the core's TmMotion. */
typedef TmMotion SecretaryMotion;

/* Bind the wrapper to the core that owns the loaded pack (secretary.c's brain
 * core). Must be called before open/any query. Passing NULL unbinds. */
void secretary_motion_bind(TmCore *core);

/* Load the VTM3 pack from the TAILMON_MOTION resource through cabinet.dll's
 * LZMS decoder, painting at width x height. A thin Win32 wrapper over the
 * core's tm_core_load_motion(); the resource bytes stay mapped for the core. */
void secretary_motion_open(HINSTANCE instance, int width, int height);
BOOL secretary_motion_open_species(HINSTANCE instance, int width, int height); // Nyamo pack + clip table
// A downloaded form's pack from memory (docs/SPECIES.md 8): VTM3 bytes and the
// clip table the tools write. The wrapper copies and owns the pack bytes.
BOOL secretary_motion_open_species_file(const void *pack, size_t pack_len, const char *clips, size_t clips_len,
                                        int width, int height);

/* Drop the wrapper's reference (the core frees its own cache in destroy). */
void secretary_motion_close(void);

/* Query and paint, delegating to the bound core's pack player. */
SecretaryMotion secretary_motion_find(int from, int to, int pose_count);
unsigned secretary_motion_routine_count(void);
unsigned secretary_motion_routine_frame_ms(void);
SecretaryMotion secretary_motion_routine(unsigned number);
unsigned secretary_motion_bridge_count(void);
SecretaryMotion secretary_motion_bridge(unsigned number);
void secretary_motion_prepare(SecretaryMotion motion, unsigned frame);
BOOL secretary_motion_paint(SecretaryMotion motion, unsigned frame, DWORD *pixels);

#endif
