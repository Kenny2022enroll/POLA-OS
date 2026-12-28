// ============================================================
// 文件: firmware/src/services/AiCloud.h
// 用途: AI 语音助手云端链路（OpenAI 兼容 API）。
//   1. transcribe(): POST {base}/v1/audio/transcriptions
//      multipart 上传 /ai_rec.wav → 识别文本（whisper 系模型）；
//   2. chat(): POST {base}/v1/chat/completions
//      系统提示词(设备能力+状态) + 用户语音文本 → 单行 JSON
//      {"action","arg","reply"}（意图+口令回复）。
// 设计: 阻塞式实现，仅限核0 worker 任务调用（页面轮询状态位）。
//   TLS 走 WiFiClientSecure + setInsecure()（无 PSRAM，不校验证书；
//   私有部署/中转服务建议用 http:// 基地址）。响应体支持 chunked
//   与 Content-Length 两种编码；JSON 提取用轻量扫描（\uXXXX 转
//   UTF-8），禁止 String 类。
// ============================================================
#pragma once
#include <Arduino.h>
#include "services/NetScratch.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "hal/Mic.h"

namespace pola {
namespace ai {

// ---- URL 解析: scheme://host[:port][/base] → 各分量 ----
inline bool parseUrl(const char* url, bool& tls, char* host, size_t hlen,
                     uint16_t& port, char* path, size_t plen) {
    const char* p = strstr(url, "://");
    if (!p) return false;
    tls = strncmp(url, "https", 5) == 0;
    p += 3;
    const char* slash = strchr(p, '/');
    const char* hostEnd = slash ? slash : url + strlen(url);
    size_t hn = (size_t)(hostEnd - p);
    if (hn == 0 || hn >= hlen) return false;
    memcpy(host, p, hn); host[hn] = 0;
    port = tls ? 443 : 80;
    char* colon = strchr(host, ':');
    if (colon) { *colon = 0; port = (uint16_t)atoi(colon + 1); }
    if (plen) path[0] = 0;
    if (slash && slash[1]) { strncpy(path, slash, plen - 1); path[plen - 1] = 0; }
    // 去尾斜杠（拼接 /v1/... 用）
    size_t l = strlen(path);
    while (l && path[l - 1] == '/') path[--l] = 0;
    return true;
}

// ---- 逐块读取响应体（处理 chunked；超时由 deadline 控制） ----
inline int readBody(WiFiClient& c, char* buf, size_t cap, uint32_t deadline,
                    int* status = nullptr) {
    // 先扫头: 状态码 + 是否 chunked + Content-Length
    if (status) *status = 0;
    bool chunked = false;
    int contentLen = -1;
    char line[128];
    size_t n;
    bool first = true;
    while ((n = c.readBytesUntil('\n', line, sizeof(line) - 1)) > 0) {
        line[n] = 0;
        if (first) {
            first = false;
            // "HTTP/1.1 200 OK" → 取第二个空格分隔字段
            const char* sp = strchr(line, ' ');
            if (sp && status) *status = atoi(sp + 1);
        }
        if (!strncmp(line, "Transfer-Encoding:", 18)) {
            if (strstr(line, "chunked")) chunked = true;
        } else if (!strncasecmp(line, "Content-Length:", 15)) {
            contentLen = atoi(line + 15);
        }
        if (line[0] == '\r' || line[0] == '\n' || n == 1) break;  // 头结束
    }
    size_t used = 0;
    uint32_t t0 = millis();
    if (chunked) {
        while (used < cap - 1 && (int32_t)(deadline - millis()) > 0) {
            n = c.readBytesUntil('\n', line, sizeof(line) - 1);
            if (n == 0 && !c.connected()) break;
            long sz = strtol(line, nullptr, 16);
            if (sz <= 0) break;
            while (sz > 0 && used < cap - 1 && c.connected()) {
                if (c.available()) {
                    size_t k = c.read((uint8_t*)buf + used,
                                      (sz < (long)(cap - 1 - used)) ? sz : (cap - 1 - used));
                    if (!k) break;
                    used += k; sz -= k;
                } else {
                    if (millis() - t0 > 30000) return (int)used;
                    delay(2);
                }
            }
            // 块尾 \r\n
            char tail[4];
            c.readBytesUntil('\n', tail, sizeof(tail) - 1);
        }
    } else {
        int want = contentLen;
        while ((want < 0 || want > 0) && used < cap - 1
               && (int32_t)(deadline - millis()) > 0) {
            if (c.available()) {
                size_t k = c.read((uint8_t*)buf + used, cap - 1 - used);
                if (!k) break;
                used += k;
                if (want > 0) want -= (int)k;
            } else if (!c.connected()) {
                break;
            } else {
                delay(2);
            }
        }
    }
    buf[used] = 0;
    return (int)used;
}

// ---- 建立 TLS/明文连接（调用方 delete 释放） ----
inline WiFiClient* connectUrl(const char* host, uint16_t port, bool tls) {
    WiFiClient* c;
    if (tls) {
        auto* s = new WiFiClientSecure();
        if (!s) return nullptr;
        s->setInsecure();      // 无 PSRAM 不做证书校验（见文件头说明）
        c = s;
    } else {
        c = new WiFiClient();
        if (!c) return nullptr;
    }
    c->setTimeout(10000);
    if (!c->connect(host, port)) { delete c; return nullptr; }
    return c;
}

// ---- JSON 字符串转义(流式追加): "与\ 加前缀, 换行剥除(单行协议)。
// 返回写入字节数; cap 含终结符, 永不越界 ----
inline size_t jsonAppendEscaped(char* dst, size_t cap, const char* src) {
    if (!cap) return 0;
    size_t o = 0;
    for (const char* p = src; *p && o + 2 < cap; ++p) {
        if (*p == '"' || *p == '\\') dst[o++] = '\\';
        if (*p != '\n' && *p != '\r') dst[o++] = *p;
    }
    dst[o] = 0;
    return o;
}

// ---- JSON 字符串字段提取（跳过已有引号语义; 支持 \uXXXX 转义） ----
inline void jsonStr(const char* body, const char* key, char* out, size_t len) {
    out[0] = 0;
    char pat[24];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(body, pat);
    if (!p) return;
    p += strlen(pat);
    while (*p == ' ' || *p == ':') p++;
    if (*p != '"') return;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 4 < len) {
        if (*p == '\\') {
            p++;
            switch (*p) {
                case 'n': out[o++] = '\n'; break;
                case 't': out[o++] = '\t'; break;
                case 'r': out[o++] = '\r'; break;
                case 'b': out[o++] = '\b'; break;
                case 'f': out[o++] = '\f'; break;
                case 'u': {
                    if (p[1] && p[2] && p[3] && p[4]) {
                        char hex[5] = {p[1], p[2], p[3], p[4], 0};
                        uint32_t cp = strtol(hex, nullptr, 16);
                        p += 4;
                        // BMP → UTF-8（代理对不处理，语音助手场景足够）
                        if (cp < 0x80) out[o++] = (char)cp;
                        else if (cp < 0x800) {
                            out[o++] = (char)(0xC0 | (cp >> 6));
                            out[o++] = (char)(0x80 | (cp & 0x3F));
                        } else {
                            out[o++] = (char)(0xE0 | (cp >> 12));
                            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                            out[o++] = (char)(0x80 | (cp & 0x3F));
                        }
                    }
                    break;
                }
                default: out[o++] = *p; break;
            }
            if (*p) p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
}

// ---- 语音转文字: multipart 上传内存中的 WAV → {"text": "..."} ----
// （WAV 分块链式存于 RAM; 流式跨块读取直接发往网络, 零 Flash 写入）
inline bool transcribe(const char* url, const char* key,
                       const MicRecorder& mic,
                       const char* model, char* outText, size_t len,
                       int* outStatus = nullptr) {
    outText[0] = 0;
    if (outStatus) *outStatus = 0;
    bool tls; char host[64]; uint16_t port; char base[48];
    if (!parseUrl(url, tls, host, sizeof(host), port, base, sizeof(base)))
        return false;
    uint32_t fsz = (uint32_t)mic.totalLen();
    if (!fsz) return false;

    static const char B[] = "----polaFormBoundary7f3a9c1d";
    char p1[160], p2[200], p3[48];
    snprintf(p1, sizeof(p1),
             "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n"
             "%s\r\n", B, model);
    snprintf(p2, sizeof(p2),
             "--%s\r\nContent-Disposition: form-data; name=\"file\"; "
             "filename=\"audio.wav\"\r\nContent-Type: audio/wav\r\n\r\n", B);
    snprintf(p3, sizeof(p3), "\r\n--%s--\r\n", B);
    char reqPath[96];
    snprintf(reqPath, sizeof(reqPath), "%s/v1/audio/transcriptions", base);
    char auth[130] = "";
    if (key[0]) snprintf(auth, sizeof(auth), "Authorization: Bearer %s\r\n", key);

    bool ok = false;
    // 只需容纳 HTTP 头 + 表单头两段（WAV 本体随后按块流式发送）
    size_t headCap = strlen(reqPath) + strlen(host) + strlen(auth)
                   + strlen(p1) + strlen(p2) + 160;
    char* head = (char*)malloc(headCap);
    if (!head) return false;
    uint32_t payload = strlen(p1) + strlen(p2) + fsz + strlen(p3);
    int hl = snprintf(head, headCap,
        "POST %s HTTP/1.1\r\nHost: %s\r\n%s"
        "Content-Type: multipart/form-data; boundary=%s\r\n"
        "Content-Length: %u\r\nConnection: close\r\n\r\n"
        "%s%s", reqPath, host, auth, B, (unsigned)payload, p1, p2);
    if (hl > 0 && hl < (int)headCap) {
        WiFiClient* c = connectUrl(host, port, tls);
        if (c) {
            c->write((const uint8_t*)head, hl);
            uint32_t sent = 0;
            uint8_t chunk[512];            // worker 栈, 跨块读→流式发
            while (sent < fsz) {
                size_t k = mic.read(sent, chunk,
                                    (fsz - sent < sizeof(chunk))
                                        ? (size_t)(fsz - sent)
                                        : sizeof(chunk));
                if (!k) break;
                size_t w = c->write(chunk, k);
                if (!w) break;
                sent += w;
            }
            ok = (sent == fsz);
            static char body[1024];    // worker 单任务独占，静态免堆
            int status = 0;
            readBody(*c, body, sizeof(body), millis() + 30000, &status);
            // 诊断: 上传字节/状态码/响应头 64B —— "识别失败"时串口定位
            Serial.printf("[ai] ASR sent=%u status=%d resp=%.64s\n",
                          (unsigned)sent, status, body);
            ok = ok && (status == 200 || status == 201);
            if (outStatus) *outStatus = status;
            if (ok) jsonStr(body, "text", outText, len);
            c->stop(); delete c;
        }
    }
    free(head);
    return ok;
}

// ---- 意图解析: chat/completions → 单行 JSON {"action","arg","reply"} ----
inline bool chat(const char* url, const char* key, const char* model,
                 const char* sysPrompt, const char* userText,
                 char* outRaw, size_t rawLen, int* outStatus = nullptr) {
    outRaw[0] = 0;
    if (outStatus) *outStatus = 0;
    bool tls; char host[64]; uint16_t port; char base[48];
    if (!parseUrl(url, tls, host, sizeof(host), port, base, sizeof(base)))
        return false;

    // 请求体: 系统提示词与用户文本流式转义写入(免 2×1KB 级静态缓冲;
    // 提示词内嵌 JSON 示例, 不转义会让服务器端 json.loads 抛错)
    // body/resp 共用 NetScratch 4KB 暂存区(请求与响应分时, 省 3.5KB 静态)
    char* body = NetScratch::instance().acquire();
    if (!body) return false;
    constexpr size_t BODY_CAP = 1500;
    int bl = snprintf(body, BODY_CAP,
        "{\"model\":\"%s\",\"stream\":false,\"temperature\":0.2,"
        "\"messages\":[{\"role\":\"system\",\"content\":\"",
        model);
    if (bl <= 0) { NetScratch::instance().release(); return false; }
    bl += (int)jsonAppendEscaped(body + bl, BODY_CAP - bl - 1, sysPrompt);
    bl += (int)snprintf(body + bl, sizeof(body) - bl,
        "\",\"role\":\"user\",\"content\":\"");
    bl += (int)jsonAppendEscaped(body + bl, BODY_CAP - bl - 1, userText);
    bl += (int)snprintf(body + bl, BODY_CAP - bl, "\"}]}");
    if (bl <= 0 || bl >= (int)BODY_CAP) {
        NetScratch::instance().release();
        return false;
    }

    char reqPath[96];
    snprintf(reqPath, sizeof(reqPath), "%s/v1/chat/completions", base);
    char auth[130] = "";
    if (key[0]) snprintf(auth, sizeof(auth), "Authorization: Bearer %s\r\n", key);
    char head[256];
    int hl = snprintf(head, sizeof(head),
        "POST %s HTTP/1.1\r\nHost: %s\r\n%s"
        "Content-Type: application/json\r\nContent-Length: %d\r\n"
        "Connection: close\r\n\r\n", reqPath, host, auth, bl);

    bool ok = false;
    WiFiClient* c = connectUrl(host, port, tls);
    if (!c) {
        NetScratch::instance().release();   // 连接失败也必须归还暂存区
        return false;
    }
    {
        c->write((const uint8_t*)head, hl);
        c->write((const uint8_t*)body, bl);
        char* resp = body + 1536;              // 同块后半段作响应缓冲(2.5KB)
        int status = 0;
        readBody(*c, resp, NetScratch::CAP - 1536, millis() + 30000, &status);
        Serial.printf("[ai] chat status=%d resp=%.64s\n", status, resp);
        if (outStatus) *outStatus = status;
        if (status == 200) {
            jsonStr(resp, "content", outRaw, rawLen);
            ok = outRaw[0] != 0;
        }
        c->stop(); delete c;
        NetScratch::instance().release();
    }
    return ok;
}

} // namespace ai
} // namespace pola
