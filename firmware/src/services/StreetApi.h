// ============================================================
// 文件: firmware/src/services/StreetApi.h
// 用途: 家行街（家庭银行街）服务端链路 —— TLS HTTP 客户端 + 流式 JSON 取值。
//
// 背景: 家行街跑在家里那台 Mac 的 Docker 栈里（https://<Mac 局域网 IP>:8443，
//   Caddy 边缘 + FastAPI 应用层）。板子只持本人的开放 API Key（请求头
//   X-Street-Key），家庭主令牌不离开那台机器 —— 板子被谁拿走，最多损失
//   一个成员的钱包，且该 Key 可在网页端「我的发布 → 开发接入」一键吊销。
//
// 传输: 自签证书 → setInsecure()（私有局域网；身份由成员 Key 兜底，
//   不校验证书链 —— 证书每次重签都会变，固件里没法预置指纹）。
//
// 内存: 响应体**不整份落盘** —— 只在共享暂存区(4KB)里滚动扫描，命中��
//   数组元素即刻回调给页面解析（页面只留紧凑行结构）。市场列表一份就
//   8KB+，整份收下会撑爆本板仅 320KB 的 DRAM。
//
// 并发: 与天气/股市/云服务共用 NetScratch 单块暂存区，同一时刻只有一个请求。
// ============================================================
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "services/NetScratch.h"
#include "core/MiniParse.h"

namespace pola {
namespace street {

// ================= JSON 扫描原语（无堆、无递归、单遍） =================

inline const char* jws(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    return p;
}

// 收尾修剪：若末尾落在多字节字符中间（半个汉字），丢掉它 —— 半个字会渲染成乱码
inline void utf8TrimTail(char* s, size_t len) {
    if (len == 0) return;
    const uint8_t last = (uint8_t)s[len - 1];
    if ((last & 0xC0) != 0x80) return;          // ASCII 结尾 → 天然完整
    size_t k = len - 1;
    while (k > 0 && ((uint8_t)s[k] & 0xC0) == 0x80) --k;
    const uint8_t lead = (uint8_t)s[k];
    const size_t expect = (lead >= 0xF0) ? 4 : (lead >= 0xE0) ? 3 : 2;
    if (len - k < expect) s[k] = 0;
}


// 有界版：跳过字符串（p 指向起始双引号），数据不完整返回 nullptr
inline const char* jstrEndB(const char* p, const char* end) {
    ++p;
    while (p < end) {
        if (*p == '\\') { p += 2; continue; }
        if (*p == '"') return p + 1;
        ++p;
    }
    return nullptr;
}

// 有界版：跳过一个完整值（对象/数组/字符串/数字/字面量），不完整返回 nullptr
inline const char* jvalEndB(const char* p, const char* end) {
    p = jws(p);
    if (p >= end) return nullptr;
    if (*p == '"') return jstrEndB(p, end);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (p < end) {
            if (*p == '"') {
                const char* e = jstrEndB(p, end);
                if (!e) return nullptr;
                p = e;
                continue;
            }
            if (*p == '{' || *p == '[') ++depth;
            else if (*p == '}' || *p == ']') {
                --depth;
                if (!depth) return p + 1;
            }
            ++p;
        }
        return nullptr;   // 半截数据
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']') ++p;
    return p;
}

// 在文本里找 "key"（要求其后紧跟 ':'，避免命中同名的字符串值）
inline const char* jfind(const char* body, const char* key) {
    char pat[24];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const size_t klen = strlen(pat);
    for (const char* p = body; (p = strstr(p, pat)) != nullptr; p += klen) {
        const char* q = jws(p + klen);
        if (*q == ':') return jws(q + 1);
    }
    return nullptr;
}

// 取数值（复用 MiniParse 的定点十进制解析，省下 strtod 的 flash）
// 注意：必须确认数字后面跟着 JSON 分隔符（, } ]）—— 否则分块到达时
// 会把「被截断的半个数字」（比如 "balance":0.8 而后面还有 3）当成完整值。
inline bool jnum(const char* body, const char* key, double& out) {
    const char* p = jfind(body, key);
    if (!p) return false;
    if (*p != '-' && *p != '+' && (*p < '0' || *p > '9')) return false;
    const char* q = p;
    if (*q == '-' || *q == '+') ++q;      // 负号/正号先跳过
    while ((*q >= '0' && *q <= '9') || *q == '.') ++q;
    if (*q != ',' && *q != '}' && *q != ']') return false;   // 半截数字 → 不认
    out = miniparse::parseDecimal(p);
    return true;
}

inline bool jint(const char* body, const char* key, int& out) {
    double v = 0;
    if (!jnum(body, key, v)) return false;
    out = (int)v;
    return true;
}

inline bool jbool(const char* body, const char* key, bool& out) {
    const char* p = jfind(body, key);
    if (!p) return false;
    if (strncmp(p, "true", 4) == 0) { out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { out = false; return true; }
    return false;
}

// 取字符串（UTF-8 原样透传；\uXXXX 仅作兜底）
inline bool jtext(const char* body, const char* key, char* out, size_t cap) {
    const char* p = jfind(body, key);
    if (!p || *p != '"') return false;
    ++p;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < cap) {
        if (*p == '\\') {
            ++p;
            switch (*p) {
                case 'n': out[o++] = '\n'; break;
                case 't': out[o++] = '\t'; break;
                case 'r': out[o++] = '\r'; break;
                case 'u': {
                    if (p[1] && p[2] && p[3] && p[4]) {
                        char hex[5] = {p[1], p[2], p[3], p[4], 0};
                        uint32_t cp = strtol(hex, nullptr, 16);
                        p += 4;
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
                default: if (*p) out[o++] = *p; break;
            }
            if (*p) ++p;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
    utf8TrimTail(out, o);
    return true;
}

// UTF-8 安全截断：不把一个多字节字符切成两半（半个汉字会渲染成乱码）
inline void utf8Cut(char* s, size_t maxBytes) {
    size_t n = strlen(s);
    if (n <= maxBytes) return;
    n = maxBytes;
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) --n;
    s[n] = 0;
}

// ================= 客户端 =================

class Api {
public:
    enum State : uint8_t { ST_IDLE, ST_CONNECT, ST_READ, ST_DONE, ST_ERROR };
    typedef void (*Sink)(void* ctx, const char* item, size_t len);

    static Api& instance() { static Api a; return a; }

    // ---- 配置（由页面从 NVS 读入；不落在这层，避免依赖内核头）----
    // url 形如 http://192.168.3.122:18080 或 https://host:8443
    // 家行街服务端用的是 **ECDSA 自签证书**，而本板 Arduino-ESP32 的
    // mbedTLS 不支持 ECDSA 证书链 → TLS 握手必失败。故默认走明文端口
    // :18080（成员 API Key 仍然逐请求鉴权，局域网即信任边界）。
    void setUrl(const char* url, const char* k) {
        tls_ = false;
        port_ = 80;
        const char* p = url ? url : "";
        if (!strncmp(p, "https://", 8)) { tls_ = true; port_ = 443; p += 8; }
        else if (!strncmp(p, "http://", 7)) { p += 7; }
        size_t i = 0;
        while (p[i] && p[i] != '/' && p[i] != ':' && i < sizeof(host_) - 1) {
            host_[i] = p[i];
            i++;
        }
        host_[i] = 0;
        if (p[i] == ':') port_ = (uint16_t)atoi(p + i + 1);
        strncpy(key_, k ? k : "", sizeof(key_) - 1);
        key_[sizeof(key_) - 1] = 0;
    }
    const char* host() const { return host_; }
    uint16_t port() const { return port_; }
    bool tls() const { return tls_; }
    bool configured() const { return host_[0] && key_[0]; }

    // ---- 请求（页面在 update() 里驱动，非阻塞读；仅 connect 短暂阻塞）----
    bool beginGet(const char* path) { return begin("GET", path, nullptr, 0); }
    bool beginPost(const char* path, const char* body) {
        return begin("POST", path, body, body ? strlen(body) : 0);
    }
    bool step();
    void abort();                 // 放弃当前请求
    void resetToIdle() { st_ = ST_IDLE; }
    State state() const { return st_; }
    int status() const { return status_; }
    const char* error() const { return err_; }
    const char* errorDetail() const { return errDetail_; }
    bool busy() const { return st_ == ST_CONNECT || st_ == ST_READ; }

    // ---- 取值登记（每次请求前 clearWants() 再登记）----
    void clearWants();
    void wantNum(const char* key, double* dst);
    void wantTxt(const char* key, char* dst, size_t cap);
    void wantArray(const char* key, Sink sink, void* ctx);
    int items() const { return itemCount_; }

private:
    static constexpr uint8_t MAX_WANTS = 4;
    static constexpr uint8_t MAX_ARRAYS = 2;

    struct NumWant { const char* key; double* dst; bool got; };
    struct TxtWant { const char* key; char* dst; size_t cap; bool got; };
    struct ArrWant { const char* key; Sink sink; void* ctx; bool started; bool done; uint32_t pos; };

    bool begin(const char* method, const char* path, const char* body, size_t bodyLen);
    bool doConnect();
    bool doRead();
    void feed();
    void scanScalars();
    void extractItems();
    void cleanup();
    void setErr(const char* e) {
        strncpy(err_, e, sizeof(err_) - 1);
        err_[sizeof(err_) - 1] = 0;
    }

    WiFiClient* client_ = nullptr;
    bool tls_ = false;
    char* buf_ = nullptr;             // NetScratch 暂存区
    size_t len_ = 0;
    char host_[32] = {0};
    char key_[56] = {0};
    uint16_t port_ = 8443;
    char path_[96] = {0};
    char method_[6] = {0};
    char body_[96] = {0};
    size_t bodyLen_ = 0;
    char err_[32] = {0};
    char errDetail_[96] = {0};   // 服务端 detail（如「钱包余额不足…」）
    int status_ = 0;
    uint32_t start_ = 0;
    bool statusParsed_ = false;
    State st_ = ST_IDLE;
    int itemCount_ = 0;

    NumWant nums_[MAX_WANTS];  uint8_t numN_ = 0;
    TxtWant txts_[MAX_WANTS];  uint8_t txtN_ = 0;
    ArrWant arrs_[MAX_ARRAYS]; uint8_t arrN_ = 0;
    uint8_t arrCur_ = 0;
};

inline void Api::clearWants() {
    numN_ = 0;
    txtN_ = 0;
    arrN_ = 0;
    arrCur_ = 0;
}

inline void Api::wantNum(const char* key, double* dst) {
    if (numN_ >= MAX_WANTS) return;
    nums_[numN_].key = key;
    nums_[numN_].dst = dst;
    nums_[numN_].got = false;
    numN_++;
}

inline void Api::wantTxt(const char* key, char* dst, size_t cap) {
    if (txtN_ >= MAX_WANTS) return;
    txts_[txtN_].key = key;
    txts_[txtN_].dst = dst;
    txts_[txtN_].cap = cap;
    txts_[txtN_].got = false;
    txtN_++;
}

inline void Api::wantArray(const char* key, Sink sink, void* ctx) {
    if (arrN_ >= MAX_ARRAYS) return;
    arrs_[arrN_].key = key;
    arrs_[arrN_].sink = sink;
    arrs_[arrN_].ctx = ctx;
    arrs_[arrN_].started = false;
    arrs_[arrN_].done = false;
    arrs_[arrN_].pos = 0;
    arrN_++;
}

inline bool Api::begin(const char* method, const char* path, const char* body, size_t bodyLen) {
    if (busy()) return false;
    if (!configured()) {
        setErr("not configured");
        st_ = ST_ERROR;
        return true;
    }
    strncpy(method_, method, sizeof(method_) - 1);
    method_[sizeof(method_) - 1] = 0;
    strncpy(path_, path, sizeof(path_) - 1);
    path_[sizeof(path_) - 1] = 0;
    bodyLen_ = 0;
    if (body && bodyLen < sizeof(body_) - 1) {
        memcpy(body_, body, bodyLen);
        body_[bodyLen] = 0;
        bodyLen_ = bodyLen;
    }
    itemCount_ = 0;
    status_ = 0;
    statusParsed_ = false;
    arrCur_ = 0;
    for (uint8_t i = 0; i < arrN_; ++i) {
        arrs_[i].started = false;
        arrs_[i].done = false;
        arrs_[i].pos = 0;
    }
    for (uint8_t i = 0; i < numN_; ++i) nums_[i].got = false;
    for (uint8_t i = 0; i < txtN_; ++i) txts_[i].got = false;
    st_ = ST_CONNECT;
    start_ = millis();
    return true;
}

inline void Api::cleanup() {
    // 服务端 4xx/5xx 会带 detail（如「钱包余额不足…」），释放暂存区前提出来
    if (buf_ && status_ >= 400 && errDetail_[0] == 0) {
        jtext(buf_, "detail", errDetail_, sizeof(errDetail_));
    }
    if (client_) {
        client_->stop();
        delete client_;
        client_ = nullptr;
    }
    if (buf_) {
        NetScratch::instance().release();
        buf_ = nullptr;
    }
    len_ = 0;
}

inline void Api::abort() {
    cleanup();
    st_ = ST_IDLE;
}

inline bool Api::step() {
    switch (st_) {
        case ST_CONNECT: return doConnect();
        case ST_READ:    return doRead();
        default:         return false;
    }
}

inline bool Api::doConnect() {
    buf_ = NetScratch::instance().acquire();
    if (!buf_) {                 // 别的页正占着暂存区
        setErr("busy");
        st_ = ST_ERROR;
        return true;
    }
    len_ = 0;
    if (tls_) {
        auto* s = new WiFiClientSecure();
        s->setInsecure();
        s->setTimeout(5000);
        client_ = s;
    } else {
        auto* c = new WiFiClient();
        c->setTimeout(5000);
        client_ = c;
    }
    if (!client_->connect(host_, port_)) {
        cleanup();
        setErr("connect failed");
        st_ = ST_ERROR;
        return true;
    }
    char req[384];
    int n = snprintf(req, sizeof(req),
                     "%s %s HTTP/1.1\r\n"
                     "Host: %s:%u\r\n"
                     "X-Street-Key: %s\r\n"
                     "User-Agent: pola-os\r\n"
                     "Accept: application/json\r\n"
                     "Connection: close\r\n",
                     method_, path_, host_, (unsigned)port_, key_);
    if (n < 0 || n >= (int)sizeof(req)) {
        cleanup();
        setErr("request too long");
        st_ = ST_ERROR;
        return true;
    }
    if (bodyLen_) {
        int m = snprintf(req + n, sizeof(req) - n,
                         "Content-Type: application/json\r\nContent-Length: %u\r\n\r\n",
                         (unsigned)bodyLen_);
        if (m > 0 && n + m < (int)sizeof(req)) n += m;
        client_->write((const uint8_t*)req, n);
        client_->write((const uint8_t*)body_, bodyLen_);
    } else {
        int m = snprintf(req + n, sizeof(req) - n, "\r\n");
        if (m > 0) n += m;
        client_->write((const uint8_t*)req, n);
    }
    st_ = ST_READ;
    return true;
}

inline bool Api::doRead() {
    bool any = false;
    const uint32_t now = millis();
    while (client_ && client_->available()) {
        size_t room = NetScratch::CAP - 1 - len_;   // 留 1 字节给 NUL
        if (room == 0) {            // 单个元素超过暂存区上限 → 明确失败，别静默卡死
            setErr("response too large");
            st_ = ST_ERROR;
            cleanup();
            return true;
        }
        size_t want = room > 512 ? 512 : room;
        int n = client_->read((uint8_t*)buf_ + len_, want);
        if (n <= 0) break;
        len_ += (size_t)n;
        buf_[len_] = 0;
        any = true;
        feed();
    }
    if (client_ && !client_->connected() && !client_->available()) {
        st_ = ST_DONE;
        cleanup();
    } else if ((int32_t)(now - start_) > 25000) {
        setErr("timeout");
        st_ = ST_ERROR;
        cleanup();
    }
    return any;
}

inline void Api::feed() {
    if (!statusParsed_) {
        const char* h = strstr(buf_, "HTTP/1.");
        if (h) {
            const char* sp = strchr(h, ' ');
            if (sp) status_ = atoi(sp + 1);
            statusParsed_ = true;
        }
    }
    scanScalars();
    extractItems();
}

// 标量扫描：命中即锁定（同名键只取第一次，避免被数组里的同名字段覆盖）
inline void Api::scanScalars() {
    if (len_ == 0) return;
    for (uint8_t i = 0; i < numN_; ++i) {
        if (nums_[i].got) continue;
        double v = 0;
        if (jnum(buf_, nums_[i].key, v)) {
            *nums_[i].dst = v;
            nums_[i].got = true;
        }
    }
    for (uint8_t i = 0; i < txtN_; ++i) {
        if (txts_[i].got) continue;
        char tmp[96];
        if (jtext(buf_, txts_[i].key, tmp, sizeof(tmp))) {
            strncpy(txts_[i].dst, tmp, txts_[i].cap - 1);
            txts_[i].dst[txts_[i].cap - 1] = 0;
            txts_[i].got = true;
        }
    }
}

// 数组元素提取：按登记顺序逐个数组来，取到一个元素就回调一次并从暂存区消费掉
inline void Api::extractItems() {
    while (arrCur_ < arrN_) {
        ArrWant& w = arrs_[arrCur_];
        if (!w.started) {
            const char* p = jfind(buf_, w.key);
            if (!p) {
                // 键可能跨块到达：只留尾部（前面的内容标量已扫过）
                if (len_ > 48) {
                    memmove(buf_, buf_ + len_ - 48, 48);
                    len_ = 48;
                    buf_[48] = 0;
                }
                return;
            }
            if (p >= buf_ + len_) return;   // ':' 刚到、值还没来齐 → 等下一块
            if (*p != '[') {          // 不是数组 → 跳过这个登记
                w.done = true;
                ++arrCur_;
                continue;
            }
            w.started = true;
            w.pos = (uint32_t)(p - buf_) + 1;
        }
        bool progressed = false;
        while (true) {
            if (w.pos >= len_) break;
            const char* q = buf_ + w.pos;
            while (q < buf_ + len_ &&
                   (*q == ' ' || *q == ',' || *q == '\n' || *q == '\r' || *q == '\t')) ++q;
            if (q >= buf_ + len_) { w.pos = len_; break; }
            if (*q == ']') {          // 数组收尾 → 换下一个登记
                w.done = true;
                ++arrCur_;
                progressed = true;
                break;
            }
            if (*q != '{' && *q != '[') {   // 标量元素：本层不需要，跳过
                const char* c = q;
                while (c < buf_ + len_ && *c != ',') ++c;
                if (c >= buf_ + len_) { w.pos = len_; break; }
                size_t consumed = (size_t)(c + 1 - buf_);
                memmove(buf_, buf_ + consumed, len_ - consumed);
                len_ -= consumed;
                buf_[len_] = 0;
                w.pos = 0;
                progressed = true;
                continue;
            }
            const char* e = jvalEndB(q, buf_ + len_);
            if (!e) { w.pos = (uint32_t)(q - buf_); break; }   // 半截 → 等下一块
            if (w.sink) w.sink(w.ctx, q, (size_t)(e - q));
            itemCount_++;
            size_t consumed = (size_t)(e - buf_);
            memmove(buf_, buf_ + consumed, len_ - consumed);
            len_ -= consumed;
            buf_[len_] = 0;
            w.pos = 0;
            progressed = true;
        }
        if (!progressed) return;
    }
}

} // namespace street
} // namespace pola