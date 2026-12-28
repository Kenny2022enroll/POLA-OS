// ============================================================
// 文件: firmware/src/ui/pages/SettingsPage.h
// 用途: 设置 —— HIG 式两级导航 + "常用/高级"分层(减法设计:
//   高频项置顶, 专业项收进高级子页, 128×64 屏一屏可见不滚动):
//   SettingsPage(显示/系统/网络/关于)
//     → DisplaySettingsPage: Auto-brt / Bright / Night / Lang
//     → SystemSettingsPage : 息屏 / 时区 / 提示 / 高级→
//       → AdvancedSettingsPage: 抬手亮屏/屏保/温控/固件更新/DeX/
//         深睡/极省电/应用同步
//         (Pro 零售版无"固件更新/应用同步/遥测"三行: POLA_NO_OTA,
//          只由持有者电脑有线刷入更新, 行号自动重排不错位)
//   数值行支持"编辑态"双向调值(如时区 27 档不再单向循环 27 次):
//   T+H 进入编辑 → O/N ±1 → T+H 确认 / P+Y 取消。
// ============================================================
#pragma once
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/pages/AboutPage.h"
#include "services/AppSync.h"
#include "services/License.h"
#include "ui/pages/HealthPage.h"
#include "ui/pages/LicensePage.h"
#include "ui/pages/NetworkPage.h"
#include "ui/pages/DeXPage.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"
#include "services/DeXServer.h"

namespace pola {

// 定义于文件后部(AdvancedSettingsPage 完整类型之后)
void openAdvancedSettings();

// ---------------- 子页共用基类: 行选择 + T+H 循环值 + 编辑态 ----------------
class SettingsSubPage : public PolaPage {
public:
    PageResult onKeyPressed(char ev) override {
        if (editing_) {                       // 编辑态: O/N 调值, T+H 定, P+Y 弃
            switch (ev) {
                case EV_NAV_NEXT:      editAdjust(1);  return RESULT_REDRAW;
                case EV_NAV_PREVIOUS:  editAdjust(-1); return RESULT_REDRAW;
                case EV_SELECT:        editing_ = false; saveAll(); return RESULT_REDRAW;
                case EV_BACK:          editing_ = false; cancelEdit(); return RESULT_REDRAW;
            }
        }
        if (ev == EV_PY_HOLD || ev == EV_BACK) return RESULT_POP;
        if (ev == EV_NAV_NEXT) { index_ = (index_ + 1) % rowCount(); return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { index_ = (index_ + rowCount() - 1) % rowCount(); return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (beginEdit()) { editing_ = true; return RESULT_REDRAW; }
            changeValue(); saveAll();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }
protected:
    // ---- 编辑态扩展点: beginEdit 返回 true 则该行进入双向调值 ----
    // 默认无编辑态, 走 changeValue 单向循环
    virtual bool beginEdit() { return false; }
    virtual void editAdjust(int dir) { (void)dir; }
    virtual void cancelEdit() {}
    virtual uint8_t rowCount() const = 0;
    virtual void changeValue() = 0;
    // 每次修改后持久化 + 立即生效（子类覆盖）
    virtual void saveAll() {}
    uint8_t index_ = 0;
    bool editing_ = false;
};

// ---------------- 显示设置 ----------------
class DisplaySettingsPage : public SettingsSubPage {
public:
    const char* pageName() const override { return "Display"; }
    static DisplaySettingsPage& instance() { static DisplaySettingsPage p; return p; }

    void onEnter() override {
        index_ = 0;
        editing_ = false;
        SystemContext& c = os().ctx();
        autoIdx_ = c.config.autoBrightness() ? 0 : 1;
        nightIdx_ = (uint8_t)c.config.nightMode();
        langIdx_ = lang::current;
        brightIdx_ = (uint8_t)c.config.brightness();   // 0..100 无级
        markDirty();
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        char line[26], value[12];
        static const char* EN[ROW_COUNT] = {"Auto-brt", "Bright", "Night", "Lang"};
        static const char* ZH[ROW_COUNT] = {"自动亮度", "亮度", "夜间", "语言"};
        for (int i = 0; i < ROW_COUNT; ++i) {
            if (i == 0)
                snprintf(value, sizeof(value), "%s",
                         tr(autoIdx_ ? "off" : "on", autoIdx_ ? "关" : "开"));
            else if (i == 1)
                snprintf(value, sizeof(value), "%s%d%s",
                         editing_ && index_ == 1 ? "<" : "", (int)brightIdx_,
                         editing_ && index_ == 1 ? ">" : "");
            else if (i == 2)
                snprintf(value, sizeof(value), "%s",
                         nightIdx_ == 2 ? tr("auto", "自动")
                       : nightIdx_ == 1 ? tr("on", "开") : tr("off", "关"));
            else
                snprintf(value, sizeof(value), "%s", langIdx_ ? "中文" : "EN");
            int y = 12 + i * 13;
            bool sel = (i == index_);
            glyph::cardBg(d, y, sel);
            snprintf(line, sizeof(line), "%s", tr(EN[i], ZH[i]));
            glyph::cardText(d, y, sel, line);
            glyph::cardValue(d, y, sel, value);
        }
        glyph::keyHints(d, true, true);
    }

private:
    DisplaySettingsPage() = default;
    friend class AppRegistry;

    static constexpr int ROW_COUNT = 4;

    uint8_t rowCount() const override { return ROW_COUNT; }
    // 亮度行走编辑态: O/N 无级 ±1%(0..100), 替代 8 档跳变
    bool beginEdit() override {
        if (index_ != 1) return false;
        if (!autoIdx_) {          // 自动亮度开启时改亮度不设死端
            autoIdx_ = 1;
            os().notify(tr("Manual brightness", "已切换为手动亮度"));
        }
        origBrightIdx_ = brightIdx_;
        return true;
    }
    void editAdjust(int dir) override {
        int v = (int)brightIdx_ + dir;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        brightIdx_ = (uint8_t)v;
    }
    void cancelEdit() override { brightIdx_ = origBrightIdx_; }
    void changeValue() override {
        switch (index_) {
            case 0: autoIdx_ = 1 - autoIdx_; break;
            case 2: nightIdx_ = (uint8_t)((nightIdx_ + 1) % 3); break;
            case 3: langIdx_ = 1 - langIdx_; break;
        }
    }
    void persist() {
        SystemContext& c = os().ctx();
        c.config.setAutoBrightness(autoIdx_ == 0);
        c.config.setBrightness(brightIdx_);
        c.config.setNightMode(nightIdx_);
        c.config.setLang(langIdx_);
        lang::set(langIdx_);
        os().applyInvert(os().nightActive());
        if (autoIdx_ != 0) os().applyBrightness((int)brightIdx_);
    }
    // 覆盖基类保存钩子: 每次修改全量持久化
    void saveAll() override;

    uint8_t autoIdx_ = 0, brightIdx_ = 80, nightIdx_ = 0, langIdx_ = 0;
    uint8_t origBrightIdx_ = 80;
};



// ---------------- 系统设置(常用) ----------------
static const char* kSysSleepOpts[3] = {"off", "30s", "60s"};
static const int32_t kSysTzValues[27] = {
    -12, -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0,
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
};

class SystemSettingsPage : public SettingsSubPage {
public:
    const char* pageName() const override { return "System"; }
    static SystemSettingsPage& instance() { static SystemSettingsPage p; return p; }

    // 高级是子页入口而非取值行: 在基类处理前截获(此前未接线, 点了无反应)
    PageResult onKeyPressed(char ev) override {
        if (ev == EV_SELECT && index_ == 4 && !editing_) {
            openAdvancedSettings();
            return RESULT_IGNORED;
        }
        return SettingsSubPage::onKeyPressed(ev);
    }

    void onEnter() override {
        index_ = 0;
        editing_ = false;
        SystemContext& c = os().ctx();
        int32_t timeout = c.config.sleepTimeout();
        sleepIdx_ = (timeout <= 0) ? 0 : (timeout <= 30 ? 1 : 2);
        tzIdx_ = 20;
        for (int i = 0; i < TZ_COUNT; ++i)
            if (kSysTzValues[i] == c.config.tzHours()) tzIdx_ = i;
        hintsIdx_ = (uint8_t)c.config.hintsMode();
        animIdx_ = c.config.transAnim() ? 0 : 1;
        markDirty();
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        char line[26], value[12];
        static const char* EN[ROW_COUNT] = {"Sleep", "TZ", "Hints", "Anim", "Advanced"};
        static const char* ZH[ROW_COUNT] = {"息屏", "时区", "提示", "转场", "高级"};
        // 卡片式滚动窗口: 最多 4 行(此前第 5 行在 y=60 被裁掉半截)
        int start = (index_ >= 4) ? (int)index_ - 3 : 0;
        for (int i = 0; i < ROW_COUNT; ++i) {
            int vi = i - start; if (vi < 0 || vi >= 4) continue;
            if (i == 0)
                snprintf(value, sizeof(value), "%s", kSysSleepOpts[sleepIdx_]);
            else if (i == 1)
                // 编辑态用尖括号提示 O/N 可双向微调
                snprintf(value, sizeof(value), "%sUTC%+d%s",
                         editing_ && index_ == 1 ? "<" : "",
                         (int)kSysTzValues[tzIdx_],
                         editing_ && index_ == 1 ? ">" : "");
            else if (i == 2)
                snprintf(value, sizeof(value), "%s",
                         hintsIdx_ == 0 ? tr("auto", "自动")
                       : hintsIdx_ == 1 ? tr("on", "开") : tr("off", "关"));
            else if (i == 3)
                snprintf(value, sizeof(value), "%s",
                         tr(animIdx_ ? "off" : "on", animIdx_ ? "关" : "开"));
            else
                snprintf(value, sizeof(value), "%s", ">");
            int y = 12 + vi * 13;
            bool sel = (i == index_);
            glyph::cardBg(d, y, sel);
            snprintf(line, sizeof(line), "%s", tr(EN[i], ZH[i]));
            glyph::cardText(d, y, sel, line);
            glyph::cardValue(d, y, sel, value);
        }
        glyph::keyHints(d, true, true);
    }

private:
    SystemSettingsPage() = default;
    friend class AppRegistry;

    static constexpr int ROW_COUNT = 5;
    static constexpr int TZ_COUNT = 27;

    uint8_t rowCount() const override { return ROW_COUNT; }

    // 时区走编辑态双向调值, 其余保持单击循环
    bool beginEdit() override {
        if (index_ != 1) return false;
        origTzIdx_ = tzIdx_;
        return true;
    }
    void editAdjust(int dir) override {
        int v = (int)tzIdx_ + dir;
        if (v < 0) v = 0;
        if (v > TZ_COUNT - 1) v = TZ_COUNT - 1;
        tzIdx_ = (uint8_t)v;
    }
    void cancelEdit() override { tzIdx_ = origTzIdx_; }

    void changeValue() override {
        switch (index_) {
            case 0: sleepIdx_ = (sleepIdx_ + 1) % 3; break;
            case 2: hintsIdx_ = (hintsIdx_ + 1) % 3; break;
            case 3: animIdx_ = 1 - animIdx_; break;
            default: break;   // 时区由编辑态处理, 高级是子页入口
        }
    }
    void saveAll() override {
        SystemContext& c = os().ctx();
        c.config.setSleepTimeout(sleepIdx_ == 0 ? 0
                                : sleepIdx_ == 1 ? 30 : 60);
        c.config.setTzHours(kSysTzValues[tzIdx_]);
        c.clock.setTzHours((int)kSysTzValues[tzIdx_]);
        c.config.setHintsMode(hintsIdx_);
        c.config.setTransAnim(animIdx_ == 0);
        os().applyHintsMode();               // 立即生效
    }

    uint8_t sleepIdx_ = 2, tzIdx_ = 20, hintsIdx_ = 0, animIdx_ = 0;
    uint8_t origTzIdx_ = 20;
};



// ---------------- 恢复出厂设置 ----------------
// 三档: 应用数据(LittleFS + 应用相关 NVS) / 网络数据(WiFi 凭证) /
// 全部恢复(全部 NVS + LittleFS → 重启)。破坏性操作: 需要连按两次
// 确认(3s 内), 防误触。
class FactoryResetPage : public SettingsSubPage {
public:
    const char* pageName() const override { return "Factory"; }
    static FactoryResetPage& instance() { static FactoryResetPage p; return p; }
    void onEnter() override { index_ = 0; confirmArm_ = 0; markDirty(); }
    bool update(uint32_t) override {
        if (confirmArm_ && millis() - confirmArm_ > 3000) {
            confirmArm_ = 0;
            return true;
        }
        return false;
    }
    void render(Display& d) override {
        static const char* EN[ROW_COUNT] = {"Apps data", "Net data", "Everything"};
        static const char* ZH[ROW_COUNT] = {"应用数据", "网络数据", "全部恢复"};
        for (int i = 0; i < ROW_COUNT; ++i) {
            int y = 12 + i * 13;
            bool sel = (i == index_);
            glyph::cardBg(d, y, sel);
            glyph::cardText(d, y, sel, tr(EN[i], ZH[i]));
        }
        d.text(confirmArm_ ? tr("Hold again to confirm", "再长按一次执行")
                           : tr("Hold T+H to confirm", "长按T+H执行"), 4, 52);
        glyph::keyHints(d, true, true);
    }
private:
    FactoryResetPage() = default;
    friend class AppRegistry;
    static constexpr int ROW_COUNT = 3;
    uint8_t rowCount() const override { return ROW_COUNT; }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_SELECT) {
            if (!confirmArm_) {
                confirmArm_ = millis();
                return RESULT_REDRAW;
            }
            execute(index_);
            return RESULT_REDRAW;
        }
        return SettingsSubPage::onKeyPressed(ev);
    }
    void changeValue() override {}

    void execute(uint8_t which) {
        SystemContext& c = os().ctx();
        if (which == 0 || which == 2) {          // 应用数据
            LittleFS.format();
            c.config.setArchNames("");
            c.config.setFreqTable("");
            c.config.setInstalledMask(0);
            c.config.setInt("hs_dodge", 0);
        }
        if (which == 1 || which == 2) {          // 网络数据
            c.config.setWifiSsid("");
            c.config.setWifiPass("");
            WiFi.disconnect();
        }
        if (which == 2) {                        // 全部恢复: 清 NVS → 重启
            c.config.factoryReset();
            os().notify(tr("Factory reset, reboot", "已恢复出厂, 重启中"));
            delay(600);
            ESP.restart();
        }
        confirmArm_ = 0;
        os().notify(tr("Data cleared", "已清除"));
    }

    uint32_t confirmArm_ = 0;
};



// ---------------- 高级设置 ----------------
// 行 ID 表驱动(而非硬编码行号): 社区版 14 行; Pro 零售版
// (POLA_NO_OTA)去掉"固件更新/应用同步/遥测"三行 —— Pro 只由持有者
// 电脑有线刷入更新, 不含任何远程更新/批量管理/遥测通道。
// 新增行只改下表与两处 switch, 行号自动重排, 不会错位。
enum AdvRow : uint8_t {
    AR_RAISE = 0, AR_SAVER, AR_THERMAL,
#if !POLA_NO_OTA
    AR_FW,                     // 固件更新(社区版)
#endif
    AR_DEX, AR_DEEPSLP, AR_ECO,
#if !POLA_NO_OTA
    AR_APPSYNC,                // 应用同步(社区版)
#endif
    AR_LICENSE,
#if !POLA_NO_OTA
    AR_BEAT,                   // 遥测心跳(社区版)
#endif
    AR_AROT, AR_RESET, AR_REBOOT, AR_POWEROFF,
};
struct AdvRowDef { AdvRow id; const char* en; const char* zh; };
// inline: 头文件被多编译单元包含(与 DicePage::MODE_MAX 同款写法)
inline const AdvRowDef ADV_ROWS[] = {
    {AR_RAISE,    "Raise",     "抬手亮屏"},
    {AR_SAVER,    "Saver",     "屏保"},
    {AR_THERMAL,  "Thermal",   "温控降频"},
#if !POLA_NO_OTA
    {AR_FW,       "Firmware",  "固件更新"},
#endif
    {AR_DEX,      "DeX",       "DeX"},
    {AR_DEEPSLP,  "DeepSlp",   "深睡"},
    {AR_ECO,      "Eco",       "极省电"},
#if !POLA_NO_OTA
    {AR_APPSYNC,  "AppSync",   "应用同步"},
#endif
    {AR_LICENSE,  "License",   "授权"},
#if !POLA_NO_OTA
    {AR_BEAT,     "Beat",      "遥测"},
#endif
    {AR_AROT,     "AutoRot",   "自动旋转"},
    {AR_RESET,    "Reset",     "恢复出厂"},
    {AR_REBOOT,   "Reboot",    "重启"},
    {AR_POWEROFF, "Power off", "关机"},
};
static constexpr int ROW_COUNT =
    (int)(sizeof(ADV_ROWS) / sizeof(ADV_ROWS[0]));

class AdvancedSettingsPage : public SettingsSubPage {
public:
    const char* pageName() const override { return "Advanced"; }
    static AdvancedSettingsPage& instance() { static AdvancedSettingsPage p; return p; }

    void onEnter() override {
        index_ = 0;
        editing_ = false;
        SystemContext& c = os().ctx();
        raiseIdx_ = c.config.raiseWake() ? 0 : 1;
        dsIdx_ = c.config.deepSleep() ? 1 : 0;
        ecoIdx_ = c.config.ecoMode() ? 1 : 0;
        saverIdx_ = c.config.saver() ? 0 : 1;
        thermIdx_ = c.config.thermal() ? 0 : 1;
        xkeyIdx_ = (uint8_t)c.config.xKey();
        dexOn_ = DeXServer::instance().active();
#if !POLA_NO_OTA
        beatIdx_ = c.config.telemetry() ? 1 : 0;
#endif
        arotIdx_ = c.config.autoRotate() ? 0 : 1;
        markDirty();
    }

    bool update(uint32_t) override {
#if !POLA_NO_OTA
        if (fwCheckResult != 0) {
            if (fwCheckResult != lastFwRes_) {
                lastFwRes_ = fwCheckResult;
                // 错误结果只走 Toast(转瞬即逝的状态不占常驻行), 值列降噪
                if (fwCheckResult >= 4 && fwCheckResult <= 9)
                    os().notify(fwErrText(fwCheckResult));
                else if (fwCheckResult == 3 || fwCheckResult == 11)
                    os().notify(tr("Downloading...", "下载中..."));
                else if (fwCheckResult == 10) {
                    os().notify(
                        tr("O/H:Update N/L:Cancel", "O+H:更新 N/L:取消"));
                    showChangelog_ = true;
                }
                return true;
            }
            // 状态10(等待确认)不超时自动消失; 其他状态3秒后重置
            if (fwCheckResult != 10 && !fwResTimer_) {
                fwResTimer_ = millis();
            }
            if (fwResTimer_ && (int32_t)(millis() - fwResTimer_) > 3000) {
                fwCheckResult = 0;
                lastFwRes_ = 0;
                fwResTimer_ = 0;
                showChangelog_ = false;
                return true;
            }
        } else {
            lastFwRes_ = 0;
            fwResTimer_ = 0;
            showChangelog_ = false;
        }
#endif // !POLA_NO_OTA
        return false;
    }

    void render(Display& d) override {
#if !POLA_NO_OTA
        if (wheel_) { wheel_->render(d); return; }
        // 更新日志确认界面(全屏)
        if (showChangelog_ && g_otaChangelog[0]) {
            d.text(tr("New Firmware", "固件更新"), 0, 0);
            d.text(tr("Update available:", "发现新版本:"), 0, 12);
            // 逐行展示更新日志(至多4行,自动截断)
            int y = 22, pos = 0, cap = (int)sizeof(g_otaChangelog);
            for (int row = 0; row < 4 && pos < cap; ++row) {
                char line[22];
                int i = 0;
                while (pos < cap && g_otaChangelog[pos] &&
                       g_otaChangelog[pos] != '\n' && i < 20) {
                    if ((uint8_t)g_otaChangelog[pos] >= 0x20)
                        line[i++] = g_otaChangelog[pos];
                    pos++;
                }
                line[i] = 0;
                if (g_otaChangelog[pos] == '\n') pos++;
                if (i > 0) d.text(line, 0, y);
                y += 10;
                if (pos >= cap || !g_otaChangelog[pos] || g_otaChangelog[pos] == '\r') break;
            }
            glyph::keyHints(d, true, true);
            return;
        }
#endif // !POLA_NO_OTA
        // 滚动窗口: 最多 4 行(卡片式)
        int start = (index_ >= 3) ? (int)index_ - 3 : 0;
        if (start > ROW_COUNT - 4) start = ROW_COUNT - 4;
        char value[32];
        char line[24];
        for (int i = 0; i < ROW_COUNT; ++i) {
            int vi = i - start; if (vi < 0 || vi >= 4) continue;
            AdvRow row = ADV_ROWS[i].id;
            value[0] = 0;
            switch (row) {
                case AR_RAISE:
                    snprintf(value, sizeof(value), "%s",
                             tr(raiseIdx_ ? "off" : "on", raiseIdx_ ? "关" : "开"));
                    break;
                case AR_SAVER:
                    snprintf(value, sizeof(value), "%s",
                             tr(saverIdx_ ? "off" : "on", saverIdx_ ? "关" : "开"));
                    break;
                case AR_THERMAL:
                    snprintf(value, sizeof(value), "%s",
                             tr(thermIdx_ ? "off" : "on", thermIdx_ ? "关" : "开"));
                    break;
#if !POLA_NO_OTA
                case AR_FW:
                    // 仅保留进行时/结果态, 错误态由 update() 走 Toast
                    if (fwCheckResult == 1)
                        snprintf(value, sizeof(value), "%s", tr("Checking...", "检查中..."));
                    else if (fwCheckResult == 3 || fwCheckResult == 11)
                        snprintf(value, sizeof(value), "%s", tr("Downloading...", "下载中..."));
                    else if (fwCheckResult == 10)
                        snprintf(value, sizeof(value), "%s", tr("Available!", "有新版本!"));
                    else if (fwCheckResult == 2)
                        snprintf(value, sizeof(value), "%s", tr("Up to date", "已是最新"));
                    else {
                        char srv[32];
                        os().ctx().config.updateServer(srv, sizeof(srv));
                        snprintf(value, sizeof(value), "%.24s",
                                 srv[0] ? srv : tr("unset", "未设置"));
                    }
                    break;
#endif
                case AR_DEX:
                    snprintf(value, sizeof(value), "%s",
                             dexOn_ ? tr("On  :81", "开  :81") : tr("Off", "关"));
                    break;
                case AR_DEEPSLP:
                    snprintf(value, sizeof(value), "%s",
                             tr(dsIdx_ ? "on" : "off", dsIdx_ ? "开" : "关"));
                    break;
                case AR_ECO:
                    snprintf(value, sizeof(value), "%s",
                             tr(ecoIdx_ ? "on" : "off", ecoIdx_ ? "开" : "关"));
                    break;
#if !POLA_NO_OTA
                case AR_APPSYNC:
                    // AppSync: 上次同步结果快照（同步动作由 EV_SELECT 触发）
                    snprintf(value, sizeof(value), "%s",
                             appSyncRes_ == 0 ? tr("ready", "就绪")
                           : appSyncRes_ > 0 ? "OK"
                           : tr("busy/err", "同步中"));
                    break;
#endif
                case AR_LICENSE: {
                    // License: 当前档位(社区版/Pro, 两档体系见 docs/版本体系.md)
                    static const char* TIERS[] = {"Community", "Pro"};
                    static const char* TIERS_ZH[] = {"社区版", "Pro"};
                    license::ensureLoaded(os().ctx().config);
                    uint8_t t = license::tier();
                    snprintf(value, sizeof(value), "%s", tr(TIERS[t], TIERS_ZH[t]));
                    break;
                }
#if !POLA_NO_OTA
                case AR_BEAT:
                    snprintf(value, sizeof(value), "%s",
                             tr(beatIdx_ ? "on" : "off", beatIdx_ ? "开" : "关"));
                    break;
#endif
                case AR_AROT:
                    snprintf(value, sizeof(value), "%s",
                             tr(arotIdx_ == 0 ? "on" : "off", arotIdx_ == 0 ? "开" : "关"));
                    break;
                case AR_RESET:
                case AR_REBOOT:
                case AR_POWEROFF:
                    snprintf(value, sizeof(value), "%s", ">");
                    break;
            }
            int y = 12 + vi * 13;
            bool sel = (i == index_);
            glyph::cardBg(d, y, sel);
            glyph::cardValue(d, y, sel, value);
            snprintf(line, sizeof(line), "%s", tr(ADV_ROWS[i].en, ADV_ROWS[i].zh));
            // 限宽: 标题不得越过右侧行值(此前文字顶出卡片/相撞)
            glyph::cardText(d, y, sel, line, 5,
                            120 - d.textWidth(value));
        }
        glyph::keyHints(d, true, true);
    }

private:
    AdvancedSettingsPage() = default;
    friend class AppRegistry;

#if !POLA_NO_OTA
    // 固件检查错误码 → 提示文案（4=未设服务器 5=无WiFi 6=连不上
    // 7=响应异常 8=下载失败 9=固件服务器未运行, 见 DeltaUpdate.h）
    const char* fwErrText(int r) {
        switch (r) {
            case 4: return tr("No update server", "未设更新服务器");
            case 5: return tr("No WiFi", "WiFi未连接");
            case 6: return tr("Can't connect", "连接失败");
            case 7: return tr("Bad reply", "响应异常");
            case 8: return tr("DL fail", "下载失败");
            case 9: return tr("No FW Server", "固件服务器未运行");
        }
        return "";
    }
#endif

    uint8_t rowCount() const override { return ROW_COUNT; }

    PageResult onKeyPressed(char ev) override {
#if !POLA_NO_OTA
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                if (wheelKind_ == 2) {
                    // 遥测地址录入完成 → 打开心跳并保存
                    os().ctx().config.setTelemetryUrl(wheel_->text());
                    os().ctx().config.setTelemetry(true);
                    beatIdx_ = 1;
                    os().notify(tr("Heartbeat on", "遥测已开启"));
                } else {
                    os().ctx().config.setUpdateServer(wheel_->text());
                }
                wheel_ = nullptr;
                return RESULT_REDRAW;
            }
            if (r == 'C') {
                wheel_ = nullptr;
                return RESULT_REDRAW;
            }
            return RESULT_REDRAW;
        }
        // 更新日志确认界面: O+H 更新, N+L 或 BACK 取消
        if (showChangelog_) {
            if (ev == EV_SELECT_HOLD) {
                showChangelog_ = false;
                confirmFirmwareUpdate();
                return RESULT_REDRAW;
            }
            if (ev == EV_BACK) {
                cancelFirmwareUpdate();
                showChangelog_ = false;
                return RESULT_REDRAW;
            }
            return RESULT_IGNORED;
        }
#endif // !POLA_NO_OTA
        if (ev == EV_SELECT) {
            switch (ADV_ROWS[index_].id) {
#if !POLA_NO_OTA
                case AR_FW: {   // 固件更新: 有服务器直接检查, 无则进入轮盘输入
                    char srv[40];
                    os().ctx().config.updateServer(srv, sizeof(srv));
                    if (srv[0]) {
                        startFirmwareCheck();
                    } else {
                        // 字符集含小写域名/端口: 支持 pola.local:8080 /
                        // upd.example.com 等写法, 不再局限于纯 IP
                        os().ctx().openUpdatePairing();   // 2min 授权窗口
                        wheel_ = new (&srvWheel_) WheelInput(
                            tr("Update Server", "更新服务器"),
                            "0123456789abcdefghijklmnopqrstuvwxyz-.:", 32);
                        wheelKind_ = 1;
                    }
                    return RESULT_REDRAW;
                }
#endif
                case AR_LICENSE:     // 授权管理: 设备号 / 档位 / 离线激活码录入
                    os().switchPage(&LicensePage::instance());
                    return RESULT_IGNORED;
                case AR_AROT:    // 自动旋转开关
                    arotIdx_ = 1 - arotIdx_;
                    return RESULT_REDRAW;
                case AR_RESET:    // 恢复出厂: 应用/网络/全部三档
                    os().switchPage(&FactoryResetPage::instance());
                    return RESULT_IGNORED;
                case AR_REBOOT:   // 系统级重启
                    os().systemReboot();
                    return RESULT_REDRAW;
                case AR_POWEROFF: // 系统级关机(深睡, 触摸 P 键开机)
                    os().systemPowerOff();
                    return RESULT_REDRAW;
#if !POLA_NO_OTA
                case AR_BEAT: {   // 遥测心跳: 默认关; 开启时若无地址先录入
                    if (beatIdx_ == 0) {
                        char url[80] = "";
                        os().ctx().config.telemetryUrl(url, sizeof(url));
                        if (!url[0]) {
                            wheel_ = new (&beatWheel_) WheelInput(
                                tr("Beat URL", "遥测地址"),
                                "0123456789abcdefghijklmnopqrstuvwxyz./:-_",
                                40);
                            wheelKind_ = 2;
                        } else {
                            os().ctx().config.setTelemetry(true);
                            beatIdx_ = 1;
                            os().notify(tr("Heartbeat on", "遥测已开启"));
                        }
                    } else {
                        os().ctx().config.setTelemetry(false);
                        beatIdx_ = 0;
                        os().notify(tr("Heartbeat off", "遥测已关闭"));
                    }
                    return RESULT_REDRAW;
                }
#endif
                case AR_DEX:     // DeX 浏览器投屏
                    if (!dexOn_) {
                        os().switchPage(&DeXPage::instance());
                        dexOn_ = true;
                    } else {
                        DeXServer::instance().stop();
                        dexOn_ = false;
                        os().notify(tr("DeX off", "DeX 已关闭"));
                    }
                    return RESULT_REDRAW;
#if !POLA_NO_OTA
                case AR_APPSYNC: {   // 应用同步: 拉清单→比对版本→下载安装资源包
                    char srv[32];
                    os().ctx().config.updateServer(srv, sizeof(srv));
                    if (!srv[0]) {
                        os().notify(tr("Set server first", "请先设置更新服务器"));
                    } else {
                        os().notify(tr("Syncing...", "同步中..."));
                        int r = appsync::sync(srv);
                        appSyncRes_ = (int8_t)r;
                        if (r > 0) {
                            char msg[22];
                            snprintf(msg, sizeof(msg), "%s %d",
                                     tr("Updated", "已更新"), r);
                            os().notify(msg);
                            g_chatUserDictLoaded = 0;   // 词典重新挂载
                        } else if (r == 0)
                            os().notify(tr("Up to date", "已是最新"));
                        else if (r == -2)
                            os().notify(tr("No WiFi", "WiFi未连接"));
                        else if (r == -3)
                            os().notify(tr("No manifest", "清单拉取失败"));
                        else
                            os().notify(tr("No server", "未连上服务器"));
                    }
                    return RESULT_REDRAW;
                }
#endif
                default: break;
            }
        }
        return SettingsSubPage::onKeyPressed(ev);
    }

    void changeValue() override {
        switch (ADV_ROWS[index_].id) {
            case AR_RAISE:   raiseIdx_ = 1 - raiseIdx_; break;
            case AR_SAVER:   saverIdx_ = 1 - saverIdx_; break;
            case AR_THERMAL: thermIdx_ = 1 - thermIdx_; break;
            case AR_DEEPSLP: dsIdx_ = 1 - dsIdx_; break;
            case AR_ECO:     ecoIdx_ = 1 - ecoIdx_; break;
            case AR_AROT:    arotIdx_ = 1 - arotIdx_; break;
            default: break;  // 固件更新/DeX/应用同步由 EV_SELECT 直接触发
        }
    }
    void saveAll() override {
        SystemContext& c = os().ctx();
        c.config.setRaiseWake(raiseIdx_ == 0);
        c.config.setSaver(saverIdx_ == 0);
        c.config.setThermal(thermIdx_ == 0);
        c.config.setXKey(xkeyIdx_);
        c.config.setDeepSleep(dsIdx_ == 1);
        c.config.setEcoMode(ecoIdx_ == 1);
        c.config.setAutoRotate(arotIdx_ == 0);
        extern char g_chatKey[5];
        strncpy(g_chatKey, xkey(xkeyIdx_), 4);
    }

    static const char* xkey(uint8_t i) {
        static const char* const K[4] = {"pola", "pola1", "pola2", "pola3"};
        return K[i & 3];
    }

    uint8_t raiseIdx_ = 0, saverIdx_ = 0, thermIdx_ = 0, xkeyIdx_ = 0,
            dsIdx_ = 0, ecoIdx_ = 0, arotIdx_ = 0;
    bool dexOn_ = false;
#if !POLA_NO_OTA
    uint8_t beatIdx_ = 0;
    int8_t appSyncRes_ = 0;
    uint8_t lastFwRes_ = 0;
    uint32_t fwResTimer_ = 0;
    bool showChangelog_ = false;
    WheelInput* wheel_ = nullptr;
    uint8_t wheelKind_ = 0;               // 1=更新服务器 2=遥测地址
    alignas(WheelInput) uint8_t srvWheel_[sizeof(WheelInput)];
    alignas(WheelInput) uint8_t beatWheel_[sizeof(WheelInput)];
#endif
};



// ---------------- 主入口 ----------------
class SettingsPage : public PolaPage {
public:
    const char* pageName() const override { return "Settings"; }
    static SettingsPage& instance() { static SettingsPage p; return p; }

    void onEnter() override { index_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_PY_HOLD) return RESULT_POP;
        if (ev == EV_SELECT_HOLD) {           // 长按T+H 打开子页(滑动页统一)
            if (index_ == 0) os().switchPage(&DisplaySettingsPage::instance());
            else if (index_ == 1) os().switchPage(&SystemSettingsPage::instance());
            else if (index_ == 2) os().switchPage(&NetworkPage::instance());
            else os().switchPage(&AboutPage::instance());
            return RESULT_IGNORED;
        }
        if (ev == EV_SELECT || ev == EV_CONFIRM) return RESULT_IGNORED;
        if (ev == EV_NAV_NEXT || ev == EV_SLIDE_NEXT) {
            index_ = (index_ + 1) % ROW_COUNT; return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS || ev == EV_SLIDE_PREVIOUS) {
            index_ = (index_ + ROW_COUNT - 1) % ROW_COUNT; return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        static const char* EN[ROW_COUNT] = {"Display", "System", "Network", "About"};
        static const char* ZH[ROW_COUNT] = {"显示", "系统", "网络", "关于"};
        for (int i = 0; i < ROW_COUNT; ++i) {
            int y = 12 + i * 13;
            bool sel = (i == index_);
            glyph::cardBg(d, y, sel);
            glyph::cardText(d, y, sel, tr(EN[i], ZH[i]));
        }
        glyph::keyHints(d, true, true);
    }

private:
    SettingsPage() = default;
    friend class AppRegistry;

    static constexpr int ROW_COUNT = 4;
    uint8_t index_ = 0;
};

// DisplaySettingsPage::saveAll 定义（引用自身成员，置于类外）
void DisplaySettingsPage::saveAll() { persist(); }

void openAdvancedSettings() {
    os().switchPage(&AdvancedSettingsPage::instance());
}

} // namespace pola