// ============================================================
// 文件: firmware/src/ui/pages/StockPage.h
// 用途: 股市行情 —— 腾讯行情接口 qt.gtimg.cn 纯 HTTP(无 TLS 开销),
//   一次请求拉全部自选, 增量式非阻塞 fetch(同 WeatherPage 模式)。
//   响应为 GBK 编码 → 名称用本地预置表显示, 只解析数值字段,
//   避免引入 GBK→UTF8 转换表。O/N 切换标的, T+H 刷新。
// ============================================================
#pragma once
#include <WiFi.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "core/MiniParse.h"
#include "ui/Glyphs.h"
#include "services/NetScratch.h"

namespace pola {

class StockPage : public PolaPage {
public:
    const char* pageName() const override { return "Stock"; }
    static StockPage& instance() { static StockPage p; return p; }

    void onEnter() override {
        idx_ = 0;
        startFetch();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) {
            cleanup();
            return RESULT_POP;
        }
        if (ev == EV_NAV_NEXT) { idx_ = (idx_ + 1) % SYM_N; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { idx_ = (idx_ + SYM_N - 1) % SYM_N; return RESULT_REDRAW; }
        if (ev == EV_SELECT) { startFetch(); return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    // 增量式 fetch: 每帧一小步(连接/发请求/收包), 随时可退出
    bool update(uint32_t) override {
        switch (st_) {
            case ST_CONNECT: {
                body_ = NetScratch::instance().acquire();   // 共享暂存区 4KB
                if (!body_) {
                    cleanup();
                    snprintf(msg_, sizeof(msg_), "%s", tr("Busy", "系统忙"));
                    st_ = ST_IDLE;
                    return true;
                }
                client_ = new WiFiClient();
                if (!client_->connect("qt.gtimg.cn", 80)) {
                    cleanup();
                    snprintf(msg_, sizeof(msg_), "%s",
                             tr("No WiFi / failed", "无网络/请求失败"));
                    st_ = ST_IDLE;
                    return true;
                }
                client_->print("GET /q=");
                for (uint8_t i = 0; i < SYM_N; ++i)
                    client_->printf("%s%s", i ? "," : "", kSymbols[i].code);
                client_->print(" HTTP/1.0\r\nHost: qt.gtimg.cn\r\n"
                               "User-Agent: pola\r\n\r\n");
                start_ = millis();
                st_ = ST_READ;
                return true;
            }
            case ST_READ: {
                uint32_t now = millis();
                while (client_->available() && bodyLen_ < MAX_BODY)
                    body_[bodyLen_++] = (char)client_->read();
                if ((bodyLen_ >= MAX_BODY
                     || (!client_->connected() && !client_->available()))
                    && now - start_ > 300) {
                    parse();
                    cleanup();
                    st_ = ST_IDLE;
                } else if (now - start_ > 15000) {
                    cleanup();
                    snprintf(msg_, sizeof(msg_), "%s", tr("Timeout", "超时"));
                    st_ = ST_IDLE;
                }
                return true;
            }
            default:
                return false;
        }
    }

    void render(Display& d) override {
        const Sym& s = kSymbols[idx_];
        Quote& q = quotes_[idx_];
        d.text(s.name, 0, 12);
        d.text(s.code, 78, 12);
        if (!q.valid) {
            if (st_ != ST_IDLE)
                glyph::spinner(d, 100, 30, (uint8_t)(millis() / 250));
            d.text(st_ != ST_IDLE ? tr("Loading...", "加载中...") : msg_, 0, 30);
            glyph::keyHints(d, true, true);
            return;
        }
        char buf[24];
        // 现价大字(用两行高度区隔)
        snprintf(buf, sizeof(buf), "%ld.%02ld",
                 (long)(q.priceC / 100), (long)(labs(q.priceC) % 100));
        d.text(buf, 0, 30);
        // 涨跌: 整数+符号, 避免浮点格式化开销(价格 ×100 定点)
        int32_t chg = q.priceC - q.prevC;
        snprintf(buf, sizeof(buf), "%s%ld.%02ld (%ld.%02ld%%)",
                 chg >= 0 ? "+" : "-",
                 labs(chg) / 100, labs(chg) % 100,
                 labs(chg) * 10000 / (q.prevC ? q.prevC : 1) / 100,
                 (labs(chg) * 10000 / (q.prevC ? q.prevC : 1)) % 100);
        d.text(buf, 0, 44);
        snprintf(buf, sizeof(buf), "%s %ld.%02ld",
                 tr("Prev", "昨收"), (long)(q.prevC / 100),
                 (long)(q.prevC % 100));
        d.text(buf, 0, 56);
    }

private:
    StockPage() = default;
    friend class AppRegistry;

    struct Sym { const char* code; const char* name; };
    static constexpr Sym kSymbols[5] = {
        {"sh000001", "上证指数"}, {"sz399001", "深证成指"},
        {"sz399006", "创业板指"}, {"sh600519", "贵州茅台"},
        {"sz300750", "宁德时代"},
    };
    static constexpr uint8_t SYM_N = 5;
    // 4KB: 5 只全量行情实际 ~3.2KB, 2880 曾把尾部标的截掉 →
    // 只有排最前的上证指数能解析出数据
    static constexpr uint16_t MAX_BODY = 4095;

    struct Quote { bool valid; int32_t priceC, prevC; };  // ×100 定点

    enum St : uint8_t { ST_IDLE, ST_CONNECT, ST_READ };
    St st_ = ST_IDLE;
    WiFiClient* client_ = nullptr;
    uint32_t start_ = 0;
    uint16_t bodyLen_ = 0;
    char* body_ = nullptr;      // 共享网络暂存区(NetScratch), 零堆分配
    char msg_[24] = "";
    uint8_t idx_ = 0;
    Quote quotes_[SYM_N] = {};

    void startFetch() {
        msg_[0] = 0;
        if (WiFi.status() != WL_CONNECTED) {
            snprintf(msg_, sizeof(msg_), "%s", tr("No WiFi", "无网络"));
            st_ = ST_IDLE;
            return;
        }
        bodyLen_ = 0;
        st_ = ST_CONNECT;
    }

    void cleanup() {
        if (client_) { client_->stop(); delete client_; client_ = nullptr; }
        if (body_) { NetScratch::instance().release(); body_ = nullptr; }
    }

    // 解析: v_sh000001="1~上证指数~000001~3261.56~3250.10~..."
    //   字段3=现价 字段4=昨收 (GBK 名称段直接跳过)
    void parse() {
        if (bodyLen_ >= MAX_BODY) bodyLen_ = MAX_BODY - 1;
        body_[bodyLen_] = 0;
        for (uint8_t i = 0; i < SYM_N; ++i) {
            char key[16];
            snprintf(key, sizeof(key), "v_%s=\"", kSymbols[i].code);
            char* p = strstr(body_, key);
            if (!p) continue;
            p += strlen(key);
            quotes_[i].valid = false;
            int field = 0;
            while (field < 5 && *p && *p != '\"') {
                char* end = strchr(p, '~');
                if (!end) break;
                *end = 0;
                if (field == 3) quotes_[i].priceC = (int32_t)(atof(p) * 100);
                if (field == 4) quotes_[i].prevC = (int32_t)(atof(p) * 100);
                p = end + 1;
                field++;
            }
            quotes_[i].valid = quotes_[i].priceC > 0 && quotes_[i].prevC > 0;
        }
    }
};

constexpr StockPage::Sym StockPage::kSymbols[5];

} // namespace pola
