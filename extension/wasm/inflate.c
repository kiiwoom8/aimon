/* inflate.c - deflate decoder after the structure of Mark Adler's puff.c (public domain algorithm: canonical Huffman
   decoding by code length counts), written for this project: bounded input and output, no allocation. */
#include "inflate.h"
#include <stdint.h>
#include <string.h>

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288

typedef struct {
    const uint8_t *in;
    size_t inlen, inpos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    size_t outlen, outpos;
    int bad;
} State;

typedef struct { short count[MAXBITS + 1]; short symbol[FIXLCODES]; } Huff;

static int need(State *s, int n)
{
    uint32_t v = s->bitbuf;
    while (s->bitcnt < n) {
        if (s->inpos >= s->inlen) { s->bad = 1; return 0; }
        v |= (uint32_t)s->in[s->inpos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> n;
    s->bitcnt -= n;
    return (int)(v & ((1u << n) - 1u));
}

static int decode(State *s, const Huff *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= MAXBITS; ++len) {
        int count;
        code |= need(s, 1);
        if (s->bad) return -1;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

/* 0 complete, >0 incomplete (fine for a one-code distance table), <0 over-subscribed */
static int construct(Huff *h, const short *length, int n)
{
    int symbol, len, left;
    short offs[MAXBITS + 1];
    for (len = 0; len <= MAXBITS; ++len) h->count[len] = 0;
    for (symbol = 0; symbol < n; ++symbol) h->count[length[symbol]]++;
    if (h->count[0] == n) return 0;
    left = 1;
    for (len = 1; len <= MAXBITS; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (len = 1; len < MAXBITS; ++len) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (symbol = 0; symbol < n; ++symbol)
        if (length[symbol]) h->symbol[offs[length[symbol]]++] = (short)symbol;
    return left;
}

static int codes(State *s, const Huff *lencode, const Huff *distcode)
{
    static const short lens[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dists[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    int symbol;
    do {
        symbol = decode(s, lencode);
        if (symbol < 0) return 0;
        if (symbol < 256) {
            if (s->outpos >= s->outlen) return 0;
            s->out[s->outpos++] = (uint8_t)symbol;
        } else if (symbol > 256) {
            int len, dist;
            size_t i;
            symbol -= 257;
            if (symbol >= 29) return 0;
            len = lens[symbol] + need(s, lext[symbol]);
            symbol = decode(s, distcode);
            if (symbol < 0 || symbol >= 30) return 0;
            dist = dists[symbol] + need(s, dext[symbol]);
            if (s->bad || (size_t)dist > s->outpos || s->outpos + (size_t)len > s->outlen) return 0;
            for (i = 0; i < (size_t)len; ++i, ++s->outpos) s->out[s->outpos] = s->out[s->outpos - (size_t)dist];
        }
    } while (symbol != 256);
    return !s->bad;
}

static int stored(State *s)
{
    unsigned len, nlen;
    s->bitbuf = 0; s->bitcnt = 0;
    if (s->inpos + 4 > s->inlen) return 0;
    len = s->in[s->inpos] | (unsigned)s->in[s->inpos + 1] << 8;
    nlen = s->in[s->inpos + 2] | (unsigned)s->in[s->inpos + 3] << 8;
    s->inpos += 4;
    if (len != (~nlen & 0xffffu) || s->inpos + len > s->inlen || s->outpos + len > s->outlen) return 0;
    memcpy(s->out + s->outpos, s->in + s->inpos, len);
    s->inpos += len; s->outpos += len;
    return 1;
}

static int fixed(State *s)
{
    static Huff lencode, distcode;
    static int built;
    if (!built) {
        short lengths[FIXLCODES];
        int symbol;
        for (symbol = 0; symbol < 144; ++symbol) lengths[symbol] = 8;
        for (; symbol < 256; ++symbol) lengths[symbol] = 9;
        for (; symbol < 280; ++symbol) lengths[symbol] = 7;
        for (; symbol < FIXLCODES; ++symbol) lengths[symbol] = 8;
        construct(&lencode, lengths, FIXLCODES);
        for (symbol = 0; symbol < MAXDCODES; ++symbol) lengths[symbol] = 5;
        construct(&distcode, lengths, MAXDCODES);
        built = 1;
    }
    return codes(s, &lencode, &distcode);
}

static int dynamic(State *s)
{
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    int nlen, ndist, ncode, index, err;
    short lengths[MAXLCODES + MAXDCODES];
    Huff lencode, distcode;
    nlen = need(s, 5) + 257;
    ndist = need(s, 5) + 1;
    ncode = need(s, 4) + 4;
    if (s->bad || nlen > MAXLCODES || ndist > MAXDCODES) return 0;
    for (index = 0; index < ncode; ++index) lengths[order[index]] = (short)need(s, 3);
    for (; index < 19; ++index) lengths[order[index]] = 0;
    if (s->bad || construct(&lencode, lengths, 19) != 0) return 0;
    index = 0;
    while (index < nlen + ndist) {
        int symbol = decode(s, &lencode), len, rep;
        if (symbol < 0) return 0;
        if (symbol < 16) lengths[index++] = (short)symbol;
        else {
            len = 0;
            if (symbol == 16) {
                if (index == 0) return 0;
                len = lengths[index - 1];
                rep = 3 + need(s, 2);
            } else if (symbol == 17) rep = 3 + need(s, 3);
            else rep = 11 + need(s, 7);
            if (s->bad || index + rep > nlen + ndist) return 0;
            while (rep--) lengths[index++] = (short)len;
        }
    }
    if (lengths[256] == 0) return 0;
    err = construct(&lencode, lengths, nlen);
    if (err && (err < 0 || nlen - lencode.count[0] != 1)) return 0;
    err = construct(&distcode, lengths + nlen, ndist);
    if (err && (err < 0 || ndist - distcode.count[0] != 1)) return 0;
    return codes(s, &lencode, &distcode);
}

int aimon_zlib_exact(const void *src, size_t n, void *dst, size_t dst_len)
{
    State s;
    const uint8_t *p = (const uint8_t *)src;
    int last;
    if (!src || !dst || n < 2) return 0;
    /* RFC 1950 header: deflate (CM 8), a window up to 32 KiB, a valid check, no preset dictionary */
    if ((p[0] & 15) != 8 || (p[0] >> 4) > 7 || ((p[0] << 8) | p[1]) % 31 || (p[1] & 32)) return 0;
    memset(&s, 0, sizeof(s));
    s.in = p + 2; s.inlen = n - 2;
    s.out = (uint8_t *)dst; s.outlen = dst_len;
    do {
        int type;
        last = need(&s, 1);
        type = need(&s, 2);
        if (s.bad) return 0;
        if (type == 0) { if (!stored(&s)) return 0; }
        else if (type == 1) { if (!fixed(&s)) return 0; }
        else if (type == 2) { if (!dynamic(&s)) return 0; }
        else return 0;
    } while (!last);
    return s.outpos == dst_len;
}
