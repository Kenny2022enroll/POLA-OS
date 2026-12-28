// ============================================================
// 文件: firmware/src/ui/pages/TunnelPage.h
// 用途: 3D 隧道 —— 伪 3D 弯道跑酷: 隧道向纵深收缩的线框门框,
//   弯道由正弦(定点三角表)驱动; O/N 操控飞行器贴壁闪避。
//   弯道振幅随距离递增(从 15 到 40)，撞墙即终，得分 = 通过的门框数。
// ============================================================
#pragma once
#include <esp_system.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Wire3D.h"
#include "ui/Glyphs.h"

namespace pola {

class TunnelPage : public PolaPage {
public:
    const char* pageName() const override { return "Tunnel"; }
    static TunnelPage& instance() { static TunnelPage p; return p; }

    void onEnter() override {
        reset();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (state_ == RUN) {
            if (ev == EV_NAV_PREVIOUS) { steer_ -= 10; clampSteer(); return RESULT_REDRAW; }
            if (ev == EV_NAV_NEXT) { steer_ += 10; clampSteer(); return RESULT_REDRAW; }
            return RESULT_IGNORED;
        }
        if (ev == EV_SELECT) { reset(); state_ = RUN; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (state_ != RUN) return false;
        uint32_t step = (uint32_t)speed_ * dt / 16;
        dist_ += step;
        speed_ = 6 + (int)(dist_ / 2400);
        if (speed_ > 16) speed_ = 16;
        // 碰撞: 最近门框处机身越出隧道
        int cx = 64 + centerOff(0);
        int half = halfW(0);
        int ship = 64 + steer_;
        if (ship < cx - half + 5 || ship > cx + half - 5) {
            state_ = OVER;
            return true;
        }
        return true;
    }

    void render(Display& d) override {
        if (state_ != RUN) {
            char b[24];
            if (state_ == READY) {
                d.text(tr("3D Tunnel", "3D隧道"), 32, 14);
                d.text(tr("O/N steer", "O/N 转向"), 20, 30);
            } else {
                d.text(tr("Crashed!", "撞墙!"), 38, 14);
                snprintf(b, sizeof(b), "%s %lu",
                         tr("Gates", "得分"), (unsigned long)(dist_ / GATE));
                d.text(b, 30, 30);
            }
            d.text(tr("T+H start", "T+H 开始"), 22, 46);
            glyph::keyHints(d, false, true);
            return;
        }
        // 线框门框: 远 → 近绘制(近处覆盖远处)
        for (int i = RINGS - 1; i >= 0; --i) {
            int y = ringY(i);
            int cx = 64 + centerOff(i);
            int hw = halfW(i);
            int yPrev = ringY(i + 1);
            int cxPrev = 64 + centerOff(i + 1);
            int hwPrev = halfW(i + 1);
            d.line(cxPrev - hwPrev, yPrev, cx - hw, y);
            d.line(cxPrev + hwPrev, yPrev, cx + hw, y);
            d.hline(cx - hw, cx + hw, y);
        }
        // 飞行器: 底部小三角
        int ship = 64 + steer_;
        d.fillRect(ship - 1, 55, 3, 2);
        d.fillRect(ship - 3, 57, 7, 2);
        d.fillRect(ship - 4, 59, 9, 3);
        // HUD
        char b[16];
        snprintf(b, sizeof(b), "%lu", (unsigned long)(dist_ / GATE));
        d.fillRect(0, 0, d.textWidth(b) + 6, 11, 1);
        d.setDrawColor(0);
        d.text(b, 2, 1);
        d.setDrawColor(1);
    }

private:
    TunnelPage() = default;
    friend class AppRegistry;

    static constexpr int RINGS = 8;
    static constexpr int GATE = 320;

    enum State : uint8_t { READY, RUN, OVER };
    State state_ = READY;
    uint32_t dist_ = 0;
    int speed_ = 6;
    int steer_ = 0;

    static int ringY(int i) { return 60 - i * 6; }
    static int halfW(int i) { int w = 36 - i * 6; return w < 8 ? 8 : w; }
    // 弯道振幅随距离递增: 前期宽(15), 后期窄(40)
    int amp() const {
        int a = 15 + (int)(dist_ / 600);
        return a > 40 ? 40 : a;
    }
    int centerOff(int i) const {
        uint8_t a = (uint8_t)(((dist_ + (uint32_t)i * GATE) / 14) & 0xFF);
        return (wire3d::sinI(a) * amp()) >> 8;
    }
    void clampSteer() {
        if (steer_ < -54) steer_ = -54;
        if (steer_ > 54) steer_ = 54;
    }
    void reset() {
        state_ = READY;
        dist_ = 0;
        speed_ = 6;
        steer_ = 0;
    }
};

} // namespace pola