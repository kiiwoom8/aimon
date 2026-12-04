// aimon_handoff.h - the pure helpers of the PC <-> phone tools (aimon_handoff.c, tools/handoff_test.c; docs/SERVER.md
// "Handoff"). Header only, standard C, no Windows: tools/handoff_test.c includes it and checks them on their own.
// The phone has the same rules in Handoff.java (isUrl, fit, message size).
#ifndef AIMON_HANDOFF_H
#define AIMON_HANDOFF_H

#include <stddef.h>
#include <string.h>

#define HO_CLIP_MAX     400   // bytes of UTF-8 a clipboard text may have to go by the relay; more goes as a parcel
#define HO_MSG_MAX      508   // bytes of one relay message (the relay's limit is 512, counted as UTF-8 of the compact JSON)
#define HO_TITLE_MAX    60    // characters of a notification's title
#define HO_TEXT_MAX     160   // characters of a notification's text
#define HO_APP_MAX      24    // characters of a notification's app label
#define HO_URL_MAX      2000  // bytes of an address that opens

// The largest n <= max whose first n bytes of the UTF-8 text s end on a character boundary (and never past s's end).
static inline size_t ho_utf8_cut(const char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) return n;
    n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;   // s[n] is a continuation byte: back to the lead byte
    return n;
}

// The number of characters (code points) of a UTF-8 text.
static inline size_t ho_utf8_len(const char *s)
{
    size_t n = 0;
    for (; *s; ++s) if (((unsigned char)*s & 0xC0) != 0x80) ++n;
    return n;
}

// The longest prefix of s with at most `chars` characters and at most `bytes` bytes, copied to out (cch bytes, always ended).
// Returns 1 when it was cut (the caller may add an ellipsis).
static inline int ho_fit(const char *s, size_t chars, size_t bytes, char *out, size_t cch)
{
    size_t i = 0, c = 0, n = strlen(s);
    if (cch == 0) return 0;
    if (bytes > cch - 1) bytes = cch - 1;
    while (i < n && c < chars) {
        size_t j = i + 1;
        while (j < n && ((unsigned char)s[j] & 0xC0) == 0x80) ++j;
        if (j > bytes) break;
        i = j;
        ++c;
    }
    memcpy(out, s, i);
    out[i] = 0;
    return i < n;
}

// The size in bytes of the text as a JSON string's content (quotes, backslashes and controls escaped as ho_json_put does).
static inline size_t ho_json_len(const char *s)
{
    size_t n = 0;
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\' || c == '\n' || c == '\r' || c == '\t' || c == '\b' || c == '\f') n += 2;
        else if (c < 0x20) n += 6;
        else n += 1;
    }
    return n;
}

// Appends s as a JSON string literal (with its quotes) to out at *len (cch bytes); 0 when it does not fit. Bytes >= 0x80 stay as they
// are (UTF-8), which is what the relay counts and sends back.
static inline int ho_json_put(char *out, size_t cch, size_t *len, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    size_t n = *len;
    if (n + 2 + ho_json_len(s) + 1 > cch) return 0;
    out[n++] = '"';
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = (char)c; }
        else if (c == '\n') { out[n++] = '\\'; out[n++] = 'n'; }
        else if (c == '\r') { out[n++] = '\\'; out[n++] = 'r'; }
        else if (c == '\t') { out[n++] = '\\'; out[n++] = 't'; }
        else if (c == '\b') { out[n++] = '\\'; out[n++] = 'b'; }
        else if (c == '\f') { out[n++] = '\\'; out[n++] = 'f'; }
        else if (c < 0x20) { out[n++] = '\\'; out[n++] = 'u'; out[n++] = '0'; out[n++] = '0'; out[n++] = hex[c >> 4]; out[n++] = hex[c & 15]; }
        else out[n++] = (char)c;
    }
    out[n++] = '"';
    out[n] = 0;
    *len = n;
    return 1;
}

// Is the (UTF-8) text one http or https address: after trimming spaces and line ends at both ends, "http://" or "https://" (any case),
// a host, no space or control character inside, at most HO_URL_MAX bytes. Anything else (two words, a sentence with a link, ftp:, a
// bare "example.com", "javascript:") is no link: the text is only copied.
static inline int ho_is_url(const char *s)
{
    const char *b, *e, *p;
    size_t n;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    b = s;
    e = s + strlen(s);
    while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    n = (size_t)(e - b);
    if (n < 8 || n > HO_URL_MAX) return 0;
    if ((b[0] | 32) == 'h' && (b[1] | 32) == 't' && (b[2] | 32) == 't' && (b[3] | 32) == 'p') {
        if (b[4] == ':' && b[5] == '/' && b[6] == '/') p = b + 7;
        else if ((b[4] | 32) == 's' && b[5] == ':' && b[6] == '/' && b[7] == '/') p = b + 8;
        else return 0;
    } else {
        return 0;
    }
    if (p >= e || *p == '/' || *p == '?' || *p == '#' || *p == ':' || *p == '@') return 0;   // no host
    for (; p < e; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c == 0x7f || c == '"' || c == '<' || c == '>') return 0;
    }
    return 1;
}

// Where the trimmed text of an address starts inside s (for opening it): sets *start and returns its length.
static inline size_t ho_url_span(const char *s, const char **start)
{
    const char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
    *start = s;
    return (size_t)(e - s);
}

#endif
