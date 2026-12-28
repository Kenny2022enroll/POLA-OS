// ============================================================
// 文件: firmware/src/ui/pages/BookPage.h
// 用途: 电子书 —— LittleFS /books/ 下的 UTF-8 .txt。
//   列表 → 阅读: UTF-8 按显示宽度折行(不拆多字节), 每页 4 行;
//   O/N 翻页, 阅读位置按书名存 NVS("bkpos_<书名>")断点续读。
//   超大文件流式 seek 读取, 不整本载入。
// ============================================================
#pragma once
#include <LittleFS.h>
#include <Preferences.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/StrSafe.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class BookPage : public PolaPage {
public:
    const char* pageName() const override { return "Book"; }
    static BookPage& instance() { static BookPage p; return p; }

    void onEnter() override {
        ensureBuiltin();     // 首次进入写入内置书(《被讨厌的勇气》精读笔记)
        scan();
        markDirty();
    }

    // ---- 内置书: 首次进入书架时落盘一次 ----
    // 内容为编写的阿德勒心理学要点笔记(非原文摘录), 全量字库可显示
    static const char BUILTIN_BOOK[] PROGMEM;
    static void ensureBuiltin() {
        // 旧版文件名超 NAME_LEN 被截断不可读 → 迁移删除
        if (LittleFS.exists("/books/被讨厌的勇气(笔记).txt"))
            LittleFS.remove("/books/被讨厌的勇气(笔记).txt");
        if (LittleFS.exists("/books/被讨厌的勇气.txt")) return;
        if (!LittleFS.exists("/books")) LittleFS.mkdir("/books");
        File f = LittleFS.open("/books/被讨厌的勇气.txt", "w");
        if (!f) return;
        const char* p = BUILTIN_BOOK;
        while (pgm_read_byte(p)) {
            char buf[64];
            size_t n = 0;
            while (n < sizeof(buf) - 1 && pgm_read_byte(p))
                buf[n++] = pgm_read_byte(p++);
            buf[n] = 0;
            f.print(buf);
        }
        f.close();
    }

    PageResult onKeyPressed(char ev) override {
        if (mode_ == LIST) {
            if (ev == EV_BACK) return RESULT_POP;
            uint8_t n = bookCount_ ? bookCount_ : 1;
            if (ev == EV_NAV_NEXT) { sel_ = (sel_ + 1) % n; return RESULT_REDRAW; }
            if (ev == EV_NAV_PREVIOUS) { sel_ = (sel_ + n - 1) % n; return RESULT_REDRAW; }
            if (ev == EV_SELECT && bookCount_) { open(sel_); return RESULT_REDRAW; }
            return RESULT_IGNORED;
        }
        // 阅读模式
        if (ev == EV_BACK) { close(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT || ev == EV_SELECT) {
            if (nextOff_ > 0 && nextOff_ < fileSize_) {
                prevOff_ = pageOff_;
                pageOff_ = nextOff_;
                paginate();
            }
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS) {
            if (pageOff_ > 0 && prevOff_ >= 0) {
                pageOff_ = prevOff_;
                computePrev();
                paginate();
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        if (mode_ == LIST) {
            if (!bookCount_) {
                d.text(tr("No books", "暂无书籍"), 0, 12);
                d.text(tr("Put .txt in /books", "把 .txt 放入 /books"), 0, 28);
                glyph::keyHints(d, false, true);
                return;
            }
            int start = (sel_ >= 3) ? sel_ - 3 : 0;
            for (uint8_t i = start; i < bookCount_ && i < start + 4; ++i) {
                int vi = i - start, y = 12 + vi * 13;
                bool s = (i == sel_);
                char line[26];
                snprintf(line, sizeof(line), "%c%.22s", s ? '>' : ' ', names_[i]);
                if (s) d.fillRect(0, y - 1, 128, 13, 1);
                d.setDrawColor(s ? 0 : 1);
                d.text(line, 0, y);
                d.setDrawColor(1);
            }
            glyph::keyHints(d, true, true);
            return;
        }
        // 阅读视图
        for (int i = 0; i < LINES; ++i)
            if (lines_[i][0]) d.text(lines_[i], 0, 12 + i * 13);
        char foot[24];
        snprintf(foot, sizeof(foot), "%lu%%",
                 (unsigned long)(fileSize_ ? pageOff_ * 100 / fileSize_ : 0));
        d.text(foot, 110, 62);
        glyph::keyHints(d, false, true);
    }

private:
    BookPage() = default;
    friend class AppRegistry;

    static constexpr uint8_t MAX_BOOKS = 10;
    // 40B: 中文书名可达 30+ 字节(如 "被讨厌的勇气(笔记).txt"),
    // 26B 截断后 open() 路径损坏 → 书打不开(此前"无法阅读"根因)
    static constexpr uint8_t NAME_LEN = 40;
    static constexpr int LINES = 4;
    static constexpr uint32_t CHUNK = 480;   // 单页素材读取量

    enum Mode : uint8_t { LIST, READ };
    Mode mode_ = LIST;

    // 书架
    uint8_t bookCount_ = 0;
    uint8_t sel_ = 0;
    char names_[MAX_BOOKS][NAME_LEN] = {};

    // 阅读
    char cur_[NAME_LEN] = "";
    File file_;
    uint32_t fileSize_ = 0;
    int32_t pageOff_ = 0, nextOff_ = -1, prevOff_ = -1;
    char lines_[LINES][52] = {};

    void scan() {
        mode_ = LIST;
        bookCount_ = 0;
        if (!LittleFS.exists("/books")) return;
        File dir = LittleFS.open("/books");
        if (!dir) return;
        for (File f = dir.openNextFile();
             f && bookCount_ < MAX_BOOKS; f = dir.openNextFile()) {
            const char* n = f.name();
            size_t len = strlen(n);
            if (len > 4 && strcasecmp(n + len - 4, ".txt") == 0) {
                strncpy(names_[bookCount_], n, NAME_LEN - 1);
                names_[bookCount_][NAME_LEN - 1] = 0;
                bookCount_++;
            }
        }
        dir.close();
    }

    // NVS 键限 15 字符: "bkpos_" + 书名前 9 字符
    void posKey(char* k, size_t cap) {
        snprintf(k, cap, "bkpos_%.9s", cur_);
    }

    void open(uint8_t i) {
        snprintf(cur_, sizeof(cur_), "%s", names_[i]);
        char path[NAME_LEN + 8];
        snprintf(path, sizeof(path), "/books/%s", cur_);
        if (file_) file_.close();
        file_ = LittleFS.open(path, "r");
        if (!file_) return;
        // 阅读期间切换全量 GB2312 字库: 子集字库(约 1100 字)会让书页
        // 大量留白 —— 书籍文本无法预先限定字符集。翻页折行测量同字体。
        d_u8g2().setFont(u8g2_font_wqy12_t_gb2312);
        fileSize_ = file_.size();
        char key[16];
        posKey(key, sizeof(key));
        Preferences p;
        p.begin("pola", true);
        pageOff_ = p.getUInt(key, 0);
        p.end();
        if (pageOff_ >= fileSize_) pageOff_ = 0;
        mode_ = READ;
        computePrev();
        paginate();
    }

    void close() {
        savePos();                    // 退出必存(节流窗口内的进度不丢)
        lastSaveMs_ = 0;
        if (file_) file_.close();
        d_u8g2().setFont(u8g2_font_wqy12_t_pola);   // 恢复子集主字体
        mode_ = LIST;
        scan();
    }

    static U8G2& d_u8g2() { return os().display().u8g2(); }

    void savePos() {
        char key[16];
        posKey(key, sizeof(key));
        Preferences p;
        p.begin("pola", false);
        p.putUInt(key, pageOff_);
        p.end();
    }
    // 节流: 阅读中 2 分钟才落一次盘, 退出时必存 —— NVS 擦写次数
    // 从"每翻页一次"降到每 2 分钟一次(约 200 倍削减)
    void savePosDebounced() {
        if (lastSaveMs_ && millis() - lastSaveMs_ < 120000) return;
        lastSaveMs_ = millis();
        savePos();
    }
    uint32_t lastSaveMs_ = 0;

    // UTF-8 字符长度
    static uint8_t utf8Len(const char* s) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x80) return 1;
        if ((c & 0xE0) == 0xC0) return 2;
        if ((c & 0xF0) == 0xE0) return 3;
        return 4;
    }

    // 从 off 折行填充一页; 返回下一页 offset(0=文末)
    uint32_t paginateFrom(uint32_t off) {
        for (int i = 0; i < LINES; ++i) lines_[i][0] = 0;
        if (!file_) return 0;
        file_.seek(off);
        static char buf[CHUNK + 8];
        int got = file_.read((uint8_t*)buf, CHUNK);
        if (got <= 0) return 0;
        buf[got] = 0;
        Display& d = os().display();
        int line = 0;
        uint32_t consumed = 0;
        int x = 0;                       // 当前行已占像素
        char* p = buf;
        while (*p && line < LINES) {
            uint8_t u8 = utf8Len(p);
            char tmp[8];
            memcpy(tmp, p, u8);
            tmp[u8] = 0;
            // 换行符
            if (tmp[0] == '\n') {
                ++line;
                x = 0;
                p += u8;
                consumed += u8;
                continue;
            }
            int w = d.textWidth(tmp);
            if (x + w > 128) {           // 折行
                ++line;
                x = 0;
                if (line >= LINES) break;
            }
            strsafe::safeAppendN(lines_[line], sizeof(lines_[0]), tmp, u8);
            x += w;
            p += u8;
            consumed += u8;
        }
        // 跳过行尾不完整 UTF-8 序列
        while (consumed > 0 && (buf[consumed] & 0xC0) == 0x80) --consumed;
        uint32_t next = off + consumed;
        if (next >= fileSize_) return 0;
        return next;
    }

    void paginate() {
        nextOff_ = paginateFrom(pageOff_);
        savePosDebounced();          // 硬件损耗: 翻页不落盘, 2 分钟节流
    }

    // 上一页起点: 从 max(0, off-CHUNK) 重新折页, 取 < off 的最大行起点
    void computePrev() {
        prevOff_ = -1;
        if (pageOff_ == 0) return;
        uint32_t from = pageOff_ > CHUNK ? pageOff_ - CHUNK : 0;
        // 逐行推进记录行起点, 直到覆盖 pageOff_
        if (!file_) return;
        file_.seek(from);
        static char buf[CHUNK + 8];
        int got = file_.read((uint8_t*)buf, CHUNK);
        if (got <= 0) { prevOff_ = from; return; }
        buf[got] = 0;
        uint32_t lineStart = from;
        bool seeNL = true;               // 文件首行起点
        for (int i = 0; i < got; ++i) {
            if (buf[i] == '\n' && from + i + 1 < pageOff_) {
                lineStart = from + i + 1;
                seeNL = true;
            }
        }
        prevOff_ = seeNL && lineStart < (uint32_t)pageOff_ ? (int32_t)lineStart
                                                           : (int32_t)from;
    }
};


// 《被讨厌的勇气》精读笔记 —— 编写的阿德勒心理学要点归纳
// (原创概述, 非原书文字; 全量 GB2312 字库显示)
const char BookPage::BUILTIN_BOOK[] PROGMEM =
"被讨厌的勇气·精读笔记\n"
"(阿德勒心理学要点·自撰概述)\n"
"\n"
"【一 目的论】\n"
"我们并非被过去决定, 而是为了当下的目的给过去赋予意义。\n"
"同样一段经历, 可以被讲述成创伤, 也可以被讲述成养分。\n"
"关键不在发生了什么, 而在你决定用它来做什么。\n"
"练习: 把一句「我因为……所以做不到」改写成「我是为了……而不去做」。\n"
"\n"
"【二 一切烦恼来自人际关系】\n"
"自卑感源于比较, 而比较只在人与人之间发生。\n"
"健全的自卑感是和「理想的自己」比, 而不是和别人比。\n"
"如果世界上只有你一个人, 烦恼会消失大半。\n"
"\n"
"【三 课题分离】\n"
"分清这是谁的课题: 后果最终由谁承担, 就是谁的课题。\n"
"别人如何评价你, 是别人的课题; 如何生活, 是你的课题。\n"
"不干涉别人的课题, 也不让别人闯入你的课题。\n"
"亲子、职场、亲密关系中的大部分冲突, 都是课题越界。\n"
"\n"
"【四 被讨厌的自由】\n"
"自由不是随心所欲, 而是不再寻求认可。\n"
"想被所有人喜欢, 就必须时刻看别人脸色, 那是不自由。\n"
"获得自由的代价, 就是被某些人讨厌。\n"
"勇气不是不害怕被讨厌, 而是明知会被讨厌仍然选择做自己。\n"
"\n"
"【五 共同体感觉】\n"
"幸福来自对共同体的贡献感, 而不是来自他人的表扬。\n"
"把对自己的执著, 转变成对他人的关心。\n"
"归属感不是被给予的, 是自己主动付出后挣来的。\n"
"\n"
"【六 活在当下】\n"
"人生不是一条通往山顶的线, 而是一连串的点。\n"
"不要把人生当作「在路上」的过程, 每一个当下都是完结。\n"
"认真但不沉重地跳舞般度过此刻, 这就是生活本身的意义。\n"
"\n"
"(笔记完 · 可对照原书阅读)\n";

} // namespace pola
