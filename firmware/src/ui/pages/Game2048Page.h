// ============================================================
// 文件: firmware/src/ui/pages/Game2048Page.h
// 用途: 2048（新增游戏）。4x4 棋盘, 滑动/O/N 上下左右移动合并
//   （内核统一逻辑: 滑动翻译为 NAV_*; 上/下用 P+Y 长按=上,
//   T+H 长按=下 —— 与贪吃蛇一致的自定义方向映射）。
//   全整数状态, 零每帧分配; 合并动画用简化的"新块闪烁"表达。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"

namespace pola {

class Game2048Page : public PolaPage {
public:
    const char* pageName() const override { return "2048"; }
    bool hidesStatusBar() const override { return true; }
    static Game2048Page& instance() { static Game2048Page p; return p; }

    void onEnter() override { reset(); markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {
            if (!over_) return RESULT_IGNORED;
            reset();
            return RESULT_REDRAW;
        }
        if (over_) return RESULT_IGNORED;
        uint8_t dir;
        switch (ev) {
            case EV_NAV_PREVIOUS: dir = 0; break;   // 左
            case EV_NAV_NEXT:     dir = 1; break;   // 右
            case EV_PY_HOLD:      dir = 2; break;   // 上
            case EV_KEY_A:        dir = 2; break;   // A键=上
            case EV_SELECT_HOLD:  dir = 3; break;   // 下
            case EV_KEY_B:        dir = 3; break;   // B键=下
            default: return RESULT_IGNORED;
        }
        if (move(dir)) {
            spawn();
            if (!canMove()) over_ = true;
            flash_ = 6;                              // 新块闪烁帧计数
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        if (flash_ > 0) { flash_--; return true; }   // 新块闪烁动画
        return false;
    }

    void render(Display& d) override {
        char buf[18];
        snprintf(buf, sizeof(buf), "%s %d", tr("Score", "得分"), score_);
        d.text(buf, 0, 0);
        int32_t hs = os().ctx().config.getInt("hs_2048", 0);
        if (hs) {
            char hb[16];
            snprintf(hb, sizeof(hb), "%s %d", tr("Hi", "最高"), (int)hs);
            d.text(hb, 80, 0);
        }
        // 4x4 棋盘: 每格 26x11, 起点 (12,13)
        for (uint8_t r = 0; r < 4; ++r) {
            for (uint8_t c = 0; c < 4; ++c) {
                int x = 12 + c * 28, y = 13 + r * 13;
                d.rect(x, y, 26, 11);
                uint16_t v = board_[r][c];
                if (!v) continue;
                char num[6];
                snprintf(num, sizeof(num), "%u", v);
                int w = d.textWidth(num);
                bool isNew = flash_ > 0 && r == fr_ && c == fc_;
                if (isNew) d.fillRect(x + 1, y + 1, 24, 9, 1);   // 新块反色闪烁
                d.setDrawColor(isNew ? 0 : 1);
                d.text(num, x + 13 - w / 2, y + 1);
                d.setDrawColor(1);
            }
        }
        if (over_) d.text(tr("Over T+H", "结束 T+H"), 34, 8);
        d.text(tr("Slide/A/B to move", "滑动/A/B键移动"), 0, 56);
    }

private:
    Game2048Page() = default;
    friend class AppRegistry;

    // 方向 dir: 0左 1右 2上 3下; 返回是否有移动
    bool move(uint8_t dir) {
        bool moved = false;
        for (uint8_t i = 0; i < 4; ++i) {
            // 提取一条线到 line[4]
            uint16_t line[4] = {};
            for (uint8_t j = 0; j < 4; ++j) {
                uint8_t r = dir == 2 ? j : (dir == 3 ? 3 - j : i);
                uint8_t c = dir == 0 ? j : (dir == 1 ? 3 - j : i);
                if (dir < 2) line[j] = board_[i][c];
                else line[j] = board_[r][i];
            }
            // 向索引0方向压缩合并
            uint16_t out[4] = {};
            uint8_t n = 0;
            for (uint8_t j = 0; j < 4; ++j) {
                if (!line[j]) continue;
                if (n && out[n - 1] == line[j]) { out[n - 1] *= 2; score_ += out[n - 1]; }
                else out[n++] = line[j];
            }
            // 写回
            for (uint8_t j = 0; j < 4; ++j) {
                uint8_t r = dir == 2 ? j : (dir == 3 ? 3 - j : i);
                uint8_t c = dir == 0 ? j : (dir == 1 ? 3 - j : i);
                uint16_t* cell = (dir < 2) ? &board_[i][c] : &board_[r][i];
                if (*cell != out[j]) { *cell = out[j]; moved = true; }
            }
        }
        return moved;
    }
    void spawn() {
        uint8_t empties[16], n = 0;
        for (uint8_t r = 0; r < 4; ++r)
            for (uint8_t c = 0; c < 4; ++c)
                if (!board_[r][c]) empties[n++] = r * 4 + c;
        if (!n) return;
        uint8_t pick = empties[esp_random() % n];
        fr_ = pick / 4; fc_ = pick % 4;
        board_[fr_][fc_] = (esp_random() % 10 == 0) ? 4 : 2;
    }
    bool canMove() const {
        for (uint8_t r = 0; r < 4; ++r)
            for (uint8_t c = 0; c < 4; ++c) {
                if (!board_[r][c]) return true;
                if (c < 3 && board_[r][c] == board_[r][c + 1]) return true;
                if (r < 3 && board_[r][c] == board_[r + 1][c]) return true;
            }
        return false;
    }
    void reset() {
        memset(board_, 0, sizeof(board_));
        score_ = 0; over_ = false; flash_ = 0;
        spawn(); spawn();
    }

    uint16_t board_[4][4] = {};
    int score_ = 0;
    bool over_ = false;
    uint8_t flash_ = 0, fr_ = 0, fc_ = 0;
};

} // namespace pola