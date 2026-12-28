// ============================================================
// 文件: firmware/src/ui/pages/NotificationsPage.h
// 用途: 通知历史页（查看更多历史通知）。
//   交互(统一 scheme): 滑动 滚动通知; 长按T+H 清空全部;
//   P+Y 返回控制中心。滚动支持长按 O/N 连发(游戏类豁免不适用本页,
//   连发由滑动代替)。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class NotificationsPage : public PolaPage {
public:
    const char* pageName() const override { return "Msgs"; }
    static NotificationsPage& instance() { static NotificationsPage p; return p; }

    void onEnter() override {
        index_ = 0;
        offset_ = 0;
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        uint8_t n = os().ctx().notify.count();
        if (ev == EV_SELECT) {
            os().ctx().notify.clear();     // T+H 清空
            index_ = offset_ = 0;
            return RESULT_REDRAW;
        }
        if (!n) return RESULT_IGNORED;
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % n; syncOffset(); return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + n - 1) % n; syncOffset(); return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        NotificationCenter& nf = os().ctx().notify;
        if (nf.count() == 0) {
            // 空态: 大铃铛（划掉风格）居中，替代文字
            glyph::bell(d, 60, 24);
            d.pixel(57, 22); d.pixel(58, 23); d.pixel(64, 31); d.pixel(65, 32);
        } else {
            for (int i = offset_; i < offset_ + VISIBLE && i < nf.count(); ++i) {
                int y = 13 + (i - offset_) * 13;   // 13/26/39, 不越界
                bool sel = (i == index_);
                glyph::rowBg(d, y, sel);
                glyph::bell(d, 4, y + 1);
                char shown[22];
                snprintf(shown, sizeof(shown), "%.18s", nf.at((uint8_t)i));
                glyph::rowText(d, y, sel, shown, 16);
            }
        }
        glyph::keyHints(d, true, true);
    }

private:
    NotificationsPage() = default;
    friend class ControlCenterPage;
    friend class AppRegistry;

    static constexpr int VISIBLE = 3;   // 3 行 + 提示，12px 字距不重叠

    void syncOffset() {
        if (index_ < offset_) offset_ = index_;
        if (index_ >= offset_ + VISIBLE) offset_ = index_ - VISIBLE + 1;
    }
    uint8_t index_ = 0, offset_ = 0;
};

} // namespace pola
