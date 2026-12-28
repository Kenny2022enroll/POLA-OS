// ============================================================
// 文件: firmware/src/core/Crypto.h
// 用途: 商业化安全底座 —— 全部共用密码学原语(头文件内联, 无 .cpp):
//   1. 设备身份: eFuse MAC 派生 12 位十六进制设备号 (授权码绑定用)
//   2. SHA-256 流式/一次性摘要 (OTA 镜像与应用包签名校验)
//   3. HMAC-SHA256 (离线授权码验证)
//   4. ECDSA P-256 验签 (签名者私钥不上设备, 固件只嵌公钥)
// 设计取舍: 授权码用 HMAC(对称) 换 23 字符可轮盘输入的长度;
//   防逆向由 OEM 级别的 Secure Boot/Flash Encryption 承担, 见
//   docs/licensing.md。 mbedtls 在 Arduino-esp32 中随 TLS 引入,
//   本文件零新增链接负担(除 ECDSA 模块)。
// ============================================================
#pragma once
#include <Arduino.h>
#include <mbedtls/sha256.h>
#include <mbedtls/md.h>
#include <mbedtls/ecp.h>
#include <mbedtls/ecdsa.h>
#include <esp_efuse.h>
#include "edition.h"   // 版次宏(POLA_EDITION_PRO): 签名公钥分流用

// ---------------- 固件签名公钥(版次分流, 见 docs/版本体系.md) ----------------
// 社区版(开源): 下方开发密钥对应 tools/keys/dev_p256.pem —— 私钥随仓库
//   分发, 任何人可签, 不构成安全边界; 自托管用户自行换钥即可
//   (openssl ecparam -name prime256v1 -genkey -noout -out prod.pem;
//    openssl ec -in prod.pem -pubout -outform DER | tail -c 64 | xxd -p)。
// Pro 版(闭源): 生产公钥由私有仓库 firmware/src/pro/ProdKeys.h 注入
//   (仅私有仓库存在, 文件自带 namespace pola::crypto); 公开仓库没有
//   该文件, 社区版构建不进此分支, 也不可能引用任何 Pro 资产。
// 注意: 本分流块必须在命名空间之外 —— ProdKeys.h 自含命名空间,
//   在 pola::crypto 内部展开会形成 pola::crypto::pola::crypto 嵌套。
#if POLA_EDITION_PRO
#include "../pro/ProdKeys.h"
#else
namespace pola {
namespace crypto {
inline const uint8_t OTA_SIGN_PUBKEY[64] = {
    // 由 tools/keys/dev_p256.pem 导出 (构建时由 tools/polasign.py 校验一致)
    0xae, 0xc8, 0xb8, 0xa1, 0x75, 0x02, 0x93, 0x3a, 0x6c, 0x60, 0x3d, 0xc0,
    0x5f, 0xab, 0xf6, 0x0c, 0x53, 0xf2, 0x28, 0xec, 0xe7, 0x67, 0x27, 0x0e,
    0xa6, 0x17, 0x20, 0x10, 0x29, 0x5b, 0xd8, 0xef,
    0xb3, 0x26, 0x12, 0xdf, 0x48, 0xa6, 0x6e, 0x73, 0x10, 0x11, 0x1a, 0x1e,
    0xf9, 0x0b, 0x45, 0x64, 0x63, 0x8b, 0x21, 0x93, 0x87, 0xc1, 0xbe, 0x27,
    0x3d, 0x3e, 0x5d, 0xbd, 0x42, 0xbe, 0x86, 0xe4,
};
} // namespace crypto
} // namespace pola
#endif

namespace pola {
namespace crypto {

// ---------------- 设备身份 ----------------
// 12 位十六进制设备号(esptool chip_id 同源), 用于授权绑定与采购下单。
inline void deviceIdHex(char out[13]) {
    snprintf(out, 13, "%012llX",
             (unsigned long long)ESP.getEfuseMac());
}
// 与 deviceIdHex 同序(大端): bytes.fromhex(deviceIdHex) == deviceIdBytes
inline void deviceIdBytes(uint8_t out[6]) {
    uint64_t m = ESP.getEfuseMac();
    for (int i = 0; i < 6; ++i) out[i] = (uint8_t)(m >> (8 * (5 - i)));
}

// ---------------- SHA-256 ----------------
inline void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    mbedtls_sha256(data, len, out, 0);
}

struct Sha256Ctx {
    mbedtls_sha256_context c;
    void start() {
        mbedtls_sha256_init(&c);
        mbedtls_sha256_starts(&c, 0);
    }
    void update(const uint8_t* data, size_t len) {
        mbedtls_sha256_update(&c, data, len);
    }
    void finish(uint8_t out[32]) {
        mbedtls_sha256_finish(&c, out);
        mbedtls_sha256_free(&c);
    }
};

// ---------------- HMAC-SHA256 (离线授权码) ----------------
inline void hmacSha256(const uint8_t* key, size_t klen,
                       const uint8_t* data, size_t len, uint8_t out[32]) {
    const mbedtls_md_info_t* info =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_hmac(info, key, klen, data, len, out);
}

// ---------------- ECDSA P-256 验签 ----------------
// pub: 64B 原始公钥(X||Y, 不带 0x04 前缀); sig: 64B r||s(非 DER)。
// 返回 true = 签名有效。
inline bool ecdsaVerifyP256(const uint8_t pub[64], const uint8_t hash[32],
                            const uint8_t sig[64]) {
    mbedtls_ecp_group grp;
    mbedtls_ecp_point Q;
    mbedtls_mpi r, s;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&Q);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    bool ok = false;
    do {
        if (mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) != 0) break;
        uint8_t buf65[65];
        buf65[0] = 0x04;
        memcpy(buf65 + 1, pub, 64);
        if (mbedtls_ecp_point_read_binary(&grp, &Q, buf65, 65) != 0) break;
        if (mbedtls_mpi_read_binary(&r, sig, 32) != 0) break;
        if (mbedtls_mpi_read_binary(&s, sig + 32, 32) != 0) break;
        ok = (mbedtls_ecdsa_verify(&grp, hash, 32, &Q, &r, &s) == 0);
    } while (false);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&Q);
    mbedtls_ecp_group_free(&grp);
    return ok;
}

// hex 字符串 → 字节 (len 个字节, 输入 2*len 个 hex 字符); 失败返回 false
inline bool hexToBytes(const char* hex, uint8_t* out, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        uint8_t v = 0;
        for (int k = 0; k < 2; ++k) {
            char c = hex[i * 2 + k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (uint8_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (uint8_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (uint8_t)(c - 'A' + 10);
            else return false;
        }
        out[i] = v;
    }
    return true;
}

inline void bytesToHex(const uint8_t* data, size_t len, char* out) {
    static const char* H = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = H[data[i] >> 4];
        out[i * 2 + 1] = H[data[i] & 0xF];
    }
    out[len * 2] = 0;
}

} // namespace crypto
} // namespace pola
