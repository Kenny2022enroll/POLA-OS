// ============================================================
// 文件: firmware/src/ui/pages/NotepadPage.h
// 用途: 便签（对应 apps/notepad.py + 编辑功能扩展）。
//   菜单: New / Open / Edit / Delete（P+Y 关闭菜单）。
//   Edit: 读取所选便签正文进字符轮盘编辑器（最长 48 字符），
//         T+H OK 覆盖保存 —— 修复"输入的字符无法保存"问题
//         （旧版仅能查看，New 的正文写入路径同样已加固）。
// 布局(HIG): 状态条 0-12 / 内容 12-51 / 提示条 52-64，
//   列表 3 行可见防止与提示行重叠。
// ============================================================
#pragma once
#include <new>
#include <LittleFS.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/Dialog.h"
#include "ui/WheelInput.h"
#include "ui/PinyinInput.h"

namespace pola {

static const char kNotesDir[] = "/notes";
static const char kNotesTrash[] = "/.trash";

class NotepadPage : public PolaPage {
public:
    const char* pageName() const override { return "Notes"; }
    static NotepadPage& instance() { static NotepadPage p; return p; }

    void onEnter() override {
        mode_ = M_LIST;
        dialog_ = nullptr;
        pendingName_[0] = 0;
        viewText_[0] = 0;
        index_ = 0; offset_ = 0; menuIndex_ = 0;
        loadList();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        switch (mode_) {
            case M_NAME:
            case M_BODY: return wheelEvent(ev);
            case M_MENU: return menuEvent(ev);
            case M_VIEW: return viewEvent(ev);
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
            case M_NAME:
            case M_BODY:
                if (wheel_) wheel_->render(d);
                break;
            case M_MENU: {   // 4 行贴状态条排布（无标题，防重叠）
                static const char* EN[MENU_COUNT] =
                    {"New", "Open", "Edit", "Delete"};
                static const char* ZH[MENU_COUNT] =
                    {"新建", "打开", "编辑", "删除"};
                for (int i = 0; i < MENU_COUNT; ++i) {
                    int y = 12 + i * 12;
                    bool sel = (i == menuIndex_);
                    glyph::rowBg(d, y, sel);
                    d.setDrawColor(sel ? 0 : 1);
                    switch (i) {   // 图标化菜单
                        case 0: glyph::plus(d, 3, y); break;
                        case 1: glyph::eye(d, 3, y + 3); break;
                        case 2: glyph::pencil(d, 3, y); break;
                        case 3: glyph::trash(d, 3, y); break;
                        default: break;
                    }
                    d.setDrawColor(1);
                    glyph::rowText(d, y, sel, tr(EN[i], ZH[i]), 16);
                }
                break;
            }
            case M_VIEW: {
                d.text(viewName_, 0, 12);
                char line[22];
                // 分页查看: O/N 翻行窗口, 每页 3 行
                const char* p = viewText_;
                for (int ln = 0; ln < viewLine_ && *p; ++ln) {
                    while (*p && *p != '\n') ++p;
                    while (*p == '\n') ++p;
                }
                for (int i = 0; i < 3 && *p; ++i) {   // 3 行防重叠
                    int cut = 0;
                    while (p[cut] && p[cut] != '\n' && cut < 20) ++cut;
                    snprintf(line, sizeof(line), "%.*s", cut, p);
                    d.text(line, 0, 24 + i * 12);
                    p += cut;
                    while (*p == '\n') ++p;
                }
                d.text(tr("O/N page any-key back", "O/N翻页 任意键返回"), 0, 52);
                break;
            }
            default:
                if (dialog_) { dialog_->render(d); break; }
                if (itemCount_ == 0) {
                    d.text(tr("(empty, T+H New)", "(空 T+H新建)"), 0, 26);
                } else {
                    for (int i = offset_; i < offset_ + VISIBLE && i < itemCount_; ++i) {
                        int y = 13 + (i - offset_) * 13;
                        bool sel = (i == index_);
                        glyph::rowBg(d, y, sel);
                        glyph::doc(d, 5, y + 1);
                        char shown[20];
                        snprintf(shown, sizeof(shown), "%.16s", items_[i]);
                        glyph::rowText(d, y, sel, shown, 16);
                    }
                }
                d.text(tr("T+H menu P+Y back", "T+H菜单 P+Y返回"), 0, 52);
                break;
        }
    }

private:
    NotepadPage() = default;
    friend class AppRegistry;

    enum Mode : uint8_t { M_LIST, M_MENU, M_NAME, M_BODY, M_VIEW, M_EDIT,
                          M_CONFIRM, M_ERROR };
    static constexpr int MENU_COUNT = 4;
    static constexpr int MAX_ITEMS = 12;
    static constexpr int VISIBLE = 3;
    static constexpr int NAME_LEN = 24;
    static constexpr int BODY_LEN = 48;

    // ---- 文件系统辅助 ----
    static void ensureDir(const char* path) {
        if (!LittleFS.exists(path)) LittleFS.mkdir(path);
    }
    static bool atomicWrite(const char* path, const char* data) {
        String tmp = String(path) + ".tmp";
        File f = LittleFS.open(tmp, "w");
        if (!f) return false;
        f.print(data);
        f.close();
        return LittleFS.rename(tmp, path);
    }

    void loadList() {
        ensureDir(kNotesDir);
        itemCount_ = 0;
        File dir = LittleFS.open(kNotesDir);
        String names[MAX_ITEMS];
        uint8_t n = 0;
        File entry;
        while ((entry = dir.openNextFile())) {
            if (!entry.isDirectory() && n < MAX_ITEMS) {
                String nm = entry.name();
                int slash = nm.lastIndexOf('/');
                if (slash >= 0) nm = nm.substring(slash + 1);
                names[n++] = nm;
            }
            entry.close();
        }
        dir.close();
        for (uint8_t i = 1; i < n; ++i) {          // 插入排序（字典序）
            String key = names[i];
            int8_t j = i - 1;
            while (j >= 0 && names[j] > key) { names[j + 1] = names[j]; --j; }
            names[j + 1] = key;
        }
        for (uint8_t i = 0; i < n; ++i) {
            strncpy(items_[i], names[i].c_str(), NAME_LEN - 1);
            items_[i][NAME_LEN - 1] = 0;    // 文件名可能≥NAME_LEN, 必须自补终结符
        }
        itemCount_ = n;
        if (index_ >= itemCount_) index_ = itemCount_ ? itemCount_ - 1 : 0;
        syncOffset();
    }

    void syncOffset() {
        if (index_ < offset_) offset_ = index_;
        if (index_ >= offset_ + VISIBLE) offset_ = index_ - VISIBLE + 1;
    }
    void fail(const char* msg) {
        mode_ = M_ERROR;
        static const char* opts[] = {tr("OK", "好的")};
        dialog_ = new (&dialogSlot_) Dialog(tr("Error", "错误"), msg, opts, 1);
    }
    void closeDialog() { mode_ = M_LIST; dialog_ = nullptr; }

    // ---- 分页编辑块搬移 ----
    void saveChunk() {                  // 当前轮盘内容写回全文缓冲
        size_t off = (size_t)editPage_ * BODY_LEN;
        size_t cl = strlen(wheel_->text());
        size_t rest = (editLen_ > off + BODY_LEN)
                      ? editLen_ - (off + BODY_LEN) : 0;
        memmove(editBuf_ + off + cl, editBuf_ + off + BODY_LEN, rest);
        memcpy(editBuf_ + off, wheel_->text(), cl);
        editLen_ = (uint16_t)(off + cl + rest);
        editBuf_[editLen_] = 0;
    }
    void loadChunk() {
        size_t off = (size_t)editPage_ * BODY_LEN;
        size_t avail = (editLen_ > off) ? editLen_ - off : 0;
        size_t cl = avail > BODY_LEN ? BODY_LEN : avail;
        char chunk[BODY_LEN + 1];
        memcpy(chunk, editBuf_ + off, cl);
        chunk[cl] = 0;
        if (wheel_) wheel_->setText(chunk);
    }

    // 读便签正文（编辑/查看共用）
    bool readNote(const char* name, char* out, size_t cap) {
        char path[NAME_LEN + 8];
        snprintf(path, sizeof(path), "%s/%s", kNotesDir, name);
        File f = LittleFS.open(path, "r");
        if (!f) return false;
        size_t n = f.read((uint8_t*)out, cap - 1);
        out[n] = 0;
        f.close();
        return true;
    }

    // 创建(空名检测)或覆盖保存（编辑走这里 —— 保存路径统一加固）
    void saveNote(const char* name, const char* body) {
        if (!name[0]) { fail(tr("Empty name", "名称为空")); return; }
        char fname[NAME_LEN];
        snprintf(fname, sizeof(fname), "%s%s", name,
                 strstr(name, ".txt") ? "" : ".txt");
        char path[NAME_LEN + 8];
        snprintf(path, sizeof(path), "%s/%s", kNotesDir, fname);
        if (!atomicWrite(path, body)) { fail(tr("Write failed", "写入失败")); return; }
        os().notify(tr("Saved", "已保存"));     // 保存成功可见反馈
        loadList();
        for (uint8_t i = 0; i < itemCount_; ++i)
            if (strcmp(items_[i], fname) == 0) { index_ = i; syncOffset(); break; }
    }

    void openNote(const char* name) {
        if (!readNote(name, viewText_, sizeof(viewText_))) {
            fail(tr("Cannot open", "无法打开"));
            return;
        }
        strncpy(viewName_, name, sizeof(viewName_) - 1);
        viewName_[sizeof(viewName_) - 1] = 0;
        mode_ = M_VIEW;
    }

    void deleteNote(const char* name) {
        ensureDir(kNotesTrash);
        char dst[NAME_LEN + 16];
        snprintf(dst, sizeof(dst), "%s/%lu_%s", kNotesTrash,
                 (unsigned long)(millis() / 1000), name);
        char path[NAME_LEN + 8];
        snprintf(path, sizeof(path), "%s/%s", kNotesDir, name);
        if (!LittleFS.rename(path, dst)) { fail(tr("Delete failed", "删除失败")); return; }
        closeDialog();
        loadList();
    }

    // ---- 事件 ----
    PageResult listEvent(char ev) {
        if (ev == EV_BACK) return RESULT_POP;
        if (itemCount_) {
            if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % itemCount_; syncOffset(); return RESULT_REDRAW; }
            if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + itemCount_ - 1) % itemCount_; syncOffset(); return RESULT_REDRAW; }
        }
        if (ev == EV_SELECT) { menuIndex_ = 0; mode_ = M_MENU; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }
    PageResult menuEvent(char ev) {
        static const char* EN[MENU_COUNT] = {"New", "Open", "Edit", "Delete"};
        if (ev == EV_BACK) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { menuIndex_ = (menuIndex_ + 1) % MENU_COUNT; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { menuIndex_ = (menuIndex_ + MENU_COUNT - 1) % MENU_COUNT; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            const char* choice = EN[menuIndex_];
            if (!strcmp(choice, "New")) {
                wheel_ = new (&nameWheel_) WheelInput(tr("Note name", "便签名"),
                    "abcdefghijklmnopqrstuvwxyz0123456789_-", 10, "");
                mode_ = M_NAME;
            } else if (itemCount_ == 0) {
                fail(tr("No notes", "没有便签"));
            } else if (!strcmp(choice, "Open")) {
                openNote(items_[index_]);
            } else if (!strcmp(choice, "Edit")) {
                // 分页编辑器: 全文载入 editBuf_, 轮盘按 48 字符/页编辑,
                // 相邻指滑动切换页, OK 写回整个文件
                if (!readNote(items_[index_], editBuf_, sizeof(editBuf_)))
                    editBuf_[0] = 0;
                editLen_ = strlen(editBuf_);
                editPage_ = 0;
                strncpy(editTarget_, items_[index_], NAME_LEN - 1);
                editTarget_[NAME_LEN - 1] = 0;
                wheel_ = new (&bodyWheel_) PinyinInput(tr("Edit body", "编辑正文"),
                    BODY_LEN, "");
                loadChunk();
                mode_ = M_EDIT;
            } else if (!strcmp(choice, "Delete")) {
                mode_ = M_CONFIRM;
                static const char* opts[] = {tr("No", "否"), tr("Yes", "是")};
                dialog_ = new (&dialogSlot_)
                    Dialog(tr("Delete?", "删除?"), items_[index_], opts, 2);
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }
    PageResult wheelEvent(char ev) {
        if (!wheel_) { mode_ = M_LIST; return RESULT_REDRAW; }
        // 分页编辑: 相邻指滑动切换 48 字符编辑页
        if (mode_ == M_EDIT && (ev == EV_SLIDE_NEXT || ev == EV_SLIDE_PREVIOUS)) {
            saveChunk();
            uint8_t pages = (uint8_t)((editLen_ + BODY_LEN - 1) / BODY_LEN);
            if (pages == 0) pages = 1;
            editPage_ = (uint8_t)((editPage_ + (ev == EV_SLIDE_NEXT ? 1 : pages - 1))
                                  % pages);
            loadChunk();
            char pg[12];
            snprintf(pg, sizeof(pg), "%s %u/%u", tr("Page", "页"),
                     (unsigned)(editPage_ + 1), (unsigned)pages);
            os().notify(pg);
            return RESULT_REDRAW;
        }
        char r = wheel_->handleEvent(ev);
        if (r == 0) return RESULT_REDRAW;
        if (mode_ == M_NAME) {
            if (r == 'D') {
                strncpy(pendingName_, wheel_->text(), NAME_LEN);
                wheel_ = new (&bodyWheel_) PinyinInput(tr("Note body", "正文"),
                    BODY_LEN, "");
                mode_ = M_BODY;
            } else {                       // cancel
                wheel_ = nullptr;
                mode_ = M_LIST;
            }
            return RESULT_REDRAW;
        }
        // M_BODY(新建) / M_EDIT(编辑): 统一走覆盖保存
        char body[BODY_LEN + 1];
        strncpy(body, wheel_->text(), BODY_LEN);
        body[BODY_LEN] = 0;
        wheel_ = nullptr;
        if (mode_ == M_EDIT) {
            // OK: 当前页存回全文再整体写盘
            saveChunk();
            char name[NAME_LEN];
            strncpy(name, editTarget_, NAME_LEN);
            mode_ = M_LIST;
            saveNote(name, editBuf_);
        } else {
            char name[NAME_LEN];
            strncpy(name, pendingName_, NAME_LEN);
            pendingName_[0] = 0;
            mode_ = M_LIST;
            if (r == 'D') saveNote(name, body);
        }
        return RESULT_REDRAW;
    }
    PageResult viewEvent(char ev) {
        if (ev == EV_SELECT_RELEASE || ev == EV_PY_RELEASE) return RESULT_IGNORED;
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            viewLine_++;
            if (!lineAt(viewLine_)) viewLine_ = 0;   // 越尾回卷
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            if (viewLine_) viewLine_--;
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) {
            mode_ = M_LIST;
            viewText_[0] = 0;
            viewLine_ = 0;
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }
    // 第 n 行行首（无该行返回 nullptr）
    static const char* lineAt(const char* p, int n) {
        for (int i = 0; i < n && *p; ++i) {
            while (*p && *p != '\n') ++p;
            while (*p == '\n') ++p;
        }
        return *p ? p : nullptr;
    }
    const char* lineAt(int n) const { return lineAt(viewText_, n); }
    PageResult confirmEvent(char ev) {
        if (!dialog_) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_BACK) { closeDialog(); return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { dialog_->next(); return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { dialog_->previous(); return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (dialog_->selected() == 1) deleteNote(items_[index_]);
            else closeDialog();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    Mode mode_ = M_LIST;
    char items_[MAX_ITEMS][NAME_LEN] = {};
    uint8_t itemCount_ = 0;
    uint8_t index_ = 0, offset_ = 0, menuIndex_ = 0;
    char pendingName_[NAME_LEN] = {};
    char editTarget_[NAME_LEN] = {};    // 编辑中的目标文件名
    char viewName_[NAME_LEN] = {};
    char viewText_[512] = {};           // 分页查看: 全文缓冲
    int viewLine_ = 0;                  // 分页查看: 顶部行号
    char editBuf_[512] = {};            // 分页编辑: 全文缓冲
    uint16_t editLen_ = 0;
    uint8_t editPage_ = 0;
    Dialog* dialog_ = nullptr;
    alignas(Dialog) uint8_t dialogSlot_[sizeof(Dialog)];
    TextSheet* wheel_ = nullptr;   // 拼音(正文)/轮盘(文件名)通用基类
    alignas(WheelInput) uint8_t nameWheel_[sizeof(WheelInput)];
    alignas(PinyinInput) uint8_t bodyWheel_[sizeof(PinyinInput)];
};



} // namespace pola