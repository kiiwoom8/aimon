/* aimon_logic.h - the decisions of Aimon for macOS that need no Apple framework, so they are tested on any machine
   (macos/test_core.c): the presence state machine (the same rules as tailmon_presence.c, docs/SERVER.md "Presence",
   without the relay, the parcels and the menu document) and the species-pack rules (docs/SPECIES.md 8). */
#ifndef AIMON_LOGIC_H
#define AIMON_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#define MP_OWNER_MAX 80
#define MP_STATE_MAX 4096

#define MP_RENEW_MS      30000   /* the holder renews her 90 s lease this often */
#define MP_LEASE_MARGIN  30000   /* shown only until lease - this, counted from the request's send time */
#define MP_RENEW_SOON_MS 20000   /* less confirmed time than this left: renew now */
#define MP_RENEW_RETRY_MS 5000   /* a failed renew is tried again this soon */
#define MP_GET_MS        300000  /* presence this often as well */
#define MP_PENDING_GET_MS 5000   /* owner but not clear yet: read again this often */

/* one presence document (the server's answer to claim / renew / presence / summon / send / release / park, or the
   `presence` object of a `wait` answer), filled by the host's JSON reader */
typedef struct {
    int has_owner;
    char owner[MP_OWNER_MAX];
    int has_from;
    char from[MP_OWNER_MAX];
    int clear, parked, released;
    long long seq, lease, now;   /* the server's clock: lease and now are server ms */
    int has_state;
    char state[MP_STATE_MAX + 1];
} MpDoc;

enum { MP_KIND_OTHER = 0, MP_KIND_CLAIM = 1 };   /* which call the document answers (a claim ends a park) */

/* what the host must do after a call into the state machine (bit flags) */
enum {
    MP_ARRIVE = 1,    /* teleport her in (tm_core_load_state(doc.state) when has_state, tm_core_arrive) */
    MP_RESUME = 2,    /* a lease lapse that was confirmed again: show her where she is (tm_core_resume_here) */
    MP_LEAVE = 4,     /* teleport her out (tm_core_leave); she is hidden once the effect ends */
    MP_CLAIM = 8,     /* call claim with MpOut.reason */
    MP_RELEASE = 16,  /* call release: she is off this screen */
    MP_RENEW = 32,    /* call renew(seq, state, shownMs) */
    MP_GET = 64,      /* call presence */
    MP_VANISH = 128   /* no confirmed lease: hide her at once (tm_core_vanish) */
};

typedef struct {
    unsigned act;
    const char *reason;   /* for MP_CLAIM: "first", "lease", "input", "unlock", "resume", "summon" */
} MpOut;

typedef struct {
    char me[MP_OWNER_MAX];
    int active;              /* signed in and running */
    int owner;               /* the last document names this device */
    int valid;               /* a reply confirmed the lease ... */
    uint32_t valid_until;    /* ... until this local ms (lease - margin from the send time) */
    int clear;               /* nobody else may still show her */
    int parked;              /* parked here (sleep, lock): no renews until a claim takes the lease back */
    int hidden;              /* the host: she is not drawn (or is leaving) */
    int lease_hidden;        /* hidden by the fail-closed rule while still the owner: resume without a teleport */
    int got_reply, boot_pending, release_due, renew_busy, takeable;
    long long seq, doc_now;
    uint32_t last_renew, last_get, pending_until;
} MpState;

void mp_init(MpState *s, const char *me);
/* `sent`: the local ms the request went out (a lease counts from there); `now`: local ms; `in_use`: the user is at
   this computer (input in the last minute). */
MpOut mp_apply(MpState *s, const MpDoc *d, int kind, uint32_t sent, uint32_t now, int in_use);
/* every second */
MpOut mp_timer(MpState *s, uint32_t now);
/* the user comes back (first input after a long idle, unlock, wake): claim her unless this device holds her */
MpOut mp_wake(MpState *s, const char *reason);
/* the host's result of a renew call */
void mp_renew_done(MpState *s, int ok, uint32_t now);
/* parking (sleep, lock): returns 1 when the host should call park */
int mp_park(MpState *s, uint32_t now);
/* 소환 on this device: MP_CLAIM "summon" when parked here, 0 when she is here and drawn (the host brings her on screen),
   else MP_GET is not needed: the host calls summon */
enum { MP_SUMMON_CALL = 1, MP_SUMMON_CLAIM = 2, MP_SUMMON_HERE = 3 };
int mp_summon(const MpState *s);

/* JSON text helpers for the host's own readers (ASCII keys, flat objects) */
int mp_unescape(const char *quoted_body, size_t len, char *out, size_t cap);   /* \" \\ \/ \n \t \r \uXXXX -> UTF-8 */

/* species packs (docs/SPECIES.md 8): the form to show for what the account's active Aimon is. `forms` are the keys of
   packs.json with their line and stage. Returns the index of the exact form, else the nearest form of the same line at
   or below stage 2 that has a pack (the higher stage wins), else -1. */
typedef struct { const char *form; const char *line; int stage; } MpPack;
int mp_pick_pack(const MpPack *packs, int n, const char *form, const char *line);

#endif
