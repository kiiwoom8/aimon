/* aimon_logic.c - see aimon_logic.h. Mirrors tailmon_presence.c apply_doc / on_timer / tailmon_presence_event. */
#include "aimon_logic.h"
#include <stdio.h>
#include <string.h>

void mp_init(MpState *s, const char *me)
{
    memset(s, 0, sizeof(*s));
    snprintf(s->me, sizeof(s->me), "%s", me ? me : "");
    s->active = me && me[0];
    s->hidden = 1;
    s->boot_pending = 1;
}

static MpOut none(void) { MpOut o = {0, ""}; return o; }

MpOut mp_apply(MpState *s, const MpDoc *d, int kind, uint32_t sent, uint32_t now, int in_use)
{
    MpOut out = none();
    int owner_me = d->has_owner && strcmp(d->owner, s->me) == 0;
    int from_me = d->has_from && strcmp(d->from, s->me) == 0;
    int first_claim = s->boot_pending && s->active && !d->has_owner;
    int free_doc = !d->has_owner || d->parked || d->lease <= d->now;   /* nobody shows her elsewhere */
    int pending = (int32_t)(now - s->pending_until) < 0;

    /* an answer the server wrote before the last applied one (a long poll and a claim crossing) is old news */
    if (d->now > 0 && d->now < s->doc_now) return out;
    if (d->now > 0) s->doc_now = d->now;
    s->takeable = s->active && (owner_me ? d->parked : free_doc);
    s->got_reply = 1;
    s->boot_pending = 0;
    if (!owner_me || d->seq != s->seq) s->lease_hidden = 0;
    s->seq = d->seq;
    s->release_due = from_me && !d->released && !owner_me;
    if (!s->active) return out;

    if (owner_me && (d->parked || s->parked)) {
        /* parked here: she stays as she is, no renews, until a claim from this device takes the lease back */
        s->owner = 1;
        if (d->parked || kind != MP_KIND_CLAIM) { s->parked = 1; s->valid = 0; s->lease_hidden = 0; return out; }
        s->parked = 0;
    }
    if (owner_me) {
        long long left = d->lease - d->now - MP_LEASE_MARGIN;
        s->owner = 1;
        s->clear = d->clear;
        if (left > 0) {
            s->valid = 1;
            s->valid_until = sent + (uint32_t)(left > 0x7FFFFFFF ? 0x7FFFFFFF : left);
        }
        if (s->clear && s->valid && (int32_t)(now - s->valid_until) < 0 && s->hidden) {
            out.act |= s->lease_hidden ? MP_RESUME : MP_ARRIVE;
            s->lease_hidden = 0;
            s->hidden = 0;
        }
        return out;
    }
    /* another device holds her (or nobody) */
    s->owner = 0; s->parked = 0; s->clear = 0; s->valid = 0;
    if (!s->hidden && !(pending && free_doc)) {
        out.act |= MP_LEAVE;
        s->pending_until = now;
        s->hidden = 1;   /* leaving counts as hidden: the release must not wait for the 360 ms effect */
    }
    if (s->release_due && s->hidden) { out.act |= MP_RELEASE; s->release_due = 0; }
    if (pending && free_doc) return out;
    if (!d->has_owner) {
        if (first_claim || in_use) { out.act |= MP_CLAIM; out.reason = "first"; }
        return out;
    }
    if (d->lease <= d->now && in_use) { out.act |= MP_CLAIM; out.reason = "lease"; }
    return out;
}

MpOut mp_timer(MpState *s, uint32_t now)
{
    MpOut out = none();
    if (!s->active) return out;
    if (s->owner && !s->parked && !s->renew_busy &&
        ((uint32_t)(now - s->last_renew) >= MP_RENEW_MS ||
         (s->valid && (int32_t)(s->valid_until - now) < MP_RENEW_SOON_MS && (uint32_t)(now - s->last_renew) >= MP_RENEW_RETRY_MS))) {
        out.act |= MP_RENEW;
        s->renew_busy = 1;
        s->last_renew = now;
    }
    /* fail closed: no confirmed lease, no pet (an offline holder hides before anyone else may show her) */
    if (!s->hidden && (int32_t)(now - s->pending_until) >= 0 && !(s->owner && s->parked) &&
        (!s->owner || !s->valid || (int32_t)(now - s->valid_until) >= 0)) {
        out.act |= MP_VANISH;
        s->lease_hidden = s->owner;
        s->valid = 0;
        s->hidden = 1;
    }
    if ((uint32_t)(now - s->last_get) >= (uint32_t)((s->owner && s->hidden) ? MP_PENDING_GET_MS : MP_GET_MS)) {
        out.act |= MP_GET;
        s->last_get = now;
    }
    if (s->release_due && s->hidden) { out.act |= MP_RELEASE; s->release_due = 0; }
    return out;
}

MpOut mp_wake(MpState *s, const char *reason)
{
    MpOut out = none();
    if (s->active && s->got_reply && (!s->owner || s->parked)) { out.act = MP_CLAIM; out.reason = reason; }
    return out;
}

void mp_renew_done(MpState *s, int ok, uint32_t now)
{
    s->renew_busy = 0;
    if (!ok) s->last_renew = now - MP_RENEW_MS + MP_RENEW_RETRY_MS;
}

int mp_park(MpState *s, uint32_t now)
{
    (void)now;
    if (!s->active || !s->owner || s->parked) return 0;
    s->parked = 1;
    s->valid = 0;
    s->lease_hidden = 0;
    return 1;
}

int mp_summon(const MpState *s)
{
    if (s->parked) return MP_SUMMON_CLAIM;
    if (s->owner && !s->hidden) return MP_SUMMON_HERE;
    return MP_SUMMON_CALL;
}

int mp_unescape(const char *p, size_t len, char *out, size_t cap)
{
    size_t i = 0, n = 0;
    while (i < len) {
        unsigned c = (unsigned char)p[i++];
        if (c == '\\' && i < len) {
            c = (unsigned char)p[i++];
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'r') c = '\r';
            else if (c == 'b') c = '\b';
            else if (c == 'f') c = '\f';
            else if (c == 'u' && i + 4 <= len) {
                unsigned cp = 0;
                int k;
                for (k = 0; k < 4; ++k) {
                    unsigned h = (unsigned char)p[i + (size_t)k];
                    cp = cp * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0);
                }
                i += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= len && p[i] == '\\' && p[i + 1] == 'u') {
                    unsigned lo = 0;
                    for (k = 0; k < 4; ++k) {
                        unsigned h = (unsigned char)p[i + 2 + (size_t)k];
                        lo = lo * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0);
                    }
                    if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
                }
                if (cp < 0x80) { if (n + 1 >= cap) return 0; out[n++] = (char)cp; }
                else if (cp < 0x800) { if (n + 2 >= cap) return 0; out[n++] = (char)(0xC0 | cp >> 6); out[n++] = (char)(0x80 | (cp & 63)); }
                else if (cp < 0x10000) { if (n + 3 >= cap) return 0; out[n++] = (char)(0xE0 | cp >> 12); out[n++] = (char)(0x80 | ((cp >> 6) & 63)); out[n++] = (char)(0x80 | (cp & 63)); }
                else { if (n + 4 >= cap) return 0; out[n++] = (char)(0xF0 | cp >> 18); out[n++] = (char)(0x80 | ((cp >> 12) & 63)); out[n++] = (char)(0x80 | ((cp >> 6) & 63)); out[n++] = (char)(0x80 | (cp & 63)); }
                continue;
            }
        }
        if (n + 1 >= cap) return 0;
        out[n++] = (char)c;
    }
    if (n >= cap) return 0;
    out[n] = 0;
    return 1;
}

int mp_pick_pack(const MpPack *packs, int n, const char *form, const char *line)
{
    int i, best = -1, best_stage = -1;
    if (!form || !form[0]) return -1;
    for (i = 0; i < n; ++i) if (!strcmp(packs[i].form, form)) return i;
    if (!line || !line[0]) return -1;
    for (i = 0; i < n; ++i) {
        if (strcmp(packs[i].line, line)) continue;
        if (packs[i].stage >= 0 && packs[i].stage <= 2 && packs[i].stage > best_stage) { best = i; best_stage = packs[i].stage; }
    }
    return best;
}
