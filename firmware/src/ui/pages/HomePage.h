// ============================================================
// 文件: firmware/src/ui/pages/HomePage.h
// 用途: 系统桌面（对应 apps/home.py，事件逻辑 1:1 移植）。
// 桌面 = CoverFlow 单一模式: SLIDE 滚动, SELECT_HOLD(按住T+H 500ms)
// 启动应用, 瞬时 SELECT 被忽略防滑动误触; PY_HOLD 进 APP 库(网格
// 界面在 StorePage, 原桌面网格模式已迁入)。
// MRU: 启动应用时记录到 ctx.taskNames。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include <time.h>
#include "ui/CoverFlow.h"
#include "ui/pages/StorePage.h"

namespace pola {

class HomePage : public PolaPage {
public:
    const char* pageName() const override { return "Home"; }
    static HomePage& instance() { static HomePage p; return p; }

    // AppRegistry::load 后回填（使用按频率排序的应用视图）
    void bindCount(uint8_t count) {
        flow_ = CoverFlow(apps().sortedTable(), count);
    }

    void onEnter() override {
        flow_.snapTo(lastIndex_ < apps().sortedCount() ? lastIndex_ : 0);
        markDirty();
    }
    void onResume() override {
        flow_.snapTo(lastIndex_);
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_PY_HOLD) {           // 长按P+Y → APP库 (上滑浮层)
            os().ctx().lastDay[os().apps().findName("Library")] = today();
            os().switchPage(&StorePage::instance(), TS_RISE);
            return RESULT_IGNORED;
        }
        if (apps().sortedCount() == 0) return RESULT_IGNORED;
        switch (ev) {
            case EV_SELECT_HOLD:      // 长按T+H: 打开应用(桌面唯一打开方式;
                                      //  轻触O+N打开容易误触发, 已按需求移除)
                launch(flow_.selected());
                return RESULT_IGNORED;
            case EV_SLIDE_NEXT:
                flow_.setEnergy(os().input().takeSlideEnergy());
                flow_.next();
                return RESULT_REDRAW;
            case EV_SLIDE_PREVIOUS:
                flow_.setEnergy(os().input().takeSlideEnergy());
                flow_.previous();
                return RESULT_REDRAW;
            default: return RESULT_IGNORED;
        }
    }

    bool update(uint32_t dt) override {
        return flow_.update(dt);      // 轮播动画 → 内核自动以 30FPS 渲染
    }

    void render(Display& d) override {
        flow_.render(d);
        glyph::keyHints(d, false, true, true); // 长按P+Y App库 长按T+H打开
    }

private:
    HomePage() : flow_(nullptr, 0) {}

    // ---- 启动应用（排序视图下标 → 注册表真实下标） ----
    void launch(uint8_t index) {
        PolaPage* page = apps().createSorted(index);
        if (!page) return;
        lastIndex_ = index;
        ctx().recordTask((int8_t)apps().sortedId(index),
                         apps().sorted(index).name);
        // 回桌面时按新频率重排
        apps().rebuildSorted(ctx());
        flow_ = CoverFlow(apps().sortedTable(), apps().sortedCount());
        // 缩放转场从被启动的图标位置放大(iOS 26 式打开)
        os().switchPage(page, TS_SLIDE,
                        CoverFlow::CENTER_X, CoverFlow::ICON_CENTER_Y);
    }

    static uint16_t today() { return (uint16_t)(time(nullptr) / 86400); }
    CoverFlow flow_;
    uint8_t lastIndex_ = 0;

    // 便捷访问
    AppRegistry& apps() { return os().apps(); }
    SystemContext& ctx() { return os().ctx(); }

    friend class AppRegistry;             // 工厂访问私有构造
};

} // namespace pola
