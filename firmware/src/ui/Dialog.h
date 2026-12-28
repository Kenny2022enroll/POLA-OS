// ============================================================
// 文件: firmware/src/ui/Dialog.h
// 用途: 通用确认/错误对话框（对应 ui/dialog.py，1:1 移植）。
//   标题 + 消息 + 选项按钮（默认 ["OK"] 或 ["No","Yes"]）。
//   O/N 切换选项，T+H 确认（selected() 返回索引，由页面执行动作）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/Display.h"
#include "core/Lang.h"

namespace pola {

class Dialog {
public:
    Dialog(const char* title, const char* message,
           const char* const* options, uint8_t optionCount)
        : title_(title), message_(message),
          options_(options), optionCount_(optionCount) {}

    void next() { index_ = (index_ + 1) % optionCount_; }
    void previous() { index_ = (index_ + optionCount_ - 1) % optionCount_; }
    uint8_t selected() const { return index_; }
    const char* selectedLabel() const { return options_[index_]; }

    void render(Display& d) const {
        d.rect(0, 14, 128, 48);                       // 对话框外框
        d.text(title_, 4, 16);
        // 长消息按实际字宽折行（最多 2 行, 溢出加省略号）
        const char* p = message_;
        for (uint8_t ln = 0; ln < 2 && *p; ++ln) {
            char buf[42];
            size_t best = 0, n = strlen(p);
            if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
            for (size_t k = 1; k <= n; ++k) {
                memcpy(buf, p, k);
                buf[k] = 0;
                if (d.textWidth(buf) >= 118) break;
                if (p[k - 1] == ' ' || p[k] == 0) best = k;
            }
            if (best == 0) best = n;                  // 无空格/单字超宽
            if (ln == 1 && p[best] != 0) {            // 第二行仍溢出 → 截断
                if (best > sizeof(buf) - 3) best = sizeof(buf) - 3;
                memcpy(buf, p, best);
                memcpy(buf + best, "..", 3);
                d.text(buf, 4, 26 + ln * 9);
                break;
            }
            memcpy(buf, p, best);
            buf[best] = 0;
            d.text(buf, 4, 26 + ln * 9);
            p += (p[best] == ' ') ? best + 1 : best;
        }
        char line[48];
        int wl = 0;
        for (uint8_t i = 0; i < optionCount_ && wl < 40; ++i) {
            line[wl++] = (i == index_) ? '>' : ' ';
            for (const char* p2 = options_[i]; *p2 && wl < 44; ++p2)
                line[wl++] = *p2;
            line[wl++] = ' ';
        }
        line[wl] = 0;
        d.text(line, 4, 45);
        d.text(tr("O/N select", "O/N 选择"), 4, 54);   // 操作提示
    }

private:
    const char* title_;
    const char* message_;
    const char* const* options_;
    uint8_t optionCount_;
    uint8_t index_ = 0;
};

} // namespace pola
