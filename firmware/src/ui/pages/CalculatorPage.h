// ============================================================
// 文件: firmware/src/ui/pages/CalculatorPage.h
// 用途: 链式计算器（对应 apps/calculator.py，1:1 移植）。
//   字符轮盘 18 键: 7 8 9 / 4 5 6 * 1 2 3 - 0 . = + C <-。
//   O/N 旋转，T+H 按键，P+Y 退出。除零进入错误态，C 清除。
// 数字格式化: 整数不带小数点（对应 _num 的 %g 语义）。
// ============================================================
#pragma once
#include <math.h>
#include "core/PolaPage.h"
#include "core/MiniParse.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

static const char kCalcTokens[] = {
    '7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-',
    '0', '.', '=', '+', 'C', '\b',
};

class CalculatorPage : public PolaPage {
public:
    const char* pageName() const override { return "Calc"; }
    static CalculatorPage& instance() { static CalculatorPage p; return p; }

    void onEnter() override {
        if (!everEntered_) { reset(); everEntered_ = true; }
        pos_ = 0;
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        switch (ev) {
            case EV_BACK: return RESULT_POP;
            case EV_NAV_NEXT: pos_ = (pos_ + 1) % TOKEN_COUNT; return RESULT_REDRAW;
            case EV_NAV_PREVIOUS: pos_ = (pos_ + TOKEN_COUNT - 1) % TOKEN_COUNT; return RESULT_REDRAW;
            case EV_SELECT: press(kCalcTokens[pos_]); return RESULT_REDRAW;
            default: return RESULT_IGNORED;
        }
    }

    bool isApp() const override { return true; }
    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        char line[20];
        if (error_) {
            d.text(tr("Div by zero C=clr", "除零错误 C=清零"), 0, 24);
            d.text(tr("Error", "错误"), 0, 36);
        } else {
            formatNum(acc_, line, sizeof(line));
            size_t len = strlen(line);
            if (op_) { line[len] = ' '; line[len + 1] = op_; line[len + 2] = 0; }
            d.text(line, 0, 24);
            d.text(cur_[0] ? cur_ : line, 0, 36);
        }
        // 轮盘: 5 格独立框，中心格反色（键盘隐喻）
        for (int k = -2; k <= 2; ++k) {
            int x = 34 + (k + 2) * 13;
            char tok = kCalcTokens[(pos_ + k + TOKEN_COUNT * 2) % TOKEN_COUNT];
            char ch[2] = {tok, 0};
            if (k == 0) {
                d.fillRect(x, 46, 13, 13, 1);
                d.setDrawColor(0);
                d.text(tok == '\b' ? "\u2190" : (tok == 'K' ? "OK" : ch), x + 4, 47);
                d.setDrawColor(1);
            } else {
                d.setDrawColor(1);
                d.text(ch, x + 4, 47);
                d.pixel(x, 58); d.pixel(x + 12, 58);   // 轨道点
            }
        }
        d.hline(34, 59, 61);
        glyph::keyHints(d, true, true);
    }

private:
    CalculatorPage() = default;
    friend class AppRegistry;

    static constexpr uint8_t TOKEN_COUNT = 18;
    static const char TOKENS[TOKEN_COUNT];
    static constexpr uint8_t MAX_ENTRY = 10;

    void reset() {
        acc_ = 0; cur_[0] = 0; op_ = 0;
        error_ = false; justEq_ = false;
    }

    void apply() {
        float b = cur_[0] ? (float)miniparse::parseDecimal(cur_) : 0;
        bool hasB = cur_[0] != 0;
        if (!op_) {
            if (hasB) { acc_ = b; cur_[0] = 0; }
            return;
        }
        float a = acc_;
        switch (op_) {
            case '+': acc_ = a + b; break;
            case '-': acc_ = a - b; break;
            case '*': acc_ = a * b; break;
            case '/':
                if (b == 0) { error_ = true; return; }
                acc_ = a / b; break;
        }
        op_ = 0;
        cur_[0] = 0;
    }

    void press(char tok) {
        if (tok == 'C') { reset(); return; }
        if (error_) return;
        if (tok == '\b') {                          // 退格（空缓冲安全）
            size_t l = strlen(cur_);
            if (l) cur_[l - 1] = 0;
            return;
        }
        if (tok == '=') { apply(); if (!error_) justEq_ = true; return; }
        if (tok == '+' || tok == '-' || tok == '*' || tok == '/') {
            if (cur_[0]) {
                apply();
                if (error_) return;
            } else if (op_ && !justEq_) {
                op_ = tok;    // 已有挂起运算符时改按运算符 = 换运算符
                return;
            }
            op_ = tok;
            justEq_ = false;
            return;
        }
        // 数字或小数点
        if (justEq_ && !cur_[0]) { acc_ = 0; justEq_ = false; }
        if (tok == '.' && strchr(cur_, '.')) return;
        size_t len = strlen(cur_);
        if (len < MAX_ENTRY) { cur_[len] = tok; cur_[len + 1] = 0; }
    }

    // 紧凑数字格式（对应 _num）: 整数不带小数点，浮点 %g 截 12 位
    static void formatNum(float v, char* buf, size_t len) {
        if (v == (float)(long long)v && v > -1e12f && v < 1e12f)
            snprintf(buf, len, "%lld", (long long)v);
        else
            snprintf(buf, len, "%g", v);
    }

    float acc_ = 0;
    char cur_[MAX_ENTRY + 1] = {};
    char op_ = 0;
    bool error_ = false;
    bool justEq_ = false;
    uint8_t pos_ = 0;
};


} // namespace pola