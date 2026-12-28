// ============================================================
// 文件: firmware/src/services/DeXServer.cpp
// 用途: DeX 模式实现 —— 多窗口 WebSocket 服务器 + HTML 页面。
// ============================================================
#include "services/DeXServer.h"
#include <WiFiClient.h>
#include <WiFiServer.h>
#include <mbedtls/sha1.h>

#include "core/PolaOS.h"
#include "core/PolaPage.h"
#include "core/MiniParse.h"

// 应用页面单例声明
#include "ui/pages/TimerPage.h"
#include "ui/pages/StopwatchPage.h"
#include "ui/pages/CalculatorPage.h"
#include "ui/pages/NotepadPage.h"
#include "ui/pages/GameMenuPage.h"
#include "ui/pages/WeatherPage.h"

namespace pola {

namespace {

constexpr uint8_t WS_OP_TEXT   = 0x01;
constexpr uint8_t WS_OP_BINARY = 0x02;
constexpr uint8_t WS_OP_CLOSE  = 0x08;
constexpr uint8_t WS_FIN       = 0x80;

} // namespace

// 注意: DeXServer 成员函数不可在匿名命名空间内定义
// (会变成 pola::{anon}::DeXServer, 与 pola::DeXServer 不匹配)
void DeXServer::wsAcceptKey(const char* key, char out[29]) {
    static const char* magic = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char combined[128];
    int n = snprintf(combined, sizeof(combined), "%s%s", key, magic);
    uint8_t sha[20];
    mbedtls_sha1((const uint8_t*)combined, n, sha);
    // base64 编码(修复: 20字节尾组只有2字节, 第4字符必须是'=',
    // 旧版恒输出数据字符 → Accept 值错误 → 浏览器拒绝握手 → 无限重连。
    // 修复版已经宿主机对照 Python base64 + RFC 6455 官方向量验证)
    static const char* b64 =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int o = 0;
    for (int i = 0; i < 20; i += 3) {
        int rem = 20 - i;
        uint32_t v = ((uint32_t)sha[i] << 16)
                   | ((i + 1 < 20 ? (uint32_t)sha[i + 1] : 0) << 8)
                   |  (i + 2 < 20 ? (uint32_t)sha[i + 2] : 0);
        out[o++] = b64[(v >> 18) & 0x3F];
        out[o++] = b64[(v >> 12) & 0x3F];
        out[o++] = (rem >= 2) ? b64[(v >> 6) & 0x3F] : '=';
        out[o++] = (rem >= 3) ? b64[ v        & 0x3F] : '=';
    }
    out[28] = 0;
}

// 按 appId 创建对应页面单例
PolaPage* createPage(const char* appId) {
    if (strcmp(appId, "Timer") == 0)     return &TimerPage::instance();
    if (strcmp(appId, "Stopwatch") == 0) return &StopwatchPage::instance();
    if (strcmp(appId, "Calc") == 0)      return &CalculatorPage::instance();
    if (strcmp(appId, "Notes") == 0)     return &NotepadPage::instance();
    if (strcmp(appId, "Games") == 0)     return &GameMenuPage::instance();
    if (strcmp(appId, "Weather") == 0)   return &WeatherPage::instance();
    return nullptr;
}

// ==================== 公共 API ====================

void DeXServer::start(EventQueue* events, Display* display) {
    if (running_) return;
    events_ = events;
    display_ = display;
    running_ = true;
    framesReady_ = false;
    for (uint8_t i = 0; i < MAX_SLOTS; ++i) slots_[i].close();
    xTaskCreatePinnedToCore(taskFunc, "pola_dex", 5120, this, 1, &task_, 0);
}

void DeXServer::stop() {
    running_ = false;
    // 关闭所有槽位
    for (uint8_t i = 0; i < MAX_SLOTS; ++i) slots_[i].close();
    framesReady_ = false;
    if (task_) {
        vTaskDelay(pdMS_TO_TICKS(100));
        vTaskDelete(task_);
        task_ = nullptr;
    }
}

const char* DeXServer::url(char* buf, size_t cap) const {
    // 不带 http:// 前缀: 128px 屏放不下全长 URL (25字符×6px=150px),
    // "192.168.x.x:81" = 18字符≈108px 可完整居中显示
    snprintf(buf, cap, "%s:%u",
             WiFi.localIP().toString().c_str(), PORT);
    return buf;
}

void DeXServer::swapSlotFrame(uint8_t i) {
    if (i >= MAX_SLOTS) return;
    if (!slots_[i].active) return;
    memcpy(slots_[i].ready, slots_[i].buffer, 1024);
    framesReady_ = true;
    slots_[i].dirty = false;
}

// ==================== 网络任务（核0） ====================

void DeXServer::taskFunc(void* arg) {
    static_cast<DeXServer*>(arg)->serve();
}

void DeXServer::serve() {
    WiFiServer server(PORT);
    server.begin();
    server.setNoDelay(true);

    WiFiClient wsClient;

    while (running_) {
        if (WiFi.status() != WL_CONNECTED) {
            wsClient.stop();
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        WiFiClient client = server.accept();
        if (client) {
            if (!wsClient || !wsClient.connected()) {
                // 读取 HTTP 请求
                char req[512] = {};
                int pos = 0;
                uint32_t start = millis();
                while (pos < 511 && millis() - start < 1000) {
                    while (client.available() > 0 && pos < 511) {
                        char c = client.read();
                        req[pos++] = c;
                        if (pos >= 4 && req[pos-4]=='\r' && req[pos-3]=='\n'
                                   && req[pos-2]=='\r' && req[pos-1]=='\n')
                            goto parsed;
                    }
                    delay(5);
                }
            parsed:
                req[pos] = 0;

                if (strstr(req, "Upgrade: websocket") ||
                    strstr(req, "upgrade: websocket")) {
                    // 配对审批(模式3): 先验证握手头, 再等设备端物理确认。
                    // 期间不回 101 —— 浏览器停在"连接中", 用户在 OLED 上
                    // T+H 允许 / P+Y 拒绝; 60s 超时自动拒绝。
                    char wsKey[64] = {};
                    if (!findHeader(req, "Sec-WebSocket-Key:", wsKey,
                                    sizeof(wsKey)) &&
                        !findHeader(req, "sec-websocket-key:", wsKey,
                                    sizeof(wsKey))) {
                        client.stop();
                    } else {
                        pairPending_ = true;
                        pairApproved_ = false;
                        pairDenied_ = false;
                        uint32_t t0 = millis();
                        bool allowed = false;
                        while (running_ && millis() - t0 < PAIR_TIMEOUT_MS) {
                            if (pairApproved_) { allowed = true; break; }
                            if (pairDenied_) break;
                            vTaskDelay(pdMS_TO_TICKS(100));
                        }
                        pairPending_ = false;
                        if (allowed && httpUpgrade(client, req)) {
                            wsClient.stop();
                            wsClient = client;
                        } else {
                            client.stop();
                        }
                    }
                } else {
                    // 返回 HTML
                    const char* html = DEX_HTML;
                    size_t hlen = strlen_P(html);
                    client.print(
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: text/html; charset=utf-8\r\n"
                        "Content-Length: " + String(hlen) + "\r\n"
                        "Connection: close\r\n"
                        "\r\n");
                    const size_t chunk = 512;
                    for (size_t i = 0; i < hlen; i += chunk) {
                        size_t n = (hlen - i > chunk) ? chunk : hlen - i;
                        char buf[chunk];
                        memcpy_P(buf, html + i, n);
                        client.write((const uint8_t*)buf, n);
                    }
                    client.flush();
                    client.stop();
                }
            } else {
                client.stop();
            }
        }

        // 向 WebSocket 客户端推送帧
        if (wsClient && wsClient.connected()) {
            // 读取客户端命令
            char inbuf[64];
            if (readClientMsg(wsClient, inbuf, sizeof(inbuf)))
                handleMsg(inbuf);

            // 推送就绪帧
            if (framesReady_) {
                for (uint8_t i = 0; i < MAX_SLOTS; ++i) {
                    if (!slots_[i].active) continue;
                    sendSlotFrame(wsClient, i);
                }
                framesReady_ = false;
            }
            // 屏幕镜像(系统功能): 伪槽 0xFE, 真实 OLED 帧
            if (mirrorReady()) {
                uint8_t pkt[1025];
                pkt[0] = MIRROR_SLOT;
                memcpy(pkt + 1, takeMirror(), 1024);
                sendWsFrame(wsClient, pkt, 1025, WS_OP_BINARY);
            }
        } else {
            framesReady_ = false;
        }

        vTaskDelay(pdMS_TO_TICKS(33));  // ~30 FPS
    }

    wsClient.stop();
    server.stop();
}

// ==================== WebSocket 帧 ====================

void DeXServer::sendSlotFrame(WiFiClient& client, uint8_t slot) {
    uint8_t pkt[1025];
    pkt[0] = slot;
    memcpy(pkt + 1, slots_[slot].ready, 1024);
    sendWsFrame(client, pkt, 1025, WS_OP_BINARY);
}

void DeXServer::sendWsFrame(WiFiClient& client, const uint8_t* data,
                             size_t len, uint8_t opcode) {
    uint8_t hdr[10];
    size_t hdrLen = 2;
    hdr[0] = WS_FIN | opcode;
    if (len < 126) {
        hdr[1] = len;
    } else if (len < 65536) {
        hdr[1] = 126;
        hdr[2] = (len >> 8) & 0xFF;
        hdr[3] = len & 0xFF;
        hdrLen = 4;
    } else {
        hdr[1] = 127;
        for (int i = 0; i < 8; ++i)
            hdr[2 + i] = (len >> (56 - i * 8)) & 0xFF;
        hdrLen = 10;
    }
    client.write(hdr, hdrLen);
    client.write(data, len);
    client.flush();
}

bool DeXServer::readClientMsg(WiFiClient& client, char* buf, size_t cap) {
    int avail = client.available();
    if (avail < 2) return false;

    uint8_t hdr[2];
    client.read(hdr, 2);
    uint8_t opcode = hdr[0] & 0x0F;
    bool masked = hdr[1] & 0x80;
    uint64_t len = hdr[1] & 0x7F;

    if (len == 126) {
        if (client.available() < 2) return false;
        uint8_t ext[2]; client.read(ext, 2);
        len = ((uint16_t)ext[0] << 8) | ext[1];
    } else if (len == 127) {
        if (client.available() < 8) return false;
        uint8_t ext[8]; client.read(ext, 8);
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | ext[i];
    }

    uint8_t maskKey[4] = {};
    if (masked) {
        if (client.available() < 4) return false;
        client.read(maskKey, 4);
    }

    if (opcode == WS_OP_CLOSE) return false;
    if (opcode != WS_OP_TEXT) {
        for (uint64_t i = 0; i < len && client.available() > 0; ++i)
            client.read();
        return false;
    }

    if (len == 0) return false;
    size_t rlen = (len > cap - 1) ? cap - 1 : (size_t)len;
    if (client.available() < (int)rlen) return false;
    client.read((uint8_t*)buf, rlen);
    buf[rlen] = 0;
    if (masked) for (size_t i = 0; i < rlen; ++i)
        buf[i] ^= maskKey[i & 3];

    if (len > rlen)
        for (uint64_t i = rlen; i < len && client.available() > 0; ++i)
            client.read();
    return true;
}

// ==================== 命令处理 ====================

void DeXServer::handleMsg(const char* msg) {
    // 格式: OPEN <slot> <appId> | CLOSE <slot> | K <slot> <key>
    //       | EXAM ON <appId> | EXAM OFF | EXAM PIN <4位>
    // EXAM 指令由核1 PolaOS::pumpDeXCommands 消费(页面/栈操作归核1)
    if (strncmp(msg, "EXAM ", 5) == 0) {
        if (!examReqFlag_) {                 // 上一条未消费则丢弃新条
            strncpy(examReq_, msg + 5, sizeof(examReq_) - 1);
            examReq_[sizeof(examReq_) - 1] = 0;
            examReqFlag_ = true;
        }
        return;
    }
    if (strncmp(msg, "OPEN ", 5) == 0) {
        int slot = 0;
        char appId[16] = {};
        {
            // 等价 sscanf(msg+5, "%d %15s")
            const char* q = msg + 5;
            miniparse::parseInt(q, &slot);
            miniparse::matchWs(q, q);
            miniparse::parseToken(q, appId, sizeof(appId));
        }
        if (slot < 0 || slot >= (int)MAX_SLOTS) return;

        PolaPage* page = createPage(appId);
        if (!page) return;

        // 如果槽位已被占用，先关闭
        if (slots_[slot].active) {
            slots_[slot].page->onExit();
            slots_[slot].close();
        }

        slots_[slot].open(appId, page);
        page->onEnter();
        PageResult r = page->onKeyPressed(EV_SELECT);
        if (r == RESULT_POP) return;

    } else if (strncmp(msg, "CLOSE ", 6) == 0) {
        int slot = atoi(msg + 6);
        if (slot < 0 || slot >= (int)MAX_SLOTS) return;
        if (slots_[slot].active) {
            slots_[slot].page->onExit();
            slots_[slot].close();
        }

    } else if (strncmp(msg, "K ", 2) == 0) {
        int slot; char key = 0;
        {
            // 等价 sscanf(msg+2, "%d %c"): 整数 + 空白 + 单字符
            const char* q = msg + 2;
            int32_t v = 0;
            if (!miniparse::parseInt(q, &v)) return;
            slot = v;
            q = miniparse::skipWs(q);
            if (*q == 0) return;
            key = *q;
        }
        if (slot < 0 || slot >= (int)MAX_SLOTS) return;
        if (!slots_[slot].active || !slots_[slot].page) return;

        char ev = EV_NONE;
        switch (key) {
            case 'S': case '\r': case '\n': ev = EV_SELECT;        break;
            case 'B': case 27:             ev = EV_BACK;           break;
            case '<': case ',':            ev = EV_NAV_PREVIOUS;   break;
            case '>': case '.':            ev = EV_NAV_NEXT;       break;
            case '[':                      ev = EV_SLIDE_PREVIOUS; break;
            case ']':                      ev = EV_SLIDE_NEXT;     break;
            case 'a': case 'A':            ev = EV_GLOBAL_AB;      break;
            default: return;
        }
        slots_[slot].page->onKeyPressed(ev);
        slots_[slot].dirty = true;
    }
}

// ==================== HTTP 升级 ====================

bool DeXServer::httpUpgrade(WiFiClient& client, const char* req) {
    char key[64] = {};
    if (!findHeader(req, "Sec-WebSocket-Key:", key, sizeof(key)) &&
        !findHeader(req, "sec-websocket-key:", key, sizeof(key)))
        return false;

    char acceptKey[29];
    wsAcceptKey(key, acceptKey);

    client.print(
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + String(acceptKey) + "\r\n"
        "\r\n");
    client.flush();
    return true;
}

const char* DeXServer::findHeader(const char* req, const char* name,
                                   char* val, size_t cap) {
    const char* p = strstr(req, name);
    if (!p) return nullptr;
    p += strlen(name);
    while (*p == ' ') ++p;
    size_t i = 0;
    while (*p && *p != '\r' && *p != '\n' && i < cap - 1)
        val[i++] = *p++;
    val[i] = 0;
    return val;
}

} // namespace pola