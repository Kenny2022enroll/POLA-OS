// ============================================================
// 文件: firmware/src/ui/pages/AboutPage.h
// 用途: 系统信息页（对应 apps/about.py，1:1 移植）。
//   四页: 版本 / 运行时 / 内存 / 会话。O/N 翻页，每秒刷新堆与运行时长。
// ============================================================
#pragma once
#include <esp_heap_caps.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "core/Crypto.h"
#include "ui/Glyphs.h"

namespace pola {

class AboutPage : public PolaPage {
public:
    const char* pageName() const override { return "About"; }
    static AboutPage& instance() { static AboutPage p; return p; }

    void onEnter() override {
        page_ = 0;
        bootMs_ = millis();        // 进页重置（Python 版 open() 同语义）
        tick_ = 0;
        refresh();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_SELECT_HOLD) {              // 长按T+H 恢复出厂
            if (!rstArm_) {
                rstArm_ = true;
                os().notify(tr("Press again!", "再按一次确认"));
                return RESULT_REDRAW;
            }
            os().ctx().config.factoryReset();
            os().notify(tr("Factory reset", "恢复出厂, 重启"));
            delay(800);
            esp_restart();
        }
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_NAV_NEXT || ev == EV_SELECT) {
            refresh();
            page_ = (page_ + 1) % PAGE_COUNT;
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS) {
            refresh();
            page_ = (page_ + PAGE_COUNT - 1) % PAGE_COUNT;
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        tick_ += dt;
        if (tick_ >= 1000) { tick_ = 0; refresh(); return true; }
        return false;
    }

    void render(Display& d) override {
        const Page& pg = pages_[page_];
        for (int i = 0; i < 3; ++i)
            if (pg.rows[i][0]) d.text(pg.rows[i], 4, 12 + i * 12);
        // 内存页(page 2): 底部画占用比例条
        if (page_ == 2) {
            d.rect(4, 48, 100, 4);
            uint32_t total = ESP.getHeapSize() / 100;
            if (total) {
                int used = 100 - (int)(ESP.getFreeHeap() / total);
                if (used > 98) used = 98;
                d.fillRect(5, 49, used, 2);
            }
        }
        char hint[20];
        snprintf(hint, sizeof(hint), "%d/%d %s", page_ + 1, PAGE_COUNT,
                 tr("O/N page holdTH=rst", "O/N翻页 长按TH恢复出厂"));
        d.text(hint, 0, 52);
    }

private:
    AboutPage() = default;
    friend class AppRegistry;

    static constexpr int PAGE_COUNT = 4;
    static constexpr int ROW_LEN = 22;
    struct Page { char rows[4][ROW_LEN]; };

    void refresh() {
        SystemContext& c = os().ctx();
        uint32_t freeK = ESP.getFreeHeap() / 1024;
        uint32_t totalK = ESP.getHeapSize() / 1024;
        uint32_t usedK = totalK - freeK;
        uint32_t up = (millis() - bootMs_) / 1000;

        memset(pages_, 0, sizeof(pages_));
        // 设备号(MD5)与 flash 占比查询较重 → 只算一次并缓存,
        // 翻页/每秒刷新不再重复计算(此前是"设置→关于"卡顿来源)
        static char devId[13] = "";
        if (!devId[0]) crypto::deviceIdHex(devId);
        static int32_t flashPct = -1;
        if (flashPct < 0)
            flashPct = (int32_t)(ESP.getSketchSize() * 100
                                 / ESP.getFreeSketchSpace());
        snprintf(pages_[0].rows[0], ROW_LEN, "POLA-OS");
        snprintf(pages_[0].rows[1], ROW_LEN, "Ver %s", cfg::VERSION);
        // 版次行: 社区版显示"社区版", Pro 显示"Pro"(构建宏注入,
        // 唯一事实来源 include/edition.h; 两版共用同一主版本号)
        snprintf(pages_[0].rows[2], ROW_LEN, "%s",
                 tr(POLA_EDITION_EN, POLA_EDITION_ZH));
        snprintf(pages_[0].rows[3], ROW_LEN, "ID %s", devId);

        snprintf(pages_[1].rows[0], ROW_LEN, "%s", tr("Runtime", "运行时"));
        snprintf(pages_[1].rows[1], ROW_LEN, "arduino-esp32");
        snprintf(pages_[1].rows[2], ROW_LEN, "Plat esp32");
        snprintf(pages_[1].rows[3], ROW_LEN, "CPU %dMHz",
                 (int)getCpuFrequencyMhz());

        snprintf(pages_[2].rows[0], ROW_LEN, "%s", tr("Memory", "内存"));
        snprintf(pages_[2].rows[1], ROW_LEN, "%s %luK", tr("Free", "空闲"),
                 (unsigned long)freeK);
        snprintf(pages_[2].rows[2], ROW_LEN, "%s %luK", tr("Used", "已用"),
                 (unsigned long)usedK);
        snprintf(pages_[2].rows[3], ROW_LEN, "Flash %ld%%", (long)flashPct);

        snprintf(pages_[3].rows[0], ROW_LEN, "%s", tr("Session", "会话"));
        // 预计剩余: 线性放电率 (开机至今 平均 %/h)
        uint32_t upH = (millis() / 3600000UL) + 1;
        static int bootPct = -1;
        if (bootPct < 0 && c.battery.available()) bootPct = c.battery.percent();
        if (bootPct > 0 && c.battery.available()) {
            int drop = bootPct - c.battery.percent();
            if (drop > 0) {
                uint32_t remH = (uint32_t)c.battery.percent() * upH / drop;
                snprintf(pages_[3].rows[3], ROW_LEN, "%s %luh",
                         tr("Left", "预计"), (unsigned long)remH);
            }
        }
        snprintf(pages_[3].rows[1], ROW_LEN, "%s %luh%02lum", tr("Up", "开机"),
                 (unsigned long)(up / 3600),
                 (unsigned long)((up % 3600) / 60));
        snprintf(pages_[3].rows[2], ROW_LEN, "%s %s", tr("Mode", "模式"),
                 c.safeMode ? tr("safe", "安全") : tr("normal", "正常"));
    }

    Page pages_[PAGE_COUNT] = {};
    uint8_t page_ = 0;
    uint32_t bootMs_ = 0;
    uint32_t tick_ = 0;
    bool rstArm_ = false;
};

} // namespace pola