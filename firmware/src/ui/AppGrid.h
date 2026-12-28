// ============================================================
// 文件: firmware/src/ui/AppGrid.h
// 用途: 2x4 平铺图标网格（对应 ui/appgrid.py，1:1 移植）。
//   桌面按住 P+Y 时的快速选择器；超过 8 个应用横向分页，
//   选择跨页环绕，右下角圆点指示页码。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/Display.h"
#include "ui/Icons.h"
#include "core/AppRegistry.h"

namespace pola {

class AppGrid {
public:
    static constexpr uint8_t COLS = 4, ROWS = 2, PER_PAGE = COLS * ROWS;
    static constexpr int CELL_W = 32, CELL_H = 26;   // 条12 + 2×26 = 64
    static constexpr int GRID_TOP = theme::STRIP_H;

    explicit AppGrid(const AppInfo* items, uint8_t count)
        : items_(items), count_(count) {}

    uint8_t count() const { return count_; }
    uint8_t selected() const { return (index_ < count_) ? index_ : 0; }
    void setIndex(uint8_t i) { if (count_) index_ = i % count_; }
    void next() { if (count_) index_ = (index_ + 1) % count_; }
    void previous() { if (count_) index_ = (index_ + count_ - 1) % count_; }
    uint8_t page() const { return selected() / PER_PAGE; }
    // 甩尾入场动画: 每格错峰 30ms 自下浮入(进入 App 库时调用一次)
    void startStagger() { staggerT0_ = millis(); }
    uint8_t pageCount() const {
        return count_ ? (uint8_t)((count_ + PER_PAGE - 1) / PER_PAGE) : 1;
    }

    void render(Display& d) const {
        if (count_ == 0) return;
        uint8_t page = this->page();
        uint16_t base = page * PER_PAGE;
        for (uint8_t cell = 0; cell < PER_PAGE; ++cell) {
            uint16_t idx = base + cell;
            if (idx >= count_) break;
            int x = (cell % COLS) * CELL_W;
            int y = GRID_TOP + (cell / COLS) * CELL_H;
            const AppInfo& info = items_[idx];
            // 甩尾: 图标错峰 30ms、160ms 浮入, 越靠后延迟越大 → 甩尾感
            int dy = 0;
            if (staggerT0_) {
                uint32_t el = millis() - staggerT0_;
                uint32_t delayMs = (uint32_t)(cell % COLS
                                   + (cell / COLS) * COLS) * 30;
                uint32_t p = (el > delayMs)
                           ? ((el - delayMs) * 1024 / 160) : 0;
                if (p < 1024) dy = (10 * (int)(1024 - p)) >> 10;
                else if (cell == PER_PAGE - 1) staggerT0_ = 0;  // 收尾
            }
            d.drawXBM(x + (CELL_W - ICON_SIZE) / 2, y + 1 + dy,
                      ICON_SIZE, ICON_SIZE, iconXbm(info.icon));
            if (idx == index_) {
                // 1px 圆角(削角)选中框
                d.rect(x + 1, y, CELL_W - 2, CELL_H - 1);
                d.setDrawColor(0);
                d.pixel(x + 1, y);
                d.pixel(x + CELL_W - 2, y);
                d.pixel(x + 1, y + CELL_H - 1);
                d.pixel(x + CELL_W - 2, y + CELL_H - 1);
                d.setDrawColor(1);
                // 呼吸脉冲: 内圈第二重描边 0.9Hz 隐/现
                if ((millis() / 550) & 1) {
                    d.setDrawColor(0);
                    d.rect(x + 3, y + 2, CELL_W - 6, CELL_H - 3);
                    d.setDrawColor(1);
                }
            }
        }
        // 页码圆点（右下角）
        uint8_t pages = pageCount();
        if (pages > 1) {
            for (uint8_t p = 0; p < pages; ++p) {
                int px = 128 - 5 * (pages - p);
                if (p == page) d.fillRect(px, 62, 3, 2);
                else d.pixel(px + 1, 62);
            }
        }
    }

private:
    const AppInfo* items_;
    uint8_t count_;
    uint8_t index_ = 0;
    mutable uint32_t staggerT0_ = 0;   // 0=动画结束/未启用
};

} // namespace pola
