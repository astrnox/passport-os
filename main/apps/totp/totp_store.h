// 2FA 账户的本地存储。密钥只保存在本机 NVS，不上传、不打印。
#pragma once

#include "totp_core.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TOTP_MAX_ACCOUNTS 6

typedef struct {
    char label[TOTP_LABEL_MAX];
    uint8_t secret[TOTP_SECRET_MAX];
    uint8_t secret_len;
    uint8_t digits;
    uint8_t period;
} totp_account_t;

typedef enum {
    TOTP_STORE_OK = 0,
    TOTP_STORE_FULL,
    TOTP_STORE_INVALID,
    TOTP_STORE_DUPLICATE,
    TOTP_STORE_IO,
} totp_store_result_t;

// 读取全部账户；返回实际数量（损坏或空白时返回 0）。
size_t totp_store_load(totp_account_t *out, size_t max);

// 从 otpauth:// 链接或裸 Base32 密钥添加一个账户。
totp_store_result_t totp_store_add(const char *text);

// 删除指定下标的账户。
totp_store_result_t totp_store_remove(size_t index);

#ifdef __cplusplus
}
#endif
