// ============================================================
// 文件: firmware/src/ui/pages/DeXPairPage.h
// 用途: DeX 连接配对审批页(模式3 鉴权)。
//   任何浏览器发起 WebSocket 连接时, 设备弹出本页 —— 必须**物理
//   触摸** T+H 才放行该连接; P+Y 拒绝。局域网内攻击者无法在无
//   物理接触的情况下注入输入或窃取画面(等同蓝牙配对模型)。
//   60s 无响应自动拒绝(DeXServer 侧超时)。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/Lang.h"
#include "services/DeXServer.h"
#include "ui/Glyphs.h"

namespace pola {

class DeXPairPage : public PolaPage {
public:
    const char* pageName() const override { return "DeXPair"; }
    static DeXPairPage& instance() { static DeXPairPage p; return p; }

    void onEnter() override {
        remainMs_ = 60000;                    // 每次配对重置 60s 窗口
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_SELECT) {                    // T+H 允许
            DeXServer::instance().pairRespond(true);
            return RESULT_POP;
        }
        if (ev == EV_BACK) {                      // P+Y 拒绝
            DeXServer::instance().pairRespond(false);
            return RESULT_POP;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        // 请求方中途断开/超时 → 自动退出本页
        if (!DeXServer::instance().pairPending()) return true;
        remainMs_ = (remainMs_ > dt) ? remainMs_ - dt : 0;
        return false;
    }

    void render(Display& d) override {
        static const char* title = "DeX";
        int tw = d.textWidth(title);
        d.text(title, 64 - tw / 2, 14);
        const char* ask = tr("Pair this PC?", "允许此电脑连接?");
        tw = d.textWidth(ask);
        d.text(ask, 64 - tw / 2, 28);
        const char* hint = tr("T+H allow  P+Y deny", "T+H允许 P+Y拒绝");
        tw = d.textWidth(hint);
        d.text(hint, 64 - tw / 2, 44);
        // 剩余时间条: 让"还有多久失效"可感知(60s 窗口)
        d.progressBar(24, 54, 80, 3,
                      (uint8_t)(remainMs_ / 600 > 100 ? 100 : remainMs_ / 600));
        glyph::keyHints(d, false, false);
    }

private:
    DeXPairPage() = default;
    friend class AppRegistry;
    uint32_t remainMs_ = 60000;
};

} // namespace pola
