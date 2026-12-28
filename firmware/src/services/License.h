// ============================================================
// 文件: firmware/src/services/License.h
// 用途: 设备授权层 —— 离线授权码激活(模式1, docs/commercial-roadmap.md §3.2)。
//
// 授权码格式(23 字符 Crockford Base32, 可带 - / 空格分隔):
//   payload 6B: [0]=版本(=1) [1]=档位(0社区/1Pro)
//               [2..3]=特性位图(LE) [4..5]=有效期(自2026-01起的月数,0=永久,LE)
//   sig 8B: HMAC-SHA256(秘密, payload||设备MAC) 截断
//   14B → 112bit → 23 字符 Base32
// 对称密钥的取舍: 换取可在 128px 屏上轮盘输入的授权码长度;
//   防固件逆向提取密钥由 Secure Boot/Flash Encryption 承担(OEM 级)。
//   每个固件构建可用 -DPOLA_LICENSE_SECRET='"..."', 覆盖默认开发密钥。
//
// 档位(2026-10 版次体系重构, 见 docs/版本体系.md):
//   原三档 社区(0)/教育(1)/OEM(2) 合并为两档 社区(0)/Pro(1);
//   旧教育码(1)与旧 OEM 码(2)均按 Pro 解析(字节兼容, 不失效)。
//   注意: 社区版二进制**不含**任何 Pro 功能实现, 档位只作状态展示;
//   Pro 功能本体在私有仓库 pro/ 目录(闭源), 由编译期开关整体并入。
//
// 特性位图语义(社区版 = 全部既有功能, Pro 只在新增功能上设门):
//   bit0 FEAT_MDM   教师端管控(DeX 考试模式/锁屏指令)
//   bit1 FEAT_CLOUD 云端服务(托管应用商店/AI 服务)
//   bit2 FEAT_OEM   OEM 预装授权标识
// ============================================================
#pragma once
#include <Arduino.h>
#include <time.h>
#include "edition.h"
#include "core/Crypto.h"
#include "core/Lang.h"
#include "services/Config.h"

#ifndef POLA_LICENSE_SECRET
#define POLA_LICENSE_SECRET "pola-dev-2026"   // 开发默认, 发布版必须覆盖
#endif

namespace pola {
namespace license {

enum Tier : uint8_t { T_COMMUNITY = 0, T_PRO = 1 };

enum : uint16_t {
    FEAT_MDM   = 1 << 0,
    FEAT_CLOUD = 1 << 1,
    FEAT_OEM   = 1 << 2,
};

// Crockford Base32 (无 I/L/O/U 歧义字符)
static const char* const CROCKFORD = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

// ---- 运行时授权状态(activate 后由 init() 于下次开机载回) ----
static uint8_t  s_tier = T_COMMUNITY;
static uint16_t s_feat = 0;
static uint16_t s_expMonth = 0;   // 自 2026-01 起的月数; 0=永久
static bool     s_loaded = false;

inline void loadFromNvs(ConfigService& cfg) {
    char hex[16] = "";
    cfg.getString(hex, sizeof(hex), "lic", "");
    uint8_t payload[6];
    if (!crypto::hexToBytes(hex, payload, 6) || payload[0] != 1) {
        s_tier = T_COMMUNITY;
        s_feat = 0;
        s_expMonth = 0;
    } else {
        // 旧教育码(1)/旧 OEM 码(2)一律按 Pro 解析(字节兼容)
        s_tier = payload[1] >= 1 ? T_PRO : T_COMMUNITY;
        s_feat = (uint16_t)payload[2] | ((uint16_t)payload[3] << 8);
        s_expMonth = (uint16_t)payload[4] | ((uint16_t)payload[5] << 8);
    }
    s_loaded = true;
}

inline void ensureLoaded(ConfigService& cfg) {
    if (!s_loaded) loadFromNvs(cfg);
}

inline uint8_t tier() {
#if POLA_PRELICENSED
    return T_PRO;                    // 出厂预授权: 开箱即 Pro
#else
    return s_tier;
#endif
}
inline uint16_t expMonth() { return s_expMonth; }

// 有效期判定: 时钟未同步(<2026-01-01)时从宽 —— 不能因没校时把付费用户锁死
inline bool expired() {
    if (s_expMonth == 0) return false;
    time_t now = time(nullptr);
    if (now < 1767225600) return false;          // 2026-01-01 UTC
    struct tm tmv;
    gmtime_r(&now, &tmv);
    int months = (tmv.tm_year + 1900 - 2026) * 12 + tmv.tm_mon;
    return months >= (int)s_expMonth;
}

inline bool has(uint16_t feature) {
#if POLA_PRELICENSED
    (void)feature;                   // 出厂预授权: 全特性开放
    return true;
#else
    return !expired() && (s_feat & feature) != 0;
#endif
}

// 授权码归一化: 去分隔符、大写、O→0 / I→1 / L→1
inline size_t normalizeCode(const char* in, char* out, size_t cap) {
    size_t n = 0;
    for (; *in && n + 1 < cap; ++in) {
        char c = *in;
        if (c == '-' || c == ' ' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        out[n++] = c;
    }
    out[n] = 0;
    return n;
}

// Base32 解码 23 字符 → 14 字节 (末字符低 3 位为填充)
inline bool decodeCode(const char* code, uint8_t out[14]) {
    uint32_t acc = 0;
    uint8_t bits = 0;
    size_t n = 0;
    for (const char* p = code; *p; ++p) {
        const char* hit = strchr(CROCKFORD, *p);
        if (!hit) return false;
        acc = (acc << 5) | (uint32_t)(hit - CROCKFORD);
        bits += 5;
        while (bits >= 8 && n < 14) {
            bits -= 8;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return n == 14;
}

// 激活: 成功写入 NVS 并更新内存状态; 失败原因写入 err(可为 nullptr)。
inline bool activate(ConfigService& cfg, const char* codeRaw,
                     char* err = nullptr, size_t errCap = 0) {
    auto fail = [&](const char* msg) {
        if (err) snprintf(err, errCap, "%s", msg);
        return false;
    };
    char code[28];
    if (normalizeCode(codeRaw, code, sizeof(code)) != 23)
        return fail(tr("Need 23 chars", "授权码需23字符"));
    uint8_t buf[14];
    if (!decodeCode(code, buf))
        return fail(tr("Bad characters", "含无效字符"));
    const uint8_t* payload = buf;
    const uint8_t* sig = buf + 6;
    if (payload[0] != 1)
        return fail(tr("Unsupported code", "不支持的码版本"));

    // HMAC(秘密, payload||MAC) 前 8 字节比对
    uint8_t mac[6], macInput[12], digest[32];
    crypto::deviceIdBytes(mac);
    memcpy(macInput, payload, 6);
    memcpy(macInput + 6, mac, 6);
    crypto::hmacSha256((const uint8_t*)POLA_LICENSE_SECRET,
                       sizeof(POLA_LICENSE_SECRET) - 1,
                       macInput, sizeof(macInput), digest);
    uint8_t diff = 0;
    for (int i = 0; i < 8; ++i) diff |= (uint8_t)(digest[i] ^ sig[i]);
    if (diff != 0)
        return fail(tr("Wrong or wrong device", "授权码或设备不匹配"));

    char hex[13];
    crypto::bytesToHex(payload, 6, hex);
    cfg.setString("lic", hex);
    s_tier = payload[1] >= 1 ? T_PRO : T_COMMUNITY;
    s_feat = (uint16_t)payload[2] | ((uint16_t)payload[3] << 8);
    s_expMonth = (uint16_t)payload[4] | ((uint16_t)payload[5] << 8);
    return true;
}

inline void deactivate(ConfigService& cfg) {
#if POLA_PRELICENSED
    (void)cfg;                       // 出厂预授权不可撤销(零售设备)
#else
    cfg.setString("lic", "");
    s_tier = T_COMMUNITY;
    s_feat = 0;
    s_expMonth = 0;
#endif
}

} // namespace license
} // namespace pola
