// ============================================================
// 文件: src/ui/pages/LicensePage.h
// 用途: 设备授权页 —— 设置→高级→授权 进入。
//   显示设备号与授权状态。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "core/Crypto.h"
#include "services/License.h"
#include "ui/Glyphs.h"

namespace pola {

class LicensePage : public PolaPage {
public:
    const char* pageName() const override { return "License"; }
    static LicensePage& instance() { static LicensePage p; return p; }

    void onEnter() override { markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        license::ensureLoaded(os().ctx().config);

        char id[13];
        crypto::deviceIdHex(id);
        char line[26];
        snprintf(line, sizeof(line), "ID %s", id);
        d.text(line, 0, 12);

        d.text(tr("Standard", "标准"), 0, 24);
        glyph::keyHints(d, true, true);
    }

private:
    LicensePage() = default;
    friend class AppRegistry;
};

} // namespace pola
