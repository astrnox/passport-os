#include "totp_core.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rotl32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

typedef struct {
    uint32_t h[5];
    uint64_t bytes;
    uint8_t block[64];
    size_t used;
} Sha1;

static void sha1_init(Sha1 *s) {
    s->h[0] = 0x67452301u;
    s->h[1] = 0xEFCDAB89u;
    s->h[2] = 0x98BADCFEu;
    s->h[3] = 0x10325476u;
    s->h[4] = 0xC3D2E1F0u;
    s->bytes = 0;
    s->used = 0;
}

static void sha1_block(Sha1 *s, const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 |
               (uint32_t)p[i * 4 + 2] << 8 | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        const uint32_t t = rotl32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl32(b, 30);
        b = a;
        a = t;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
}

static void sha1_update(Sha1 *s, const uint8_t *data, size_t len) {
    s->bytes += len;
    while (len) {
        const size_t room = sizeof(s->block) - s->used;
        const size_t take = len < room ? len : room;
        memcpy(s->block + s->used, data, take);
        s->used += take;
        data += take;
        len -= take;
        if (s->used == sizeof(s->block)) {
            sha1_block(s, s->block);
            s->used = 0;
        }
    }
}

static void sha1_final(Sha1 *s, uint8_t out[20]) {
    const uint64_t bits = s->bytes * 8;
    uint8_t pad = 0x80;
    sha1_update(s, &pad, 1);
    const uint8_t zero = 0;
    while (s->used != 56) sha1_update(s, &zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - i * 8));
    sha1_update(s, len, sizeof(len));
    for (int i = 0; i < 5; ++i) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

static int base32_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '2' && c <= '7') return c - '2' + 26;
    return -1;
}

static bool key_equals(const char *key, const char *name) {
    while (*key && *name) {
        if (tolower((unsigned char)*key) != tolower((unsigned char)*name)) return false;
        ++key;
        ++name;
    }
    return *key == 0 && *name == 0;
}

static bool key_matches(const char *key, size_t len, const char *name) {
    size_t i = 0;
    for (; i < len && name[i]; ++i) {
        if (tolower((unsigned char)key[i]) != tolower((unsigned char)name[i])) return false;
    }
    return i == len && name[i] == 0;
}

// 在 query 中查找 name=value（name 不区分大小写），value 复制到 out。
static bool query_value(const char *query, const char *name, char *out, size_t cap) {
    if (!query || !name || !out || cap == 0) return false;
    const char *p = query;
    while (*p) {
        while (*p == '&') ++p;
        const char *end = p;
        while (*end && *end != '&') ++end;
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq && key_matches(p, (size_t)(eq - p), name)) {
            size_t n = (size_t)(end - eq - 1);
            if (n >= cap) n = cap - 1;
            memcpy(out, eq + 1, n);
            out[n] = 0;
            return true;
        }
        p = end;
    }
    return false;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *in, size_t len, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < cap; ++i) {
        if (in[i] == '%' && i + 2 < len) {
            const int hi = hex_digit(in[i + 1]), lo = hex_digit(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out[o++] = (char)(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        out[o++] = in[i];
    }
    out[o] = 0;
}

// 截断到不超过 cap-1 字节，且不切断 UTF-8 多字节字符。
static void copy_utf8(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) --n;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

bool totp_base32_decode(const char *in, uint8_t *out, size_t cap, size_t *out_len) {
    if (!in || !out || !out_len) return false;
    uint32_t acc = 0;
    int bits = 0;
    size_t used = 0;
    for (const char *p = in; *p; ++p) {
        if (*p == ' ' || *p == '\t' || *p == '-' || *p == '=') continue;
        const int v = base32_value(*p);
        if (v < 0) return false;
        acc = (acc << 5) | (uint32_t)v;
        bits += 5;
        while (bits >= 8) {
            if (used >= cap) return false;
            bits -= 8;
            out[used++] = (uint8_t)(acc >> bits);
            acc &= (1u << bits) - 1u;
        }
    }
    *out_len = used;
    return used > 0;
}

void totp_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    Sha1 s;
    sha1_init(&s);
    if (data && len) sha1_update(&s, data, len);
    sha1_final(&s, out);
}

void totp_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
                               size_t len, uint8_t out[20]) {
    uint8_t k[64] = {0};
    if (key_len > sizeof(k)) {
        uint8_t digest[20];
        totp_sha1(key, key_len, digest);
        memcpy(k, digest, sizeof(digest));
    } else if (key && key_len) {
        memcpy(k, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36);
        opad[i] = (uint8_t)(k[i] ^ 0x5C);
    }
    Sha1 s;
    uint8_t inner[20];
    sha1_init(&s);
    sha1_update(&s, ipad, sizeof(ipad));
    if (data && len) sha1_update(&s, data, len);
    sha1_final(&s, inner);
    sha1_init(&s);
    sha1_update(&s, opad, sizeof(opad));
    sha1_update(&s, inner, sizeof(inner));
    sha1_final(&s, out);
    memset(k, 0, sizeof(k));
    memset(ipad, 0, sizeof(ipad));
    memset(opad, 0, sizeof(opad));
    memset(inner, 0, sizeof(inner));
}

uint32_t totp_code(const uint8_t *secret, size_t secret_len, uint64_t counter,
                              uint8_t digits) {
    if (!secret || !secret_len || (digits != 6 && digits != 8)) return 0;
    uint8_t msg[8];
    for (int i = 7; i >= 0; --i) {
        msg[i] = (uint8_t)(counter & 0xFF);
        counter >>= 8;
    }
    uint8_t mac[20];
    totp_hmac_sha1(secret, secret_len, msg, sizeof(msg), mac);
    const unsigned offset = mac[19] & 0x0F;
    const uint32_t binary = ((uint32_t)(mac[offset] & 0x7F) << 24) |
                            ((uint32_t)mac[offset + 1] << 16) |
                            ((uint32_t)mac[offset + 2] << 8) |
                            (uint32_t)mac[offset + 3];
    static const uint32_t kPow10[] = {1, 10, 100, 1000, 10000, 100000,
                                      1000000, 10000000, 100000000};
    return binary % kPow10[digits];
}

uint32_t totp_code_at(const uint8_t *secret, size_t secret_len, uint64_t unix_seconds,
                                 uint8_t digits, uint8_t period) {
    if (!period) period = 30;
    return totp_code(secret, secret_len, unix_seconds / period, digits);
}

bool totp_uri_parse(const char *text, char *label, size_t label_cap,
                               uint8_t *secret, size_t secret_cap, size_t *secret_len,
                               uint8_t *digits, uint8_t *period) {
    if (!text || !label || !secret || !secret_len || !digits || !period) return false;
    label[0] = 0;
    *secret_len = 0;
    *digits = 6;
    *period = 30;
    if (label_cap < 2 || secret_cap < 1) return false;

    static const char kPrefix[] = "otpauth://totp/";
    const size_t prefix_len = sizeof(kPrefix) - 1;
    if (strncmp(text, kPrefix, prefix_len) != 0) {
        // 简写：整段就是 Base32 密钥。
        if (!totp_base32_decode(text, secret, secret_cap, secret_len)) return false;
        copy_utf8(label, label_cap, "账户");
        return true;
    }

    const char *p = text + prefix_len;
    const char *query = strchr(p, '?');
    const char *params = query ? query + 1 : NULL;
    const size_t label_len = query ? (size_t)(query - p) : strlen(p);
    if (label_len) {
        char decoded[TOTP_LABEL_MAX * 4];
        url_decode(p, label_len, decoded, sizeof(decoded));
        copy_utf8(label, label_cap, decoded);
    }
    if (!label[0]) copy_utf8(label, label_cap, "账户");

    char value[256];
    if (query_value(params, "algorithm", value, sizeof(value))) {
        if (!key_equals(value, "SHA1")) return false;
    }
    if (query_value(params, "digits", value, sizeof(value))) {
        const long d = strtol(value, NULL, 10);
        if (d != 6 && d != 8) return false;
        *digits = (uint8_t)d;
    }
    if (query_value(params, "period", value, sizeof(value))) {
        const long s = strtol(value, NULL, 10);
        if (s < 15 || s > 120) return false;
        *period = (uint8_t)s;
    }
    if (!query_value(params, "secret", value, sizeof(value))) return false;
    return totp_base32_decode(value, secret, secret_cap, secret_len);
}
