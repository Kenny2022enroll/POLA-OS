// ============================================================
// 文件: firmware/src/ui/pages/ChatPage.h
// 用途: 板间通讯。UDP 广播/单播双通道 + 定向发送(最近对端) +
//   消息持久化(/chat.log, 超64KB自动截断) + 历史浏览。
//   IM 式界面: 消息气泡(我方右对齐实心/对方左对齐描边), 自动换行
//   至多 3 行, O/N 翻看历史; 中文系统默认拼音输入法(PinyinInput),
//   英文系统走字符轮盘 —— 中文消息不再需要拼写词典。
//   新消息: 核0 接收任务置 g_chatUnseen, 内核每帧泵 pumpNotify()
//   → Toast + 系统通知环(控制中心可查), 页面前台时不重复打扰。
// ============================================================
#pragma once
#include <WiFi.h>
#include <WiFiUdp.h>
#include <LittleFS.h>
#include <freertos/portmacro.h>
#include <mbedtls/aes.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/StrSafe.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"
#include "ui/PinyinInput.h"
#include "ui/InputHistory.h"
#include "services/AppSync.h"

namespace pola {

inline char g_chatKey[5] = "pola";
inline char g_expPin[5] = "";

// 应用包资源化词典
inline char g_chatUserDict[16][13];
inline const char* g_chatUserDictPtr[16];
inline uint8_t g_chatUserDictN = 0;
inline uint8_t g_chatUserDictLoaded = 0;

// 对方上线通知 (任务写, 内核泵读清)
inline volatile bool g_chatPeerOnline = false;
inline char g_chatPeerOnlineIp[16] = {};

inline void chatLoadUserDict() {
    g_chatUserDictN = appsync::loadWordList(
        "Chat", "dict.txt", g_chatUserDict, 16);
    for (uint8_t i = 0; i < g_chatUserDictN; ++i)
        g_chatUserDictPtr[i] = g_chatUserDict[i];
    g_chatUserDictLoaded = 1;
}

// AES-128 密钥: 4 字符 XKey 展开为 16 字节
inline void chatAesKey(uint8_t k[16]) {
    for (int i = 0; i < 16; ++i) k[i] = (uint8_t)g_chatKey[i & 3];
}

// AES-128-CTR 加密: out[0..15]=nonce, out[16..]=密文。返回总长度。
// 使用 mbedtls_aes_crypt_ecb 手动实现 CTR 模式, 确保加解密完全对称
inline size_t chatAesEnc(const char* plain, size_t plen,
                         uint8_t* out, size_t cap) {
    if (plen + 17 > cap) return 0;  // +16 nonce +1 checksum
    // 生成12字节随机nonce + 4字节零计数器
    for (int i = 0; i < 12; ++i) out[i] = (uint8_t)esp_random();
    out[12] = out[13] = out[14] = out[15] = 0;  // 计数器从0开始
    uint8_t key[16];
    chatAesKey(key);
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, key, 128);
    // CTR模式: 对每个16字节块, AES(nonce+counter) XOR 明文
    uint8_t ecb_buf[16];
    uint8_t ctr[16];
    memcpy(ctr, out, 16);  // 保存初始nonce+counter到独立缓冲区
    size_t off = 0;
    while (off < plen) {
        mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, ctr, ecb_buf);
        size_t chunk = (plen - off < 16) ? (plen - off) : 16;
        for (size_t i = 0; i < chunk; ++i)
            out[16 + off + i] = (uint8_t)plain[off + i] ^ ecb_buf[i];
        off += chunk;
        // 计数器+1 (大端, 最后4字节)
        for (int i = 15; i >= 12; --i) {
            if (++ctr[i] != 0) break;
        }
    }
    mbedtls_aes_free(&ctx);
    // 注意: out[0..15] 始终保持初始nonce+counter(全零), 供解密方使用
    // 校验和: XOR所有密文字节
    uint8_t cksum = 0;
    for (size_t i = 16; i < plen + 16; ++i) cksum ^= out[i];
    out[plen + 16] = cksum;
    return plen + 17;
}

// UTF-8验证: 检查字符串是否为合法UTF-8序列, 返回true=非法
inline bool chatIsInvalidUtf8(const char* s, size_t len) {
    for (size_t i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0) break;
        size_t need;
        if ((c & 0x80) == 0) need = 1;
        else if ((c & 0xE0) == 0xC0) need = 2;
        else if ((c & 0xF0) == 0xE0) need = 3;
        else if ((c & 0xF8) == 0xF0) need = 4;
        else return true;  // 非法首字节
        if (i + need > len) return true;  // 截断
        for (size_t j = 1; j < need; ++j)
            if ((s[i + j] & 0xC0) != 0x80) return true;  // 非法续字节
        i += need;
    }
    return false;
}

// AES-128-CTR 解密: in[0..15]=nonce+counter, in[16..ilen-1]=密文, in[ilen-1]=校验和
inline size_t chatAesDec(const uint8_t* in, size_t ilen,
                         char* out, size_t cap) {
    if (ilen < 18 || ilen - 17 > cap) return 0;
    // 验证校验和
    uint8_t cksum = 0;
    for (size_t i = 16; i < ilen - 1; ++i) cksum ^= in[i];
    if (cksum != in[ilen - 1]) return 0;
    // 拷贝nonce+counter到可变缓冲区
    uint8_t ctr[16];
    memcpy(ctr, in, 16);
    uint8_t key[16];
    chatAesKey(key);
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, key, 128);
    // CTR解密: 与加密完全对称
    uint8_t ecb_buf[16];
    size_t plen = ilen - 17;
    size_t off = 0;
    while (off < plen) {
        mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, ctr, ecb_buf);
        size_t chunk = (plen - off < 16) ? (plen - off) : 16;
        for (size_t i = 0; i < chunk; ++i)
            out[off + i] = (char)(in[16 + off + i] ^ ecb_buf[i]);
        off += chunk;
        // 计数器+1 (大端, 最后4字节)
        for (int i = 15; i >= 12; --i) {
            if (++ctr[i] != 0) break;
        }
    }
    mbedtls_aes_free(&ctx);
    out[plen] = 0;
    // UTF-8验证
    if (chatIsInvalidUtf8(out, plen)) return 0;
    return plen;
}

struct ChatStore {
    // LEN 96: 时间戳前缀(11B) + 发送者(≤24B) + 正文(≤48B UTF-8 ≈16
    // 汉字)。此前 40B 会把超一行(约13汉字)的内容整段截丢, 对方看不到
    static constexpr uint8_t MAX = 6, LEN = 96, PEERS = 4;
    char msgs[MAX][LEN] = {};
    char peers[PEERS][16] = {};
    uint8_t peerCount = 0;
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    uint8_t head = 0, count = 0;
    volatile bool ackReq = false, ackGot = false;   // 可靠化: 回执
    void push(const char* msg, const char* fromIp) {
        portENTER_CRITICAL(&mux);
        if (count == MAX) head = (head + 1) % MAX;
        strncpy(msgs[(head + count) % MAX], msg, LEN - 1);
        msgs[(head + count) % MAX][LEN - 1] = 0;
        // UTF-8安全检查: 确保不在多字节序列中间截断
        char* buf = msgs[(head + count) % MAX];
        size_t len = strlen(buf);
        if (len > 0) {
            // 回退到完整的UTF-8字符边界
            while (len > 0 && (buf[len - 1] & 0xC0) == 0x80) {
                buf[--len] = 0;
            }
        }
        count++;
        if (fromIp && fromIp[0]) {          // 记录对端 (去重)
            bool dup = false;
            for (uint8_t i = 0; i < peerCount; ++i)
                if (!strcmp(peers[i], fromIp)) { dup = true; break; }
            if (!dup && peerCount < PEERS) {
                // 新对端上线 → 通知
                strncpy(g_chatPeerOnlineIp, fromIp, 15);
                g_chatPeerOnlineIp[15] = 0;
                g_chatPeerOnline = true;
                for (uint8_t j = peerCount; j > 0; --j)
                    strncpy(peers[j], peers[j - 1], 15);
                strncpy(peers[0], fromIp, 15);
                peerCount++;
            }
        }
        portEXIT_CRITICAL(&mux);
    }
    bool popLatest(char out[LEN], char fromIp[16]) {
        bool got = false;
        portENTER_CRITICAL(&mux);
        if (count) {
            strncpy(out, msgs[(head + count - 1) % MAX], LEN - 1);
            out[LEN - 1] = 0;
            if (peerCount) strncpy(fromIp, peers[0], 15);
            fromIp[15] = 0;   // 15 字符 IP 时 strncpy 不写终结符, 出参自补
            count--; got = true;
        }
        portEXIT_CRITICAL(&mux);
        return got;
    }
    // 窥视最新一条(不消费) —— 系统通知用
    bool peekLatest(char out[LEN]) {
        portENTER_CRITICAL(&mux);
        if (count)
            strncpy(out, msgs[(head + count - 1) % MAX], LEN - 1),
            out[LEN - 1] = 0;
        portEXIT_CRITICAL(&mux);
        return count;
    }
};

inline ChatStore g_chat;
inline volatile uint8_t g_chatRoom = 0;   // 当前房间号 (页面写, 任务读)
inline volatile uint8_t g_chatOtherRoom = 0;  // 其他房间来过消息 (任务写, 页面读清)
inline volatile bool g_chatUnseen = false;    // 有新消息待通知 (任务写, 内核泵读清)

// UTF-8 安全截断: 最多 maxBytes 字节, 不切断多字节序列
inline void chatUtf8Take(char* dst, size_t cap,
                         const char* src, size_t maxBytes) {
    size_t n = 0;
    while (src[n] && n < maxBytes && n + 1 < cap) {
        if ((unsigned char)src[n] >= 0xC0) {          // 多字节首字节
            uint8_t need = ((src[n] & 0xE0) == 0xC0) ? 2
                         : ((src[n] & 0xF0) == 0xE0) ? 3
                         : ((src[n] & 0xF8) == 0xF0) ? 4 : 1;
            if (n + need > maxBytes) break;           // 会切断 → 停
        }
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

// ---- 聊天导出服务器（静态对象, 零堆）----
// 控制中心开启后监听 45680, 浏览器访问 http://<ip>:45680 下载 /chat.log;
// 由内核每帧泵 pumpExport()（页面不活动时也可下载）。
inline WiFiServer g_expSrv(45680);
inline volatile bool g_expOn = false;

inline void chatUdpTask(void*) {
    WiFiUDP udp;
    WiFiServer chatSrv(45678);          // 定向单播走 TCP (可靠性)
    chatSrv.begin();
    bool bound = false;
    for (;;) {
        if (!bound) {
            if (WiFi.status() == WL_CONNECTED) bound = udp.begin(45678) == 1;
            if (!bound) { vTaskDelay(pdMS_TO_TICKS(2000)); continue; }
        }
        // TCP 直连消息 (定向)
        WiFiClient cc = chatSrv.accept();
        if (cc) {
            char pkt[160] = {}, ip[16] = {};
            cc.setTimeout(500);
            size_t n2 = cc.readBytes(pkt, sizeof(pkt) - 1);
            if (n2 < 27) { cc.stop(); continue; }  // 太短, 不是有效消息
            strncpy(ip, cc.remoteIP().toString().c_str(), 15);
            cc.stop();
            if (strncmp(pkt, "POLACHAT", 8) == 0) {
                size_t dl = chatAesDec((const uint8_t*)(pkt + 9),
                                       n2 - 9, pkt + 9, sizeof(pkt) - 9);
                if (dl == 0) continue;  // 解密失败(密钥不匹配或数据损坏), 丢弃
                pkt[9 + dl] = 0;
                if (pkt[8] < '0' || pkt[8] > '9' ||
                    (uint8_t)(pkt[8] - '0') == g_chatRoom) {
                    g_chat.push(pkt + 9, ip);
                    g_chatUnseen = true;
                } else {
                    g_chatOtherRoom = (uint8_t)(pkt[8] - '0');
                }
            }
        }
        int n = udp.parsePacket();
        if (n > 0) {
            char pkt[160] = {}, ip[16] = {};
            int bytesRead = udp.read(pkt, sizeof(pkt) - 1);
            pkt[bytesRead] = 0;
            strncpy(ip, udp.remoteIP().toString().c_str(), 15);
            ip[15] = 0;
            // 先检查ACK (ACK包只有7字节, 不走加密通道)
            if (strncmp(pkt, "POLAACK", 7) == 0) {
                g_chat.ackGot = true;
            }
            // 太短: 8(POLACHAT) + 1(room) + 16(nonce) + 1(密文) + 1(校验和) = 27
            else if (bytesRead >= 27 && strncmp(pkt, "POLACHAT", 8) == 0) {
                size_t dl = chatAesDec((const uint8_t*)(pkt + 9),
                                       bytesRead - 9, pkt + 9, sizeof(pkt) - 9);
                if (dl == 0) continue;  // 解密失败(密钥不匹配或数据损坏), 丢弃
                pkt[9 + dl] = 0;
                if (pkt[8] < '0' || pkt[8] > '9' ||
                    (uint8_t)(pkt[8] - '0') == g_chatRoom) {
                    g_chat.push(pkt + 9, ip);
                    g_chatUnseen = true;          // → 系统通知
                    // 可靠化: 自动回执 ACK (单播回发送方)
                    udp.beginPacket(udp.remoteIP(), 45678);
                    udp.write((const uint8_t*)"POLAACK", 7);
                    udp.endPacket();
                } else {
                    g_chatOtherRoom = (uint8_t)(pkt[8] - '0');
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

class ChatPage : public PolaPage {
public:
    const char* pageName() const override { return "Chat"; }
    static ChatPage& instance() { static ChatPage p; return p; }

    void onEnter() override {
        mode_ = M_LIST; page_ = 0;
        room_ = (uint8_t)os().ctx().config.getInt("chatroom", 0);
        g_chatRoom = room_;
        if (!g_chatUserDictLoaded) chatLoadUserDict();
        loadHistory();
        markDirty();
    }

    bool imeChord() const override {
        // 中文系统下 M_EDIT 打开的是 PinyinInput: O+N 长按归输入法
        return wheel_ != nullptr && mode_ == M_EDIT && lang::current;
    }

    PageResult onKeyPressed(char ev) override {
        if (mode_ == M_EDIT || mode_ == M_NICK) {
            if (!wheel_) { mode_ = M_LIST; return RESULT_REDRAW; }
            // 内核统一翻译后到达: 长按T+H=EV_SELECT(选字/上屏/补全),
            // 长按P+Y=EV_BACK(退格, 空缓冲取消), 滑动=EV_NAV_*(滚动)
            char r = wheel_->handleEvent(ev);
            if (r == 0) return RESULT_REDRAW;
            if (mode_ == M_NICK && r == 'D') {           // 存别名
                char key[12];
                snprintf(key, sizeof(key), "pn%s", peerTag(target_ - 1));
                os().ctx().config.setString(key, wheel_->text());
                os().notify(tr("Nick saved", "别名已存"));
            }
            if (mode_ == M_EDIT && r == 'D') send(wheel_->text());
            wheel_ = nullptr; mode_ = M_LIST;
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) {
            if (page_) { page_ = 0; return RESULT_REDRAW; }  // 回最新消息
            return RESULT_POP;
        }
        if (ev == EV_NAV_NEXT) {                    // 翻更旧的消息
            if (page_ + 1 < histCount_) {
                page_++;
                scrollT0_ = millis(); scrollDir_ = -1;   // 旧消息自上滑入
                return RESULT_REDRAW;
            }
            return RESULT_IGNORED;
        }
        if (ev == EV_NAV_PREVIOUS) {
            if (page_) {
                page_--;
                scrollT0_ = millis(); scrollDir_ = +1;   // 新消息自下滑入
                return RESULT_REDRAW;
            }
            return RESULT_IGNORED;
        }
        if (ev == EV_SELECT_HOLD && target_ == 0) {  // 切换房间号 0-9
            room_ = (room_ + 1) % 10;
            g_chatRoom = room_;
            os().ctx().config.setInt("chatroom", room_);
            char msg[20];
            snprintf(msg, sizeof(msg), "%s %d", tr("Room", "房间"), room_);
            os().notify(msg);
            return RESULT_REDRAW;
        }
        if (ev == EV_SELECT_HOLD && target_ > 0) {   // 给对端起别名
            char key[12], cur[16] = "";
            snprintf(key, sizeof(key), "pn%s", peerTag(target_ - 1));
            os().ctx().config.getString(cur, sizeof(cur), key, "");
            wheel_ = new (&wheelBuf_) WheelInput(tr("Nick", "别名"),
                "abcdefghijklmnopqrstuvwxyz"
                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                "0123456789_-", 12, cur);
            mode_ = M_NICK;
            return RESULT_REDRAW;
        }
        if (ev == EV_SELECT) {
            // 中文系统 → 拼音输入法(六键 T9); 英文系统 → 字符轮盘
            if (lang::current) {
                wheel_ = new (&wheelBuf_) PinyinInput(tr("Msg", "消息"),
                                                      ChatStore::LEN);
            } else {
                auto* w = new (&wheelBuf_) WheelInput(tr("Msg", "消息"),
                    "abcdefghijklmnopqrstuvwxyz"
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                    "0123456789 .,!?-_", 48, "", WheelInput::D_CHAT);
                if (g_chatUserDictN)
                    w->setExtraDict(g_chatUserDictPtr, g_chatUserDictN);
                wheel_ = w;
            }
            mode_ = M_EDIT;
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        if (scrollT0_ && millis() - scrollT0_ < 140) return true;  // 动画中
        // 其他房间来过消息 → 提示 (多房间: 只收当前房间, 其余不进收件箱)
        if (g_chatOtherRoom) {
            char nb[20];
            snprintf(nb, sizeof(nb), "%s %d", tr("Msg in room", "房间有消息"),
                     (int)g_chatOtherRoom);
            g_chatOtherRoom = 0;
            os().notify(nb);
        }
        // 可靠化: 3s 无 ACK → 重发一次; 再 3s 无 → 提示未确认
        if (ackWait_ && millis() - ackAt_ > 3000) {
            if (!resent_) { resent_ = true; ackAt_ = millis(); sendWire(lastMsg_); }
            else {
                ackWait_ = false;
                os().notify(tr("Not confirmed", "对方未确认"));
            }
        }
        if (g_chat.ackGot) { g_chat.ackGot = false;
            if (ackWait_) { ackWait_ = false;
                // 双勾: 最后一条我方消息追加 ✓
                uint8_t idx = (histCount_ + HIST - 1) % HIST;
                strsafe::safeAppend(hist_[idx], sizeof(hist_[idx]), " \xE2\x9C\x93");
                os().notify(tr("Delivered", "已送达")); } }
        char msg[ChatStore::LEN], ip[16];
        bool got = false;
        while (g_chat.popLatest(msg, ip)) {
            char ts[ChatStore::LEN];
            snprintf(ts, sizeof(ts), "[%s] %s",
                     os().ctx().clock.formatTime(), msg);
            strncpy(msg, ts, ChatStore::LEN - 1);
            msg[ChatStore::LEN - 1] = 0;    // 时间戳占满时 strncpy 无终结符
            if (ip[0]) {                       // 同步对端列表 (去重插头)
                if (strcmp(peers_[0], ip) && strcmp(peers_[1], ip)
                    && strcmp(peers_[2], ip)) {
                    for (uint8_t j = 2; j > 0; --j)
                        strncpy(peers_[j], peers_[j - 1], 15);
                    strncpy(peers_[0], ip, 15);
                    if (target_ > 0) target_ = 1;
                }
            }
            strncpy(hist_[histCount_ % HIST], msg, ChatStore::LEN - 1);
            hist_[histCount_ % HIST][ChatStore::LEN - 1] = 0;
            // 清除对应位置的布局缓存(新消息会触发重新计算)
            layoutValid_[histCount_ % HIST] = 0;
            histCount_++;
            appendLog(msg);
            got = true;
        }
        return got;
    }

    void render(Display& d) override {
        if (mode_ == M_EDIT && wheel_) {
            wheel_->render(d);
            const char* sg = wheel_->suggest();     // 词尾补全提示(轮盘)
            if (sg) {
                char sl[26];
                snprintf(sl, sizeof(sl), "%s %s", tr("TH:", "补全:"), sg);
                d.text(sl, 0, 52);
            }
            return;
        }
        // 头行: 目标 + 通道
        char head[26];
        char to[18];
        if (target_ == 0) strncpy(to, tr("all", "全部"), sizeof(to) - 1);
        else {
            char key[12], nick[16] = "";
            snprintf(key, sizeof(key), "pn%s", peerTag(target_ - 1));
            os().ctx().config.getString(nick, sizeof(nick), key, "");
            if (nick[0]) snprintf(to, sizeof(to), "%s", nick);
            else snprintf(to, sizeof(to), "%s", peers_[target_ - 1]);
        }
        snprintf(head, sizeof(head), "%s>%s R%d", tr("To", "发往"), to,
                 (int)room_);
        d.text(head, 0, 0);
        if (WiFi.status() == WL_CONNECTED) {
            int32_t rssi = WiFi.RSSI();
            glyph::wifi(d, 104, 0, rssi >= -60 ? 3 : rssi >= -75 ? 2 : 1);
        }
        renderBubbles(d);
        if (g_expOn) d.text("EXP", 96, 52);   // 导出服务器运行提示
        glyph::keyHints(d, true, true);
    }

    // ---- IM 式消息气泡: 自底向上铺放, 放不下的旧消息留在上方 ----
    // 我方 = 右对齐实心气泡; 对方 = 左对齐描边气泡。每条消息按像素
    // 宽度自动换行(UTF-8 边界对齐, 至多 3 行, 溢出补 "...")。
    void renderBubbles(Display& d) {
        if (histCount_ == 0) {
            d.text(tr("(empty)", "(暂无消息)"), 2, 26);
            return;
        }
        if (page_ >= histCount_) page_ = histCount_ - 1;
        int scrollOff = 0;
        if (scrollT0_ && millis() - scrollT0_ < 140) {
            int pr = 1024 * (int)(millis() - scrollT0_) / 140;
            scrollOff = scrollDir_ * (16 * (1024 - pr) >> 10);
        } else {
            scrollT0_ = 0;
        }
        int y = 63 + scrollOff;
        int newest = (int)(histCount_ - 1 - page_);
        int m = newest;
        bool olderRemain = false;
        for (; m >= 0; --m) {
            const char* raw = hist_[m % HIST];
            bool mine = (strncmp(raw, "\xE6\x88\x91: ", 5) == 0);
            const char* body = mine ? raw + 5 : raw;
            char from[24] = "";
            if (!mine && body[0] == '[') {
                const char* rb = strchr(body, ']');
                body = (rb && rb[1] == ' ') ? rb + 2 : body;
            }
            // 对方消息: 去掉 "板-<发件人> " 前缀, 提取发件人显示名
            // 解密后明文以空格开头 (格式 " 板-xxx 消息内容")
            while (*body == ' ') body++;
            // "板-" = E6 9D BF 2D 共 4 字节 (不是 5)
            if (!mine && strncmp(body, "\xe6\x9d\xbf-", 4) == 0) {
                const char* sp = strchr(body, ' ');
                if (sp) {
                    size_t flen = (size_t)(sp - body - 4);
                    if (flen < sizeof(from)) {
                        memcpy(from, body + 4, flen);
                        from[flen] = 0;
                    }
                    body = sp + 1;
                }
            }
            
            // 使用缓存避免每帧重复计算
            uint32_t h = hashStr(body, ChatStore::LEN);
            BubbleLayout* cache = &layoutCache_[m % HIST];
            bool cacheHit = (layoutValid_[m % HIST] && cache->hash == h);
            
            if (!cacheHit) {
                // 缓存未命中, 重新计算布局
                char text[ChatStore::LEN];
                strncpy(text, body, sizeof(text) - 1);
                text[sizeof(text) - 1] = 0;
                // UTF-8安全: strncpy可能在多字节中间截断
                size_t tlen = strlen(text);
                while (tlen > 0 && (text[tlen - 1] & 0xC0) == 0x80) {
                    text[--tlen] = 0;
                }
                cache->lines = wrapBubble(text, d, 96, cache->ln);
                cache->width = 0;
                for (int i = 0; i < cache->lines; ++i) {
                    int w = d.textWidth(cache->ln[i]);
                    if (w > cache->width) cache->width = w;
                }
                cache->width += 8;
                cache->mine = mine;
                cache->hash = h;
                strncpy(cache->from, from, sizeof(cache->from) - 1);
                cache->from[sizeof(cache->from) - 1] = 0;
                layoutValid_[m % HIST] = 1;
            }
            
            int bw = cache->width;
            int bh = cache->lines * 13 + 3;
            if (cache->from[0]) bh += 9;   // 发件人标签占用额外高度
            if (y - bh < 12) { olderRemain = (m >= 0); break; }
            int bx = mine ? 126 - bw : 2;
            y -= bh;
            // 对方消息: 先画发件人标签
            if (cache->from[0]) {
                d.text(cache->from, bx + 2, y); y += 9;
            }
            if (cache->mine) {
                d.fillRect(bx, y, bw, bh - (cache->from[0] ? 9 : 0), 1);
                roundCorners(d, bx, y, bw, bh - (cache->from[0] ? 9 : 0));
                d.setDrawColor(0);
                for (int i = 0; i < cache->lines; ++i)
                    d.text(cache->ln[i], bx + 4, y + 2 + i * 13);
                d.setDrawColor(1);
            } else {
                d.rect(bx, y, bw, bh - (cache->from[0] ? 9 : 0), 1);
                roundCorners(d, bx, y, bw, bh - (cache->from[0] ? 9 : 0));
                for (int i = 0; i < cache->lines; ++i)
                    d.text(cache->ln[i], bx + 4, y + 2 + i * 13);
            }
            y -= 3;
        }
        // 滚动指示: 上方还有更旧的消息(^) / 下方还有更新消息(v)
        if (olderRemain || (m >= 0)) {
            d.pixel(63, 13); d.pixel(62, 14); d.pixel(64, 14); d.pixel(63, 15);
        }
        if (page_ > 0) {
            d.pixel(63, 60); d.pixel(62, 59); d.pixel(64, 59); d.pixel(63, 58);
        }
    }

    // 气泡四角抹圆(1px 削角, 与桌面选中框同语言)
    static void roundCorners(Display& d, int x, int y, int w, int h) {
        d.setDrawColor(0);
        d.pixel(x, y);
        d.pixel(x + w - 1, y);
        d.pixel(x, y + h - 1);
        d.pixel(x + w - 1, y + h - 1);
        d.setDrawColor(1);
    }

    // 贪心像素换行(UTF-8 字符边界对齐), 至多 3 行, 溢出末行补 "..."
    static int wrapBubble(const char* s, Display& d, int maxW,
                          char ln[3][64]) {
        for (int i = 0; i < 3; ++i) ln[i][0] = 0;
        int line = 0;
        size_t off = 0;
        for (const char* p = s; *p; ) {
            const char* q = p + 1;
            while ((*q & 0xC0) == 0x80) q++;
            size_t cl = (size_t)(q - p);
            char chbuf[5];
            memcpy(chbuf, p, cl);
            chbuf[cl] = 0;
            if (off && d.textWidth(ln[line]) + d.textWidth(chbuf) > maxW) {
                if (line == 2) {                   // 末行放不下 → 截断
                    memcpy(ln[2] + off, "...", 4);
                    return 3;
                }
                line++; off = 0;
            }
            if (off + cl >= sizeof(ln[line])) break;             // 行缓冲防御
            memcpy(ln[line] + off, p, cl);
            off += cl;
            ln[line][off] = 0;
            p = q;
        }
        return line + 1;
    }

    // 新消息 → 系统通知(内核每帧泵; 前台在本页时不打扰)
    static void pumpNotify() {
        if (!g_chatUnseen) return;
        g_chatUnseen = false;
        PolaPage* cur = os().currentPage();
        if (cur && strcmp(cur->pageName(), "Chat") == 0) return;
        char msg[ChatStore::LEN];
        if (!g_chat.peekLatest(msg)) return;
        char head[20];
        chatUtf8Take(head, sizeof(head), msg, 12);
        char toast[26];
        snprintf(toast, sizeof(toast), "%s%s",
                 tr("New msg: ", "新消息:"), head);
        os().notify(toast);
    }

    // 对方上线 → 系统通知(内核每帧泵; 前台在本页时不打扰)
    static void pumpPeerNotify() {
        if (!g_chatPeerOnline) return;
        g_chatPeerOnline = false;
        PolaPage* cur = os().currentPage();
        if (cur && strcmp(cur->pageName(), "Chat") == 0) return;
        // 提取IP末段作为显示名
        const char* ip = g_chatPeerOnlineIp;
        const char* dot = strrchr(ip, '.');
        const char* tag = dot ? dot + 1 : ip;
        char toast[32];
        snprintf(toast, sizeof(toast), "%s %s",
                 tr("Peer online:", "对方上线:"), tag);
        os().notify(toast);
    }

    // 目标切换 (O/N 在消息区翻历史占用了, 目标用 SELECT_HOLD 切换)
    void cycleTarget() { target_ = (target_ + 1) % (g_chat.peerCount + 1); }

    // ---- 聊天导出（控制中心开关, 内核每帧泵）----
    // 安全: 导出开启时生成 4 位 PIN 并 Toast 告知, 请求必须携带
    // /chat.log?pin=XXXX —— 此前任何局域网设备都能无鉴权拉取全部聊天。
    static void pumpExport() {
        if (!g_expOn) return;
        WiFiClient c = g_expSrv.accept();
        if (!c) return;
        // 读请求首行校验 PIN
        char req[64] = "";
        c.setTimeout(1);
        size_t rn = c.readBytesUntil('\n', req, sizeof(req) - 1);
        req[rn] = 0;
        req[strcspn(req, "\r")] = 0;
        char want[16];
        snprintf(want, sizeof(want), "?pin=%s", g_expPin);
        if (!strstr(req, want)) {
            c.print("HTTP/1.0 403 Forbidden\r\n"
                    "Content-Type: text/plain\r\n\r\n"
                    "PIN required: /chat.log?pin=XXXX\r\n");
            c.stop();
            return;
        }
        char header[112], fname[28];
        time_t now = time(nullptr);
        if (now > 1577836800) {               // 时钟已同步才有意义
            tm t;
            localtime_r(&now, &t);
            snprintf(fname, sizeof(fname), "chat-%04d%02d%02d-%02d%02d%02d.txt",
                     t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
                     t.tm_hour, t.tm_min, t.tm_sec);
        } else {
            snprintf(fname, sizeof(fname), "chat.txt");
        }
        snprintf(header, sizeof(header),
                 "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n"
                 "Content-Disposition: attachment; filename=\"%s\"\r\n\r\n",
                 fname);
        c.print(header);
        // 按日切分: 日志行带 "[MM-DD ..." 前缀, 日期变化时插入分隔头
        File f = LittleFS.open("/chat.log", "r");
        if (f) {
            char curDay[6] = "";
            char line[160];
            while (f.available()) {
                size_t n = f.readBytesUntil('\n', line, sizeof(line) - 1);
                line[n] = 0;
                if (!n) continue;
                if (n > 6 && line[0] == '[' && line[3] == '-') {
                    if (strncmp(curDay, line + 1, 5) != 0) {
                        strncpy(curDay, line + 1, 5);
                        char sep[32];
                        snprintf(sep, sizeof(sep), "\r\n===== 20%.5s =====\r\n",
                                 line + 1);
                        c.print(sep);
                    }
                }
                c.print(line);
                c.print("\r\n");
            }
            f.close();
        }
        c.stop();
    }
    static bool exportActive() { return g_expOn; }
    static void startExport() {
        if (WiFi.status() != WL_CONNECTED) {
            os().notify(tr("Need WiFi", "需 WiFi 连接"));
            return;
        }
        if (!g_expOn) {
            g_expSrv.begin();
            g_expOn = true;
            // 每次开启生成新 PIN(免全程固定凭证)
            uint32_t seed = millis() ^ esp_random();
            snprintf(g_expPin, sizeof(g_expPin), "%04u",
                     (unsigned)(seed % 10000));
        }
        char url[34];
        snprintf(url, sizeof(url), "%s:45680/chat.log?pin=%s",
                 WiFi.localIP().toString().c_str(), g_expPin);
        os().notify(url);       // URL 内含 PIN(每次开启重新生成)
    }
    static void stopExport() {
        if (g_expOn) { g_expSrv.stop(); g_expOn = false; }
    }

private:
    ChatPage() = default;
    uint8_t room_ = 0;
    const char* peerTag(uint8_t idx) {
        static char tag[5];
        const char* ip = peers_[idx];
        const char* dot = strrchr(ip, '.');
        strncpy(tag, dot ? dot + 1 : ip, sizeof(tag) - 1);
        tag[sizeof(tag) - 1] = 0;
        return tag;
    }
    friend class AppRegistry;

    // 发送: target 0=广播, >0=单播到对端
    // XOR 设备密钥 (v2 加密, 防随手翻看; 对端同为 v2 固件才能解)
    void send(const char* text) {
        hist::remember(text);               // 输入历史环形记忆
        strncpy(lastMsg_, text, sizeof(lastMsg_) - 1);
        lastMsg_[sizeof(lastMsg_) - 1] = 0;
        ackWait_ = true; resent_ = false; ackAt_ = millis();
        sendWire(lastMsg_);
        char echo[ChatStore::LEN];
        snprintf(echo, sizeof(echo), "我: %s", text);
        strncpy(hist_[histCount_ % HIST], echo, ChatStore::LEN - 1);
        hist_[histCount_ % HIST][ChatStore::LEN - 1] = 0;
        layoutValid_[histCount_ % HIST] = 0;
        histCount_++;
        appendLog(echo);
    }
    void sendWire(const char* text) {
        char pkt[160], plain[144];
        char nick[16] = "";
        char nk[12];
        snprintf(nk, sizeof(nk), "pn%s",
                 (target_ == 0) ? "" : peerTag(target_ - 1));
        os().ctx().config.getString(nick, sizeof(nick), "mynick", "");
        // 别名广播: 有别名则随消息附带, 双方自动互换称呼
        char from[24];
        if (nick[0])
            snprintf(from, sizeof(from), "%u(%s)",
                     (unsigned)(WiFi.localIP() & 0xFF), nick);
        else
            snprintf(from, sizeof(from), "%u",
                     (unsigned)(WiFi.localIP() & 0xFF));
        // 先拼装明文, 再将房间号后内容 AES-CTR 加密写入 pkt
        int hdrLen = snprintf(plain, sizeof(plain),
                              "POLACHAT%d 板-%s %s", room_, from, text);
        size_t ctLen = chatAesEnc(plain + 9, hdrLen - 9,
                                  (uint8_t*)(pkt + 9), sizeof(pkt) - 9);
        memcpy(pkt, plain, 9);                       // 拷贝头到 pkt
        size_t pktLen = 9 + ctLen;
        if (WiFi.status() != WL_CONNECTED) {
            os().notify(tr("Need WiFi", "需 WiFi 连接"));
            return;
        }
        if (page_ > 0) g_chat.ackGot = true;   // 删除路径不占用 ACK
        WiFiUDP udp;
        IPAddress dst(255, 255, 255, 255);
        if (target_ != 0) dst.fromString(peers_[target_ - 1]);
        udp.beginPacket(dst, 45678);
        udp.write((const uint8_t*)pkt, pktLen);
        udp.endPacket();
    }
    static void dropLast(uint8_t n) {
        File f = LittleFS.open("/chat.log", "r");
        if (!f) return;
        char tmp[2048] = {};
        size_t n2 = f.read((uint8_t*)tmp, sizeof(tmp) - 1);
        f.close();
        int lines = 0;
        for (size_t i = 0; i < n2; ++i) if (tmp[i] == '\n') lines++;
        int keep = lines > (int)n ? lines - n : 0;
        File w = LittleFS.open("/chat.log", "w");
        if (!w) return;
        int seen = 0; size_t start = 0;
        for (size_t i = 0; i < n2 && seen < keep; ++i)
            if (tmp[i] == '\n') { w.write((const uint8_t*)(tmp + start), i - start + 1); seen++; start = i + 1; }
        w.close();
    }
    static void appendLog(const char* msg) {
        if (LittleFS.exists("/chat.log") &&
            LittleFS.open("/chat.log", "r").size() > 65536)
            LittleFS.remove("/chat.log");        // 超 64KB 截断重新开始
        File f = LittleFS.open("/chat.log", "a");
        if (!f) return;
        // 按日切分导出: 带时间戳前缀 "[HH:MM:SS] ..." 的行扩为
        // "[MM-DD HH:MM:SS] ..."; 无前缀行(如回显失败)原样写
        time_t now = time(nullptr);
        if (now > 1577836800 && msg[0] == '[') {
            tm t;
            localtime_r(&now, &t);
            char line[ChatStore::LEN + 8];
            snprintf(line, sizeof(line), "[%02d-%02d %s",
                     t.tm_mon + 1, t.tm_mday, msg + 1);
            f.println(line);
        } else {
            f.println(msg);
        }
        f.close();
    }
    void loadHistory() {                          // 读回最近 HIST 条
        File f = LittleFS.open("/chat.log", "r");
        histCount_ = 0;
        if (!f) return;
        // 日志可能很长: 只保留最后 HIST 条(倒序读到文件尾)
        char line[ChatStore::LEN];
        while (f.available()) {
            size_t n = f.readBytesUntil('\n', line, ChatStore::LEN - 1);
            line[n] = 0;
            if (!n) continue;
            strncpy(hist_[histCount_ % HIST], line, ChatStore::LEN - 1);
            hist_[histCount_ % HIST][ChatStore::LEN - 1] = 0;
            layoutValid_[histCount_ % HIST] = 0;
            histCount_++;
        }
        f.close();
    }

    enum : uint8_t { M_LIST, M_EDIT, M_NICK };
    static constexpr uint8_t HIST = 12;
    char hist_[HIST][ChatStore::LEN] = {};
    uint16_t histCount_ = 0;
    char peers_[3][16] = {};               // 最近对端 (排除广播)
    uint8_t target_ = 0;
    uint16_t page_ = 0;                    // 从最新往回翻看的条数
    uint32_t scrollT0_ = 0;                // 翻页滚动动画起点(0=空闲)
    int8_t scrollDir_ = 0;                 // 滑动方向(-1=旧消息入 +1=回新)
    TextSheet* wheel_ = nullptr;
    static constexpr size_t WHEEL_BUF =
        (sizeof(WheelInput) > sizeof(PinyinInput)) ? sizeof(WheelInput)
                                                   : sizeof(PinyinInput);
    alignas(WheelInput) uint8_t wheelBuf_[WHEEL_BUF];
    bool ackWait_ = false, resent_ = false;
    uint32_t ackAt_ = 0;
    char lastMsg_[49] = "";
    uint8_t mode_ = M_LIST;
    
    // 消息布局缓存(优化渲染性能, 避免每帧重复计算textWidth)
    struct BubbleLayout {
        char ln[3][64];    // 换行后的文本
        int16_t width;     // 最大宽度
        int8_t lines;      // 行数
        char from[24];     // 发件人
        bool mine;         // 是否我方消息
        uint32_t hash;     // 内容hash(用于检测变化)
    };
    BubbleLayout layoutCache_[HIST] = {};
    uint32_t layoutValid_[HIST] = {};  // 缓存有效性标记
    
    // 计算消息内容的简单hash(用于检测变化)
    static uint32_t hashStr(const char* s, size_t maxLen) {
        uint32_t h = 0;
        for (size_t i = 0; i < maxLen && s[i]; ++i)
            h = h * 31 + (uint8_t)s[i];
        return h;
    }
};

} // namespace pola