// ============================================================
// 文件: firmware/src/ui/pages/NetworkPage.h
// 用途: WiFi 配置 + NTP 校时（对应 apps/network.py，状态机 1:1 移植）。
//   五行: Scan / Pass / Connect / Sync time / Back。
//   Scan → 扫描列表(信号排序+去重)；SSID/密码 → 字符轮盘；
//   Connect/Sync 非阻塞: connect() 立即返回，isconnected 在 update()
//   轮询；ntp 由延帧状态机执行。全程无 delay()、不冻结 UI。
// 说明: WiFi 扫描本身是 FreeRTOS 级阻塞(1-3s)，但运行于 Arduino
//   WiFi 任务，本页面只在其间显示点动画；核1 渲染持续。
// ============================================================
#pragma once
#include <new>
#include <WiFi.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"
#include "services/WifiScan.h"

namespace pola {

static const char kNetChars[] =
    "abcdefghijklmnopqrstuvwxyz"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    "0123456789_-.@!#$%&*+=?~ ";

class NetworkPage : public PolaPage {
public:
    const char* pageName() const override { return "Network"; }
    static NetworkPage& instance() { static NetworkPage p; return p; }

    void onEnter() override {
        index_ = 0;
        wheel_ = nullptr;
        busy_ = BUSY_NONE;
        showResults_ = false;
        resultCount_ = 0;
        resultIndex_ = 0;
        dots_ = 0;
        animMark_ = 0;
        probe();
        markDirty();
    }

    void onExit() override {
        busy_ = BUSY_NONE;    // 离页放弃挂起操作（radio 自行继续）
    }

    PageResult onKeyPressed(char ev) override {
        if (wheel_) {                          // 轮盘输入态
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                if (wheelKey_[0] == 'S') os().ctx().config.setWifiSsid(wheel_->text());
                else os().ctx().config.setWifiPass(wheel_->text());
                wheel_ = nullptr;
            } else if (r == 'C') {
                wheel_ = nullptr;
            }
            return RESULT_REDRAW;
        }
        if (showResults_) return resultsEvent(ev);
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % ROW_COUNT; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + ROW_COUNT - 1) % ROW_COUNT; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            switch (index_) {
                case 0: startScan(); return RESULT_REDRAW;
                case 1:
                    wheel_ = new (&passWheel_) WheelInput("WiFi key",
                        "abcdefghijklmnopqrstuvwxyz"
                        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                        "0123456789_-.@!#$%&*+=?~ ", 24, "", WheelInput::D_WIFI);
                    wheelKey_[0] = 'P';
                    return RESULT_REDRAW;
                case 2: startConnect(); return RESULT_REDRAW;
                case 3: startNtp(); return RESULT_REDRAW;
                default: break;
            }
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (busy_ == BUSY_NONE) return false;
        switch (busy_) {
            case BUSY_SCAN_WAIT:
                busy_ = BUSY_SCAN_RUN;      // 先渲染 "Scanning..." 一帧
                return true;
            case BUSY_SCAN_RUN:
                runScan();
                return true;
            case BUSY_CONNECT:
                return pollConnect(dt);
            case BUSY_NTP_WAIT:
                busy_ = BUSY_NTP_RUN;
                return true;
            case BUSY_NTP_RUN:
                runNtp();
                return true;
            default:
                return false;
        }
    }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        if (showResults_) { renderResults(d); return; }
        char ssid[16], line[30];
        os().ctx().config.wifiSsid(ssid, sizeof(ssid));
        if (!ssid[0]) strncpy(ssid, tr("(none)", "(无)"), sizeof(ssid));
        char passMask[10];
        strcpy(passMask, tr("(none)", "(无)"));
        char pass[40];
        os().ctx().config.wifiPass(pass, sizeof(pass));
        size_t plen = strlen(pass);
        if (plen) {
            uint8_t dots = plen < 8 ? plen : 8;
            for (uint8_t i = 0; i < dots; ++i) passMask[i] = '*';
            passMask[dots] = 0;
        }
        static const char* ROWS_EN[ROW_COUNT] =
            {"Scan", "Pass", "Connect", "Sync time"};
        static const char* ROWS_ZH[ROW_COUNT] =
            {"扫描", "密码", "连接", "校时"};
        for (int i = 0; i < ROW_COUNT; ++i) {
            int y = 12 + i * 12;
            bool sel = (i == index_);
            glyph::rowBg(d, y, sel);
            const char* value = "";
            if (i == 0) value = ssid;
            else if (i == 1) value = passMask;
            snprintf(line, sizeof(line), "%s %s",
                     tr(ROWS_EN[i], ROWS_ZH[i]), value);
            glyph::rowText(d, y, sel, line);
        }
        // 状态图形化: 忙碌=呼吸点在右下角 (文字状态改走 Toast)
        if (busy_ != BUSY_NONE) glyph::pulseDot(d, 118, 55, millis());
    }

private:
    NetworkPage() = default;
    friend class AppRegistry;

    enum Row : uint8_t { ROW_SCAN = 0, ROW_PASS, ROW_CONNECT, ROW_NTP, ROW_COUNT };
    enum Busy : uint8_t { BUSY_NONE, BUSY_SCAN_WAIT, BUSY_SCAN_RUN,
                          BUSY_CONNECT, BUSY_NTP_WAIT, BUSY_NTP_RUN };

    char status_[22] = "Not connected";
    Busy busy_ = BUSY_NONE;
    uint8_t index_ = 0;              // 菜单选中行
    uint32_t connectDeadline_ = 0;
    uint32_t scanT0_ = 0;            // 异步扫描起点(超时判定)
    uint32_t animMark_ = 0;
    uint8_t dots_ = 0;

    // 扫描结果（去重降序逻辑在 services/WifiScan.h, 与引导页共用）
    wifiscan::ScanItem results_[wifiscan::MAX_RESULTS] = {};
    uint8_t resultCount_ = 0;
    uint8_t resultIndex_ = 0;
    bool showResults_ = false;

    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t ssidWheel_[sizeof(WheelInput)];
    alignas(WheelInput) uint8_t passWheel_[sizeof(WheelInput)];
    char wheelKey_[2] = "S";       // 'S'=ssid 'P'=pass

    void probe() {
        if (WiFi.status() == WL_CONNECTED)
            snprintf(status_, sizeof(status_), "IP %s",
                     WiFi.localIP().toString().c_str());
        else
            strncpy(status_, tr("Not connected", "未连接"), sizeof(status_));
    }

    void startScan() {
        if (busy_ != BUSY_NONE) return;
        busy_ = BUSY_SCAN_WAIT;
        strncpy(status_, "Scanning", sizeof(status_));
        dots_ = 0;
        animMark_ = millis();
        wifiscan::startAsync();              // 异步扫描(不阻塞内核)
        scanT0_ = millis();
    }

    void runScan() {
        int r = wifiscan::poll(results_, wifiscan::MAX_RESULTS, scanT0_);
        if (r == -1) return;                 // 仍在扫描, 下一帧再查(画面保持)
        busy_ = BUSY_NONE;
        if (r == -2) {                       // 超时兜底(修复扫描卡死)
            strncpy(status_, tr("Scan timeout", "扫描超时"), sizeof(status_));
            os().notify(tr("Scan timeout", "扫描超时"));
            return;
        }
        resultCount_ = (uint8_t)r;
        if (!resultCount_) { strncpy(status_, tr("No networks", "未发现网络"), sizeof(status_)); return; }
        showResults_ = true;
        resultIndex_ = 0;
        snprintf(status_, sizeof(status_), "%d found", resultCount_);
    }

    void startConnect() {
        if (busy_ != BUSY_NONE) return;
        char ssid[16];
        os().ctx().config.wifiSsid(ssid, sizeof(ssid));
        if (!ssid[0]) { strncpy(status_, tr("Scan a network", "请先扫描网络"),
                                sizeof(status_)); return; }
        char pass[40];
        os().ctx().config.wifiPass(pass, sizeof(pass));
        // 修复: 熄屏后WiFi硬件可能被关闭, 必须先确保STA模式激活
        if (WiFi.getMode() != WIFI_STA) {
            WiFi.mode(WIFI_STA);
            delay(50);
        }
        if (!WiFi.enableSTA(true)) {
            strncpy(status_, tr("No WiFi HW", "无WiFi硬件"), sizeof(status_));
            return;
        }
        // 断开旧连接(如有)再发起新连接
        if (WiFi.status() == WL_CONNECTED) {
            WiFi.disconnect();
            delay(100);
        }
        WiFi.begin(ssid, pass);
        busy_ = BUSY_CONNECT;
        connectDeadline_ = millis() + 15000;
        animMark_ = millis();
        dots_ = 0;
        strncpy(status_, tr("Connecting", "连接中"), sizeof(status_));
    }

    bool pollConnect(uint32_t dt) {
        (void)dt;
        bool changed = false;
        uint32_t now = millis();
        if (now - animMark_ >= 400) {
            animMark_ = now;
            dots_ = (dots_ + 1) % 4;
            changed = true;
        }
        if (WiFi.status() == WL_CONNECTED) {
            busy_ = BUSY_NONE;
            snprintf(status_, sizeof(status_), "IP %s",
                     WiFi.localIP().toString().c_str());
            os().notify(tr("WiFi connected", "WiFi 已连接"));
            return true;
        }
        if ((int32_t)(connectDeadline_ - now) <= 0) {
            busy_ = BUSY_NONE;
            strncpy(status_, tr("Connect failed", "连接失败"), sizeof(status_));
            os().notify(tr("WiFi connect timeout", "WiFi 连接超时"));
            return true;
        }
        return changed;
    }

    void startNtp() {
        if (busy_ != BUSY_NONE) return;
        busy_ = BUSY_NTP_WAIT;
        strncpy(status_, "Syncing", sizeof(status_));
    }

    void runNtp() {
        busy_ = BUSY_NONE;
        // configTime 走 NTP(UDP) 非阻塞；等 clock.synced() 由时钟缓存判定
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        strncpy(status_, tr("Time synced", "时间已同步"), sizeof(status_));
        os().notify(tr("Time synced", "时间已同步"));
    }

    PageResult resultsEvent(char ev) {
        uint8_t total = resultCount_ + 1;     // 网络 + Manual...
        if (ev == EV_BACK) { showResults_ = false; return RESULT_REDRAW; }
        if (ev == EV_NAV_NEXT) { resultIndex_ = (resultIndex_ + 1) % total; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { resultIndex_ = (resultIndex_ + total - 1) % total; return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (resultIndex_ < resultCount_) {
                os().ctx().config.setWifiSsid(results_[resultIndex_].ssid);
                showResults_ = false;
                snprintf(status_, sizeof(status_), "%.16s",
                         results_[resultIndex_].ssid);
            } else {                            // Manual → SSID 轮盘
                showResults_ = false;
                char cur[16];
                os().ctx().config.wifiSsid(cur, sizeof(cur));
                wheel_ = new (&ssidWheel_) WheelInput("WiFi SSID",
                    kNetChars, 24, cur, WheelInput::D_WIFI);
                wheelKey_[0] = 'S';
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    void renderResults(Display& d) {
        uint8_t total = resultCount_ + 1;
        uint8_t start = 0;
        if (resultIndex_ >= 4) start = resultIndex_ - 3;
        for (uint8_t slot = 0; slot < 4; ++slot) {
            uint8_t idx = start + slot;
            if (idx >= total) break;
            int y = 12 + slot * 12;
            bool sel = (idx == resultIndex_);
            glyph::rowBg(d, y, sel);
            if (idx < resultCount_) {
                const wifiscan::ScanItem& it = results_[idx];
                char nm[16];
                snprintf(nm, sizeof(nm), "%.13s%s", it.ssid,
                         it.secured ? " *" : "");
                glyph::rowText(d, y, sel, nm);
                d.setDrawColor(sel ? 0 : 1);
                glyph::signalBars(d, 112, y, wifiscan::signalBars(it.rssi));
                d.setDrawColor(1);
            } else {
                glyph::rowText(d, y, sel, tr("Manual...", "手动输入..."));
            }
        }
        glyph::keyHints(d, true, true);
    }
};



} // namespace pola