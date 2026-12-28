// ============================================================
// 文件: firmware/src/ui/pages/WeatherPage.h
// 用途: 天气查询（对应 apps/weather.py）。
//   wttr.in 纯 HTTP（格式: 地点|天气|温度|风|湿度，~40B）。
//   需先在 Network 应用连 WiFi；T+H/O/N 刷新。
// 阻塞处理: HTTP 请求天然阻塞（无异步栈），沿用 Python 的
//   "先画 Loading 再下一帧请求" 延帧策略 —— 状态由 update()
//   状态机推进，不使用 delay()。
// ============================================================
#pragma once
#include <WiFi.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "services/NetScratch.h"

namespace pola {

class WeatherPage : public PolaPage {
public:
    const char* pageName() const override { return "Weather"; }
    static WeatherPage& instance() { static WeatherPage p; return p; }

    void onEnter() override {
        lineCount_ = 0;
        bodyLen_ = 0;
        status_ = ST_LOADING;
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) {
            cleanup();                       // 随时退出, 立即终止请求
            return RESULT_POP;
        }
        if (ev == EV_SELECT || ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {
            cleanup();
            bodyLen_ = 0;
            lineCount_ = 0;
            status_ = ST_LOADING;
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    // 增量式非阻塞 fetch: 每帧只做一小步 (连接/发请求/收包 ≤ 几 ms)，
    // 彻底消除旧版 10s 阻塞导致的"打开后无法退出"。
    bool update(uint32_t) override {
        switch (status_) {
            case ST_LOADING:
                status_ = ST_CONNECT;
                return true;
            case ST_CONNECT: {
                body_ = NetScratch::instance().acquire();   // 共享暂存区(4KB)
                if (!body_) {
                    status_ = ST_IDLE;
                    strncpy(lines_[0], tr("Busy", "系统忙"), 20);
                    lineCount_ = 1;
                    return true;
                }
                client_ = new WiFiClient();          // 单次会话对象, 结束即释放
                if (!client_->connect("wttr.in", 80)) {
                    cleanup();
                    status_ = ST_IDLE;
                    lineCount_ = 0;
                    strncpy(lines_[lineCount_++], tr("Fetch failed", "请求失败"), 20);
                    return true;
                }
                client_->print("GET /?format=%l|%C|%t|%w|%h HTTP/1.0\r\n"
                               "Host: wttr.in\r\nUser-Agent: pola\r\n\r\n");
                start_ = millis();
                status_ = ST_READ;
                return true;
            }
            case ST_READ: {
                uint32_t now = millis();
                while (client_->available() && bodyLen_ < MAX_BODY) {
                    body_[bodyLen_++] = (char)client_->read();
                    if (now - start_ > 15000) break;   // 总超时
                }
                if (bodyLen_ >= MAX_BODY || (!client_->connected() && !client_->available())
                    || now - start_ > 15000) {
                    parse();
                    cleanup();
                    status_ = ST_IDLE;
                }
                return true;
            }
            default:
                return false;
        }
    }

    void render(Display& d) override {
        glyph::sun(d, 110, 13);
        if (status_ == ST_CONNECT || status_ == ST_READ)
            glyph::spinner(d, 116, 52, (uint8_t)(millis() / 250));
        for (int i = 0; i < lineCount_ && i < 3; ++i)
            d.text(lines_[i], 0, 24 + i * 12);
        d.text(statusText(), 0, 52);
    }

private:
    WeatherPage() = default;
    friend class AppRegistry;

    enum Status : uint8_t { ST_IDLE, ST_LOADING, ST_CONNECT, ST_READ };
    static constexpr int MAX_BODY = 2048;

    const char* statusText() const {
        switch (status_) {
            case ST_IDLE: return tr("OK T+H refresh", "OK T+H刷新");
            case ST_LOADING: return tr("Loading...", "加载中...");
            case ST_CONNECT: return tr("Connecting", "连接中");
            case ST_READ: return tr("Fetching", "请求中");
        }
        return "";
    }

    // 解析响应 (跳过 HTTP 头, 按竖直杠分段)
    void parse() {
        status_ = ST_IDLE;
        lineCount_ = 0;
        if (bodyLen_ >= MAX_BODY) bodyLen_ = MAX_BODY - 1;
        body_[bodyLen_] = 0;
        char* content = strstr(body_, "\r\n\r\n");
        content = content ? content + 4 : body_;
        static const char* labels[] = {"", "Cond: ", "Temp: ", "Wind: ", "Hum: "};
        static const char* labels_zh[] = {"", "天气: ", "温度: ", "风: ", "湿度: "};
        char* part = content;
        for (int i = 0; i < 5 && lineCount_ < 3; ++i) {
            char* next = (i < 4) ? strchr(part, '|') : nullptr;
            if (i < 4 && !next) return;
            int len = next ? (int)(next - part) : (int)strlen(part);
            if (len > 18) len = 18;
            char* p2 = part;
            while (len && (*p2 == ' ' || *p2 == '\r' || *p2 == '\n')) { ++p2; --len; }
            while (len && (p2[len - 1] == ' ' || p2[len - 1] == '\r' || p2[len - 1] == '\n')) --len;
            if (i == 0) {
                if (len == 0) return;
                snprintf(lines_[lineCount_++], 22, "%.*s", len, p2);
            } else {
                snprintf(lines_[lineCount_++], 22, "%s%.*s",
                         tr(labels[i], labels_zh[i]), len, p2);
            }
            if (next) part = next + 1;
        }
    }
    void cleanup() {
        if (client_) { client_->stop(); delete client_; client_ = nullptr; }
        if (body_) { NetScratch::instance().release(); body_ = nullptr; }
    }
    WiFiClient* client_ = nullptr;
    char* body_ = nullptr;      // 共享网络暂存区(NetScratch), 不再常驻 .bss
    uint16_t bodyLen_ = 0;
    uint32_t start_ = 0;
    Status status_ = ST_IDLE;
    char lines_[3][22] = {};

    uint8_t lineCount_ = 0;
};

} // namespace pola