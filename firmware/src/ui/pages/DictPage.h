// ============================================================
// 文件: firmware/src/ui/pages/DictPage.h
// 用途: 词典(英→中) —— 数据源两级:
//   1. LittleFS /apps/Dict/words.txt(经 AppSync 下发, "word<TAB>释义"
//      每行一条, UTF-8, 顺序扫描前缀匹配)
//   2. 无包时回退内置常用词表(PROGMEM)
// 流程: 轮盘输入 → 前缀匹配前 5 条列表 → T+H 看完整释义(折行)。
// ============================================================
#pragma once
#include <LittleFS.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/StrSafe.h"
#include "core/Lang.h"
#include "ui/WheelInput.h"
#include "ui/Glyphs.h"

namespace pola {

class DictPage : public PolaPage {
public:
    const char* pageName() const override { return "Dict"; }
    static DictPage& instance() { static DictPage p; return p; }

    void onEnter() override {
        wheel_ = new (&wheelBuf_) WheelInput(
            tr("Word", "单词"),
            "abcdefghijklmnopqrstuvwxyz", 16, query_);
        search();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                strncpy(query_, wheel_->text(), sizeof(query_) - 1);
                query_[sizeof(query_) - 1] = 0;
                wheel_ = nullptr;
                sel_ = 0;
                search();
                return RESULT_REDRAW;
            }
            if (r == 'C') { wheel_ = nullptr; return RESULT_REDRAW; }
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) {
            if (mode_ == DETAIL) { mode_ = LIST; return RESULT_REDRAW; }
            return RESULT_POP;
        }
        if (mode_ == DETAIL) {
            if (ev == EV_NAV_NEXT) { ++detailTop_; clampDetail(); return RESULT_REDRAW; }
            if (ev == EV_NAV_PREVIOUS) { if (detailTop_) --detailTop_; return RESULT_REDRAW; }
            if (ev == EV_SELECT) { wheel_ = new (&wheelBuf_) WheelInput(
                    tr("Word", "单词"),
                    "abcdefghijklmnopqrstuvwxyz", 16, query_);
                return RESULT_REDRAW; }
            return RESULT_IGNORED;
        }
        if (ev == EV_NAV_NEXT) { sel_ = (sel_ + 1) % MAX_HIT; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { sel_ = (sel_ + MAX_HIT - 1) % MAX_HIT; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (hit_[sel_][0]) { showDetail(sel_); return RESULT_REDRAW; }
            wheel_ = new (&wheelBuf_) WheelInput(
                tr("Word", "单词"), "abcdefghijklmnopqrstuvwxyz", 16, query_);
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        if (mode_ == DETAIL) {
            char head[26];
            snprintf(head, sizeof(head), "%.18s", hitWord_);
            d.text(head, 0, 12);
            for (int i = 0; i < LINES; ++i)
                if (detail_[detailTop_ + i][0])
                    d.text(detail_[detailTop_ + i], 0, 26 + i * 12);
            glyph::keyHints(d, false, true);
            return;
        }
        char q[24];
        snprintf(q, sizeof(q), "%s: %s", tr("Word", "单词"), query_);
        d.text(q, 0, 12);
        bool any = false;
        for (int i = 0; i < MAX_HIT; ++i) {
            if (!hit_[i][0]) break;
            any = true;
            int y = 26 + i * 7;
            char line[26];
            if (hitMeaning_[i][0])
                snprintf(line, sizeof(line), "%c%.9s %.10s",
                         i == sel_ ? '>' : ' ', hit_[i], hitMeaning_[i]);
            else
                snprintf(line, sizeof(line), "%c%.21s",
                         i == sel_ ? '>' : ' ', hit_[i]);
            d.text(line, 0, y);
        }
        if (!any) d.text(tr("(no match)", "(无匹配)"), 0, 26);
        glyph::keyHints(d, true, true);
    }

private:
    DictPage() = default;
    friend class AppRegistry;

    static constexpr int MAX_HIT = 5;
    static constexpr int LINES = 3;
    static constexpr int MAX_DETAIL = 9;      // 释义折行上限
    static const char* PATH;

    enum Mode : uint8_t { LIST, DETAIL };
    Mode mode_ = LIST;

    char query_[17] = "";
    char hit_[MAX_HIT][18] = {};
    char hitMeaning_[MAX_HIT][30] = {};
    char hitWord_[18] = "";
    char detail_[MAX_DETAIL][26] = {};
    int detailLines_ = 0;
    int detailTop_ = 0;
    uint8_t sel_ = 0;
    bool fromFile_ = false;
    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t wheelBuf_[sizeof(WheelInput)];

    // 内置词表(回退): "word|释义\n"
    static const char BUILTIN[];

    void search() {
        memset(hit_, 0, sizeof(hit_));
        memset(hitMeaning_, 0, sizeof(hitMeaning_));
        if (!query_[0]) return;
        fromFile_ = false;
        int n = 0;
        // 1) AppSync 词库包
        if (LittleFS.exists(PATH)) {
            File f = LittleFS.open(PATH, "r");
            if (f) {
                char line[64];
                while (n < MAX_HIT && f.available()) {
                    int len = f.readBytesUntil('\n', line, sizeof(line) - 1);
                    line[len] = 0;
                    char* cr = strchr(line, '\r');
                    if (cr) *cr = 0;
                    if (!strncasecmp(line, query_, strlen(query_))) {
                        store(n, line);
                        ++n;
                    }
                }
                f.close();
                fromFile_ = n > 0;
            }
        }
        // 2) 内置词表
        if (!n) {
            const char* p = BUILTIN;
            char line[64];
            while (n < MAX_HIT && *p) {
                const char* nl = strchr(p, '\n');
                size_t len = nl ? (size_t)(nl - p) : strlen(p);
                if (len >= sizeof(line)) len = sizeof(line) - 1;
                memcpy(line, p, len);
                line[len] = 0;
                if (!strncasecmp(line, query_, strlen(query_))) {
                    store(n, line);
                    ++n;
                }
                p += len + (nl ? 1 : 0);
            }
        }
    }

    // "word\t释义" / "word|释义" → word + 释义
    void store(int slot, const char* line) {
        const char* sep = strchr(line, '\t');
        if (!sep) sep = strchr(line, '|');
        size_t wlen = sep ? (size_t)(sep - line) : strlen(line);
        if (wlen >= sizeof(hit_[0])) wlen = sizeof(hit_[0]) - 1;
        memcpy(hit_[slot], line, wlen);
        hit_[slot][wlen] = 0;
        if (sep) {
            snprintf(hitMeaning_[slot], sizeof(hitMeaning_[0]), "%.28s", sep + 1);
        }
    }

    void showDetail(int slot) {
        snprintf(hitWord_, sizeof(hitWord_), "%s", hit_[slot]);
        memset(detail_, 0, sizeof(detail_));
        // 释义按显示宽度折行(UTF-8 安全)
        const char* p = hitMeaning_[slot];
        Display& d = os().display();
        int line = 0, x = 0;
        while (*p && line < MAX_DETAIL) {
            uint8_t u8 = utf8Len(p);
            char tmp[5];
            memcpy(tmp, p, u8);
            tmp[u8] = 0;
            int w = d.textWidth(tmp);
            if (x + w > 126) { ++line; x = 0; if (line >= MAX_DETAIL) break; }
            strsafe::safeAppendN(detail_[line], sizeof(detail_[0]), tmp, u8);
            x += w;
            p += u8;
        }
        detailLines_ = line + 1;
        detailTop_ = 0;
        mode_ = DETAIL;
    }

    void clampDetail() {
        if (detailTop_ + LINES > detailLines_)
            detailTop_ = detailLines_ > LINES ? detailLines_ - LINES : 0;
    }

    static uint8_t utf8Len(const char* s) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x80) return 1;
        if ((c & 0xE0) == 0xC0) return 2;
        if ((c & 0xF0) == 0xE0) return 3;
        return 4;
    }
};

const char* DictPage::PATH = "/apps/Dict/words.txt";

// 内置回退词表(释义用字纳入字库子集)
const char DictPage::BUILTIN[] =
    "apple|苹果\nbook|书\ncloud|云\nclock|时钟\ncode|代码\n"
    "computer|计算机\nday|天,日\ndoor|门\nfire|火\nflower|花\n"
    "game|游戏\nhand|手\nhome|家\nkey|钥匙\nlight|光,灯\n"
    "line|线,行\nmoon|月亮\nmountain|山\nname|名字\nnight|夜\n"
    "paper|纸\nrain|雨\nriver|河\nroad|路\nschool|学校\n"
    "sea|海\nsky|天空\nstar|星\nsun|太阳\ntime|时间\n"
    "tree|树\nwater|水\nwind|风\nwindow|窗\nword|词,字\n"
    "work|工作\nworld|世界\nyear|年\n";

} // namespace pola
