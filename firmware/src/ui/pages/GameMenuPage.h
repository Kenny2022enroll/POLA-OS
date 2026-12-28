// ============================================================
// GameMenuPage.h — 全部游戏统一入口（桌面只留这一个游戏图标,
// 单款游戏不再分散占桌面; 桌面隐藏由 AppRegistry::load 设置）。
//   O/N 选择(滚动窗口, 一屏最多 4 行), T+H 进入, P+Y 返回桌面。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/pages/GamePage.h"
#include "ui/pages/SnakePage.h"
#include "ui/pages/Game2048Page.h"
#include "ui/pages/MazePage.h"
#include "ui/pages/TunnelPage.h"
#include "ui/pages/AstroPage.h"
#include "ui/pages/DicePage.h"

namespace pola {

class GameMenuPage : public PolaPage {
public:
    const char* pageName() const override { return "Games"; }
    static GameMenuPage& instance() { static GameMenuPage p; return p; }

    void onEnter() override { index_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % ROW_COUNT; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + ROW_COUNT - 1) % ROW_COUNT; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            switch (index_) {
                case 0: os().switchPage(&GamePage::instance()); break;
                case 1: os().switchPage(&SnakePage::instance()); break;
                case 2: os().switchPage(&Game2048Page::instance()); break;
                case 3: os().switchPage(&MazePage::instance()); break;
                case 4: os().switchPage(&TunnelPage::instance()); break;
                case 5: os().switchPage(&AstroPage::instance()); break;
                case 6: os().switchPage(&DicePage::instance()); break;
            }
            return RESULT_IGNORED;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        static const char* EN[ROW_COUNT] =
            {"Dodge", "Snake", "2048", "Maze 3D", "Tunnel", "Astro", "Dice"};
        static const char* ZH[ROW_COUNT] =
            {"躲避块", "贪吃蛇", "2048", "3D迷宫", "3D隧道", "星际", "骰子"};
        // 滚动窗口: 一屏最多 4 行(行距 12px, 与状态条/提示条零重叠)
        int start = (index_ >= 3) ? (int)index_ - 3 : 0;
        if (start > ROW_COUNT - 4) start = ROW_COUNT - 4;
        char line[26];
        for (int i = 0; i < ROW_COUNT; ++i) {
            int vi = i - start; if (vi < 0 || vi >= 4) continue;
            int y = 12 + vi * 12;
            bool sel = (i == index_);
            glyph::rowBg(d, y, sel);
            snprintf(line, sizeof(line), "%s", tr(EN[i], ZH[i]));
            glyph::rowText(d, y, sel, line);
        }
        glyph::keyHints(d, true, true);
    }

    bool isApp() const override { return true; }

private:
    GameMenuPage() = default;
    friend class AppRegistry;

    static constexpr int ROW_COUNT = 7;
    static constexpr int VISIBLE = 4;
    uint8_t index_ = 0;
};

} // namespace pola
