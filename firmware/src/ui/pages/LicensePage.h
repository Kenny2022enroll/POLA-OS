// ============================================================
// 文件: firmware/src/ui/pages/LicensePage.h
// 用途: 授权管理页(模式1 UI) —— 设置→高级→License 进入。
//   显示: 设备号(采购/授权时提供给发行方)、当前档位与授权状态。
//   T+H: 轮盘输入 23 字符授权码(Crockford Base32)离线激活。
// 版次分流(2026-10 重构, 见 docs/版本体系.md):
//   社区版: 无 Pro 功能可授权, 不显示激活入口, 仅展示设备号与档位;
//   Pro 零售版(-DPOLA_PRELICENSED=1): 出厂已授权, 同样无激活入口;
//   Pro 非预授权构建(开发/试用): 显示授权码激活轮盘。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "core/Crypto.h"
#include "services/License.h"
#include "ui/WheelInput.h"
#include "ui/Glyphs.h"

namespace pola {

class LicensePage : public PolaPage {
public:
    const char* pageName() const override { return "License"; }
    static LicensePage& instance() { static LicensePage p; return p; }

    void onEnter() override {
#if POLA_EDITION_PRO && !POLA_PRELICENSED
        wheel_ = nullptr;
#endif
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
#if POLA_EDITION_PRO && !POLA_PRELICENSED
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                char err[24] = "";
                bool ok = license::activate(os().ctx().config,
                                            wheel_->text(),
                                            err, sizeof(err));
                wheel_ = nullptr;
                os().notify(ok ? tr("Activated!", "激活成功") : err);
                return RESULT_REDRAW;
            }
            if (r == 'C') {
                wheel_ = nullptr;
                return RESULT_REDRAW;
            }
            return RESULT_REDRAW;
        }
        if (ev == EV_SELECT) {
            wheel_ = new (&wheelBuf_) WheelInput(
                tr("License code", "授权码"),
                license::CROCKFORD, 23);
            return RESULT_REDRAW;
        }
#else
        (void)ev;                       // 社区版/预授权 Pro: 无激活入口
#endif
        if (ev == EV_BACK) return RESULT_POP;
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
#if POLA_EDITION_PRO && !POLA_PRELICENSED
        if (wheel_) { wheel_->render(d); return; }
#endif
        license::ensureLoaded(os().ctx().config);

        char id[13];
        crypto::deviceIdHex(id);
        char line[26];
        snprintf(line, sizeof(line), "ID %s", id);
        d.text(line, 0, 12);

        static const char* TIERS[] = {"Community", "Pro"};
        static const char* TIERS_ZH[] = {"社区版", "Pro"};
        uint8_t t = license::tier();
        snprintf(line, sizeof(line), "%s",
                 tr(TIERS[t], TIERS_ZH[t]));
        d.text(line, 0, 24);

#if POLA_EDITION_PRO && !POLA_PRELICENSED
        if (license::expMonth() == 0)
            snprintf(line, sizeof(line), "%s", tr("Perpetual", "永久授权"));
        else
            snprintf(line, sizeof(line), "%s %u-%02u",
                     tr("Until", "有效期至"),
                     (unsigned)(2026 + license::expMonth() / 12),
                     (unsigned)(license::expMonth() % 12 + 1));
        d.text(line, 0, 36);
        if (license::expired())
            d.text(tr("EXPIRED", "已过期"), 0, 48);
#elif POLA_EDITION_PRO
        d.text(tr("Factory licensed", "出厂已授权"), 0, 36);
#else
        d.text(tr("Pro: separate edition", "Pro 为独立闭源版"), 0, 36);
#endif
        glyph::keyHints(d, true, true);
    }

private:
    LicensePage() = default;
    friend class AppRegistry;

#if POLA_EDITION_PRO && !POLA_PRELICENSED
    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t wheelBuf_[sizeof(WheelInput)];
#endif
};

} // namespace pola
