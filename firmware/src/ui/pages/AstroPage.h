// ============================================================
// 文件: firmware/src/ui/pages/AstroPage.h
// 用途: 星际 —— 真 3D 投影射击: 陨石带 (x,y,z) 坐标, 透视投影
//   (尺寸/位置随 z 收缩)扑面而来; O/N 平移飞船, T+H 发射激光。
//   躲过 +1, 击碎 +5; 全整数定点, 对象池零分配。
// ============================================================
#pragma once
#include <esp_system.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class AstroPage : public PolaPage {
public:
    const char* pageName() const override { return "Astro"; }
    static AstroPage& instance() { static AstroPage p; return p; }

    void onEnter() override {
        reset();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (state_ == RUN) {
            switch (ev) {
                case EV_NAV_PREVIOUS: shipX_ -= 8; clampShip(); return RESULT_REDRAW;
                case EV_NAV_NEXT:     shipX_ += 8; clampShip(); return RESULT_REDRAW;
                case EV_SELECT:       fire(); return RESULT_REDRAW;
                default: return RESULT_IGNORED;
            }
        }
        if (ev == EV_SELECT) { reset(); state_ = RUN; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (state_ != RUN) return false;
        int speed = 12 + score_ / 8;
        if (speed > 40) speed = 40;
        uint32_t mv = (uint32_t)speed * dt / 16;

        // 陨石推进 + 投影碰撞
        for (auto& a : rocks_) {
            if (!a.act) continue;
            if (a.z > mv) a.z -= mv;
            else { a.act = false; ++score_; spawn(a); continue; }
            if (a.z < 128) {
                int sx = projectX(a);
                int sy = projectY(a);
                int r = radius(a);
                // X+Y 双向碰撞检测 (此前漏掉了 Y 轴, 导致飞过头顶的陨石也判撞)
                if (sx + r > shipX_ - 4 && sx - r < shipX_ + 4 &&
                    sy > 48 && sy < 63 && r > 7) {
                    state_ = OVER;
                    return true;
                }
            }
        }
        // 激光推进 + 命中判定 (光束从舰首向前射出, z 递增靠近陨石)
        if (beamAct_) {
            beamZ_ += 128 * (int32_t)dt / 16;
            if (beamZ_ > 1600) beamAct_ = false;
            for (auto& a : rocks_) {
                if (!a.act) continue;
                if (abs(beamX_ - a.x) < 14 &&
                    beamZ_ >= a.z - 64 && beamZ_ <= a.z + 64) {
                    a.act = false;
                    beamAct_ = false;
                    score_ += 5;
                    spawn(a);
                    break;
                }
            }
        }
        return true;
    }

    void render(Display& d) override {
        if (state_ != RUN) {
            char b[24];
            if (state_ == READY) {
                d.text(tr("Astro", "星际"), 40, 14);
                d.text(tr("O/N move T+H fire", "O/N平移 T+H发射"), 4, 30);
            } else {
                d.text(tr("Ship lost!", "飞船被击中!"), 20, 14);
                snprintf(b, sizeof(b), "%s %d", tr("Score", "得分"), score_);
                d.text(b, 30, 30);
            }
            d.text(tr("T+H start", "T+H 开始"), 22, 46);
            glyph::keyHints(d, false, true);
            return;
        }
        // 远 → 近绘制陨石(透视投影)
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& a : rocks_) {
                if (!a.act) continue;
                bool far = a.z >= 512;
                if ((pass == 0) != far) continue;
                int sx = projectX(a), sy = projectY(a), r = radius(a);
                if (far) {
                    d.pixel(sx, sy - r / 2); d.pixel(sx, sy + r / 2);
                    d.pixel(sx - r / 2, sy); d.pixel(sx + r / 2, sy);
                } else {
                    d.line(sx, sy - r, sx + r, sy);
                    d.line(sx + r, sy, sx, sy + r);
                    d.line(sx, sy + r, sx - r, sy);
                    d.line(sx - r, sy, sx, sy - r);
                    d.pixel(sx, sy);
                }
            }
        }
        // 激光: 舰首向前射出的一条线(同透视投影)
        if (beamAct_) {
            int32_t tailZ = beamZ_ - 80;
            if (tailZ < 0) tailZ = 0;
            d.line(projectXAt(beamX_, beamZ_), projectYAt(0, beamZ_),
                   projectXAt(beamX_, tailZ), projectYAt(0, tailZ));
        }
        // 飞船: 底部 V 形
        d.line(shipX_ - 7, 62, shipX_, 54);
        d.line(shipX_, 54, shipX_ + 7, 62);
        d.pixel(shipX_, 56);
        // HUD
        char b[12];
        snprintf(b, sizeof(b), "%d", score_);
        d.fillRect(0, 0, d.textWidth(b) + 6, 11, 1);
        d.setDrawColor(0);
        d.text(b, 2, 1);
        d.setDrawColor(1);
    }

private:
    AstroPage() = default;
    friend class AppRegistry;

    static constexpr int POOL = 6;

    struct Rock { bool act; int32_t x, y, z; };
    Rock rocks_[POOL] = {};
    enum State : uint8_t { READY, RUN, OVER };
    State state_ = READY;
    int shipX_ = 64;
    int score_ = 0;
    bool beamAct_ = false;
    int32_t beamX_ = 0, beamZ_ = 0;

    static int s16(int32_t z) { int s = 4096 / (z < 128 ? 128 : z); return s > 32 ? 32 : s; }
    static int projectXAt(int32_t x, int32_t z) { return 64 + ((x * s16(z)) >> 4); }
    static int projectYAt(int32_t y, int32_t z) { return 30 + ((y * s16(z)) >> 4); }
    int projectX(const Rock& a) const { return projectXAt(a.x, a.z); }
    int projectY(const Rock& a) const { return projectYAt(a.y, a.z); }
    static int radius(const Rock& a) { return s16(a.z); }

    void clampShip() {
        if (shipX_ < 8) shipX_ = 8;
        if (shipX_ > 120) shipX_ = 120;
    }
    void fire() {
        if (beamAct_) return;
        beamAct_ = true;
        beamX_ = shipX_ - 64;
        beamZ_ = 0;         // 从舰首向前射出, z 递增靠近陨石
    }
    void spawn(Rock& a) {
        a.act = true;
        a.x = (int32_t)(esp_random() % 128) - 64;
        a.y = (int32_t)(esp_random() % 48) - 24;
        a.z = 1536;
    }
    void reset() {
        state_ = READY;
        score_ = 0;
        shipX_ = 64;
        beamAct_ = false;
        for (auto& a : rocks_) { a.act = true; spawn(a); }
    }
};

} // namespace pola