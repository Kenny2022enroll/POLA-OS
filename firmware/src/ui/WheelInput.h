// ============================================================
// 文件: firmware/src/ui/WheelInput.h
// 用途: 单拇指字符轮盘输入组件（对应 ui/wheel.py，1:1 移植）。
//   O/N 旋转，T+H 选定，P+Y 退格（空缓冲时取消）。
//   字符集尾部固定两个控制 token: "<-"(退格) 与 "OK"(提交)。
//   供 Network(SSID/密码) 与 Notes(名称/正文) 复用。
//   缓冲区为固定数组 —— 无 String、无堆分配。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "hal/Display.h"
#include "core/Events.h"
#include "core/Lang.h"

namespace pola {

// 输入组件公共接口(全屏拼音 PinyinInput 与字符轮盘 WheelInput 同构,
// 宿主页面用基类指针持有, placement-new 槽位按最大尺寸分配)。
// 首次使用引导: 首次打开任一输入法时先显示手势说明页, 任意键继续
// (NVS 持久化, 每台设备只引导一次)。
class TextSheet {
public:
    TextSheet() : guideActive_(!guidePersisted()) {}
    virtual ~TextSheet() = default;

    // 宿主统一入口: 引导期间吞掉任意"新按下"的一键并落盘"已引导"。
    // 松开类事件不算 —— 打开输入框的长按 T+H 松手时会补发
    // EV_SELECT_RELEASE, 若据此跳过引导, 用户根本没看到引导页
    // (表现为"输入法引导页被直接跳过")。
    char handleEvent(char ev) {
        if (guideActive_) {
            if (ev == EV_SELECT_RELEASE || ev == EV_PY_RELEASE) return 0;
            guideActive_ = false;
            Preferences p;
            p.begin("pola", false);
            p.putBool("kb_guide", true);
            p.end();
            return 0;
        }
        return onEvent(ev);
    }
    // 渲染入口: 返回 true 表示本帧是引导页(子类 render 顶部调用)
    bool renderGuide(Display& d) {
        if (!guideActive_) return false;
        d.text(tr("Slide: scroll", "滑动: 滚动选字"), 8, 16);
        d.text(tr("Hold T+H: confirm", "长按T+H: 确认"), 8, 30);
        d.text(tr("P+Y: backspace/exit", "P+Y: 退格/退出"), 8, 44);
        d.text(tr("Any key to start", "按任意键开始"), 20, 58);
        return true;
    }

    virtual char onEvent(char ev) = 0;
    virtual const char* text() const = 0;
    virtual void render(Display& d) = 0;
    virtual uint8_t length() const { return (uint8_t)strlen(text()); }
    virtual void setText(const char*) {}
    // 词尾补全(轮盘专用; 拼音输入法无此概念):
    virtual const char* suggest() const { return nullptr; }
    virtual void appendStr(const char*) {}

private:
    static bool guidePersisted() {
        Preferences p;
        p.begin("pola", true);
        bool v = p.getBool("kb_guide", false);
        p.end();
        return v;
    }
    bool guideActive_;
};

class WheelInput : public TextSheet {
public:
    static constexpr uint8_t MAX_LEN = 48;   // 便签正文编辑需要 48

    // 补全词典分组（设计理念迭代 §5: 按应用上下文选词）
    enum Dict : uint8_t { D_GENERAL, D_CHAT, D_WIFI };

    // charset 必须是静态字符串（存活期覆盖输入全程）
    WheelInput(const char* title, const char* charset, uint8_t maxlen,
               const char* initial = "", Dict dict = D_GENERAL)
        : title_(title), charset_(charset), n_((uint8_t)strlen(charset)),
          dict_(dict) {
        if (maxlen > MAX_LEN) maxlen = MAX_LEN;
        maxlen_ = maxlen;
        strncpy(buf_, initial, maxlen);
        buf_[maxlen] = 0;
        len_ = (uint8_t)strlen(buf_);
    }

    // 处理事件；返回 '\0'=无结果, 'D'=done(提交), 'C'=cancel
    char onEvent(char ev) override {
        switch (ev) {
            case EV_BACK:
                return back();
            case EV_NAV_NEXT:
                pos_ = (pos_ + 1) % (n_ + 2);
                return 0;
            case EV_NAV_PREVIOUS:
                pos_ = (uint8_t)((pos_ + n_ + 1) % (n_ + 2));  // +n+1=模数-1 → 上键
                return 0;
            case EV_SELECT: {
                char tok = token(pos_);
                if (tok == 'K') return 'D';        // OK
                if (tok == '\b') return back();
                if (len_ < maxlen_) { buf_[len_++] = tok; buf_[len_] = 0; }
                return 0;
            }
            default:
                return 0;
        }
    }

    const char* text() const override { return buf_; }
    uint8_t length() const { return len_; }
    void setText(const char* s) {           // 载入（输入历史回填用）
        strncpy(buf_, s, maxlen_);
        buf_[maxlen_] = 0;
        len_ = (uint8_t)strlen(buf_);
        pos_ = 0;
    }
    // 外部词表（OTA 应用包资源化词典, §7 M2）: 优先于内置词典,
    // 指针须指向调用方存活期 ≥ 输入全程的静态存储
    void setExtraDict(const char* const* words, uint8_t n) {
        extraDict_ = words;
        extraN_ = n;
    }

    // 词尾补全: 候选词命中前缀时返回完整词, 否则 nullptr
    const char* suggest() const {
        static const char* DICT_GENERAL[] = {
            "the", "and", "you", "this", "that", "hello", "test",
            "pola", "wifi", "message", "note", "home", "timer",
            "clock", "name", "today", "good", "night", "thanks", "please",
        };
        static const char* DICT_CHAT[] = {
            "hello", "hi", "ok", "yes", "no", "thanks", "sorry",
            "where", "when", "here", "come", "wait", "later", "now",
            "good", "morning", "night", "bye", "call", "help", "sure",
        };
        static const char* DICT_WIFI[] = {
            "pola", "home", "guest", "office", "phone", "android",
            "iphone", "router", "link", "net", "test", "lab", "room",
        };
        const char* const* dict = DICT_GENERAL;
        uint8_t cnt = sizeof(DICT_GENERAL) / sizeof(DICT_GENERAL[0]);
        if (dict_ == D_CHAT) {
            dict = DICT_CHAT;
            cnt = sizeof(DICT_CHAT) / sizeof(DICT_CHAT[0]);
        } else if (dict_ == D_WIFI) {
            dict = DICT_WIFI;
            cnt = sizeof(DICT_WIFI) / sizeof(DICT_WIFI[0]);
        }
        size_t n = strlen(buf_);
        if (n < 2) return nullptr;
        // 应用包自定义词表优先
        for (uint8_t i = 0; i < extraN_; ++i)
            if (strncmp(extraDict_[i], buf_, n) == 0 && strlen(extraDict_[i]) > n)
                return extraDict_[i];
        for (uint8_t i = 0; i < cnt; ++i)
            if (strncmp(dict[i], buf_, n) == 0 && strlen(dict[i]) > n)
                return dict[i];
        return nullptr;
    }
    void appendStr(const char* tail) {   // 追加补全尾部
        size_t n = strlen(buf_);
        strncpy(buf_ + n, tail + n, maxlen_ - n);
        buf_[maxlen_] = 0;
        len_ = strlen(buf_);
    }

    void render(Display& d) override {
        if (renderGuide(d)) return;
        d.text(title_, 0, 12);
        // 缓冲区显示行（最多显示末 14 个字符）
        char line[20];
        const char* shown = buf_;
        uint8_t shownLen = len_;
        if (shownLen > 14) { shown = buf_ + (shownLen - 14); shownLen = 14; }
        snprintf(line, sizeof(line), "[%.*s_]", shownLen, shown);
        d.text(line, 0, 24);
        // 轮盘滚动动画: pos_ 变化后 100ms 内字符带从移动方向滑入,
        // 高亮框固定在中心不动 —— 字母"从框下滑过", 到位后中心字符
        // 反色定影, 选择点更直观(老虎机式)
        static uint8_t lastPos = 0;
        static uint32_t animT0 = 0;
        static int8_t animDir = 0;         // -1=从右滑入(next) 1=从左(prev)
        static bool posInit = false;
        if (!posInit) { lastPos = pos_; posInit = true; }
        else if (pos_ != lastPos) {
            uint8_t d = (uint8_t)(pos_ - lastPos);
            animDir = (d == 1) ? -1 : ((uint8_t)(lastPos - pos_) == 1) ? 1 : 0;
            animT0 = millis();
            lastPos = pos_;
        }
        int off = 0;
        bool animating = false;
        if (animDir && millis() - animT0 < 100) {
            int pr = 1024 * (int)(millis() - animT0) / 100;
            off = animDir * (13 * (1024 - pr) >> 10);
            animating = true;
        } else {
            animDir = 0;
        }
        // 固定中心高亮框(不随字符带移动)
        constexpr int BOX_X = 34 + 2 * 13;         // = 60
        d.fillRect(BOX_X, 37, 13, 13, 1);
        // 轮盘: 5 格字符带整体滑动, 中心格到位后反色
        for (int k = -2; k <= 2; ++k) {
            int x = 34 + (k + 2) * 13 + off;
            uint8_t idx = (uint8_t)((pos_ + k + (n_ + 2) * 2) % (n_ + 2));
            char tok = token(idx);
            char chBuf[2] = {tok, 0};
            const char* label = tok == '\b' ? "\u2190"
                              : tok == 'K' ? "OK" : chBuf;
            if (k == 0 && !animating) {
                d.setDrawColor(0);                 // 定影: 反色字符
                d.text(label, BOX_X + 4, 38);
                d.setDrawColor(1);
            } else {
                d.text(label, x + 4, 38);          // 滑动中: 黑字白底
            }
        }
        d.text(tr("O/N move T+H pick P+Y del", "O/N移动 T+H选 P+Y删"), 0, 52);
    }

private:
    // token 编码: 字符本身；'\b'=退格；'K'=OK
    char token(uint8_t i) const {
        if (i < n_) return charset_[i];
        return (i == n_) ? '\b' : 'K';
    }
    char back() {
        if (len_) { buf_[--len_] = 0; return 0; }
        return 'C';    // 空缓冲再退格 → 取消
    }

    const char* title_;
    const char* charset_;
    uint8_t n_;
    uint8_t dict_ = D_GENERAL;
    const char* const* extraDict_ = nullptr;
    uint8_t extraN_ = 0;
    uint8_t maxlen_ = MAX_LEN;
    uint8_t len_ = 0;
    uint8_t pos_ = 0;
    char buf_[MAX_LEN + 1] = {};
};

} // namespace pola
