// ============================================================
// 文件: firmware/src/ui/pages/TasksPage.h
// 用途: 最近任务（已移出桌面，由控制中心进入）。
//   图形化: 最近 4 个应用以 **图标网格** 呈现（替代名称列表），
//   选中图标反色框 + 下方显示该应用名（当前语言）。T+H 启动。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/Icons.h"

namespace pola {

class TasksPage : public PolaPage {
public:
    const char* pageName() const override { return "Tasks"; }
    static TasksPage& instance() { static TasksPage p; return p; }

    void onEnter() override { index_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        uint8_t n = os().ctx().taskCount;
        if (ev == EV_BACK) return RESULT_POP;
        if (!n) return RESULT_IGNORED;
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % n; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + n - 1) % n; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            int8_t id = os().apps().findName(os().ctx().taskNames[index_]);
            if (id >= 0) os().switchPage(os().apps().create((uint8_t)id));
            return RESULT_IGNORED;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        SystemContext& c = os().ctx();
        if (!c.taskCount) {
            glyph::bell(d, 60, 26);
            d.text(tr("Open an app first", "先打开一个应用"), 24, 40);
            glyph::keyHints(d, true, false);
            return;
        }
        // 图标网格: 最多 4 个应用图标水平居中, 选中反色框
        const int cell = 28;
        int total = c.taskCount * cell;
        int x0 = 64 - total / 2;
        for (uint8_t i = 0; i < c.taskCount; ++i) {
            int x = x0 + i * cell;
            // appName → 注册表索引; 未安装(OTA 已移除)显示占位图标
            int8_t id = os().apps().findName(c.taskNames[i]);
            IconId icon = ICON_ABOUT;
            const char* name = c.taskNames[i][0] ? c.taskNames[i] : "?";
            if (id >= 0) {
                icon = os().apps().at((uint8_t)id).icon;
                name = appName(os().apps().at((uint8_t)id));
            }
            if (i == index_) d.fillRect(x + 1, 26, 26, 26, 1);
            else d.rect(x + 1, 26, 26, 26, 1);
            d.setDrawColor(i == index_ ? 0 : 1);
            d.drawXBM(x + 2, 27, ICON_SIZE, ICON_SIZE, iconXbm(icon));
            d.setDrawColor(1);
            if (i == index_) {
                int w = d.textWidth(name);
                d.text(name, 64 - w / 2, 56);
            }
        }
        glyph::keyHints(d, true, true);
    }

    // ---- 应用界面截图 (退出时 UI 的实时快照, 替代名称列表) ----

private:
    TasksPage() = default;
    friend class ControlCenterPage;
    friend class AppRegistry;

    uint8_t index_ = 0;
};

} // namespace pola