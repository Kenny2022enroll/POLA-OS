// ============================================================
// 文件: firmware/src/ui/PinyinInput.h
// 用途: 声母+韵母+声调 三阶拼音输入法 v3，带联想词自动续写。
//
// 输入流程: 声母(4×6 网格) → 韵母(筛选后列表) →
//           声调(5 选 1) → 候选字(4×2 网格) → 联想词(自动续)。
//
// 键位(统一手势语言):
//   O 滑动/N 滑动 = 导航(上/下或左/右)
//   B 键 = 确认当前选择(递进下一阶段)
//   A 键 = 回退(退格)
//   P+Y 长按 = 完毕(发送) / 取消
//
// 硬件策略: 数据全部 flash 只读, 候选扫描无堆分配。
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/Events.h"
#include "core/Lang.h"
#include "core/Shade.h"
#include "ui/PinyinData.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"

namespace pola {

class PinyinInput : public TextSheet {
public:
    static constexpr uint8_t MAX_LEN = 48;
    static constexpr uint8_t MAX_CAND = 16;
    static constexpr uint8_t MAX_LINK = 8;

    enum Stage : uint8_t {
        STAGE_INITIAL,   // 选声母
        STAGE_FINAL,     // 选韵母
        STAGE_TONE,       // 选声调
        STAGE_CHARS,      // 选候选字
        STAGE_LINK,       // 联想词
    };

    PinyinInput(const char* title, uint8_t maxlen, const char* initial = "")
        : maxlen_(maxlen > MAX_LEN ? MAX_LEN : maxlen) {
        (void)title;
        if (initial) {
            strncpy(out_, initial, maxlen_);
            out_[maxlen_] = 0;
            outLen_ = (uint8_t)strlen(out_);
        }
    }

    char onEvent(char ev) override {
        switch (stage_) {
        case STAGE_INITIAL:  return handleInitial(ev);
        case STAGE_FINAL:     return handleFinal(ev);
        case STAGE_TONE:      return handleTone(ev);
        case STAGE_CHARS:     return handleChars(ev);
        case STAGE_LINK:      return handleLink(ev);
        }
        return 0;
    }

    const char* text() const override { return out_; }
    void setText(const char* s) override {
        strncpy(out_, s, maxlen_);
        out_[maxlen_] = 0;
        outLen_ = (uint8_t)strlen(out_);
        resetInput();
    }
    uint8_t length() const override { return outLen_; }

    void render(Display& d) override {
        if (renderGuide(d)) return;

        renderStatusBar(d);

        switch (stage_) {
        case STAGE_INITIAL:  renderInitial(d); break;
        case STAGE_FINAL:     renderFinal(d);   break;
        case STAGE_TONE:      renderTone(d);    break;
        case STAGE_CHARS:     renderChars(d);   break;
        case STAGE_LINK:      renderLink(d);    break;
        }
    }

private:
    // ============ 状态 ============
    Stage stage_ = STAGE_INITIAL;
    uint8_t maxlen_;
    char out_[MAX_LEN + 1] = "";
    uint8_t outLen_ = 0;
    uint8_t sel_ = 0;          // 当前阶段选中索引
    uint8_t scroll_ = 0;       // 列表滚动偏移

    // 拼音状态
    uint8_t curInit_ = 0;      // 当前选中声母(0..23)
    uint8_t curFinal_ = 0;     // 当前选中韵母(0..36)
    uint8_t curTone_ = 0;      // 当前选中声调(0=轻声)
    bool tonePicked_ = false;  // 是否已选定声调(区分已选/未选)

    // 候选扫描结果缓存
    uint16_t cand_[MAX_CAND] = {};
    uint8_t nCand_ = 0;

    // 联想词缓存: 刚上屏字的序号 + 联想候选
    uint16_t lastCharIdx_ = 0xFFFF;
    uint8_t nLink_ = 0;

    // 韵母筛选: 当前声母可用的韵母列表(动态计算)
    uint8_t validFinals_[37];
    uint8_t validFinalN_ = 0;

    void resetInput() {
        stage_ = STAGE_INITIAL;
        sel_ = 0;
        scroll_ = 0;
        curInit_ = 0;
        curFinal_ = 0;
        curTone_ = 0;
        tonePicked_ = false;
        nCand_ = 0;
        nLink_ = 0;
        lastCharIdx_ = 0xFFFF;
    }

    // ============ 阶段1: 声母选择 ============
    char handleInitial(char ev) {
        if (ev == EV_BACK || ev == EV_PY_HOLD)
            return outLen_ ? 'D' : 'C';
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            sel_ = (sel_ + 1) % pinyin::INITIAL_N;
            return 0;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            sel_ = (sel_ + pinyin::INITIAL_N - 1) % pinyin::INITIAL_N;
            return 0;
        }
        if (ev == EV_KEY_B || ev == EV_SELECT) {
            curInit_ = sel_;
            enterFinal();
            return 0;
        }
        if (ev == EV_KEY_A) {
            if (outLen_ > 0) { backspaceChar(); return 0; }
            return 'C';
        }
        return 0;
    }

    void enterFinal() {
        stage_ = STAGE_FINAL;
        sel_ = 0;
        scroll_ = 0;
        buildValidFinals();
    }

    void buildValidFinals() {
        validFinalN_ = 0;
        for (uint8_t f = 0; f < pinyin::FINAL_N; ++f) {
            if (pinyin::finalValid(curInit_, f))
                validFinals_[validFinalN_++] = f;
        }
    }

    void renderInitial(Display& d) {
        d.text(tr("Initial", "\u58F0\u6BCD"), 2, 11);

        for (uint8_t r = 0; r < 4; ++r) {
            for (uint8_t c = 0; c < 6; ++c) {
                uint8_t idx = r * 6 + c;
                if (idx >= pinyin::INITIAL_N) break;
                int x = 3 + c * 21;
                int y = 22 + r * 9;
                bool sel = (idx == sel_);
                const char* label = pinyin::INITIALS[idx];
                if (label[0] == 0) label = "0";
                if (sel) {
                    d.fillRect(x - 1, y - 1, 20, 10, 1);
                    d.setDrawColor(0);
                    d.text(label, x + (20 - d.textWidth(label)) / 2, y);
                    d.setDrawColor(1);
                } else {
                    d.text(label, x + (20 - d.textWidth(label)) / 2, y);
                }
            }
        }

        d.text(tr("B:pick A:del PY:done", "B:\u9009 A:\u5220 PY:\u5B8C"), 2, 51);
    }

    // ============ 阶段2: 韵母选择 ============
    char handleFinal(char ev) {
        if (ev == EV_KEY_A || ev == EV_BACK) {
            stage_ = STAGE_INITIAL;
            sel_ = curInit_;
            return 0;
        }
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            if (sel_ + 1 < validFinalN_) sel_++;
            if (sel_ >= scroll_ + 4) scroll_ = sel_ - 3;
            return 0;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            if (sel_ > 0) sel_--;
            if (sel_ < scroll_) scroll_ = sel_;
            return 0;
        }
        if (ev == EV_KEY_B || ev == EV_SELECT) {
            curFinal_ = validFinals_[sel_];
            enterTone();
            return 0;
        }
        if (ev == EV_PY_HOLD) return outLen_ ? 'D' : 'C';
        return 0;
    }

    void enterTone() {
        stage_ = STAGE_TONE;
        sel_ = 0;
        tonePicked_ = false;
    }

    void renderFinal(Display& d) {
        const char* initLabel = pinyin::INITIALS[curInit_];
        if (initLabel[0] == 0) initLabel = "0";
        char hdr[16];
        snprintf(hdr, sizeof(hdr), "%s + ?", initLabel);
        d.text(hdr, 2, 11);

        for (uint8_t i = scroll_; i < validFinalN_ && i < scroll_ + 4; ++i) {
            int y = 22 + (i - scroll_) * 9;
            bool sel = (i == sel_);
            const char* fl = pinyin::FINALS[validFinals_[i]];
            if (sel) {
                d.fillRect(1, y - 1, 126, 10, 1);
                d.setDrawColor(0);
                d.text(fl, 8, y);
                d.setDrawColor(1);
            } else {
                d.text(fl, 8, y);
            }
        }
        d.text(tr("O/N:scroll B:pick A:back", "O/N:\u6EDA B:\u9009 A:\u8FD4"),
               2, 51);
    }

    // ============ 阶段3: 声调选择 ============
    static const char* toneLabels(uint8_t t) {
        static const char* const T[5] = {
            "1-", "2/", "3v", "4\\", "0."
        };
        return T[t < 5 ? t : 0];
    }

    char handleTone(char ev) {
        if (ev == EV_KEY_A || ev == EV_BACK) {
            stage_ = STAGE_FINAL;
            sel_ = 0;
            for (uint8_t i = 0; i < validFinalN_; ++i)
                if (validFinals_[i] == curFinal_) { sel_ = i; break; }
            return 0;
        }
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            if (sel_ < 4) sel_++;
            return 0;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            if (sel_ > 0) sel_--;
            return 0;
        }
        if (ev == EV_KEY_B || ev == EV_SELECT) {
            curTone_ = sel_;
            tonePicked_ = true;
            enterChars();
            return 0;
        }
        if (ev == EV_PY_HOLD) return outLen_ ? 'D' : 'C';
        return 0;
    }

    void enterChars() {
        stage_ = STAGE_CHARS;
        sel_ = 0;
        scroll_ = 0;
        scanCandidates();
    }

    void scanCandidates() {
        nCand_ = 0;
        // curTone_: 0=一声(1), 1=二声(2), 2=三声(3), 3=四声(4), 4=轻声(0)
        uint8_t tone = (curTone_ < 4) ? (curTone_ + 1) : 0;
        for (uint16_t i = 0; i < pinyin::CHAR_N && nCand_ < MAX_CAND; ++i) {
            if (pinyin::syllExact(pinyin::CHARS[i].syll, curInit_,
                                  curFinal_, tone)) {
                cand_[nCand_++] = i;
            }
        }
        if (nCand_ == 0) {
            for (uint16_t i = 0; i < pinyin::CHAR_N && nCand_ < MAX_CAND; ++i) {
                if (pinyin::syllNoTone(pinyin::CHARS[i].syll,
                                       curInit_, curFinal_)) {
                    cand_[nCand_++] = i;
                }
            }
        }
    }

    void renderTone(Display& d) {
        const char* initLabel = pinyin::INITIALS[curInit_];
        if (initLabel[0] == 0) initLabel = "0";
        const char* finalLabel = pinyin::FINALS[curFinal_];
        char hdr[24];
        snprintf(hdr, sizeof(hdr), "%s%s + ?", initLabel, finalLabel);
        d.text(hdr, 2, 11);

        for (uint8_t t = 0; t < 5; ++t) {
            int x = 6 + t * 24;
            int y = 30;
            bool sel = (t == sel_);
            if (sel) {
                d.fillRect(x - 2, y - 1, 22, 12, 1);
                d.setDrawColor(0);
                d.text(toneLabels(t), x, y);
                d.setDrawColor(1);
            } else {
                d.text(toneLabels(t), x, y);
            }
        }
        d.text(tr("B:confirm A:back", "B:\u786E\u8BA4 A:\u8FD4\u56DE"),
               2, 51);
    }

    // ============ 阶段4: 候选字 ============
    char handleChars(char ev) {
        if (ev == EV_KEY_A) {
            // 回退到声调选择
            stage_ = STAGE_TONE;
            sel_ = curTone_;
            return 0;
        }
        if (ev == EV_BACK) {
            stage_ = STAGE_TONE;
            sel_ = curTone_;
            return 0;
        }
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            if (nCand_ == 0) return 0;
            sel_ = (sel_ + 1) % (nCand_ + 1);
            if (sel_ >= scroll_ + 7) scroll_ = ((sel_ / 7) * 7);
            return 0;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            if (nCand_ == 0) return 0;
            sel_ = (sel_ + nCand_) % (nCand_ + 1);
            if (sel_ < scroll_) scroll_ = ((sel_ / 7) * 7);
            return 0;
        }
        if (ev == EV_KEY_B || ev == EV_SELECT) {
            if (nCand_ == 0) return 0;
            // "重输"格 (最后一个)
            if (sel_ == nCand_) {
                // 不清已输出内容, 重新开始拼音输入
                curInit_ = 0; curFinal_ = 0; curTone_ = 0;
                tonePicked_ = false;
                stage_ = STAGE_INITIAL;
                sel_ = 0;
                return 0;
            }
            commitChar(cand_[sel_]);
            return 0;
        }
        if (ev == EV_PY_HOLD) return outLen_ ? 'D' : 'C';
        return 0;
    }

    void commitChar(uint16_t charIdx) {
        const auto& pc = pinyin::CHARS[charIdx];
        if (outLen_ + 3 > maxlen_) return;
        out_[outLen_++] = pc.utf8[0];
        out_[outLen_++] = pc.utf8[1];
        out_[outLen_++] = pc.utf8[2];
        out_[outLen_] = 0;

        // 检查是否有联想词
        nLink_ = pc.linkN;
        lastCharIdx_ = charIdx;
        if (nLink_ > 0 && nLink_ <= MAX_LINK) {
            stage_ = STAGE_LINK;
            sel_ = 0;
        } else {
            // 无联想词, 重新输入
            resetInput();
        }
    }

    void renderChars(Display& d) {
        const char* initLabel = pinyin::INITIALS[curInit_];
        if (initLabel[0] == 0) initLabel = "0";
        const char* finalLabel = pinyin::FINALS[curFinal_];
        char pyBuf[20];
        uint8_t dispTone = (curTone_ < 4) ? (curTone_ + 1) : 0;
        snprintf(pyBuf, sizeof(pyBuf), "%s%s%d", initLabel, finalLabel,
                 dispTone);
        d.text(pyBuf, 2, 11);

        if (nCand_ == 0) {
            d.text(tr("No match, B:retry", "\u65E0\u5339\u914D B:\u91CD\u8F93"),
                   2, 30);
            return;
        }

        uint8_t start = (sel_ / 7) * 7;
        for (uint8_t cell = 0; cell < 8; ++cell) {
            int x = (cell % 4) * 32;
            int y = 22 + (cell / 4) * 13;
            bool isRetry = (cell == 7);
            uint16_t ci = isRetry ? 0xFFFF : (start + cell);
            bool active = isRetry || (ci < nCand_);
            bool sel = active && (isRetry ? (sel_ == nCand_)
                                         : (sel_ == ci));

            if (sel) {
                d.fillRect(x, y - 1, 32, 13, 1);
                if ((millis() / 550) & 1) {
                    d.setDrawColor(0);
                    d.rect(x + 2, y + 1, 28, 9);
                    d.setDrawColor(1);
                }
            }
            d.setDrawColor(sel ? 0 : 1);
            if (isRetry) {
                d.text(tr("Rety", "\u91CD\u8F93"), x + 4, y);
            } else if (ci < nCand_) {
                const auto& pc = pinyin::CHARS[cand_[ci]];
                char ch[4] = {(char)pc.utf8[0], (char)pc.utf8[1],
                              (char)pc.utf8[2], 0};
                d.text(ch, x + 10, y);
            }
            d.setDrawColor(1);
        }
        d.text(tr("B:pick A:tone", "B:\u9009 A:\u58F0\u8C03"), 2, 51);
    }

    // ============ 阶段5: 联想词 ============
    char handleLink(char ev) {
        if (ev == EV_KEY_A || ev == EV_BACK) {
            // 跳过联想, 重新输入
            resetInput();
            return 0;
        }
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            if (sel_ + 1 < nLink_ + 1) sel_++;  // +1 for "skip"
            return 0;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            if (sel_ > 0) sel_--;
            return 0;
        }
        if (ev == EV_KEY_B || ev == EV_SELECT) {
            // "跳过"格
            if (sel_ == nLink_) {
                resetInput();
                return 0;
            }
            // 选中联想字
            uint16_t linkIdx = pinyin::linkChar(lastCharIdx_, sel_);
            if (linkIdx != 0xFFFF) {
                commitLinkChar(linkIdx);
            }
            return 0;
        }
        if (ev == EV_PY_HOLD) return outLen_ ? 'D' : 'C';
        return 0;
    }

    void commitLinkChar(uint16_t charIdx) {
        const auto& pc = pinyin::CHARS[charIdx];
        if (outLen_ + 3 > maxlen_) {
            resetInput();
            return;
        }
        out_[outLen_++] = pc.utf8[0];
        out_[outLen_++] = pc.utf8[1];
        out_[outLen_++] = pc.utf8[2];
        out_[outLen_] = 0;

        // 链式联想: 再看这个字有没有联想词
        nLink_ = pc.linkN;
        lastCharIdx_ = charIdx;
        if (nLink_ > 0 && nLink_ <= MAX_LINK) {
            stage_ = STAGE_LINK;
            sel_ = 0;
        } else {
            resetInput();
        }
    }

    void renderLink(Display& d) {
        d.text(tr("Link words", "\u8054\u60F3\u8BCD"), 2, 11);

        for (uint8_t i = 0; i < nLink_ && i < 8; ++i) {
            int x = (i % 4) * 32;
            int y = 22 + (i / 4) * 13;
            bool sel = (i == sel_);
            uint16_t li = pinyin::linkChar(lastCharIdx_, i);
            if (li == 0xFFFF) continue;
            const auto& pc = pinyin::CHARS[li];
            if (sel) {
                d.fillRect(x, y - 1, 32, 13, 1);
                d.setDrawColor(0);
                char ch[4] = {(char)pc.utf8[0], (char)pc.utf8[1],
                              (char)pc.utf8[2], 0};
                d.text(ch, x + 10, y);
                d.setDrawColor(1);
            } else {
                char ch[4] = {(char)pc.utf8[0], (char)pc.utf8[1],
                              (char)pc.utf8[2], 0};
                d.text(ch, x + 10, y);
            }
        }
        {
            int x = (8 % 4) * 32;
            int y = 22 + (8 / 4) * 13;
            bool sel = (sel_ == nLink_);
            if (sel) {
                d.fillRect(x, y - 1, 32, 13, 1);
                d.setDrawColor(0);
                d.text(tr("Skip", "\u8DF3\u8FC7"), x + 6, y);
                d.setDrawColor(1);
            } else {
                d.text(tr("Skip", "\u8DF3\u8FC7"), x + 6, y);
            }
        }
        d.text(tr("B:pick A:skip", "B:\u9009 A:\u8DF3\u8FC7"), 2, 51);
    }

    // ============ 公共渲染 ============
    void renderStatusBar(Display& d) {
        // 待发送栏: 右对齐, 末尾 2 字反色
        if (outLen_) {
            uint8_t tail = outLen_;
            for (uint8_t k = 0; k < 2 && tail > 0; ++k) {
                tail--;
                while (tail > 0 && (out_[tail] & 0xC0) == 0x80) tail--;
            }
            char tailBuf[8];
            snprintf(tailBuf, sizeof(tailBuf), "%s", out_ + tail);
            int tw = d.textWidth(tailBuf);
            d.fillRect(126 - tw, 0, tw + 2, 13, 1);
            d.setDrawColor(0);
            d.text(tailBuf, 127 - tw, 1);
            d.setDrawColor(1);
        } else {
            d.text(tr("PY hold:done", "\u957F\u6309PY\u5B8C\u6210"), 2, 1);
        }
    }

    void backspaceChar() {
        if (outLen_ > 0) {
            outLen_--;
            while (outLen_ > 0 && (out_[outLen_] & 0xC0) == 0x80) outLen_--;
            out_[outLen_] = 0;
        }
        resetInput();
    }
};

}  // namespace pola