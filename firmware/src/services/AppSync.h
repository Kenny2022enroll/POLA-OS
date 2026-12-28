// ============================================================
// 文件: firmware/src/services/AppSync.h
// 用途: OTA 应用资源包同步（design-iteration.md §7 M1）。
//   应用资源包按 appName 寻址, 只写 LittleFS /apps/<name>/,
//   不触碰 app 分区（零变砖风险）。页面运行时按名挂载资源
//   （见 §7 M2: Chat 词典）, 未安装走内置默认。
//
// 服务器约定（upd_srv, 端口 8080, 同固件检查通道）:
//   GET /apps/manifest          每行: "<name> <ver>\n"
//   GET /apps/<name>.pack       包格式:
//     POLA-APP <name> <ver>\n
//     FILE <filename> <size>\n<size 字节原始数据>
//     ...（若干 FILE 记录）
//     CRC32 <8位十六进制>\n                # 对全部 FILE 数据流计算
//
// 包名/版本不匹配即拒收; 全部数据校验通过才落版本号（原子语义）。
// 签名(模式2): 服务器可选在 CRC32 行后追加 "SIG <128位hex>" ——
//   ECDSA P-256(r||s), 对 "POLA-APP <name> <ver>\n" + 全部 FILE 数据流
//   的 SHA-256 签名(私钥不上设备, 固件只嵌公钥, 见 core/Crypto.h)。
//   有 SIG 且验签失败 → 拒收; 无 SIG(旧包) → 维持 CRC32 语义。
// 仅核1 调用（同步过程中阻塞 UI, 与固件检查同模式）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <WiFiClient.h>
#include <LittleFS.h>
#include "core/AppRegistry.h"
#include "core/Crypto.h"
#include "core/MiniParse.h"

namespace pola {
namespace appsync {

// ---- CRC32（无表位运算, 包体校验用） ----
inline uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t n) {
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (uint8_t k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320 & -(int32_t)(crc & 1));
    }
    return ~crc;
}

// 连接 + GET + 跳过响应头（复用固件检查的 8080 端口与重试策略）
inline WiFiClient* httpConnect(const char* server, const char* path) {
    WiFiClient* c = new WiFiClient();       // 调用方 delete（低频操作）
    c->setTimeout(10);
    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0) delay(500);
        if (!c->connect(server, 8080)) continue;
        c->printf("GET %s HTTP/1.0\r\nHost: %s:8080\r\nConnection: close\r\n\r\n",
                  path, server);
        c->flush();
        uint32_t start = millis();
        bool headerDone = false;
        while (millis() - start < 10000) {
            if (!c->connected() && !c->available()) break;
            if (c->available()) {
                String line = c->readStringUntil('\n');
                if (line.length() <= 2) { headerDone = true; break; }
            }
        }
        if (headerDone) return c;
        c->stop();
    }
    delete c;
    return nullptr;
}

// 读一行（\n 结尾, 去 \r）; 返回 false=流结束
inline bool readLine(WiFiClient* c, char* out, size_t cap) {
    size_t n = 0;
    int32_t start = millis();
    while (millis() - start < 10000) {
        if (!c->available()) {
            if (!c->connected()) return n > 0;
            delay(1);
            continue;
        }
        char ch = (char)c->read();
        if (ch == '\n') { out[n] = 0; return true; }
        if (ch != '\r' && n < cap - 1) out[n++] = ch;
    }
    out[n] = 0;
    return n > 0;
}

// 下载并安装一个包: /apps/<name>/ 下展开 FILE 记录, 末尾 CRC32 校验
inline bool installPack(const char* server, const char* name,
                        const char* ver) {
    char path[80];
    snprintf(path, sizeof(path), "/apps/%s.pack", name);
    WiFiClient* c = httpConnect(server, path);
    if (!c) return false;

    char dir[24];
    snprintf(dir, sizeof(dir), "/apps/%s", name);
    if (!LittleFS.exists("/apps")) LittleFS.mkdir("/apps");
    if (!LittleFS.exists(dir)) LittleFS.mkdir(dir);

    bool ok = false;
    char line[64];
    uint32_t crc = 0;
    crypto::Sha256Ctx sha;          // 签名区域: 包头 + 全部 FILE 数据流
    sha.start();
    do {
        if (!readLine(c, line, sizeof(line))) break;
        if (strncmp(line, "POLA-APP ", 9) != 0) break;   // 非包格式
        if (strstr(line + 9, name) != line + 9) break;   // 包名不符拒收
        sha.update((const uint8_t*)line, strlen(line));
        sha.update((const uint8_t*)"\n", 1);
        // 逐 FILE 记录: "FILE <fn> <size>"
        bool fileOk = true;
        char sigHex[130] = "";
        for (;;) {
            if (!readLine(c, line, sizeof(line))) { fileOk = false; break; }
            if (strncmp(line, "CRC32 ", 6) == 0) {
                uint32_t want = (uint32_t)strtoul(line + 6, nullptr, 16);
                ok = fileOk && (want == crc);
                // CRC32 行后可跟 SIG 行(旧包无 → EOF, 维持原语义)
                char next[64];
                if (ok && readLine(c, next, sizeof(next)) &&
                    strncmp(next, "SIG ", 4) == 0) {
                    strncpy(sigHex, next + 4, sizeof(sigHex) - 1);
                } else if (ok) {
                    sigHex[0] = ' ';   // 无签名标记(非空即旧包)
                    sigHex[1] = 0;
                }
                break;
            }
            if (strncmp(line, "FILE ", 5) != 0) { fileOk = false; break; }
            char fn[32];
            uint32_t sz32 = 0;
            {
                // 等价 sscanf(line+5, "%31s %lu")
                const char* q = line + 5;
                if (!miniparse::parseToken(q, fn, sizeof(fn))) { fileOk = false; break; }
                miniparse::matchWs(q, q);
                if (!miniparse::parseUInt(q, &sz32)) { fileOk = false; break; }
            }
            unsigned long size = sz32;
            if (size > 65536) {
                fileOk = false; break;
            }
            char fpath[24 + 32];
            snprintf(fpath, sizeof(fpath), "%s/%s", dir, fn);
            File f = LittleFS.open(fpath, "w");
            if (!f) { fileOk = false; break; }
            uint8_t buf[256];
            uint32_t start = millis();     // 停滞服务器兜底: 同步在核1 阻塞 UI
            while (size) {
                size_t chunk = size < sizeof(buf) ? size : sizeof(buf);
                if (millis() - start > 30000) { fileOk = false; break; }
                if (!c->available() && !c->connected()) { fileOk = false; break; }
                int got = c->read(buf, chunk);
                if (got <= 0) { delay(1); continue; }
                f.write(buf, got);
                crc = crc32Update(crc, buf, got);
                sha.update(buf, got);
                size -= got;
                start = millis();          // 有进展即重置
            }
            f.close();
        }
        // 签名验证(模式2): 有 SIG 行 → 必须验签通过才落包
        if (ok && sigHex[0] && sigHex[0] != ' ') {
            uint8_t sig[64], hash[32];
            sha.finish(hash);
            if (!crypto::hexToBytes(sigHex, sig, 64) ||
                !crypto::ecdsaVerifyP256(crypto::OTA_SIGN_PUBKEY, hash, sig)) {
                ok = false;          // 验签失败 → 拒收(等同 CRC 错)
            }
        } else {
            uint8_t discard[32];
            sha.finish(discard);     // 旧包无签名: 丢弃摘要, 维持 CRC 语义
        }
    } while (false);
    c->stop();
    delete c;
    if (!ok) LittleFS.rmdir(dir);            // 失败不留半包
    return ok;
}

// 同步入口: 拉清单 → 比对本地版本 → 逐包下载。
// 返回: >=0=安装/更新的包数, -1=无服务器, -2=无 WiFi, -3=清单拉取失败
inline int sync(const char* server) {
    if (WiFi.status() != WL_CONNECTED) return -2;
    if (!server || !server[0]) return -1;
    char manifest[384] = "";
    WiFiClient* c = httpConnect(server, "/apps/manifest");
    if (!c) return -1;
    size_t total = 0;
    while (c->available() && total < sizeof(manifest) - 1)
        manifest[total++] = (char)c->read();
    manifest[total] = 0;
    c->stop();
    delete c;
    if (!total) return -3;

    int updated = 0;
    char path[80];
    for (char* p = strtok(manifest, "\n"); p; p = strtok(nullptr, "\n")) {
        char name[12], ver[12];
        {
            // 等价 sscanf(p, "%11s %11s")
            const char* q = p;
            if (!miniparse::parseToken(q, name, sizeof(name))) continue;
            miniparse::matchWs(q, q);
            if (!miniparse::parseToken(q, ver, sizeof(ver))) continue;
        }
        char key[20];
        snprintf(key, sizeof(key), "appv_%.10s", name);
        char cur[12] = "";
        SystemContext& ctx = PolaOS::instance().ctx();
        ctx.config.getString(cur, sizeof(cur), key, "");
        if (!strcmp(cur, ver)) continue;     // 版本一致 → 跳过
        if (installPack(server, name, ver)) {
            snprintf(path, sizeof(path), "/apps/%s", name);
            ctx.config.setString(key, ver);
            updated++;
        }
    }
    return updated;
}

// 资源挂载辅助（M2）: 读 /apps/<name>/<file> 逐行词表到调用方数组。
// 返回词数; 文件不存在/为空返回 0（调用方回退内置默认）。
inline uint8_t loadWordList(const char* name, const char* file,
                            char (*out)[13], uint8_t maxWords) {
    char path[48];
    snprintf(path, sizeof(path), "/apps/%s/%s", name, file);
    File f = LittleFS.open(path, "r");
    if (!f) return 0;
    uint8_t n = 0;
    char line[24];
    while (n < maxWords && f.available()) {
        size_t len = f.readBytesUntil('\n', line, sizeof(line) - 1);
        line[len] = 0;
        char* cr = strchr(line, '\r');
        if (cr) *cr = 0;
        if (!line[0] || line[0] == '#') continue;
        strncpy(out[n], line, 12);
        out[n][12] = 0;
        if (out[n][0]) n++;
    }
    f.close();
    return n;
}

} // namespace appsync
} // namespace pola
