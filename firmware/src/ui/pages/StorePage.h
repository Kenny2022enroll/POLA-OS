// ============================================================
// 文件: firmware/src/ui/pages/StorePage.h
// 用途: APP 库 —— 归档应用的默认界面为 2×4 图标网格
//   (原桌面网格模式迁入; PY_HOLD 从桌面进入, 上滑浮层)。
//   交互语义(对齐 iOS App Library + 桌面肌肉记忆):
//     T+H 轻点  = 移回桌面(库的主操作)
//     长按 T+H  = 直接启动(与桌面"按住打开"一致)
//     P+Y       = 返回
//   归档判定: NTP 校时后启用, 核心应用永不归档; 空库时空态内
//   长按可循环归档阈值(3/7/14/30 天) —— 在最相关的场景暴露设置。
//   本页与桌面同为"桌面级"页面: 内核跳过手势翻译(滑动即翻格,
//   长按语义保留)。
// ============================================================
#pragma once
#include <time.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/AppGrid.h"

namespace pola {

class StorePage : public PolaPage {
public:
    const char* pageName() const override { return "Library"; }
    static StorePage& instance() { static StorePage p; return p; }

    void onEnter() override {
        rebuild();
        if (selKeep_ < viewCount_) grid_.setIndex(selKeep_);
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (viewCount_ == 0) {
            // 空库: 长按循环归档阈值 —— 设置待在最相关的场景
            if (ev == EV_SELECT_HOLD) {
                static const int32_t D[4] = {3, 7, 14, 30};
                int32_t cur = os().ctx().config.archDays();
                int idx = 1;
                for (int k = 0; k < 4; ++k) if (D[k] == cur) { idx = k; break; }
                os().ctx().config.setArchDays(D[(idx + 1) % 4]);
                os().notify(tr("Archive days", "归档天数"));
                return RESULT_REDRAW;
            }
            return RESULT_IGNORED;
        }
        switch (ev) {
            case EV_SLIDE_NEXT:     grid_.next();     return RESULT_REDRAW;
            case EV_SLIDE_PREVIOUS: grid_.previous(); return RESULT_REDRAW;
            case EV_SELECT: {                    // 轻点: 移回桌面
                uint8_t id = viewIds_[grid_.selected()];
                os().ctx().archivedMask &= ~(1UL << id);
                os().ctx().lastDay[id] = today();
                os().apps().rebuildSorted(os().ctx());
                selKeep_ = grid_.selected();
                rebuild();
                if (viewCount_ == 0) {
                    os().notify(tr("Restored", "已移回桌面"));
                    return RESULT_REDRAW;
                }
                if (selKeep_ >= viewCount_) selKeep_ = viewCount_ - 1;
                grid_.setIndex(selKeep_);
                os().notify(tr("Restored", "已移回桌面"));
                return RESULT_REDRAW;
            }
            case EV_SELECT_HOLD: {               // 长按: 直接启动
                uint8_t id = viewIds_[grid_.selected()];
                PolaPage* page = os().apps().create(id);
                if (!page) return RESULT_IGNORED;
                os().ctx().recordTask((int8_t)id, os().apps().at(id).name);
                os().switchPage(page);           // 翻牌转场进应用
                return RESULT_IGNORED;
            }
            default: return RESULT_IGNORED;
        }
    }

    bool update(uint32_t) override {
        // 选中框呼吸脉冲(0.9Hz) → 需要重绘
        uint32_t phase = millis() / 550;
        if (phase != pulse_) { pulse_ = phase; return viewCount_ > 0; }
        return false;
    }

    void render(Display& d) override {
        if (viewCount_ == 0) {
            d.text(tr("APP Library", "APP 库"), 30, 12);
            d.text(tr("(no archived apps)", "(没有归档应用)"), 8, 26);
            char b[24];
            snprintf(b, sizeof(b), "%s %ld %s", tr("Auto after", "无使用"),
                     (long)os().ctx().config.archDays(), tr("days", "天归入"));
            d.text(b, 8, 38);
            d.text(tr("Hold T+H: days", "长按T+H: 调整"), 8, 50);
            return;
        }
        grid_.render(d);
        char b[16];
        snprintf(b, sizeof(b), "%d", viewCount_);
        d.fillRect(0, 0, d.textWidth(b) + 6, 11, 1);
        d.setDrawColor(0);
        d.text(b, 2, 1);
        d.setDrawColor(1);
    }

private:
    StorePage() = default;
    friend class AppRegistry;

    // 归档子集视图(AppGrid 顺序索引 → 注册表真实 id)
    void rebuild() {
        viewCount_ = 0;
        for (uint8_t i = 0; i < os().apps().count()
                           && viewCount_ < 28; ++i) {
            if ((os().ctx().archivedMask >> i) & 1) {
                viewIds_[viewCount_] = i;
                view_[viewCount_] = os().apps().at(i);
                ++viewCount_;
            }
        }
        grid_ = AppGrid(view_, viewCount_);
    }
    static uint16_t today() { return (uint16_t)(time(nullptr) / 86400); }

    // 容量对齐注册表槽位: 归档数超过视图容量时会静默不可见且无法恢复
    // (APP_SLOTS 定义于 Context.h, 经 PolaPage.h → PolaOS.h 可见)
    AppInfo view_[28] = {};
    uint8_t viewIds_[28] = {};
    uint8_t viewCount_ = 0;
    uint8_t selKeep_ = 0;
    uint32_t pulse_ = 0;
    AppGrid grid_{nullptr, 0};
};

} // namespace pola
