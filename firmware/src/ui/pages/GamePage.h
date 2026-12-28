// ============================================================
// 文件: firmware/src/ui/pages/GamePage.h
// 用途: 躲避落块小游戏（对应 apps/game.py，逻辑 1:1 移植）。
//   T+H 开始/暂停/重开，O 左移 / N 右移挡板，P+Y 退出。
//   方块落速随分数增加；到底得分、撞板结束。
// 性能: 全状态为预分配数组 + 整数（_acc 累加器防帧率耦合），
//   30FPS 下每帧仅几次 fillRect —— 无任何每帧分配。
// ============================================================
#pragma once
#include <esp_system.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "hal/AccelSensor.h"

namespace pola {

class GamePage : public PolaPage {
public:
    const char* pageName() const override { return "Game"; }
    static GamePage& instance() { static GamePage p; return p; }

    void onEnter() override {
        reset();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {
            if (state_ == READY || state_ == OVER) { reset(); state_ = RUN; }
            else if (state_ == RUN) state_ = PAUSED;
            else state_ = RUN;
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS && px_ > 0) { px_ -= STEP; return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) {
            if (px_ < 128 - PLAYER_W - STEP + 1) px_ += STEP;
            if (px_ > 128 - PLAYER_W) px_ = 128 - PLAYER_W;
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool rawEvents() const override { return true; }   // 游戏: 原始手势(方向自定义)
    bool update(uint32_t dt) override {
        if (state_ != RUN) return false;
        // 体感输入(模式6): 倾斜掌控板移动挡板(每帧 ≤2px, 与 O/N 并存)。
        // 以开局时刻的 X 轴读数为零点(静态偏置校准) —— 否则加速度计
        // 的固定偏置会把挡板持续推向一边直到屏幕边缘
        if (!accel_.ok()) accel_.init();
        if (accel_.ok()) {
            int8_t ax, ay, az;
            accel_.read(ax, ay, az);
            int v = ((int)ax - tiltBias_) * TILT_SIGN / TILT_DIV;
            if (v != 0) {
                px_ += v;
                if (px_ < 0) px_ = 0;
                if (px_ > 128 - PLAYER_W) px_ = 128 - PLAYER_W;
            }
        }
        spawnMs_ += dt;
        if (spawnMs_ >= SPAWN_MS) { spawnMs_ -= SPAWN_MS; spawn(); }
        acc_ += (int32_t)speed_ * (int32_t)dt;
        int32_t dy = acc_ / 1000;
        if (dy <= 0) return true;
        acc_ %= 1000;
        bool moved = false;
        for (auto& b : blocks_) {
            if (!b.active) continue;
            b.y += dy;
            if (b.y + BLOCK >= PLAYER_Y && b.x + BLOCK > px_ && b.x < px_ + PLAYER_W) {
                state_ = OVER;
                int32_t hs = os().ctx().config.getInt("hs_dodge", 0);
                if (score_ > hs) os().ctx().config.setInt("hs_dodge", score_);
                return true;
            }
            if (b.y > 64) {
                b.active = false;
                score_++;
                speed_ = speed_ + SPEED_STEP < SPEED_MAX
                         ? speed_ + SPEED_STEP : SPEED_MAX;
            }
            moved = true;
        }
        return moved;
    }

    void render(Display& d) override {
        char buf[16];
        snprintf(buf, sizeof(buf), "%s %d", tr("Score", "得分"), score_);
        d.text(buf, 0, 12);
        int32_t hs = os().ctx().config.getInt("hs_dodge", 0);
        if (hs) {
            char hb[12];
            snprintf(hb, sizeof(hb), "%s %d", tr("Hi", "最高"), (int)hs);
            d.text(hb, 78, 12);
        }
        if (state_ == READY) {
            d.text(tr("Dodge blocks", "躲避落块"), 0, 24);
            d.text(tr("T+H start", "T+H开始"), 0, 36);
            d.text(tr("O/N move P+Y quit", "O/N移动 P+Y退出"), 0, 48);
        } else if (state_ == OVER) {
            d.text(tr("Game over", "游戏结束"), 0, 24);
            d.text(tr("T+H retry", "T+H重开"), 0, 36);
        } else if (state_ == PAUSED) {
            d.text(tr("Paused T+H run", "已暂停 T+H继续"), 0, 24);
        }
        if (state_ == RUN || state_ == PAUSED || state_ == OVER) {
            d.fillRect(px_, PLAYER_Y, PLAYER_W, PLAYER_H);
            for (const auto& b : blocks_)
                if (b.active) d.fillRect(b.x, b.y, BLOCK, BLOCK);
        }
    }

private:
    GamePage() = default;
    friend class AppRegistry;

    enum State : uint8_t { READY, RUN, PAUSED, OVER };
    struct Block { int16_t x, y; bool active; };

    static constexpr int PLAYER_Y = 54, PLAYER_W = 10, PLAYER_H = 3;
    static constexpr int STEP = 8, BLOCK = 4, MAX_BLOCKS = 3;
    static constexpr int32_t SPAWN_MS = 900;
    static constexpr int SPEED_BASE = 24, SPEED_STEP = 2, SPEED_MAX = 60;
    static constexpr int TILT_SIGN = 1, TILT_DIV = 6;  // 体感: 灵敏度 1/6 g

    AccelSensor accel_;   // 体感输入(独立于上方 acc_ 落速累加器)
    int tiltBias_ = 0;    // X 轴静态偏置(开局校准)

    // 随机 x（对应 _rand: esp_random 硬件随机源，零依赖）
    static int randomCol() {
        return (int)(esp_random() % ((128 - BLOCK) / STEP)) * STEP;
    }

    void reset() {
        state_ = READY; score_ = 0;
        px_ = 60; speed_ = SPEED_BASE;
        acc_ = 0; spawnMs_ = 0;
        for (auto& b : blocks_) b.active = false;
        // 体感零点校准: 连采 8 次取均值作为 X 轴静态偏置
        if (!accel_.ok()) accel_.init();
        int sum = 0; int8_t ax, ay, az;
        for (int i = 0; i < 8; ++i) {
            if (accel_.ok()) { accel_.read(ax, ay, az); sum += ax; }
            delay(5);
        }
        tiltBias_ = accel_.ok() ? sum / 8 : 0;
    }
    void spawn() {
        for (auto& b : blocks_)
            if (!b.active) {
                b.x = randomCol(); b.y = 12; b.active = true;
                return;
            }
    }

    State state_ = READY;
    int score_ = 0;
    int px_ = 60;
    int speed_ = SPEED_BASE;
    int32_t acc_ = 0;          // 像素×毫秒 累加器
    int32_t spawnMs_ = 0;
    Block blocks_[MAX_BLOCKS] = {};
};

} // namespace pola