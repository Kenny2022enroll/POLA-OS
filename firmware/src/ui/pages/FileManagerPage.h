// ============================================================
// 文件: firmware/src/ui/pages/FileManagerPage.h
// 用途: 文件管理器（对应 apps/filemanager.py，逻辑 1:1 移植）。
//   浏览/新建/重命名/分页预览/删除（进 /.trash，保留7天自动清）。
//   根目录隐藏系统路径；写入 .tmp+rename 原子化；改名/新建先查重。
// 内存: 目录列表静态数组（12 条），预览块静态缓冲（512B×4页）。
// ============================================================
#pragma once
#include <new>
#include <LittleFS.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/Dialog.h"

namespace pola {

static const char kFilesCharset[] = "abcdefghijklmnopqrstuvwxyz0123456789._-";
static const char kFilesTrash[] = "/.trash";

class FileManagerPage : public PolaPage {
public:
    const char* pageName() const override { return "Files"; }
    static FileManagerPage& instance() { static FileManagerPage p; return p; }

    void onEnter() override {
        cwd_ = "/";
        index_ = 0; offset_ = 0;
        mode_ = M_LIST;
        dialog_ = nullptr;
        menuIndex_ = 0;
        load();
        purgeTrash();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        switch (mode_) {
            case M_MENU: return menuEvent(ev);
            case M_INPUT: return inputEvent(ev);
            case M_PREVIEW: return previewEvent(ev);
            case M_CONFIRM: return confirmEvent(ev);
            case M_ERROR:
                if (ev == EV_SELECT || ev == EV_BACK) { closeDialog(); return RESULT_REDRAW; }
                return RESULT_IGNORED;
            default: return listEvent(ev);
        }
    }

    bool isApp() const override { return true; }
    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        switch (mode_) {
            case M_MENU: {
                const char* name = itemCount_ ? items_[index_].name : "(empty)";
                char line[20];
                snprintf(line, sizeof(line), "%.16s", name);
                d.text(line, 0, 12);
                static const char* MENU[MENU_COUNT] =
                    {"Open", "Rename", "Delete", "New File", "Back"};
                static const char* MENU_ZH[MENU_COUNT] =
                    {"打开", "重命名", "删除", "新建文件", "返回"};
                int top = menuIndex_ ? menuIndex_ - 1 : 0;   // 滚动窗口
                if (top > MENU_COUNT - 3) top = MENU_COUNT - 3;
                for (int i = top; i < top + 3 && i < MENU_COUNT; ++i) {
                    int y = 24 + (i - top) * 12;
                    bool sel = (i == menuIndex_);
                    glyph::rowBg(d, y, sel);
                    d.setDrawColor(sel ? 0 : 1);
                    switch (i) {   // 图标化菜单
                        case 0: glyph::eye(d, 3, y + 3); break;
                        case 1: glyph::pencil(d, 3, y); break;
                        case 2: glyph::trash(d, 3, y); break;
                        case 3: glyph::plus(d, 3, y); break;
                        default: break;
                    }
                    d.setDrawColor(1);
                    glyph::rowText(d, y, sel, tr(MENU[i], MENU_ZH[i]), 16);
                }
                glyph::keyHints(d, true, true);
                break;
            }
            case M_INPUT: {
                d.text(inputAction_ == ACT_NEW ? tr("New file", "新建文件")
                                     : tr("Rename", "重命名"), 0, 12);
                char line[20];
                const char* shown = buf_;
                uint8_t len = strlen(buf_);
                if (len > 14) shown = buf_ + len - 14;
                snprintf(line, sizeof(line), "[%s_]", shown);
                d.text(line, 0, 24);
                char wheel[16];
                int wl = 0;
                for (int k = -2; k <= 2; ++k) {
                    wheel[wl++] = wheelToken((wheelPos_ + k + WHEEL_LEN * 2) % WHEEL_LEN);
                    wheel[wl++] = ' ';
                }
                wheel[wl] = 0;
                d.text(wheel, 8, 38);
                d.text(tr("O/N move T+H pick P+Y del", "O/N移动 T+H选 P+Y删"), 0, 52);
                break;
            }
            case M_PREVIEW: {
                d.text(previewName_, 0, 12);
                renderPreviewChunk(d);
                char line[24];
                snprintf(line, sizeof(line), "%d/%d O/N page P+Y exit",
                         previewPage_ + 1, previewPages_);
                d.text(line, 0, 52);
                break;
            }
            default:
                if (dialog_) { dialog_->render(d); break; }
                renderHeader(d);
                for (int i = offset_; i < offset_ + VIS_ROWS && i < itemCount_; ++i) {
                    renderRow(d, i);
                }
                if (!itemCount_) glyph::keyHints(d, true, true);
                break;
        }
    }

private:
    FileManagerPage() = default;
    friend class AppRegistry;

    enum Mode : uint8_t { M_LIST, M_MENU, M_INPUT, M_PREVIEW, M_CONFIRM, M_ERROR };
    enum InputAction : uint8_t { ACT_NONE, ACT_NEW, ACT_RENAME };
    static constexpr int MENU_COUNT = 5;
    static constexpr int MAX_ITEMS = 12;
    static constexpr int VIS_ROWS = 2;
    static constexpr int NAME_LEN = 24;
    static constexpr int WHEEL_CHARS = 38;    // a-z 0-9 ._- = 38
    static constexpr int WHEEL_LEN = WHEEL_CHARS + 2;
    static constexpr int PREV_CHUNK = 512;

    struct Entry { char name[NAME_LEN]; bool isDir; uint32_t size; };

    Entry items_[MAX_ITEMS] = {};
    uint8_t itemCount_ = 0;
    uint8_t index_ = 0, offset_ = 0, menuIndex_ = 0;
    const char* cwd_ = "/";
    Mode mode_ = M_LIST;
    InputAction inputAction_ = ACT_NONE;
    char buf_[16] = {};
    uint8_t wheelPos_ = 0;
    char previewName_[NAME_LEN] = {};
    char previewData_[PREV_CHUNK * 4] = {};
    size_t previewLen_ = 0;
    uint16_t previewPage_ = 0, previewPages_ = 1;
    Dialog* dialog_ = nullptr;
    alignas(Dialog) uint8_t dialogSlot_[sizeof(Dialog)];

    // ---- 模型 ----
    static bool hiddenRoot(const char* n) {
        static const char* kHidden[] = {
            "apps", "core", "drivers", "plugins", "services",
            "third_party", "ui", "data", "assets", "tests",
            ".trash", ".git", "flash", "lib", "firmware",
        };
        for (auto h : kHidden) if (!strcmp(n, h)) return true;
        return false;
    }
    static bool hiddenFile(const char* n) {
        static const char* kHidden[] = {
            "main.py", "boot.py", "LICENSE", "README.md",
            ".gitignore", ".DS_Store", "main.cpp",
        };
        for (auto h : kHidden) if (!strcmp(n, h)) return true;
        return false;
    }
    bool visible(const char* n) const {
        if (strcmp(cwd_, "/") != 0) return true;
        return !hiddenRoot(n) && !hiddenFile(n);
    }

    String pathOf(const char* name) const {
        String p = cwd_;
        if (!p.endsWith("/")) p += "/";
        return p + name;
    }

    void load() {
        itemCount_ = 0;
        File dir = LittleFS.open(cwd_);
        String names[MAX_ITEMS];
        bool isDirs[MAX_ITEMS];
        uint8_t n = 0;
        if (dir && dir.isDirectory()) {
            File entry;
            while ((entry = dir.openNextFile()) && n < MAX_ITEMS) {
                String nm = entry.name();
                int slash = nm.lastIndexOf('/');
                if (slash >= 0) nm = nm.substring(slash + 1);
                if (visible(nm.c_str())) {
                    names[n] = nm;
                    isDirs[n] = entry.isDirectory();
                    n++;
                }
                entry.close();
            }
            dir.close();
        }
        // 排序: 目录优先，同类按名称（插入排序）
        for (uint8_t i = 1; i < n; ++i) {
            String kn = names[i]; bool kd = isDirs[i];
            int8_t j = i - 1;
            while (j >= 0 && (isDirs[j] != kd
                   ? (kd && !isDirs[j]) : (names[j] > kn))) {
                names[j + 1] = names[j]; isDirs[j + 1] = isDirs[j]; --j;
            }
            names[j + 1] = kn; isDirs[j + 1] = kd;
        }
        for (uint8_t i = 0; i < n; ++i) {
            size_t nl = utf8Safe(names[i].c_str(), NAME_LEN - 1);
            memcpy(items_[i].name, names[i].c_str(), nl);
            items_[i].name[nl] = 0;
            items_[i].isDir = isDirs[i];
            if (!isDirs[i]) {
                File f = LittleFS.open(pathOf(items_[i].name), "r");
                items_[i].size = f ? f.size() : 0;
                if (f) f.close();
            } else items_[i].size = 0;
        }
        itemCount_ = n;
        if (index_ >= itemCount_) index_ = itemCount_ ? itemCount_ - 1 : 0;
        syncOffset();
    }
    void syncOffset() {
        if (index_ < offset_) offset_ = index_;
        if (index_ >= offset_ + VIS_ROWS) offset_ = index_ - VIS_ROWS + 1;
    }
    bool goUp() {
        if (strcmp(cwd_, "/") == 0) return false;
        String p = cwd_;
        p.remove(p.lastIndexOf('/') == 0 ? 1 : p.lastIndexOf('/'));
        static char buf[32];
        strncpy(buf, p.c_str(), sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = 0;
        cwd_ = buf;
        index_ = 0; offset_ = 0;
        load();
        return true;
    }

    // ---- 回收站 ----
    void purgeTrash() {
        File dir = LittleFS.open(kFilesTrash);
        if (!dir) return;
        uint32_t now = millis() / 1000;
        File entry;
        while ((entry = dir.openNextFile())) {
            String nmS = entry.name();          // 2.x 返回 String
            int slash = nmS.lastIndexOf('/');
            if (slash >= 0) nmS = nmS.substring(slash + 1);
            const char* nm = nmS.c_str();
            const char* us = strchr(nm, '_');
            if (us && us != nm) {
                uint32_t ts = (uint32_t)atol(nm);
                if (now > ts && now - ts >= 7u * 24 * 3600)
                    LittleFS.remove(String(kFilesTrash) + "/" + nmS);
            }
            entry.close();
        }
        dir.close();
    }

    void fail(const char* msg) {
        mode_ = M_ERROR;
        static const char* opts[] = {tr("OK", "好的")};
        dialog_ = new (&dialogSlot_) Dialog(tr("Error", "错误"), msg, opts, 1);
    }
    void closeDialog() { mode_ = M_LIST; dialog_ = nullptr; }

    // ---- 事件 ----
    PageResult listEvent(char ev) {
        if (ev == EV_BACK) return goUp() ? RESULT_REDRAW : RESULT_POP;
        if (itemCount_) {
            if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % itemCount_; syncOffset(); return RESULT_REDRAW; }
            if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + itemCount_ - 1) % itemCount_; syncOffset(); return RESULT_REDRAW; }
        }
        if (ev == EV_SELECT) { menuIndex_ = 0; mode_ = M_MENU; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }
    PageResult menuEvent(char ev) {
        static const char* MENU[MENU_COUNT] =
            {"Open", "Rename", "Delete", "New File", "Back"};
        if (ev == EV_BACK) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { menuIndex_ = (menuIndex_ + 1) % MENU_COUNT; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { menuIndex_ = (menuIndex_ + MENU_COUNT - 1) % MENU_COUNT; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            const char* choice = MENU[menuIndex_];
            if (!strcmp(choice, "Back")) { closeDialog(); }
            else if (!strcmp(choice, "New File")) startInput(ACT_NEW, "");
            else if (!itemCount_) { fail("Empty dir"); }
            else {
                Entry& e = items_[index_];
                if (!strcmp(choice, "Open")) {
                    closeDialog();
                    if (e.isDir) {
                        static char sub[32];
                        strncpy(sub, pathOf(e.name).c_str(), sizeof(sub) - 1);
                        sub[sizeof(sub) - 1] = 0;
                        cwd_ = sub;
                        index_ = 0; offset_ = 0;
                        load();
                    } else openPreview(e.name);
                } else if (!strcmp(choice, "Rename")) {
                    if (e.isDir) fail("Dirs not allowed");
                    else startInput(ACT_RENAME, e.name);
                } else if (!strcmp(choice, "Delete")) {
                    if (e.isDir) fail("Dirs not allowed");
                    else {
                        mode_ = M_CONFIRM;
                        static const char* opts[] = {tr("No", "否"), tr("Yes", "是")};
                        dialog_ = new (&dialogSlot_)
                            Dialog(tr("Delete?", "删除?"), e.name, opts, 2);
                    }
                }
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }
    PageResult inputEvent(char ev) {
        if (ev == EV_BACK) { backspace(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { wheelPos_ = (wheelPos_ + 1) % WHEEL_LEN; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { wheelPos_ = (wheelPos_ + WHEEL_LEN - 1) % WHEEL_LEN; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            char tok = wheelToken(wheelPos_);
            if (tok == 'K') commitInput();
            else if (tok == '\b') backspace();
            else if (strlen(buf_) < 12) {
                size_t l = strlen(buf_);
                buf_[l] = tok; buf_[l + 1] = 0;
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }
    PageResult previewEvent(char ev) {
        if (ev == EV_BACK) { mode_ = M_LIST; previewLen_ = 0; return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT || ev == EV_SELECT) {
            previewPage_ = (previewPage_ + 1) % previewPages_; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) {
            previewPage_ = (previewPage_ + previewPages_ - 1) % previewPages_; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }
    PageResult confirmEvent(char ev) {
        if (!dialog_) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_BACK) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { dialog_->next(); return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { dialog_->previous(); return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (dialog_->selected() == 1) deleteSelected();
            else closeDialog();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    // ---- 动作 ----
    void startInput(InputAction action, const char* initial) {
        inputAction_ = action;
        strncpy(buf_, initial, sizeof(buf_) - 1);
        buf_[sizeof(buf_) - 1] = 0;
        wheelPos_ = 0;
        mode_ = M_INPUT;
    }
    void backspace() {
        size_t l = strlen(buf_);
        if (l) buf_[l - 1] = 0;
        else { mode_ = M_LIST; inputAction_ = ACT_NONE; }
    }
    void commitInput() {
        char name[16];
        strncpy(name, buf_, sizeof(name) - 1);
        name[sizeof(name) - 1] = 0;
        InputAction action = inputAction_;
        mode_ = M_LIST; inputAction_ = ACT_NONE; buf_[0] = 0;
        if (action == ACT_NEW) createFile(name);
        else if (action == ACT_RENAME) renameSelected(name);
    }
    bool atomicWrite(const char* path) {
        String tmp = String(path) + ".tmp";
        File f = LittleFS.open(tmp, "w");
        if (!f) return false;
        f.close();
        return LittleFS.rename(tmp, path);
    }
    void createFile(const char* name) {
        if (!name[0] || hiddenRoot(name) || hiddenFile(name)) { fail("Bad name"); return; }
        String path = pathOf(name);
        if (LittleFS.exists(path)) { fail("Already exists"); return; }
        if (!atomicWrite(path.c_str())) { fail("Write failed"); return; }
        os().notify(tr("Saved", "已创建"));
        load();
        selectName(name);
    }
    void renameSelected(const char* newName) {
        if (!newName[0]) { fail("Empty name"); return; }
        if (hiddenRoot(newName) || hiddenFile(newName)) { fail("Reserved name"); return; }
        char oldName[NAME_LEN];
        strncpy(oldName, items_[index_].name, NAME_LEN);
        if (!strcmp(oldName, newName)) { closeDialog(); return; }
        String dst = pathOf(newName);
        if (LittleFS.exists(dst)) { fail("Already exists"); return; }
        if (!LittleFS.rename(pathOf(oldName), dst)) { fail("Rename failed"); return; }
        os().notify(tr("Renamed", "已重命名"));
        load();
        selectName(newName);
    }
    void selectName(const char* name) {
        for (uint8_t i = 0; i < itemCount_; ++i)
            if (!strcmp(items_[i].name, name)) { index_ = i; syncOffset(); return; }
    }
    void deleteSelected() {
        Entry& e = items_[index_];
        if (e.isDir) { fail("Dirs not allowed"); return; }
        LittleFS.mkdir(kFilesTrash);
        String dst = String(kFilesTrash) + "/" + String(millis() / 1000) + "_" + e.name;
        if (!LittleFS.rename(pathOf(e.name), dst)) { fail("Delete failed"); return; }
        closeDialog();
        load();
    }
    void openPreview(const char* name) {
        File f = LittleFS.open(pathOf(name), "r");
        if (!f) { fail("Cannot open"); return; }
        previewLen_ = f.read((uint8_t*)previewData_, sizeof(previewData_) - 1);
        f.close();
        previewData_[previewLen_] = 0;
        strncpy(previewName_, name, NAME_LEN - 1);
        previewName_[NAME_LEN - 1] = 0;
        previewPage_ = 0;
        previewPages_ = (uint16_t)((previewLen_ + PREV_CHUNK - 1) / PREV_CHUNK);
        if (!previewPages_) previewPages_ = 1;
        mode_ = M_PREVIEW;
    }

    // ---- 绘制辅助 ----
    // UTF-8 安全截断: 保证不切多字节字符。返回截后字节数。
    static size_t utf8Safe(const char* s, size_t maxBytes) {
        if (!s || maxBytes == 0) return 0;
        size_t n = strlen(s);
        if (n <= maxBytes) return n;
        n = maxBytes;
        while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) --n;
        return n;
    }
    static char wheelToken(uint8_t i) {
        if (i < WHEEL_CHARS) return kFilesCharset[i];
        return i == WHEEL_CHARS ? '\b' : 'K';
    }
    static const char* fmtSize(uint32_t size) {
        static char buf[8];
        if (size >= 1048576) snprintf(buf, sizeof(buf), "%luM", (unsigned long)(size / 1048576));
        else if (size >= 1024) snprintf(buf, sizeof(buf), "%luK", (unsigned long)(size / 1024));
        else snprintf(buf, sizeof(buf), "%luB", (unsigned long)size);
        return buf;
    }
    void renderHeader(Display& d) {
        char line[32];
        size_t clen = strlen(cwd_);
        if (clen > 18) {
            size_t tail = utf8Safe(cwd_ + clen - 15, 15);
            snprintf(line, sizeof(line), "~%.*s", (int)tail, cwd_ + clen - 15);
        } else {
            snprintf(line, sizeof(line), "%s", cwd_);
        }
        d.text(line, 0, 12);
    }
    void renderRow(Display& d, int i) {
        // 图形化: 图标(文件夹/文档) + 名称，右对齐大小；反色选中
        const Entry& e = items_[i];
        int y = 24 + (i - offset_) * 12;
        bool sel = (i == index_);
        glyph::rowBg(d, y, sel);
        if (e.isDir) glyph::folder(d, 4, y + 2);
        else glyph::doc(d, 5, y + 1);
        char shown[24];
        size_t cut = utf8Safe(e.name, 11);
        snprintf(shown, sizeof(shown), "%.*s", (int)cut, e.name);
        glyph::rowText(d, y, sel, shown, 16);
        if (!e.isDir)
            glyph::rowValue(d, y, sel, fmtSize(e.size));
    }
    const char* footer() {
        if (!itemCount_) return tr("T+H new  P+Y up", "T+H新建 P+Y上级");
        const Entry& e = items_[index_];
        if (e.isDir) return tr("Dir  T+H menu", "目录 T+H菜单");
        static char buf[20];
        snprintf(buf, sizeof(buf), "%s%s %s", tr("Size ", "大小"), fmtSize(e.size),
                 tr("T+H menu", "T+H菜单"));
        return buf;
    }
    void renderPreviewChunk(Display& d) {
        // 每页 4 行 x 16 列文本预览（不可打印字符显示 '.'）
        int start = previewPage_ * PREV_CHUNK;
        const char* p = previewData_ + start;
        size_t remaining = previewLen_ - (size_t)start;
        if (remaining > PREV_CHUNK) remaining = PREV_CHUNK;
        char line[18];
        int lines = 0, col = 0, li = 0;
        for (size_t i = 0; i < remaining && lines < 3; ++i) {
            char c = p[i];
            if (c == '\n' || col >= 16) {
                line[li] = 0;
                d.text(line, 0, 24 + lines * 12);
                lines++; col = 0; li = 0;
                if (c == '\n') continue;
            }
            if (c == '\t') c = ' ';
            else if (c < 32 || c > 126) c = '.';
            line[li++] = c; col++;
        }
        if (li && lines < 3) { line[li] = 0; d.text(line, 0, 24 + lines * 12); }
    }
};




} // namespace pola