// ============================================================
// 文件: firmware/src/ui/pages/BrowserPage.h
// 用途: 浏览器 —— 128×64 屏上的纯文本网页阅读器。
//   抓取: HTTP / HTTPS(WiFiClientSecure,setInsecure —— 设备无
//   CA 存储, 提示"不验证证书", 仅用于阅读场景), 支持 ≤2 次重定向;
//   增量式收包(每帧 ≤1.5KB, 随时 P+Y 中止)。
//   渲染: HTML → 纯文本 —— 剥离 script/style/标签, 处理常见
//   实体, 块级标签转换行, 按显示宽度折行(UTF-8 不拆字节)。
//   内存: 响应体 4KB + 文本行 150×48B 静态缓冲, 零堆分配。
// ============================================================
#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/StrSafe.h"
#include "core/Lang.h"
#include "ui/WheelInput.h"
#include "ui/Glyphs.h"

namespace pola {

class BrowserPage : public PolaPage {
public:
    const char* pageName() const override { return "Browser"; }
    static BrowserPage& instance() { static BrowserPage p; return p; }

    void onEnter() override {
        mode_ = MENU;
        wheel_ = nullptr;
        char last[48] = "";
        os().ctx().config.getString(last, sizeof(last), "web_url", "");
        if (last[0]) {
            snprintf(menuUrl_, sizeof(menuUrl_), "%.30s", last);
            hasLast_ = true;
        } else {
            hasLast_ = false;
        }
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                if (wheelKind_ == WK_SEARCH) {
                    // 搜索词 → DuckDuckGo Lite(空格→+)
                    char q[24];
                    snprintf(q, sizeof(q), "%.20s", wheel_->text());
                    for (char* p = q; *p; ++p) if (*p == ' ') *p = '+';
                    snprintf(url_, sizeof(url_),
                             "lite.duckduckgo.com/lite/?q=%s", q);
                } else {
                    snprintf(url_, sizeof(url_), "%.44s", wheel_->text());
                }
                wheel_ = nullptr;
                startFetch();
                return RESULT_REDRAW;
            }
            if (r == 'C') { wheel_ = nullptr; return RESULT_REDRAW; }
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) {
            if (mode_ == VIEW || mode_ == LOADING) {
                cleanup();
                mode_ = MENU;
                return RESULT_REDRAW;
            }
            return RESULT_POP;
        }
        if (mode_ == MENU) {
            if (ev == EV_NAV_NEXT) { sel_ = (sel_ + 1) % 4; return RESULT_REDRAW; }
            if (ev == EV_NAV_PREVIOUS) { sel_ = (sel_ + 3) % 4; return RESULT_REDRAW; }
            if (ev == EV_SELECT) {
                switch (sel_) {
                    case 0:     // 搜索
                        wheel_ = new (&wheelBuf_) WheelInput(
                            tr("Search", "搜索"),
                            "abcdefghijklmnopqrstuvwxyz0123456789", 20);
                        wheelKind_ = WK_SEARCH;
                        return RESULT_REDRAW;
                    case 1:     // 输入网址
                        wheel_ = new (&wheelBuf_) WheelInput(
                            tr("URL", "网址"),
                            "abcdefghijklmnopqrstuvwxyz0123456789"
                            ".-_/:?=&%+~#", 40, url_);
                        wheelKind_ = WK_URL;
                        return RESULT_REDRAW;
                    case 2:     // 上次页面
                        if (hasLast_) { snprintf(url_, sizeof(url_), "%.44s", menuUrl_); startFetch(); }
                        return RESULT_REDRAW;
                    case 3:     // 演示: wttr.in
                        snprintf(url_, sizeof(url_), "wttr.in/Shanghai?format=3");
                        startFetch();
                        return RESULT_REDRAW;
                }
            }
            return RESULT_IGNORED;
        }
        if (mode_ == LOADING) return RESULT_IGNORED;
        // VIEW: O/N 滚动
        if (ev == EV_NAV_NEXT) { if (top_ < lineCount_ - VIEW_N) ++top_; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { if (top_) --top_; return RESULT_REDRAW; }
        if (ev == EV_SELECT) { top_ = 0; return RESULT_REDRAW; }   // 回页首
        return RESULT_IGNORED;
    }

    // 增量式抓取: 每帧一小步, 不冻结 UI; 总超时 20s
    bool update(uint32_t) override {
        if (mode_ != LOADING) return false;
        if (millis() - loadStart_ > 20000) {
            fail(tr("Timeout", "超时"));
            return true;
        }
        switch (st_) {
            case ST_CONNECT: {
                // URL 已在 startFetch 解析
                if (isHttps_) {
                    auto* s = new WiFiClientSecure();
                    s->setInsecure();        // 设备无 CA 存储: 阅读场景不验证书
                    client_ = s;
                } else {
                    client_ = new WiFiClient();
                }
                client_->setTimeout(6);
                bool ok = client_->connect(host_, port_);
                if (!ok) { fail(tr("Connect failed", "连接失败")); return true; }
                client_->printf("GET %s HTTP/1.0\r\nHost: %s\r\n"
                                "User-Agent: pola/0.6\r\nConnection: close\r\n\r\n",
                                path_[0] ? path_ : "/", host_);
                st_ = ST_HEADERS;
                return true;
            }
            case ST_HEADERS: {
                // 逐行读响应头(每帧限步, 避免慢服务器卡帧)
                for (int step = 0; step < 8; ++step) {
                    if (!client_->available()) {
                        if (!client_->connected()) { fail(tr("No reply", "无响应")); return true; }
                        return false;
                    }
                    String line = client_->readStringUntil('\n');
                    if (line.startsWith("HTTP/1.")) {
                        int code = line.substring(9, 12).toInt();
                        if (code / 100 == 3) st_ = ST_REDIRECT;
                    } else if (line.startsWith("Location:")) {
                        line.trim();
                        snprintf(redirect_, sizeof(redirect_), "%s",
                                 line.c_str() + 9);
                    } else if (line.length() <= 2) {
                        if (st_ == ST_REDIRECT) { doRedirect(); return true; }
                        st_ = ST_BODY;
                        return true;
                    }
                }
                return true;
            }
            case ST_BODY: {
                int got;
                while ((got = client_->available()) > 0
                       && bodyLen_ < MAX_BODY) {
                    // 钳制到剩余容量: available() 可能一次报满,
                    // 无钳制时 bodyLen_ 接近 MAX_BODY 会越界写
                    int cap = (int)MAX_BODY - bodyLen_;
                    if (cap > 512) cap = 512;
                    int n = client_->read((uint8_t*)(body_ + bodyLen_),
                                          got < cap ? got : cap);
                    if (n <= 0) break;
                    bodyLen_ += n;
                }
                if (bodyLen_ >= MAX_BODY
                    || (!client_->connected() && !client_->available())) {
                    cleanup();
                    stripToLines();
                    mode_ = VIEW;
                }
                return true;
            }
            default:
                return false;
        }
    }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        if (mode_ == MENU) {
            static const char* EN[4] = {"Search", "URL", "Last", "Demo"};
            static const char* ZH[4] = {"搜索", "输入网址", "上次页面", "示例页"};
            for (int i = 0; i < 4; ++i) {
                int y = 12 + i * 13;
                char line[26];
                snprintf(line, sizeof(line), "%c%s", i == sel_ ? '>' : ' ',
                         tr(EN[i], ZH[i]));
                if (i == 2 && hasLast_) {
                    snprintf(line, sizeof(line), "%c%.20s",
                             i == sel_ ? '>' : ' ', menuUrl_);
                }
                if (i == sel_) d.fillRect(0, y - 1, 128, 13, 1);
                d.setDrawColor(i == sel_ ? 0 : 1);
                d.text(line, 0, y);
                d.setDrawColor(1);
            }
            glyph::keyHints(d, true, true);
            return;
        }
        if (mode_ == LOADING) {
            glyph::spinner(d, 116, 10, (uint8_t)(millis() / 250));
            d.text(tr("Loading...", "加载中..."), 0, 12);
            char u[26];
            snprintf(u, sizeof(u), "%.24s", url_);
            d.text(u, 0, 28);
            d.text(tr("P+Y stop", "P+Y 中止"), 0, 52);
            return;
        }
        // 阅读视图
        if (!lineCount_) {
            d.text(tr("(empty page)", "(空白页)"), 0, 12);
            glyph::keyHints(d, false, true);
            return;
        }
        for (int i = 0; i < VIEW_N; ++i) {
            int li = top_ + i;
            if (li >= lineCount_) break;
            d.text(lines_[li], 0, 12 + i * 13);
        }
        char foot[12];
        snprintf(foot, sizeof(foot), "%d/%d", top_ + 1, lineCount_);
        d.text(foot, 100, 62);
        glyph::keyHints(d, false, true);
    }

private:
    BrowserPage() = default;
    friend class AppRegistry;

    static constexpr uint16_t MAX_BODY = 4096;
    static constexpr int MAX_LINES = 150;
    static constexpr int LINE_LEN = 48;
    static constexpr int VIEW_N = 4;

    enum Mode : uint8_t { MENU, LOADING, VIEW };
    enum St : uint8_t { ST_CONNECT, ST_HEADERS, ST_REDIRECT, ST_BODY };
    enum WheelKind : uint8_t { WK_SEARCH, WK_URL };

    Mode mode_ = MENU;
    St st_ = ST_CONNECT;
    uint8_t sel_ = 0;
    bool hasLast_ = false;
    char menuUrl_[32] = "";
    char url_[48] = "";
    char host_[40] = "";
    char path_[48] = "";
    uint16_t port_ = 80;
    bool isHttps_ = false;
    uint8_t redirects_ = 0;
    char redirect_[48] = "";

    WiFiClient* client_ = nullptr;
    uint32_t loadStart_ = 0;
    uint16_t bodyLen_ = 0;
    char body_[MAX_BODY] = {};
    char lines_[MAX_LINES][LINE_LEN] = {};
    int lineCount_ = 0;
    int top_ = 0;

    WheelInput* wheel_ = nullptr;
    uint8_t wheelKind_ = WK_URL;
    alignas(WheelInput) uint8_t wheelBuf_[sizeof(WheelInput)];

    void fail(const char* msg) {
        cleanup();
        mode_ = MENU;
        os().notify(msg);
    }

    void cleanup() {
        if (client_) { client_->stop(); delete client_; client_ = nullptr; }
    }

    // "http(s)://host[:port]/path" → 组件; 省略 scheme 视为 http
    bool parseUrl() {
        isHttps_ = false;
        port_ = 80;
        const char* p = url_;
        if (!strncasecmp(p, "https://", 8)) { isHttps_ = true; port_ = 443; p += 8; }
        else if (!strncasecmp(p, "http://", 7)) p += 7;
        snprintf(host_, sizeof(host_), "%s", p);
        char* slash = strchr(host_, '/');
        if (slash) {
            snprintf(path_, sizeof(path_), "%s", slash);
            *slash = 0;
        } else {
            snprintf(path_, sizeof(path_), "/");
        }
        char* colon = strchr(host_, ':');
        if (colon) { port_ = (uint16_t)atoi(colon + 1); *colon = 0; }
        return host_[0] && port_;
    }

    void startFetch() {
        if (!parseUrl()) { os().notify(tr("Bad URL", "网址无效")); return; }
        bodyLen_ = 0;
        redirects_ = 0;
        lineCount_ = 0;
        top_ = 0;
        mode_ = LOADING;
        st_ = ST_CONNECT;
        loadStart_ = millis();
        os().ctx().config.setString("web_url", url_);
        markDirty();
    }

    void doRedirect() {
        cleanup();
        if (++redirects_ > 2) { fail(tr("Too many redirects", "重定向过多")); return; }
        if (strstr(redirect_, "://")) {
            snprintf(url_, sizeof(url_), "%.44s", redirect_);
        } else if (redirect_[0] == '/') {
            // 同站相对路径
            char scheme[10];
            snprintf(scheme, sizeof(scheme), "%s", isHttps_ ? "https://" : "http://");
            char u[48];
            snprintf(u, sizeof(u), "%s%s%s", scheme, host_, redirect_);
            snprintf(url_, sizeof(url_), "%.44s", u);
        } else {
            fail(tr("Bad redirect", "重定向无效"));
            return;
        }
        if (!parseUrl()) { fail(tr("Bad redirect", "重定向无效")); return; }
        bodyLen_ = 0;
        st_ = ST_CONNECT;
    }

    static uint8_t utf8Len(const char* s) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x80) return 1;
        if ((c & 0xE0) == 0xC0) return 2;
        if ((c & 0xF0) == 0xE0) return 3;
        return 4;
    }

    // HTML → 纯文本行(剥离标签/脚本, 实体解码, 按显示宽度折行)
    void stripToLines() {
        if (bodyLen_ >= MAX_BODY) bodyLen_ = MAX_BODY - 1;
        body_[bodyLen_] = 0;
        lineCount_ = 0;
        top_ = 0;
        Display& d = os().display();
        int line = 0, x = 0;
        char* out = lines_[0];
        out[0] = 0;
        auto newline = [&]() {
            if (++line >= MAX_LINES) return;
            out = lines_[line];
            out[0] = 0;
            x = 0;
        };
        auto emit = [&](const char* s) {
            int w = d.textWidth(s);
            if (x + w > 126 && line < MAX_LINES - 1) newline();
            strsafe::safeAppend(out, LINE_LEN, s);
            x += w;
        };
        auto emitChar = [&](const char* s, uint8_t n) {
            char tmp[5];
            memcpy(tmp, s, n);
            tmp[n] = 0;
            emit(tmp);
        };

        char* p = body_;
        bool inTag = false, skip = false;   // skip: script/style 内容块
        char tag_[8] = "";                   // 当前标签名(小写)
        while (*p && line < MAX_LINES) {
            if (!inTag) {
                // 内容块中: 直接跳过, 直到遇到其闭合标签的开头
                if (skip) {
                    if (!strncasecmp(p, "</script", 8) ||
                        !strncasecmp(p, "</style", 7)) {
                        inTag = true;      // 交给标签路径消费到 '>'
                        tag_[0] = 0;
                    } else {
                        p++;
                        continue;
                    }
                }
                if (*p == '<') {
                    inTag = true;
                    // 识别 script/style 内容块 + 解析标签名
                    if (!strncasecmp(p, "<script", 7) ||
                        !strncasecmp(p, "<style", 6)) skip = true;
                    {
                        const char* q = p + 1;
                        size_t n = 0;
                        while (*q && *q != '>' && *q != ' ' && *q != '/'
                               && n < sizeof(tag_) - 1)
                            tag_[n++] = (char)(*q | 0x20);
                        tag_[n] = 0;
                    }
                    p++;
                    continue;
                }
                if (*p == '&') {                 // 实体
                    if (!strncmp(p, "&amp;", 5)) { emit("&"); p += 5; continue; }
                    if (!strncmp(p, "&lt;", 4)) { emit("<"); p += 4; continue; }
                    if (!strncmp(p, "&gt;", 4)) { emit(">"); p += 4; continue; }
                    if (!strncmp(p, "&quot;", 6)) { emit("\""); p += 6; continue; }
                    if (!strncmp(p, "&#39;", 5)) { emit("'"); p += 5; continue; }
                    if (!strncmp(p, "&nbsp;", 6)) { emit(" "); p += 6; continue; }
                }
                if (*p == ' ' || *p == '\r' || *p == '\n' || *p == '\t') {
                    // 折叠空白(词间单空格)
                    if (x && out[0] && out[strlen(out) - 1] != ' ') emit(" ");
                    p++;
                    continue;
                }
                emitChar(p, utf8Len(p));
                p += utf8Len(p);
                continue;
            }
            // inTag
            if (*p == '>') {
                // 块级标签(开/闭皆可) → 换行; td/th → 词间距
                if (!skip) {
                    static const char* const NL_TAGS[] = {
                        "br", "p", "div", "tr", "li", "h1", "h2", "h3",
                        "h4", "h5", "h6", "title", "table", "ul", "ol",
                        "blockquote", "hr"};
                    static const char* const SP_TAGS[] = {"td", "th"};
                    const char* name = tag_ + (tag_[0] == '/' ? 1 : 0);
                    bool hit = false;
                    for (auto t : NL_TAGS)
                        if (!strcasecmp(name, t)) { newline(); hit = true; break; }
                    if (!hit)
                        for (auto t : SP_TAGS)
                            if (!strcasecmp(name, t)) { emit(" "); break; }
                }
                skip = false;
                inTag = false;
                p++;
                continue;
            }
            p++;
        }
        lineCount_ = line + (out[0] ? 1 : 0);
        if (lineCount_ > MAX_LINES) lineCount_ = MAX_LINES;
    }
};

} // namespace pola
