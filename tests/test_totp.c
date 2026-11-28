// RFC 6238 附录 B 的 SHA-1 测试向量，外加 Base32 与 otpauth 解析。
#include "apps/totp/totp_core.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char kSeed[] = "12345678901234567890";
static const char kSeedBase32[] = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";

static void test_base32() {
    uint8_t out[TOTP_SECRET_MAX];
    size_t len = 0;
    assert(totp_base32_decode(kSeedBase32, out, sizeof(out), &len));
    assert(len == 20);
    assert(memcmp(out, kSeed, 20) == 0);

    // 空格、连字符与结尾 '=' 都应被忽略。
    assert(totp_base32_decode("gezd gnbv-gy3t qojq gezd gnbv gy3t qojq====", out, sizeof(out), &len));
    assert(len == 20 && memcmp(out, kSeed, 20) == 0);
    assert(!totp_base32_decode("GEZD1", out, sizeof(out), &len));
}

static void test_vectors() {
    uint8_t key[TOTP_SECRET_MAX];
    size_t key_len = 0;
    assert(totp_base32_decode(kSeedBase32, key, sizeof(key), &key_len));

    struct {
        uint64_t seconds;
        uint32_t eight;
        uint32_t six;
    } vectors[] = {
        {59ULL, 94287082u, 287082u},
        {1111111109ULL, 7081804u, 81804u},
        {1111111111ULL, 14050471u, 50471u},
        {1234567890ULL, 89005924u, 5924u},
        {2000000000ULL, 69279037u, 279037u},
        {20000000000ULL, 65353130u, 353130u},
    };
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        const uint64_t counter = vectors[i].seconds / 30;
        const uint32_t eight = totp_code(key, key_len, counter, 8);
        const uint32_t six = totp_code_at(key, key_len, vectors[i].seconds, 6, 30);
        if (eight != vectors[i].eight || six != vectors[i].six) {
            fprintf(stderr, "vector %zu: got %08u/%06u want %08u/%06u\n", i, eight, six,
                    vectors[i].eight, vectors[i].six);
            assert(0);
        }
    }
}

static void test_uri() {
    char label[TOTP_LABEL_MAX];
    uint8_t secret[TOTP_SECRET_MAX];
    size_t secret_len = 0;
    uint8_t digits = 0, period = 0;
    const char *uri =
        "otpauth://totp/GitHub:me%40example.com?secret=" "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"
        "&issuer=GitHub&digits=6&period=30";
    assert(totp_uri_parse(uri, label, sizeof(label), secret, sizeof(secret), &secret_len,
                          &digits, &period));
    assert(strcmp(label, "GitHub:me@example.com") == 0);
    assert(secret_len == 20 && digits == 6 && period == 30);

    // 裸 Base32 密钥应能直接使用，标签回退为“账户”。
    assert(totp_uri_parse(kSeedBase32, label, sizeof(label), secret, sizeof(secret), &secret_len,
                          &digits, &period));
    assert(strcmp(label, "账户") == 0);

    // 只支持 SHA-1；非 6/8 位数字与越界周期都要拒绝。
    assert(!totp_uri_parse("otpauth://totp/A?secret=GEZDGNBV&algorithm=SHA256", label,
                           sizeof(label), secret, sizeof(secret), &secret_len, &digits, &period));
    assert(!totp_uri_parse("otpauth://totp/A?secret=GEZDGNBV&digits=7", label, sizeof(label),
                           secret, sizeof(secret), &secret_len, &digits, &period));
    assert(!totp_uri_parse("otpauth://totp/A?secret=GEZDGNBV&period=5", label, sizeof(label),
                           secret, sizeof(secret), &secret_len, &digits, &period));
}

static void test_sha1() {
    // "abc" 的标准 SHA-1。
    static const char kAbc[] = "abc";
    static const uint8_t kExpected[20] = {
        0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
        0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d,
    };
    uint8_t digest[20];
    totp_sha1((const uint8_t *)kAbc, 3, digest);
    assert(memcmp(digest, kExpected, sizeof(digest)) == 0);
}

int main(void) {
    test_base32();
    test_vectors();
    test_uri();
    test_sha1();
    puts("TOTP: RFC 6238 vectors, Base32 and otpauth parsing: PASS");
    return 0;
}
