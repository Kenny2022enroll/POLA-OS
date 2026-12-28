// ============================================================
// 文件: firmware/src/ui/pages/OnboardingPage.h
// 用途: 首次开机引导 —— "做中学"交互式设计(替代原 5 页静态文字):
//   选语言 → 逐个实际做出核心手势(滑动/O/N/T+H/P+Y/T+H长按)才能
//   前进, 做错即时"再试一次"反馈, 最后可选连接 WiFi(扫描/密码轮盘
//   复用 WheelInput 与 services/WifiScan.h)。
//   teachEvents() 豁免内核翻译层 —— 引导教的正是原始手势本身
//   (T+H 长按 500ms、P+Y 短按与长按的区分), 同 GesturePage。
//   任何时刻 P+Y 长按跳过全部; 结束写 NVS onboarded + first_day。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"
#include "services/WifiScan.h"

namespace pola {

class OnboardingPage : public PolaPage {
public:
    const char* pageName() const override { return "Welcome"; }
    static OnboardingPage& instance() { static OnboardingPage p; return p; }

    // 教学页必须收到原始手势: 内核统一翻译会把长按折算成短按,
    // 而"长按"正是要教的内容(与 GesturePage 同理)
    bool teachEvents() const override { return true; }

    void onEnter() override {
        step_ = S_LANG;
        langIdx_ = lang::current;
        wstate_ = W_IDLE;
        wheel_ = nullptr;
        flashUntil_ = 0;
        markDirty();
    }

    void onExit() override { wheel_ = nullptr; wstate_ = W_IDLE; }

    PageResult onKeyPressed(char ev) override {
        if (step_ == S_WIFI) return wifiEvent(ev);
        switch (ev) {
            case EV_PY_HOLD:
                // P+Y 长按 = 跳过全部; 唯独 P+Y 教学步算超额完成
                if (step_ == S_BACK) { advance(); return RESULT_REDRAW; }
                finish();
                return RESULT_POP;
            case EV_BACK:
                if (step_ == S_BACK) { advance(); return RESULT_REDRAW; }
                if (step_ == S_DONE) { finish(); return RESULT_POP; }
                return flashRetry();
            case EV_SELECT:
                if (step_ == S_HOLD) return RESULT_IGNORED;  // 长按步: 和弦瞬发的短按不计错
                if (step_ == S_LANG) { os().ctx().config.setLang(langIdx_); advance(); return RESULT_REDRAW; }
                if (step_ == S_SELECT) { advance(); return RESULT_REDRAW; }
                if (step_ == S_DONE) { finish(); return RESULT_POP; }
                return flashRetry();
            case EV_SELECT_HOLD:
                // 长按在"点按"步也算过(和弦做对了, 只是按久了), 不设死端
                if (step_ == S_SELECT || step_ == S_HOLD) { advance(); return RESULT_REDRAW; }
                if (step_ == S_DONE) { finish(); return RESULT_POP; }
                return flashRetry();
            case EV_SLIDE_NEXT:
            case EV_SLIDE_PREVIOUS:
                if (step_ == S_SLIDE) { advance(); return RESULT_REDRAW; }
                return flashRetry();
            case EV_NAV_NEXT:
            case EV_NAV_PREVIOUS:
                if (step_ == S_LANG) {
                    langIdx_ = 1 - langIdx_;
                    lang::set(langIdx_);        // 即时切换, 整页立即换语言
                    return RESULT_REDRAW;
                }
                if (step_ == S_ON) { advance(); return RESULT_REDRAW; }
                return flashRetry();
            default:
                return RESULT_IGNORED;          // 松开等衍生事件不响应
        }
    }

    bool update(uint32_t) override {
        if (flashUntil_ && millis() > flashUntil_) { flashUntil_ = 0; return true; }
        if (step_ == S_WIFI) return wifiUpdate();
        return false;
    }

    void render(Display& d) override {
        switch (step_) {
            case S_LANG:   renderLang(d);   break;
            case S_WIFI:   renderWifi(d);   break;
            case S_DONE:   renderDone(d);   break;
            default:       renderGesture(d); break;
        }
        if (flashUntil_) d.text(tr("try again", "再试一次"), 64, 40);
    }

private:
    OnboardingPage() = default;
    friend class AppRegistry;

    // ---- 引导步骤 ----
    enum : uint8_t { S_LANG, S_SLIDE, S_ON, S_SELECT, S_BACK, S_HOLD,
                     S_WIFI, S_DONE, STEP_COUNT };
    // ---- WiFi 子状态 ----
    // W_SCAN_WAIT: 先渲染一帧"扫描中"再进 W_SCAN 执行阻塞扫描
    // (扫描是 FreeRTOS 级阻塞, 与 NetworkPage 同构的两段式)
    enum : uint8_t { W_IDLE, W_SCAN_WAIT, W_SCAN, W_RESULTS, W_PASS, W_CONNECT };

    uint8_t step_ = S_LANG;
    uint8_t langIdx_ = 0;
    uint32_t flashUntil_ = 0;

    // WiFi 输入态（静态单例 + placement new, 与 NetworkPage 同模式）
    uint8_t wstate_ = W_IDLE;
    uint32_t scanT0_ = 0;            // 异步扫描起点(超时判定)
    wifiscan::ScanItem results_[wifiscan::MAX_RESULTS] = {};
    uint8_t resultCount_ = 0;
    uint8_t resultIndex_ = 0;
    uint32_t connectDeadline_ = 0;
    uint32_t animMark_ = 0;
    uint8_t dots_ = 0;
    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t passWheel_[sizeof(WheelInput)];

    void advance() {
        ++step_;
        if (step_ == S_WIFI) { wstate_ = W_IDLE; wheel_ = nullptr; }
        markDirty();
    }

    PageResult flashRetry() {
        flashUntil_ = millis() + 700;
        return RESULT_REDRAW;
    }

    void finish() {
        SystemContext& c = os().ctx();
        c.config.setLang(langIdx_);     // 语言预览结果随引导落盘(跳过也生效)
        c.config.setOnboarded();
        // 渐进披露基准日: footer 提示显示到首用后第 7 天
        int32_t fd = 0;
        c.config.firstDay(fd);
        if (fd == 0) c.config.setFirstDay((int32_t)(time(nullptr) / 86400));
    }

    // ================= 渲染 =================

    // 小键帽图形: 边框 + 字母, 引导图示用
    void keycap(Display& d, int x, int y, char label) {
        d.rect(x, y, 13, 13);
        char s[2] = {label, 0};
        d.text(s, x + 4, y + 1);
    }

    void renderLang(Display& d) {
        d.text(tr("Welcome", "欢迎"), 0, 12);
        d.hline(0, 23, 128);
        d.text(tr("POLA-OS", "POLA-OS"), 4, 30);
        d.text(tr("Choose language:", "选择语言:"), 4, 41);
        // 两个语言项, 选中反色
        const char* OPTS[2] = {"中文", "English"};
        for (int i = 0; i < 2; ++i) {
            int x = 64, y = 27 + i * 14;
            bool sel = (i == langIdx_);
            if (sel) d.fillRect(x - 2, y - 1, 58, 13, 1);
            d.setDrawColor(sel ? 0 : 1);
            d.text(OPTS[i], x + 8, y);
            d.setDrawColor(1);
        }
        d.text(tr("Slide choose  O+N ok", "滑动选择  O+N 确认"), 0, 52);
    }

    void renderGesture(Display& d) {
        // 下标与 step_ 枚举对齐, [S_LANG] 占位不渲染(有专属页面)
        static const char* TITLE_EN[STEP_COUNT] =
            {"", "Swipe", "Move", "Select", "Back", "Hold", "WiFi", "Ready"};
        static const char* TITLE_ZH[STEP_COUNT] =
            {"", "滑动", "移动", "确认", "返回", "长按", "网络", "就绪"};
        static const char* HINT_EN[STEP_COUNT] =
            {"", "Slide a finger across pads", "Press O or N (games)",
             "Tap O+N or T+H together", "Tap P+Y together",
             "Hold T+H until bar fills", "", ""};
        static const char* HINT_ZH[STEP_COUNT] =
            {"", "手指在金手指上划一下", "按一下 O 或 N(游戏中使用)",
             "同时点按 O+N 或 T+H", "同时点按 P+Y",
             "按住 T+H 直到进度条满", "", ""};
        // 图示: 右上角操作示意
        switch (step_) {
            case S_SLIDE:                       // 左右滑箭头
                d.hline(96, 18, 24);
                d.pixel(97, 17); d.pixel(96, 18); d.pixel(97, 19);
                d.pixel(118, 17); d.pixel(119, 18); d.pixel(118, 19);
                d.pixel(104, 16); d.pixel(104, 20);
                d.pixel(110, 16); d.pixel(110, 20);
                break;
            case S_ON:                          // O / N 键帽
                keycap(d, 96, 14, 'O');
                keycap(d, 112, 14, 'N');
                break;
            case S_SELECT: case S_HOLD:         // T+H 键帽(长按加进度条)
                keycap(d, 96, 14, 'T');
                keycap(d, 112, 14, 'H');
                if (step_ == S_HOLD) {
                    d.hline(96, 30, 29);
                    d.fillRect(96, 29, 10, 3, 1);   // 示意填充
                }
                break;
            case S_BACK:                        // P+Y 键帽
                keycap(d, 96, 14, 'P');
                keycap(d, 112, 14, 'Y');
                break;
            default: break;
        }
        d.text(tr(TITLE_EN[step_], TITLE_ZH[step_]), 0, 12);
        d.hline(0, 23, 92);
        d.text(tr(HINT_EN[step_], HINT_ZH[step_]), 4, 30);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d/%d", step_ + 1, (int)STEP_COUNT);
        d.text(buf, 4, 42);
        d.text(tr("hold P+Y skip", "长按P+Y跳过"), 64, 52);
    }

    void renderWifi(Display& d) {
        if (wheel_) { wheel_->render(d); return; }
        d.text(tr("WiFi", "网络"), 0, 12);
        d.hline(0, 23, 128);
        if (wstate_ == W_SCAN_WAIT || wstate_ == W_CONNECT) {
            d.text(wstate_ == W_SCAN_WAIT ? tr("Scanning...", "扫描中...")
                                          : tr("Connecting...", "连接中..."), 4, 30);
            glyph::pulseDot(d, 118, 32, millis());
            return;
        }
        if (wstate_ == W_RESULTS) {
            uint8_t start = 0;
            if (resultIndex_ >= 4) start = resultIndex_ - 3;
            for (uint8_t slot = 0; slot < 4; ++slot) {
                uint8_t idx = start + slot;
                if (idx >= resultCount_) break;
                int y = 12 + slot * 12;
                bool sel = (idx == resultIndex_);
                glyph::rowBg(d, y, sel);
                char nm[16];
                snprintf(nm, sizeof(nm), "%.13s%s", results_[idx].ssid,
                         results_[idx].secured ? " *" : "");
                glyph::rowText(d, y, sel, nm);
                d.setDrawColor(sel ? 0 : 1);
                glyph::signalBars(d, 112, y,
                                  wifiscan::signalBars(results_[idx].rssi));
                d.setDrawColor(1);
            }
            glyph::keyHints(d, true, true);
            return;
        }
        // W_IDLE: 未配置, 两个入口
        char ssid[16];
        os().ctx().config.wifiSsid(ssid, sizeof(ssid));
        if (ssid[0]) {
            char line[30];
            snprintf(line, sizeof(line), "%s %.12s",
                     tr("Saved:", "已存:"), ssid);
            d.text(line, 4, 30);
        } else {
            d.text(tr("Connect to WiFi now?", "现在连接 WiFi?"), 4, 30);
        }
        d.text(tr("T+H scan  P+Y later", "T+H 扫描  P+Y 稍后"), 0, 52);
    }

    void renderDone(Display& d) {
        d.text(tr("All set!", "一切就绪!"), 0, 12);
        d.hline(0, 23, 128);
        glyph::check(d, 4, 30);
        d.text(tr("Gestures learned", "手势已掌握"), 14, 28);
        d.text(tr("Hold T+H to start", "按住 T+H 开始使用"), 4, 42);
    }

    // ================= WiFi 子状态机 =================
    // 与 NetworkPage 同构: 扫描的 FreeRTOS 阻塞发生在 update() 轮询里,
    // 进入态先渲染一帧提示再执行, 核1 渲染不冻结。

    PageResult wifiEvent(char ev) {
        if (wheel_) {                            // 密码轮盘输入态
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                os().ctx().config.setWifiPass(wheel_->text());
                wheel_ = nullptr;
                startConnect();
            } else if (r == 'C') {
                wheel_ = nullptr;
                wstate_ = W_RESULTS;
            }
            return RESULT_REDRAW;
        }
        switch (ev) {
            case EV_PY_HOLD:                     // 长按 P+Y 跳过全部
                finish();
                return RESULT_POP;
            case EV_BACK:                        // P+Y 稍后再连 → 完成页
                wstate_ = W_IDLE;
                step_ = S_DONE;
                markDirty();
                return RESULT_REDRAW;
            case EV_SELECT:
                if (wstate_ == W_IDLE) {
                    wstate_ = W_SCAN_WAIT;       // 先渲染一帧"扫描中"
                    wifiscan::startAsync();      // 异步扫描(不阻塞内核)
                    scanT0_ = millis();
                } else if (wstate_ == W_RESULTS) {
                    pickNetwork();
                }
                return RESULT_REDRAW;
            case EV_NAV_NEXT: case EV_SLIDE_NEXT:
                if (wstate_ == W_RESULTS && resultCount_) {
                    resultIndex_ = (resultIndex_ + 1) % resultCount_;
                    return RESULT_REDRAW;
                }
                return RESULT_IGNORED;
            case EV_NAV_PREVIOUS: case EV_SLIDE_PREVIOUS:
                if (wstate_ == W_RESULTS && resultCount_) {
                    resultIndex_ = (resultIndex_ + resultCount_ - 1) % resultCount_;
                    return RESULT_REDRAW;
                }
                return RESULT_IGNORED;
            default:
                return RESULT_IGNORED;
        }
    }

    void pickNetwork() {
        const wifiscan::ScanItem& it = results_[resultIndex_];
        os().ctx().config.setWifiSsid(it.ssid);
        if (it.secured) {
            wheel_ = new (passWheel_) WheelInput(
                tr("WiFi key", "WiFi 密码"),
                "abcdefghijklmnopqrstuvwxyz"
                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                "0123456789_-.@!#$%&*+=?~ ", 24, "", WheelInput::D_WIFI);
            wstate_ = W_PASS;
        } else {
            startConnect();
        }
    }

    void startConnect() {
        char ssid[16], pass[40];
        os().ctx().config.wifiSsid(ssid, sizeof(ssid));
        os().ctx().config.wifiPass(pass, sizeof(pass));
        WiFi.mode(WIFI_STA);           // 确保网络栈就绪(凭证可能已被清空)
        WiFi.begin(ssid, pass);
        wstate_ = W_CONNECT;
        connectDeadline_ = millis() + 15000;
        animMark_ = millis();
        dots_ = 0;
    }

    bool wifiUpdate() {
        if (wstate_ == W_SCAN_WAIT) {
            // 异步扫描收割: -1=进行中(保持"扫描中"画面), -2=超时
            int r = wifiscan::poll(results_, wifiscan::MAX_RESULTS, scanT0_);
            if (r == -1) return true;
            if (r == -2) {
                wstate_ = W_IDLE;
                os().notify(tr("Scan timeout", "扫描超时"));
                return true;
            }
            resultCount_ = (uint8_t)r;
            if (!resultCount_) {
                wstate_ = W_IDLE;
                os().notify(tr("No networks", "未发现网络"));
            } else {
                resultIndex_ = 0;
                wstate_ = W_RESULTS;
            }
            return true;
        }
        if (wstate_ == W_CONNECT) {
            uint32_t now = millis();
            bool changed = false;
            if (now - animMark_ >= 400) {
                animMark_ = now;
                dots_ = (dots_ + 1) % 4;
                changed = true;
            }
            if (WiFi.status() == WL_CONNECTED) {
                wstate_ = W_IDLE;
                os().notify(tr("WiFi connected", "WiFi 已连接"));
                step_ = S_DONE;
                changed = true;
            } else if ((int32_t)(connectDeadline_ - now) <= 0) {
                wstate_ = W_IDLE;
                os().notify(tr("Connect failed", "连接失败"));
                changed = true;
            }
            return changed;
        }
        return false;
    }
};

} // namespace pola
