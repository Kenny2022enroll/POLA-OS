// ============================================================
// 文件: firmware/src/ui/StatusBar.h
// 用途: 内核持有的顶部状态条（对应 ui/status_bar.py）。
//   左:时钟(或安全模式横幅) 中:六指触摸高亮"PYTHON" 右:电池%。
// 优化: 全部变更检测走缓存比较（时间分钟级、触摸位图、电量值），
//   低电量 <10% 时 500ms 闪烁。布局按 wqy12 字体微调。
// 注意: states 是核0 输入任务的跨核快照，单字读取安全。
// ============================================================
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include "hal/Display.h"
#include "ui/Theme.h"
#include "config.h"
#include "core/Lang.h"
#include "pins_arduino.h"
#include "ui/Glyphs.h"
#if POLA_EDITION_PRO
#include "pro/ProBadge.h"   // 私有仓库: Pro 状态条徽标(闭源)
#endif

namespace pola {

class ClockService;
class BatteryService;
class InputManager;

class StatusBar {
public:
    static constexpr const char* PAD_LABELS = "PYTHON";
    static constexpr int KEYS_X = 44;      // 6 格 × 7px，wqy12 半角 6px + 1 间距
    static constexpr int CELL_W = 7;

    void bind(ClockService* clock, const BatteryService* battery,
              const InputManager* input, bool safeMode) {
        clock_ = clock; battery_ = battery; input_ = input;
        safeMode_ = safeMode;
    }
    void setThrottled(bool on) { throttled_ = on; }
    // 顶部 PYTHON 提示条字样跟随"提示"设置(自动/开/关): 关闭时不画
    // 字母, 但保留触摸反色块作为输入反馈
    void setKeyLabels(bool on) { keyLabelsWanted_ = on; }
    // 灵动岛: 后台计时/秒表等实时模块, 文本如 "T12:34"(空串=隐藏)。
    // 显示时替换 PYTHON 字样区域(触摸反馈块保留)
    void setIsland(const char* txt) {
        if (strncmp(txt, island_, sizeof(island_)) == 0) return;
        strncpy(island_, txt, sizeof(island_) - 1);
        island_[sizeof(island_) - 1] = 0;
        islandChanged_ = true;
    }

    // 第8项优化: 检查是否需要重绘(不改变内部状态)
    bool needsRedraw() const {
        // 如果缓存与当前值不同, 需要重绘
        const char* t = clock_ ? clock_->formatTime() : "POLA";
        if (strcmp(t, textCache_) != 0) return true;
        uint16_t st = input_ ? input_->states : 0;
        if (st != statesCache_) return true;
        uint8_t sp = input_ ? input_->selectHoldPct : 0;
        uint8_t bp = input_ ? input_->backHoldPct : 0;
        uint8_t op = input_ ? input_->onHoldPct : 0;
        if (sp != selPctCache_ || bp != backPctCache_ || op != onPctCache_) return true;
        int batt = batteryState();
        if (batt != battCache_) return true;
        if (keyLabelsWanted_ != keyLabels_) return true;
        if (island_[0]) return true;
        if (battCache_ >= 0 && battCache_ <= cfg::BATT_MIN_PERCENT_BLINK) return true;
        return false;
    }

    // 返回 true 表示状态条内容有变化（内核据此重绘）
    bool update(uint32_t deltaMs) {
        bool changed = false;
        const char* t = timeText();
        if (strcmp(t, textCache_) != 0) {
            strncpy(textCache_, t, sizeof(textCache_) - 1);
            changed = true;
        }
        uint16_t st = input_ ? input_->states : 0;
        if (st != statesCache_) { statesCache_ = st; changed = true; }
        // 长按进度变化 → 需要重绘触摸格填充
        uint8_t sp = input_ ? input_->selectHoldPct : 0;
        uint8_t bp = input_ ? input_->backHoldPct : 0;
        uint8_t op = input_ ? input_->onHoldPct : 0;
        if (sp != selPctCache_ || bp != backPctCache_ || op != onPctCache_) {
            selPctCache_ = sp; backPctCache_ = bp; onPctCache_ = op;
            changed = true;
        }
        int batt = batteryState();
        if (batt != battCache_) { battCache_ = batt; changed = true; }
        if (keyLabelsWanted_ != keyLabels_) { keyLabels_ = keyLabelsWanted_; changed = true; }
        if (islandChanged_) { islandChanged_ = false; changed = true; }
        // 低电量闪烁
        if (battCache_ >= 0 && battCache_ <= cfg::BATT_MIN_PERCENT_BLINK) {
            blinkMs_ += deltaMs;
            if (blinkMs_ >= 1000) blinkMs_ = 0;
            bool on = blinkMs_ < 500;
            if (on != blinkOn_) { blinkOn_ = on; changed = true; }
        } else if (!blinkOn_) {
            blinkOn_ = true; changed = true;
        }
        return changed;
    }

    void render(Display& d) {
        d.text(textCache_[0] ? textCache_ : timeText(), 0, 0);
#if POLA_EDITION_PRO
        probadge::draw(d);      // Pro 专属状态条徽标(闭源, 见 pro/ProBadge.h)
#endif
        rgbStatus();
        renderKeys(d);
        renderWifi(d);
        renderThermal(d);
        renderBattery(d);
    }

private:
    const char* timeText() const {
        if (safeMode_) return lang::tr("SAFE", "安全模式");
        return clock_ ? clock_->formatTime() : "POLA";
    }
    // -2=隐藏  -1=充电  0..100=电量
    int batteryState() const {
        if (!battery_ || !battery_->available()) return -2;
        if (battery_->charging()) return -1;
        return battery_->percent();
    }

    void renderKeys(Display& d) const {
        if (island_[0]) {                           // 灵动岛: 反色药丸模块
            // 紧凑药丸: 随文本自适应, 最宽不超过半屏(64px)
            int tw = d.textWidth(island_);
            int iw = tw + 8;
            if (iw > 64) iw = 64;
            int ix = KEYS_X - 2 + (6 * CELL_W + 4 - iw) / 2;
            d.fillRect(ix, 0, iw, theme::STRIP_H, 1);
            d.setDrawColor(0);
            d.text(island_, ix + (iw - tw) / 2, 0);
            d.setDrawColor(1);
            return;
        }
        int x = KEYS_X;
        for (int i = 0; i < 6; ++i) {
            char label[2] = {PAD_LABELS[i], 0};
            // 长按进行中: 触摸格底部渐进填充（T+H/P+Y/O+N 两格同步）
            uint8_t pct = (i == 2 || i == 3) ? selPctCache_
                         : (i == 0 || i == 1) ? backPctCache_
                         : (i == 4 || i == 5) ? onPctCache_ : 0;
            if (statesCache_ & (1u << i)) {
                d.fillRect(x, 0, CELL_W, theme::STRIP_H, 1);   // 白底
                if (keyLabels_) {
                    d.setDrawColor(0);                          // 黑字反色
                    d.text(label, x, 0);
                    d.setDrawColor(1);
                }
                if (pct && pct < 255) {
                    // 已按满时长未触发前的进度: 白底上挖黑色渐进条
                    int h = (int)pct * theme::STRIP_H / 255;
                    if (h > 0) d.fillRect(x, theme::STRIP_H - h, CELL_W, h, 0);
                }
            } else if (keyLabels_) {
                d.text(label, x, 0);
            }
            x += CELL_W;
        }
    }

    // 图形化状态指示（减少文字）:
    //   右上角: 电池图标（内部填充=电量，低电量闪烁）+ WiFi 弧线图标
    void renderBattery(Display& d) const {
        if (battCache_ == -2) return;               // 无电池电路 → 整槽隐藏
        if (battCache_ == -1) { renderBolt(d, 121, 0); return; }
        if (battCache_ <= cfg::BATT_MIN_PERCENT_BLINK && !blinkOn_) return;
        // 拓展板接入(电池在位): 图标 + 数字电量(数字在 WiFi 图标左侧)
        char b[5];
        snprintf(b, sizeof(b), "%d", battCache_);
        int w = d.textWidth(b);
        d.text(b, 103 - w, 0);
        glyph::battery(d, 117, 1, battCache_);
    }

    // 温控降频指示: 小温度计 (3x8), 常驻直到恢复全速
    void renderThermal(Display& d) const {
        if (!throttled_) return;
        d.vline(100, 1, 5);          // 管身
        d.pixel(100, 6); d.pixel(100, 7);  // 球泡
        d.pixel(99, 2); d.pixel(101, 2);   // 顶部刻度
    }

    // RGB 状态灯 (PIN_RGB 启用后): 低电量红 / 充电绿呼吸
    void rgbStatus() const {
#if PIN_RGB >= 0
        if (battCache_ >= 0 && battCache_ <= 10) {
            // 低电量: 红 + 状态条同步闪烁
            uint8_t r = blinkOn_ ? 255 : 0;
            for (int i = 0; i < 3; ++i) neopixelWrite(cfg::PIN_RGB, r, 0, 0);
        } else if (battCache_ == -1) {
            // 充电: 绿色呼吸 (3 颗)
            uint8_t g = (millis() / 4) & 0xFF;
            for (int i = 0; i < 3; ++i) neopixelWrite(cfg::PIN_RGB, 0, g, 0);
        } else {
            for (int i = 0; i < 3; ++i) neopixelWrite(cfg::PIN_RGB, 0, 0, 0);
        }
#endif
    }

    void renderWifi(Display& d) const {
        if (WiFi.status() != WL_CONNECTED) return;
        int32_t rssi = WiFi.RSSI();
        int s = rssi >= -60 ? 3 : rssi >= -75 ? 2 : 1;
        glyph::wifi(d, 104, 0, s);
    }

    // 闪电符号（移植 BOLT_ROWS 位图，6x8）
    static void renderBolt(Display& d, int x, int y) {
        static const char* rows[8] = {
            "...XX.", "..XX..", ".XX...", "XXXXXX",
            "..XX..", ".XX...", "XX....", "X.....",
        };
        for (int r = 0; r < 8; ++r)
            for (int c = 0; c < 6; ++c)
                if (rows[r][c] == 'X') d.pixel(x + c, y + r);
    }

    ClockService* clock_ = nullptr;    // 非const: ClockService 内部有分钟缓存
    const BatteryService* battery_ = nullptr;
    const InputManager* input_ = nullptr;
    bool safeMode_ = false;
    char textCache_[8] = "";
    uint16_t statesCache_ = 0;
    uint8_t selPctCache_ = 0, backPctCache_ = 0, onPctCache_ = 0;
    int battCache_ = -3;
    uint32_t blinkMs_ = 0;
    bool blinkOn_ = true;
    bool throttled_ = false;
    bool keyLabels_ = true, keyLabelsWanted_ = true;
    char island_[10] = "";
    bool islandChanged_ = false;
};

} // namespace pola