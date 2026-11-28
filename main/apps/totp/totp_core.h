// RFC 6238 TOTP 的纯 C 实现：Base32 解码、SHA-1/HMAC 与 otpauth:// 解析。
// 不依赖 mbedtls，便于在主机上按 RFC 测试向量回归；密钥只在本地内存与 NVS 中出现。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TOTP_SECRET_MAX 32
#define TOTP_LABEL_MAX 24

// 解码 Base32（忽略空格、连字符与结尾 '='，大小写不敏感）。
bool totp_base32_decode(const char *in, uint8_t *out, size_t cap, size_t *out_len);

// 解析 otpauth://totp/Label?secret=...&digits=6&period=30。
// 也接受只粘贴 Base32 密钥的简写形式（标签记为“账户”）。
// 仅支持 SHA-1；algorithm=SHA256/SHA512 会被拒绝。
bool totp_uri_parse(const char *text, char *label, size_t label_cap,
                    uint8_t *secret, size_t secret_cap, size_t *secret_len,
                    uint8_t *digits, uint8_t *period);

// 计算时间片 counter 对应的动态码。digits 支持 6 或 8。
uint32_t totp_code(const uint8_t *secret, size_t secret_len, uint64_t counter,
                   uint8_t digits);

// 便捷封装：按 Unix 秒与周期求码。
uint32_t totp_code_at(const uint8_t *secret, size_t secret_len, uint64_t unix_seconds,
                      uint8_t digits, uint8_t period);

// 仅供测试：SHA-1/HMAC 中间值。
void totp_sha1(const uint8_t *data, size_t len, uint8_t out[20]);
void totp_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *data,
                    size_t len, uint8_t out[20]);

#ifdef __cplusplus
}
#endif
