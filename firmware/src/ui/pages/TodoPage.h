// ============================================================
// 文件: firmware/src/ui/pages/TodoPage.h
// 用途: 待办清单 —— LittleFS /todo.txt, 每行 "[ ] 文本"/"[x] 文本"
//   (可直接用 Files 应用人工编辑)。O/N 选择, T+H 勾选/取消,
//   长按 T+H 删除, 末行"+ 添加"进入轮盘输入。
//   写入走 .tmp + os.rename 等价物(LittleFS.rename)原子落盘。
// ============================================================
#pragma once
#include <LittleFS.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/WheelInput.h"
#include "ui/PinyinInput.h"
#include "ui/Glyphs.h"
#include "core/Shade.h"

namespace pola {

class TodoPage : public PolaPage {
public:
    const char* pageName() const override { return "Todo"; }
    static TodoPage& instance() { static TodoPage p; return p; }

    void onEnter() override {
        index_ = 0;
        wheel_ = nullptr;
        load();
        markDirty();
    }

    void onExit() override { save(); }

    PageResult onKeyPressed(char ev) override {
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                if (count_ < MAX_N && wheel_->text()[0]) {
                    done_[count_] = false;
                    strncpy(items_[count_], wheel_->text(), ITEM_LEN - 1);
                    items_[count_][ITEM_LEN - 1] = 0;
                    ++count_;
                    save();
                    if (index_ + 1 < count_) ++index_;
                }
                wheel_ = nullptr;
                return RESULT_REDRAW;
            }
            if (r == 'C') { wheel_ = nullptr; return RESULT_REDRAW; }
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) return RESULT_POP;
        uint8_t n = count_ + 1;                 // + 末行"添加"
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % n; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + n - 1) % n; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (index_ == count_) {             // 添加
                wheel_ = new (&wheelBuf_) PinyinInput(
                    tr("New task", "新任务"), 24);
            } else {
                done_[index_] = !done_[index_];
                save();
            }
            return RESULT_REDRAW;
        }
        if (ev == EV_SELECT_HOLD && index_ < count_) {   // 长按删除
            for (uint8_t i = index_; i + 1 < count_; ++i) {
                done_[i] = done_[i + 1];
                strcpy(items_[i], items_[i + 1]);
            }
            --count_;
            if (index_ >= count_ && index_) --index_;
            save();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        // 滚动窗口 4 行; 每行: [√]/[ ] + 文本
        int start = (index_ >= 3) ? index_ - 3 : 0;
        uint8_t n = count_ + 1;
        for (uint8_t i = start; i < n && i < start + 4; ++i) {
            int vi = i - start;
            int y = 12 + vi * 13;
            bool sel = (i == index_);
            glyph::rowBg(d, y, sel);
            d.setDrawColor(sel ? 0 : 1);
            if (i == count_) {
                d.text(tr("+ Add", "+ 添加"), 3, y);
            } else {
                d.text(done_[i] ? "[x]" : "[ ]", 3, y);
                d.text(items_[i], 30, y);
            }
            d.setDrawColor(1);
        }
        // 边缘渐隐(光照层): 上/下还有内容时, 边缘行打孔变疏 —— "更多"暗示
        if (start > 0)
            for (int x = 0; x < 128; ++x)
                if (shade::dither(x, 12, shade::L_DITHER50)) {
                    d.setDrawColor(0); d.pixel(x, 12); d.setDrawColor(1);
                }
        if (start + 4 < n)
            for (int x = 0; x < 128; ++x)
                if (shade::dither(x, 63, shade::L_DITHER50)) {
                    d.setDrawColor(0); d.pixel(x, 63); d.setDrawColor(1);
                }
        glyph::keyHints(d, true, true);
    }

private:
    TodoPage() = default;
    friend class AppRegistry;

    static constexpr uint8_t MAX_N = 20;
    static constexpr uint8_t ITEM_LEN = 25;   // 24 字符 + \0
    static const char* PATH;

    void load() {
        count_ = 0;
        File f = LittleFS.open(PATH, "r");
        if (!f) return;
        char line[ITEM_LEN + 8];
        while (count_ < MAX_N && f.available()) {
            size_t n = f.readBytesUntil('\n', line, sizeof(line) - 1);
            line[n] = 0;
            char* cr = strchr(line, '\r');
            if (cr) *cr = 0;
            if (!line[0]) continue;
            bool done = (line[1] == 'x');
            const char* text = (line[0] == '[')
                ? ((line[3] == ' ') ? line + 4 : line + 3)
                : line;
            done_[count_] = done;
            strncpy(items_[count_], text, ITEM_LEN - 1);
            items_[count_][ITEM_LEN - 1] = 0;
            ++count_;
        }
        f.close();
    }

    void save() {
        File f = LittleFS.open("/todo.tmp", "w");
        if (!f) return;
        for (uint8_t i = 0; i < count_; ++i)
            f.printf("%s %s\n", done_[i] ? "[x]" : "[ ]", items_[i]);
        f.close();
        LittleFS.remove(PATH);
        LittleFS.rename("/todo.tmp", PATH);
    }

    uint8_t count_ = 0;
    uint8_t index_ = 0;
    bool done_[MAX_N] = {};
    char items_[MAX_N][ITEM_LEN] = {};
    TextSheet* wheel_ = nullptr;
    alignas(PinyinInput) uint8_t wheelBuf_[sizeof(PinyinInput)];
};

const char* TodoPage::PATH = "/todo.txt";

} // namespace pola
