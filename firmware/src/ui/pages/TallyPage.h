// ============================================================
// 文件: firmware/src/ui/pages/TallyPage.h
// 用途: 计数器（新增应用）。T+H +1, N +1, O -1,
//   长按T+H 清零（确认语义统一）。大数字居中。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class TallyPage : public PolaPage {
public:
    const char* pageName() const override { return "Tally"; }
    static TallyPage& instance() { static TallyPage p; return p; }

    void onEnter() override { count_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) { ++count_; return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { ++count_; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { if (count_) --count_; return RESULT_REDRAW; }
        if (ev == EV_SELECT_HOLD) { count_ = 0; return RESULT_REDRAW; }  // 清零
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        d.text(tr("Tally", "计数器"), 0, 0);
        char buf[12];
        snprintf(buf, sizeof(buf), "%d", count_);
        int w = d.textWidth(buf);
        d.text(buf, 64 - w / 2, 24);
        if (count_ == 0)
            d.text(tr("T+H count", "T+H计数"), 30, 44);
        glyph::keyHints(d, true, true);
    }

private:
    TallyPage() = default;
    friend class AppRegistry;

    int count_ = 0;
};

} // namespace pola
