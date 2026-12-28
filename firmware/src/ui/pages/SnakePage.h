// ============================================================
// 文件: firmware/src/ui/pages/SnakePage.h
// 用途: 贪吃蛇。
//   滑动/O/N 控制方向, T+H 暂停/继续, P+Y 退出。
//   网格 4px 格, 32x12 竞技场（有边界, 撞墙即死）。
//   食物类型: 普通(+1分) 和 奖励(+3分, 仅一格),
//   蛇身环形缓冲 64 节, 零每帧分配。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"

namespace pola {

class SnakePage : public PolaPage {
public:
    const char* pageName() const override { return "Snake"; }
    bool hidesStatusBar() const override { return true; }
    static SnakePage& instance() { static SnakePage p; return p; }

    void onEnter() override { reset(); markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {
            if (state_ == RUN) state_ = PAUSE;
            else { if (state_ == OVER || state_ == READY) reset(); state_ = RUN; }
            return RESULT_REDRAW;
        }
        int8_t ndx = dirX_, ndy = dirY_;
        switch (ev) {
            case EV_KEY_B:          ndx = 0;  ndy = 1; break;   // B 下
            case EV_KEY_A:          ndx = 0;  ndy = -1; break;  // A 上
            case EV_PY_HOLD:        ndx = -1; ndy = 0; break;   // P+Y 左
            case EV_NAV_NEXT:       ndx = 1;  ndy = 0; break;   // N 右
            case EV_NAV_PREVIOUS:   ndx = -1; ndy = 0; break;   // O 左
            default: return RESULT_IGNORED;
        }
        if (state_ == PAUSE) state_ = RUN;
        if (state_ == RUN && !(ndx == -dirX_ && ndy == -dirY_)) {
            pendX_ = ndx; pendY_ = ndy;
        }
        return RESULT_REDRAW;
    }

    bool rawEvents() const override { return true; }
    bool update(uint32_t dt) override {
        if (state_ != RUN) return false;
        acc_ += dt;
        if (acc_ < speedMs_) return false;
        acc_ -= speedMs_;
        if (acc_ > speedMs_) acc_ = speedMs_ / 2;
        step();
        return true;
    }

    void render(Display& d) override {
        char buf[18];
        snprintf(buf, sizeof(buf), "%s %d", tr("Score", "得分"), score_);
        d.text(buf, 0, 0);
        int32_t hs = os().ctx().config.getInt("hs_snake", 0);
        if (hs) {
            char hb[16];
            snprintf(hb, sizeof(hb), "%s %d", tr("Hi", "最高"), (int)hs);
            d.text(hb, 84, 0);
        }
        // 竞技场边框
        d.rect(0, 12, 128, 52);
        // 食物: 奖励类型画菱形 + 中心点, 普通画实心
        if (foodType_ == BONUS) {
            d.pixel(foodX_ * 4 + 1, 13 + foodY_ * 4 + 2);
            d.pixel(foodX_ * 4 + 2, 13 + foodY_ * 4 + 1);
            d.pixel(foodX_ * 4 + 2, 13 + foodY_ * 4 + 3);
            d.pixel(foodX_ * 4 + 3, 13 + foodY_ * 4 + 2);
        } else {
            d.fillRect(foodX_ * 4 + 1, 13 + foodY_ * 4 + 1, 2, 2);
        }
        // 蛇身
        for (uint8_t i = 0; i < len_; ++i) {
            uint8_t idx = (head_ - i + MAX_LEN) % MAX_LEN;
            d.fillRect(snakeX_[idx] * 4, 12 + snakeY_[idx] * 4, 3, 3);
        }
        if (state_ == READY) d.text(tr("T+H start", "T+H开始"), 32, 30);
        else if (state_ == PAUSE) d.text(tr("Paused", "已暂停"), 40, 30);
        else if (state_ == OVER) {
            d.text(tr("Game over", "游戏结束"), 34, 26);
            d.text(tr("T+H retry", "T+H重开"), 36, 38);
        }
    }

private:
    SnakePage() = default;
    friend class AppRegistry;

    enum State : uint8_t { READY, RUN, PAUSE, OVER };
    enum FoodType : uint8_t { NORMAL, BONUS };
    static constexpr uint8_t COLS = 32, ROWS = 12;
    static constexpr uint8_t MAX_LEN = 64;

    void reset() {
        state_ = READY; score_ = 0; len_ = 3; head_ = 2;
        dirX_ = 1; dirY_ = 0; pendX_ = 1; pendY_ = 0;
        speedMs_ = 200; acc_ = 0;
        for (uint8_t i = 0; i < 3; ++i) { snakeX_[i] = 8 - i; snakeY_[i] = 5; }
        placeFood();
    }
    void saveHigh() {
        int32_t hs = os().ctx().config.getInt("hs_snake", 0);
        if (score_ > hs) os().ctx().config.setInt("hs_snake", score_);
    }
    void placeFood() {
        // 20% 概率生成奖励食物 (至少吃到 5 个普通后才可能出)
        foodType_ = (score_ >= 5 && (esp_random() % 5) == 0) ? BONUS : NORMAL;
        for (int tries = 0; tries < 200; ++tries) {
            uint8_t fx = esp_random() % COLS, fy = esp_random() % ROWS;
            bool onSnake = false;
            for (uint8_t i = 0; i < len_; ++i) {
                uint8_t idx = (head_ - i + MAX_LEN) % MAX_LEN;
                if (snakeX_[idx] == fx && snakeY_[idx] == fy) { onSnake = true; break; }
            }
            if (!onSnake) { foodX_ = fx; foodY_ = fy; return; }
        }
        foodX_ = 0; foodY_ = 0;
    }
    void step() {
        dirX_ = pendX_; dirY_ = pendY_;
        head_ = (head_ + 1) % MAX_LEN;
        uint8_t px = snakeX_[(head_ + MAX_LEN - 1) % MAX_LEN];
        uint8_t py = snakeY_[(head_ + MAX_LEN - 1) % MAX_LEN];
        int16_t nx = (int16_t)px + dirX_;
        int16_t ny = (int16_t)py + dirY_;
        // 撞墙检测 (取消环绕边界)
        if (nx < 0 || nx >= COLS || ny < 0 || ny >= ROWS) {
            saveHigh(); state_ = OVER; return;
        }
        snakeX_[head_] = (uint8_t)nx;
        snakeY_[head_] = (uint8_t)ny;
        if (snakeX_[head_] == foodX_ && snakeY_[head_] == foodY_) {
            score_ += (foodType_ == BONUS) ? 3 : 1;
            if (len_ < MAX_LEN) len_++;
            speedMs_ = speedMs_ > 96 ? speedMs_ - 6 : 90;
            if (score_ == 10 || score_ == 20 || score_ == 40) {
                char ms[20];
                snprintf(ms, sizeof(ms), "%s %d!", tr("Milestone", "里程碑"), score_);
                os().notify(ms);
            }
            placeFood();
        } else if (len_ >= 4) {
            // 撞自身检测: 包含尾节——有边界竞技场中头尾不会无限追逐
            for (uint8_t i = 1; i < len_; ++i) {
                uint8_t idx = (head_ - i + MAX_LEN) % MAX_LEN;
                if (snakeX_[idx] == snakeX_[head_] && snakeY_[idx] == snakeY_[head_]) {
                    saveHigh(); state_ = OVER; return;
                }
            }
        }
    }

    State state_ = READY;
    uint8_t snakeX_[MAX_LEN] = {}, snakeY_[MAX_LEN] = {};
    uint8_t head_ = 0, len_ = 3;
    int8_t dirX_ = 1, dirY_ = 0, pendX_ = 1, pendY_ = 0;
    uint8_t foodX_ = 0, foodY_ = 0;
    FoodType foodType_ = NORMAL;
    int score_ = 0;
    uint32_t speedMs_ = 200;
    int32_t acc_ = 0;
};

} // namespace pola