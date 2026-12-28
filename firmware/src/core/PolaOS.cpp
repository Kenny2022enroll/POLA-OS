// ============================================================
// 文件: firmware/src/core/PolaOS.cpp
// 用途: 内核实现（对应 core/kernel.py Kernel.run/step/_dispatch/
//   _render/_draw_transition/_enter_sleep/_exit_sleep + boot.py Boot）。
// Python→C++ 关键转换点均在注释中标出。
// ============================================================
#include "core/PolaOS.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <esp_sleep.h>
#include <driver/touch_pad.h>
#include <U8g2lib.h>
#include "core/Lang.h"
#include "core/DeltaUpdate.h"
#include "core/OtaHealth.h"
#include "core/ExamCtrl.h"      // 考试/锁定模式: 社区版桩 / Pro 闭源实现(pro/)
#include "core/Trans3D.h"
#if POLA_EDITION_PRO
#include "../pro/ProBoot.h"     // Pro 专属开机动画(闭源, 仅私有仓库存在)
#endif
#include "services/License.h"
#include "services/Heartbeat.h"
#include "ui/pages/DeXPairPage.h"
#include "ui/pages/LicensePage.h"
#include "ui/pages/ChatPage.h"
#include "ui/pages/StorePage.h"
#include "hal/BleNotify.h"
#include "ui/pages/HomePage.h"
#include "ui/pages/TimerPage.h"
#include "ui/pages/PomodoroPage.h"
#include "ui/pages/StopwatchPage.h"
#include "ui/pages/NotificationsPage.h"
#include "ui/pages/OnboardingPage.h"
#include "ui/pages/ControlCenterPage.h"
#include "ui/pages/DeXPage.h"
#include "ui/pages/AssistantPage.h"
#include "services/DeXServer.h"

namespace pola {

// ---------------- 装配（对应 Boot.__init__） ----------------
// 开机 LOGO: "POLA OS" 点格文字(初版样式) —— 3×5 点阵字形, 与锁屏
// 大时钟同一点格语言; 每格 4×4 实块 + 1px 间距, 伴随屏幕渐亮。
// 经 bootSplash() 在上电瞬间最先调用, 仅此一次。
static const uint8_t LOGO_GLYPH[6][5] = {   // P O L A S(空格另计)
    {0b111, 0b101, 0b111, 0b100, 0b100},    // P
    {0b111, 0b101, 0b101, 0b101, 0b111},    // O
    {0b100, 0b100, 0b100, 0b100, 0b111},    // L
    {0b111, 0b101, 0b111, 0b101, 0b101},    // A
    {0b111, 0b100, 0b111, 0b001, 0b111},    // S
};
static const char LOGO_TEXT[7] = {'P', 'O', 'L', 'A', ' ', 'O', 'S'};

void PolaOS::showBootLogo() {
    U8G2& u = display_.u8g2();
    u.setFont(u8g2_font_wqy12_t_pola);
    constexpr int CELL = 3;

    // 收集所有应从亮起的格点坐标
    struct Dot { int x, y; };
    Dot dots[90];
    int nDots = 0;
    int x0 = (128 - (6 * 4 * CELL + CELL)) / 2;
    int y0 = 24;
    int gx = x0;
    for (int k = 0; k < 7; ++k) {
        char c = LOGO_TEXT[k];
        if (c != ' ') {
            int g = (c == 'P') ? 0 : (c == 'O') ? 1 : (c == 'L') ? 2
                  : (c == 'A') ? 3 : 4;
            for (int r = 0; r < 5; ++r)
                for (int col = 0; col < 3; ++col)
                    if (LOGO_GLYPH[g][r] & (1u << (2 - col)))
                        dots[nDots++] = {gx + col * CELL, y0 + r * CELL};
        }
        gx += 4 * CELL;
    }

    // Fisher-Yates 洗牌 → 随机逐点点亮
    for (int i = nDots - 1; i > 0; --i) {
        int j = esp_random() % (i + 1);
        Dot t = dots[i]; dots[i] = dots[j]; dots[j] = t;
    }

    // 逐点随机点亮 + 同步渐亮
    for (int step = 1; step <= nDots; ++step) {
        display_.setBrightness(ctx_.power.brightness * step / nDots);
        display_.beginFrame();
        for (int i = 0; i < step; ++i)
            u.drawBox(dots[i].x, dots[i].y, CELL - 1, CELL - 1);
        display_.endFrame();
        delay(12);
    }

    // 版次收尾: 仅 Pro 版播放专属开机动画(社区版保持无标签的既有
    // 行为)。实现位于私有仓库 firmware/src/pro/ProBoot.cpp(闭源)——
    // 开源侧只有这一个调用点(契约见 ExamCtrl.h 同款模式)。
#if POLA_EDITION_PRO
    proboot::playFinale(display_);
#endif
    delay(700);
    
    // 保存 logo 帧到快照缓冲, 供后续与主界面交叉过渡
    uint8_t* buf = display_.buffer();
    memcpy(transSnap_, buf, sizeof(transSnap_));
    
    display_.setBrightness(ctx_.power.brightness);
    u.setFont(u8g2_font_wqy12_t_pola);
}

// 一通电立刻亮: 显示屏初始化 + LOGO 渐亮动画最优先执行
// (main.cpp 在六指安全模式检测/NVS/传感器/网络之前调用)
void PolaOS::bootSplash() {
    display_.init();
    showBootLogo();
    bootShown_ = true;
}

void PolaOS::setup(bool safeMode) {
    // OTA 启动健康检查(模式4): 挂起槽连续 3 次启动未见健康确认 →
    // 切回另一槽重启。必须在任何外设/网络初始化之前执行。
    // (Pro 零售版无 OTA: 只用有线刷入, 无挂起槽概念, POLA_NO_OTA 剔除)
#if !POLA_NO_OTA
    if (otahealth::bootCheck()) {
        delay(300);
        esp_restart();
    }
#endif
    ctx_.safeMode = safeMode;
    ctx_.config.init();
    license::loadFromNvs(ctx_.config);      // 授权状态载入(模式1)
    ctx_.clock.init(ctx_.config.tzHours());
    ctx_.power.setBrightness(ctx_.config.brightness());
    ctx_.battery.init();
    ctx_.ambient.init();
    lang::set((uint8_t)ctx_.config.lang());

    // OTA更新日志恢复: 从NVS读取上次OTA的更新日志(如有)
    // (Pro 零售版无 OTA, 整块剔除; g_otaChangelog 定义在 DeltaUpdate.cpp,
    //  该 TU 在 Pro 构建中被 src_filter 排除, 故此处引用必须门控)
#if !POLA_NO_OTA
    {
        char logBuf[512] = {};
        ctx_.config.getString(logBuf, sizeof(logBuf), "ota_log", "");
        if (logBuf[0]) {
            strncpy(g_otaChangelog, logBuf, sizeof(g_otaChangelog) - 1);
            g_otaChangelog[sizeof(g_otaChangelog) - 1] = 0;
            // 显示后清除NVS(避免每次开机都显示)
            ctx_.config.setString("ota_log", "");
        }
    }
#endif

    // 开机自动重连 WiFi（全异步）: 仅在已存凭证时开启射频；
    // setAutoReconnect 让断线后由 WiFi 任务自动重连，不占内核时间。
    // 射频延迟启动: 电池供电时, 开机瞬间的 WiFi 连接 + BLE 广播浪涌
    // 易触发欠压复位(表现为"用拓展板电池系统不启动") → 推迟到开机
    // 2.5s 后再启动(见 tick)。
    {
        char ssid[16], pass[40];
        ctx_.config.wifiSsid(ssid, sizeof(ssid));
        wifiCred_ = ssid[0] != 0;
        if (wifiCred_) {
            ctx_.config.wifiPass(pass, sizeof(pass));
            strncpy(wifiSsid_, ssid, sizeof(wifiSsid_) - 1);
            wifiSsid_[sizeof(wifiSsid_) - 1] = 0;
            strncpy(wifiPass_, pass, sizeof(wifiPass_) - 1);
            wifiPass_[sizeof(wifiPass_) - 1] = 0;
            WiFi.mode(WIFI_STA);
            WiFi.setAutoReconnect(true);
        } else {
            // 无凭证: 仍保持 STA 空载(不发起连接)。lwIP 栈必须就绪 ——
            // DeltaUpdate/聊天等 TCP/UDP 服务无条件启动, 若从未初始化
            // 网络栈会触发 lwip "Invalid mbox" 断言重启(无凭证开机
            // 曾表现为启动循环, 恢复出厂后必现)
            WiFi.mode(WIFI_STA);
            Serial.println("[boot] WiFi idle (no credentials)");
        }
    }

    if (!bootShown_) {          // bootSplash 未被提前调用时兜底
        display_.init();
        showBootLogo();
    }
    // 夜间主题（整屏反色）在第一帧前生效 —— poweron 会复位面板，故仅此处一次
    nightApplied_ = nightActive();
    if (nightApplied_) display_.setInvert(true);
    ctx_.battery.probeExt();    // 拓展板电量探测(I2C, 核1, 显示总线就绪后)

    events_.init();
    apps_.load(safeMode);

    // 板卡代际识别（v1→v3 适配; Wire 已由 display_.init() 就绪。
    // 探测结果缓存后供 AccelSensor/MagSensor 门面与 Health 页复用）
    const BoardCaps& caps = boardCaps();
    Serial.printf("[boot] Board %s: accel=%s mag=%s\r\n",
                  caps.gen, accelName(caps.accel), magName(caps.mag));

    // 扩展子系统: 抬手亮屏传感器 / BLE 通知
    // (Pro 零售版不启动 OTA/增量更新/更新服务器发现: POLA_NO_OTA)
    if (!safeMode) {
        accel_.init();
#if !POLA_NO_OTA
        startDeltaUpdate();       // 块级增量 OTA 服务 (:3233)
        startDiscoveryListener(); // UDP 发现: 接收管理器广播的更新服务器 IP (:3234)
#endif
        startChatTask();          // 板间通讯 UDP 接收 (:45678)
    }

    // 核0: 输入采样任务(4ms) + 传感器低频任务
    startInputTask(input_, events_);
    xTaskCreatePinnedToCore(sensorTaskFunc, "pola_sens", 2048, this,
                            1, nullptr, 0);

    statusBar_.bind(&ctx_.clock, &ctx_.battery, &input_, safeMode);

    // 深睡唤醒: 结算跨睡眠的计时器(到点 → 完成态 + 提醒; 中途醒 → 续跑)
    TimerPage::restoreFromSleep();

    // 桌面入栈（首启动画: 空栈 push 无转场）
    nav_.push(&HomePage::instance());
    if (TimerPage::sleepFiredPending())
        nav_.push(&TimerPage::instance());    // onEnter 消费完成态并提醒
#if !POLA_NO_OTA
    if (otahealth::consumeRollbackNotice())
        notify(tr("Rolled back to previous firmware", "固件已自动回滚"));
#endif
    if (!safeMode && !ctx_.config.onboarded())
        nav_.push(&OnboardingPage::instance());
    if (safeMode) notify(tr("Booted in SAFE MODE", "已进入安全模式"));

    // 首帧手动亮度；自动亮度由传感器任务+内核管道接管
    display_.setBrightness(ctx_.config.brightness());

    // 归档状态持久化（名称寻址）: 载回归档应用名称列表并解析成掩码;
    // 旧版本数据是位掩码, 首次升级时迁移为名称列表 (OTA 增删应用不再错位)
    if (ctx_.config.hasArchNames()) {
        char names[96] = "";
        ctx_.config.archNames(names, sizeof(names));
        for (char* p = strtok(names, ","); p; p = strtok(nullptr, ",")) {
            int8_t id = apps_.findName(p);
            if (id >= 0) ctx_.archivedMask |= (1UL << id);
        }
    } else {
        ctx_.archivedMask = (uint32_t)ctx_.config.installedMask();
        persistArchivedNames();               // 迁移: 掩码 → 名称列表
    }
    loadFreqTable();                          // 启动频率统计（名称寻址）
    applyHintsMode();                         // 渐进披露: footer 提示可见性
    input_.setHoldScale((int8_t)ctx_.config.holdAdj());  // 长按阈值偏好
    
    // 开机过渡动画: logo 从清晰→模糊, 主界面从模糊→清晰的交叉淡入淡出
    if (bootShown_ && ctx_.config.transAnim()) {
        renderBootTransition();
    }
    
    lastFrameMs_ = millis();
    busyUntil_ = millis() + 2000;      // 开机后保持快速率 2s（对应 busy_until）
}

// ---------------- 主循环节拍 ----------------
// 帧同步机制（替代 delay 的核心）:
//   在事件队列上带超时阻塞 —— 有输入立即醒、无输入精确睡到下一帧。
void PolaOS::tick() {
    // 射频延迟启动(2.5s): 缓解电池供电时的开机浪涌(见 setup 注释)。
    // BLE 广播 + WiFi 连接是开机阶段最大的电流尖峰来源。
    if (!radioUp_ && millis() > 2500) {
        radioUp_ = true;
        if (!ctx_.safeMode) {
            startBle();
            // WiFi+BLE共存: 必须在BLE启动后重新设置modem sleep
            // BLE初始化会覆盖WiFi的电源管理设置, 导致abort
            esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
#if !POLA_NO_OTA
            startOta();            // Pro 零售版无 OTA(只用有线刷入)
#endif
        }
        Serial.println("[boot] BLE up");
    }
    // WiFi 再延 2.5s(BLE 之后): 拓展板电池供电时, BLE+WiFi 同帧启动
    // 的电流尖峰会触发欠压复位("拓展板供电不断重启"根因之一);
    // 供电在位时同时降 TX 功率削峰
    if (radioUp_ && !wifiUp_ && millis() > 5000) {
        wifiUp_ = true;
        if (!ctx_.safeMode && wifiCred_) {
            WiFi.begin(wifiSsid_, wifiPass_);
            // WiFi+BLE共存: 必须保持MIN_MODEM, 不能用NONE
            // (BLE已初始化, 用NONE会触发abort)
            esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
            Serial.println("[boot] WiFi up");
        }
    }
    // NTP 校时: 联网即同步(独立于 OTA; Pro 零售版同样需要)。
    // WiFi 重连(断线再连)时 ntpStarted_ 已置位不重复发起 —— SNTP
    // 内部自行重试, 无需应用层干预。
    if (!sleeping_) ensureNtpStarted();
    // 睡眠中暂停后台网络泵(HTTP 检查/遥测/导出) —— 省电, 也避免
    // 低速时钟下的长阻塞任务干扰唤醒路径
    if (!sleeping_) {
#if !POLA_NO_OTA
        pumpOta();                              // OTA 心跳: 全路径保活(含屏保/睡眠)
        if (!saver_) pumpFwCheck();              // 固件自检: 锁屏/屏保中暂停
        heartbeat::pump();                      // 匿名遥测心跳(默认关, 模式5)
#endif
        ChatPage::pumpExport();                 // 聊天导出服务器泵(不依赖页面活动)
        ChatPage::pumpNotify();                 // 新消息 → 系统通知(Toast+通知环)
        ChatPage::pumpPeerNotify();             // 对方上线 → 系统通知
    }
    pumpDeXCommands();                          // DeX 配对审批 + 考试指令
#if !POLA_NO_OTA
    otahealth::confirmHealthy();                // OTA 挂起槽 60s 健康确认(模式4)
#endif
    // 屏幕自动旋转: 每 ~400ms 检测一次加速度计方向 (millis计时, 不受帧率影响)
    {
        bool autoRot = ctx_.config.autoRotate();
        static bool wasAutoRot_ = true;          // 上一次的开关状态
        if (!autoRot && wasAutoRot_) {
            // 用户关闭自动旋转 → 强制恢复到正常方向
            if (rotation_ != 0) {
                rotation_ = 0;
                display_.setRotation(0);
            }
        }
        wasAutoRot_ = autoRot;
        if (autoRot && accel_.ok() && !sleeping_) {
            uint32_t ms = millis();
            if (ms - lastRotateMs_ >= 400 || lastRotateMs_ == 0) {
                lastRotateMs_ = ms;
                int8_t acc[3];
                accel_.read(acc[0], acc[1], acc[2]);
                uint8_t rot = AccelSensor::orientation(acc, rotation_);
                if (rot != rotation_) {
                    rotation_ = rot;
                    display_.setRotation(rot);
                }
            }
        }
    }
    uint32_t now = millis();
    // 睡眠中保持 40ms 心跳让 observeWake 累计 dt（对应 Python 睡眠不停快轮询）
    uint32_t interval = sleeping_ ? 40 : frameInterval_;
    int32_t wait = (int32_t)(lastFrameMs_ + interval) - (int32_t)now;
    if (wait < 0) wait = 0;

    char ev;
    bool gotEvent = false;
    if (events_.pop(ev, (uint32_t)wait)) {
        gotEvent = true;
        do {
            // 唤醒事件抑制窗: 唤醒后 600ms 内的输入是"抬腕/唤醒触摸"
            // 的和弦回声 —— 直接丢弃, 否则 T+H 回声会误开第一个应用
            if (millis() < wakeInputIgnoreUntil_) continue;
            handleEvent(ev);
        } while (events_.pop(ev, 0));
    }

    now = millis();
    if ((int32_t)(now - lastFrameMs_) >= (int32_t)interval
        || (gotEvent && sleeping_)) {           // 事件可即刻唤醒睡眠帧
        uint32_t dt = now - lastFrameMs_;
        if (dt > 250) dt = 250;                 // 防御异常大 dt
        lastFrameMs_ = now;
        stepFrame(dt);
    }
}

// ---------------- 事件分发（对应 Kernel._dispatch） ----------------
void PolaOS::handleEvent(char ev) {
    char ev0 = ev;                              // 原始手势(选中动画方向判定)
    if (sleeping_) return;                      // 睡眠中事件仅作唤醒信号

    // 滑动冷却: 一次手势只消费一个滑动事件, 其余在冷却窗内丢弃
    if (ev == EV_SLIDE_NEXT || ev == EV_SLIDE_PREVIOUS) {
        uint32_t now = millis();
        if (now < slideCooldownUntil_) return;
        slideCooldownUntil_ = now + 250;        // 250ms 冷却(更跟手)
    } else {
        slideCooldownUntil_ = 0;                // 非滑动事件重置冷却
    }

    PolaPage* page = nav_.current();
    if (!page) return;

    // 考试/锁定模式(模式3): 锁定在指定应用内 —— 语音助手静音、
    // 不得弹到锁定层以下(A+B 控制中心仍可用, 里面只剩"考试关闭"PIN 行)
    // (状态查询走 exam:: 接口: 社区版恒 false, Pro 为闭源实现)
    if (exam::active()) {
        if (ev == EV_GLOBAL_ON) return;
        if ((ev == EV_BACK || ev == EV_PY_HOLD) && nav_.depth() <= exam::lockedDepth())
            return;
    }

    // 中文输入法活动时接管 O+N 长按(字母组 4), 不触发语音助手
    if (ev == EV_GLOBAL_ON && page->imeChord()) {
        page->onKeyPressed(ev);
        return;
    }

    // 全局 A+B 和弦 → 统一暂缓到松开判定短按/长按
    if (ev == EV_GLOBAL_AB
        && strcmp(page->pageName(), "ControlCenter") != 0
        && strcmp(page->pageName(), "DeX") != 0) {
        abPendingIsland_ = true;
        return;
    }

    // 全局 O+N 长按 → 语音助手覆盖层（浮层语义同控制中心）
    if (ev == EV_GLOBAL_ON
        && strcmp(page->pageName(), "Assistant") != 0
        && strcmp(page->pageName(), "ControlCenter") != 0
        && strcmp(page->pageName(), "DeX") != 0) {
        switchPage(&AssistantPage::instance(), TS_RISE);
        return;
    }

    // 统一操作逻辑（桌面页除外，桌面有自有手势语义）:
    //   滑动 = 选择/移动    长按T+H = 确认    长按P+Y = 退出
    //   O/N = 应用自定义
    bool raw = page->rawEvents();            // 游戏等豁免页
    const char* pn = page->pageName();
    bool desktopLike = strcmp(pn, "Home") == 0
                    || strcmp(pn, "Library") == 0   // APP库: 滑动翻格/长按语义
                    || strcmp(pn, "Settings") == 0; // 设置: 长按T+H 打开子页
    if (page->teachEvents()) {
        // 教学页(引导/手势练习): 原始手势直通不消解 —— 教的正是
        // 原始手势本身, 游戏路径的"长按弹栈/短按悬置"会破坏教学判定
    } else if (!raw) {
        // 统一交互(最终版): 确认等系统级动作一律长按触发 —— 短按
        // T+H / 轻触 O+N 在内核层吞掉; 桌面页(Home/Library/Settings)
        // 的短按 P+Y 也吞掉, 其余页面短按 P+Y 返回走长按(PY_HOLD 翻译)
        if (ev == EV_SELECT || ev == EV_CONFIRM) return;
        if (!desktopLike) {
            if (ev == EV_BACK) return;        // 返回 = 长按P+Y
            switch (ev) {
                case EV_SLIDE_NEXT:
                    if (strcmp(page->pageName(), "2048") != 0)
                        ev = EV_NAV_PREVIOUS;     // 应用内滑动方向与选中项对齐
                    break;
                case EV_SLIDE_PREVIOUS:
                    if (strcmp(page->pageName(), "2048") != 0)
                        ev = EV_NAV_NEXT;
                    break;
                case EV_SELECT_HOLD:      ev = EV_SELECT; break;
                case EV_PY_HOLD:          ev = EV_BACK; break;   // 长按退出
                default: break;
            }
        }
    } else if (raw) {
        // raw 页(游戏)与系统手势冲突消解:
        //   滑动仍翻译为 NAV(方向) — 游戏只收 NAV/和弦事件;
        //   P+Y 和弦: 短按(松开前未达长按阈值) = 上方向,
        //             长按 = 退出;
        //   T+H 和弦: 短按 = 暂停/确认(吞掉瞬时 SELECT),
        //             长按 = SELECT_HOLD 方向事件 (吞掉瞬时 SELECT)
        switch (ev) {
            case EV_SLIDE_NEXT:       ev = EV_NAV_PREVIOUS; break;  // 与应用内滑动方向一致
            case EV_SLIDE_PREVIOUS:   ev = EV_NAV_NEXT; break;
            case EV_BACK:
                pendingBackExit_ = true;
                return;
            case EV_PY_HOLD:
                pendingBackExit_ = false;     // 长按 → 退出
                nav_.pop();
                input_.armWakeLock();
                return;
            case EV_PY_RELEASE:
                if (pendingBackExit_) {       // 短按 → 上方向(游戏内)
                    pendingBackExit_ = false;
                    ev = EV_PY_HOLD;
                    break;
                }
                return;
            case EV_SELECT:
                // 悬置: 等待长按判定。滑动滚过 T+H 不悬置 —— 否则松手
                // 会被误判为短按, 游戏中表现为"滑动时总误触发暂停"
                if (tickDiff(millis(), input_.lastSlideMs) > 300)
                    pendingSelect_ = true;
                return;
            case EV_SELECT_HOLD:
                pendingSelect_ = false;       // 长按 → 方向, 取消短按
                break;
            case EV_SELECT_RELEASE:
                if (pendingSelect_) {         // 短按 → 确认(转 EV_SELECT 发给游戏)
                    pendingSelect_ = false;
                    ev = EV_SELECT;           // 转译后下发
                    break;
                }
                break;   // 长按松手: 原样下发(迷宫靠它停止行走)
            default: break;
        }
    }

    PageResult r = page->onKeyPressed(ev);
    if (r == RESULT_REDRAW && ev0 == EV_SELECT) {
        // 长按确认反馈: 内容向下轻按 3px 再回弹(~90ms), 类似按压手感
        navAnimDir_ = 1;
        navAnimT0_ = millis();
    }
    if (r == RESULT_POP) {
        nav_.pop();
        PolaPage* cur = nav_.current();
        if (cur) cur->markDirty();
        // 吞掉本次手势余下事件: 弹栈的 P+Y 不得再触发下层页面的 PY_HOLD
        input_.armWakeLock();
    } else if (r == RESULT_REDRAW) {
        page->markDirty();
    }
}

// ---------------- 帧步进（对应 Kernel.step） ----------------
// 电源三态: ACTIVE → (空闲 timeout/2) → SAVER 屏保大时钟 → (空闲 timeout)
// → SLEEP。睡眠中输入或"抬手"唤醒。
void PolaOS::stepFrame(uint32_t dt) {
    // 增量更新进度条: 最高优先级，覆盖睡眠/屏保/所有页面。
    // deltaTask 在核0 写 flash，核1 此处渲染进度，两端互不阻塞。
    if (deltaActive) {
        // 从睡眠/屏保中恢复面板电源（否则 OLED 不亮）
        if (sleeping_) exitSleep();
        if (saver_) {
            saver_ = false;
            display_.setBrightness(ctx_.power.brightness);
        }
        // 每帧强制重绘进度条（进度变化由 volatile deltaProgress 驱动）
        display_.beginFrame();
        renderDeltaProgress(display_);
        display_.endFrame();
        // 重置空闲计时防止再次进入睡眠
        ctx_.power.resetIdle();
        return;
    }

    bool inputActive = input_.activityFlag;     // 核0 自上帧累积的活动标志
    input_.activityFlag = false;
    // 底栏迷你提示自动隐藏: 触摸后保持可见 5s, 无操作即淡出。
    // 可见性翻转时必须主动标脏 —— 静态页面没有其他重绘来源,
    // 否则旧提示永远留在屏上(此前"自动隐藏不生效"的原因)
    if (inputActive || input_.states != 0) lastTouchMs_ = millis();
    bool hintsShown = lastTouchMs_ == 0
        || (int32_t)(millis() - lastTouchMs_) < cfg::HINTS_HIDE_MS;
    if (hintsShown != glyph::g_hintsShown) {
        glyph::g_hintsShown = hintsShown;
        PolaPage* hp = nav_.current();
        if (hp) hp->markDirty();
    }

    bool dexActive = DeXServer::instance().active();

    // 屏保/睡眠计时（timeout=0 → 功能关闭；DeX 活跃时禁止休眠）
    int32_t timeout = ctx_.config.sleepTimeout();
    if (inputActive) ctx_.power.resetIdle();   // 活动重置空闲计时
    if (timeout > 0 && !sleeping_ && !saver_ && !dexActive) {
        ctx_.power.update(dt, timeout);         // 内部累计 idleMs
        if (ctx_.config.saver() && ctx_.power.idleMs() >= (uint32_t)timeout * 500) {
            saver_ = true;                      // 一半空闲时间 → 屏保
            saverMs_ = 0;
            saverLastMin_ = 0xFFFF;
            display_.setBrightness(25);         // 屏保降亮度
        }
    }

    if (ctx_.power.isSleeping()) {
        // 抬手亮屏: 睡眠中低频轮询加速度计（8 帧分频 ≈ 320ms）
        bool raised = pollRaiseToWake();
        if (raised || ctx_.power.observeWake(inputActive, dt)) {
            ctx_.power.wake();
            exitSleep(true);            // 唤醒直接回大时钟(不闪桌面)
            input_.reset();
            events_.clear();
            wakeInputIgnoreUntil_ = millis() + 500;   // 吃掉和弦回声
            PolaPage* page = nav_.current();
            if (page) page->markDirty();
            // 唤醒宽限: 抬手唤醒(非触摸)后 3s 无任何输入 → 自动回睡。
            // 兜底姿态漂移/触摸噪声导致的偶发误亮屏; 真正抬腕看钟的
            // 用户看完即灭, 想操作时随手一碰即可留下。
            wakeGraceUntil_ = (raised && !inputActive)
                            ? millis() + cfg::WAKE_GRACE_MS : 0;
        } else {
            if (!sleepDrawn_) enterSleep();
            return;                             // 睡眠中不渲染
        }
    }
    // 唤醒宽限到期且仍无输入 → 回睡(不进屏保, 直接熄屏)。
    // 回睡后抬手唤醒冷却 8s: 用户持机看表的姿态 ≠ 入睡基线,
    // 立刻重新抬手判定会造成醒/睡乒乓(锁屏"卡死"观感)。
    if (wakeGraceUntil_) {
        if (inputActive || input_.states != 0) {
            wakeGraceUntil_ = 0;                // 用户真在操作 → 留在桌面
        } else if ((int32_t)(millis() - wakeGraceUntil_) >= 0) {
            wakeGraceUntil_ = 0;
            raiseCooldownUntil_ = millis() + 8000;
            saver_ = false;
            Serial.println("[saver] grace expired, back to sleep");
            ctx_.power.sleep();
            return;
        }
    }
    if (saver_) {
        // 屏保期间任何输入 / DeX 激活 → 立即回正常显示
        if (inputActive || input_.states != 0 || dexActive) {
            if (inputActive || input_.states != 0) {
                Serial.println("[saver] unlock");
                unlockAnim();
                // 锁屏解锁手势只解锁不启动: 吃掉随后的和弦回声,
                // 否则解锁触摸会被当 EV_SELECT 打开第一个应用
                wakeInputIgnoreUntil_ = millis() + 500;
            }
            saver_ = false;
            ctx_.power.activity();
            display_.setBrightness(ctx_.power.brightness);
            PolaPage* page = nav_.current();
            if (page) page->markDirty();
        } else {
            // 屏保再持续 timeout/2 → 睡眠 (可选深度睡眠: 触摸唤醒)
            saverMs_ += dt;
            // 兜底: 正常应在 timeout/2 入睡, 超时 60s 仍停留 → 强制入睡
            if (timeout > 0
                && saverMs_ >= (uint32_t)timeout * 500 + 60000) {
                Serial.println("[saver] failsafe force sleep");
                saver_ = false;
                ctx_.power.sleep();
                return;
            }
            if (timeout > 0 && saverMs_ >= (uint32_t)timeout * 500) {
                saver_ = false;
                if (ctx_.config.deepSleep()) {
                    notify(tr("Deep sleep", "进入深睡"));
                    delay(300);
                    enterDeepSleep();   // 唤醒=重启(触摸唤醒)
                }
                ctx_.power.sleep();
                return;
            }
            renderSaver();                      // 分钟变化才重绘
            return;
        }
    }

    // 自动亮度管道: 核0 算好目标，内核串行应用（I2C 仅核1 触碰）
    if (pendingBrightness_ >= 0 && ctx_.config.autoBrightness()) {
        ctx_.power.setBrightness(pendingBrightness_);
        display_.setBrightness(pendingBrightness_);
    }
    pendingBrightness_ = -1;

    statusBar_.setThrottled(ctx_.thermalThrottled);
    ctx_.battery.pollExt(millis());             // 拓展板电量低频查询(10s)
    // 灵动岛: 计时/秒表后台运行时, 状态栏 PYTHON 区实时显示
    if (ctx_.timerRunning) TimerPage::bgSweep();   // 后台到点结算
    if (ctx_.pomoRunning) PomodoroPage::bgSweep(); // 番茄钟阶段轮转
    {
        PolaPage* cur = nav_.current();
        const char* nm = cur ? cur->pageName() : "";
        char island[10] = "";
        if (ctx_.timerRunning && strcmp(nm, "Timer") != 0) {
            int32_t left = (int32_t)(ctx_.timerEndAt - millis());
            snprintf(island, sizeof(island), "T%d:%02d",
                     (int)(left / 60000), (int)((left / 1000) % 60));
        } else if (ctx_.pomoRunning && strcmp(nm, "Pomo") != 0) {
            int32_t left = (int32_t)(ctx_.pomoEndAt - millis());
            snprintf(island, sizeof(island), "%c%d:%02d",
                     ctx_.pomoFocus ? 'P' : 'B',
                     (int)(left / 60000), (int)((left / 1000) % 60));
        } else if (ctx_.swRunning && strcmp(nm, "Stopwatch") != 0) {
            int32_t s = ctx_.swBaseSec
                      + (int32_t)((millis() - ctx_.swStartMs) / 1000);
            snprintf(island, sizeof(island), "S%d:%02d",
                     (int)(s / 60), (int)(s % 60));
        }
        statusBar_.setIsland(island);
    }
    bool statusChanged = statusBar_.update(dt);

    PolaPage* page = nav_.current();
    // 统一交互 scheme: O/N 单指方向键仅游戏类(raw)与教学页放行
    input_.navPadsEnabled = page && (page->rawEvents() || page->teachEvents());
    bool pageChanged = page && page->update(dt);


    // 输入能量耦合: A/B 按住时浮层升起停在半程("按住"的物理感,
    // >3s 防呆自动继续); 松手瞬间按住时长 → 归位加速(时长正相关)
    if (nav_.transitionOld() && nav_.style() == TS_RISE
        && nav_.transitionDir() > 0) {
        if (input_.abBoth && input_.abHoldMs < 3000) {
            input_.activityFlag = true;        // 按住也算活动(不进睡眠)
            if (nav_.transitionProgress() < 560) {
                nav_.boostElapsed(0);          // 保持当前进度
                PolaPage* pg = nav_.current();
                if (pg) pg->markDirty();
                transitionHeld_ = true;
                // 冻结: 跳过本帧转场推进
                lastFrameMs_ = millis();
                return;
            }
        } else if (transitionHeld_) {
            uint16_t held = input_.takeAbReleased();
            if (held == 0) held = 400;         // 无样本兜底
            if (held > 1200) held = 1200;
            nav_.boostElapsed(held * 220 >> 8);// ≤~1s 额外推进
            transitionHeld_ = false;
        }
    }
    // 灵动岛 AB 待决: 松开后按按住时长决定跳转
    if (abPendingIsland_ && !input_.abBoth) {
        uint16_t held = input_.takeAbReleased();
        abPendingIsland_ = false;
        if (held == 0) held = 400;            // 无样本兜底(极快短按)
        PolaPage* cur = nav_.current();
        const char* nm = cur ? cur->pageName() : "";
        if (held < 500) {
            // 短按 → 灵动岛对应应用(防无限重入)/通知中心
            if (ctx_.timerRunning && strcmp(nm, "Timer") != 0)
                switchPage(&TimerPage::instance(), TS_SLIDE);
            else if (ctx_.pomoRunning && strcmp(nm, "Pomo") != 0)
                switchPage(&PomodoroPage::instance(), TS_SLIDE);
            else if (ctx_.swRunning && strcmp(nm, "Stopwatch") != 0)
                switchPage(&StopwatchPage::instance(), TS_SLIDE);
            else if (strcmp(nm, "Msgs") != 0)
                switchPage(&NotificationsPage::instance(), TS_RISE);
        } else {
            // 长按 → 控制中心(防无限重入)
            if (strcmp(nm, "ControlCenter") != 0)
                switchPage(&ControlCenterPage::instance(), TS_RISE);
        }
        // 防止本帧 transitionHeld_ 二次消费 abReleasedMs
        transitionHeld_ = false;
    }
    // 优先保证转场动画不消失: 单帧喂给转场时间轴的 dt 封顶 60ms,
    // 即使某帧被 I2C/flash 卡住(实测可到 250ms), 动画也至少播 4 帧
    bool transitionActive = nav_.update(dt > 60 ? 60 : dt);

    // 防烧屏计时: 静态画面(无输入/无页面变化)累计 2 分钟换相位
    if (inputActive || pageChanged || transitionActive || deltaActive) {
        burnMs_ = 0;
    } else {
        burnMs_ += dt;
        if (burnMs_ >= 120000) {
            burnMs_ = 0;
            burnPhase_ = (burnPhase_ + 1) & 3;
            if (page) page->markDirty();
        }
    }

    // 转场快照化: 首个转场帧把旧页渲染进快照缓冲, 之后每帧只做位块搬移。
    // 快照与"来源页"绑定: 快速连续切换时新转场来源页 != 快照来源页
    // → 强制重拍 —— 否则旧转场的幽灵页面会残留在背景(前后页重叠)。
    if (transitionActive) {
        if (!transSnapValid_ || nav_.transitionOld() != snapForOld_) {
            PolaPage* oldP = nav_.transitionOld();
            if (oldP) {
                display_.resetDrawOffset();
                display_.beginFrame();
                oldP->render(display_);
                memcpy(transSnap_, display_.buffer(), sizeof(transSnap_));
            }
            snapForOld_ = nav_.transitionOld();
            transSnapValid_ = true;
        }
    } else {
        transSnapValid_ = false;
        snapForOld_ = nullptr;
    }

    // 16FPS 中间档: 页面静态但状态栏在动（闪烁/Toast/时钟）——
    // 30FPS 全开浪费, 8FPS 又显迟钝
    bool mid = !inputActive && !pageChanged && !transitionActive
               && (statusChanged || toastUntil_ > millis());
    // 超帧率: 转场期间 60FPS(运动感知最敏感的场景)
    updateRate(inputActive || pageChanged || statusChanged
               || transitionActive || input_.states != 0 || deltaActive
               || dexActive, mid, transitionActive, millis());
    // 高帧率页面(3D 迷宫等): 活动期间 60FPS
    if (page && page->highRate()) frameInterval_ = 1000 / cfg::FPS_TRANS;

    // 手动亮度平滑爬坡(约 300ms): 每帧插值逼近目标
    if (rampT0_) {
        uint32_t t = millis() - rampT0_;
        if (t >= 250 || rampFrom_ == rampTo_) {
            ctx_.power.setBrightness(rampTo_);
            display_.setBrightness(rampTo_);
            rampT0_ = 0;
        } else {
            int cur = rampFrom_ + (int)((rampTo_ - rampFrom_) * (int32_t)t / 250);
            ctx_.power.setBrightness(cur);
            display_.setBrightness(cur);
        }
    }
    // Toast 进出场动画期间逐帧重绘(滑入 150ms / 淡出 200ms)
    if (toastUntil_ > millis()) {
        uint32_t age = millis() - toastT0_;
        if (age < 150 || toastUntil_ - millis() < 200) {
            PolaPage* pg = nav_.current();
            if (pg) pg->markDirty();
        }
    }
    thermalGovernor();                          // 温控调速（5s 周期）
    humaneSweep();                              // 人性化巡检(5s 周期)
    dropGuard();                                // 跌落保护（500ms 周期）
    archiveSweep();                             // APP 库自动归档（60s 周期）
    holdAdaptiveMonitor();                      // 长按阈值自适应提示

    // 渲染: 转场优先；否则仅在有脏页/状态栏变化 / DeX 活跃时整帧重绘
    if (transitionActive) {
        renderTransition();
    } else if (pageChanged || (page && page->consumeDirty()) || statusChanged
               || deltaActive || dexActive) {
        renderFrame();
    }

    // Toast 过期 → 清除并重绘一次
    bool toastNow = toastUntil_ > millis();
    if (toastShowing_ && !toastNow) {
        toastShowing_ = false;
        PolaPage* p2 = nav_.current();
        if (p2) p2->markDirty();
    }
}

// 速率切换（对应 Kernel._update_rate + Scheduler.set_idle）:
// 忙碌保持 500ms 快速率(30FPS)；转场期间超帧率 60FPS(仅 220ms 窗口)；
// 状态栏动效走 16FPS 中间档, 空闲退到 8FPS（极省电模式 500ms）
void PolaOS::updateRate(bool busy, bool mid, bool trans, uint32_t now) {
    if (trans) {
        frameInterval_ = 1000 / cfg::FPS_TRANS;
        return;
    }
    if (busy) busyUntil_ = now + cfg::BUSY_HOLD_MS;
    if ((int32_t)(busyUntil_ - now) > 0)
        frameInterval_ = 1000 / cfg::FPS_ACTIVE;
    else if (mid)
        frameInterval_ = 1000 / cfg::FPS_MID;
    else
        frameInterval_ = ctx_.config.ecoMode() ? 500 : 1000 / cfg::FPS_IDLE;
}

// ---------------- 渲染 ----------------
void PolaOS::renderFrame() {
    PolaPage* page = nav_.current();
    if (!page && !deltaActive) return;
    display_.resetDrawOffset();
    // 防烧屏: 静态画面每 2 分钟整屏 1px 换位(4 相位循环)
    int offY = burnPhase_ >> 1;
    // 确认反馈动画: 90ms 内内容向下轻按 3px 渐次归位
    uint32_t na = millis() - navAnimT0_;
    if (navAnimDir_ && na < 90)
        offY += navAnimDir_ * (3 * (90 - (int)na) / 90);
    display_.setDrawOffset(burnPhase_ & 1, offY);
    display_.beginFrame();          // clearBuffer
    if (deltaActive) {
        renderDeltaProgress(display_);
    } else {
        page->render(display_);
        if (!page->hidesStatusBar())
            statusBar_.render(display_);
        if (toastUntil_ > millis()) { toastShowing_ = true; renderToast(display_); }
    }
    display_.endFrame();            // sendBuffer（1MHz I2C ≈ 10ms）

    // 屏幕镜像(系统功能): 把真实 OLED 帧推给 DeX 浏览器(伪槽 0xFE)
    if (DeXServer::instance().active())
        DeXServer::instance().pushMirror(display_.buffer());

    // DeX 模式：离屏渲染应用槽位，推送给浏览器
    if (DeXServer::instance().active()) {
        u8g2_t* u8g2 = display_.raw();
        uint8_t* savedBuf = u8g2->tile_buf_ptr;

        for (uint8_t i = 0; i < DeXServer::MAX_SLOTS; ++i) {
            auto& slot = DeXServer::instance().slot(i);
            if (!slot.active || !slot.page) continue;
            if (!slot.dirty && !slot.page->consumeDirty()) continue;
            u8g2->tile_buf_ptr = slot.buffer;
            memset(slot.buffer, 0, sizeof(slot.buffer));
            slot.page->render(display_);
            slot.dirty = false;
            DeXServer::instance().swapSlotFrame(i);
        }

        u8g2->tile_buf_ptr = savedBuf;
    }
}

// 离屏渲染辅助 —— 强制重绘所有活跃槽位（OPEN 后调用）
void PolaOS::renderDeXSlots() {
    u8g2_t* u8g2 = display_.raw();
    uint8_t* savedBuf = u8g2->tile_buf_ptr;

    for (uint8_t i = 0; i < DeXServer::MAX_SLOTS; ++i) {
        auto& slot = DeXServer::instance().slot(i);
        if (!slot.active || !slot.page) continue;
        slot.dirty = true;
        slot.page->markDirty();
        u8g2->tile_buf_ptr = slot.buffer;
        memset(slot.buffer, 0, sizeof(slot.buffer));
        slot.page->render(display_);
        slot.dirty = false;
        DeXServer::instance().swapSlotFrame(i);
    }

    u8g2->tile_buf_ptr = savedBuf;
}

// 开机过渡动画: logo 从清晰→模糊→消失, 主界面从模糊→清晰的交叉淡入淡出
// 共 16 帧(~400ms), 通过帧缓冲像素级混合 + 扩散模糊实现
void PolaOS::renderBootTransition() {
    PolaPage* mainPage = nav_.current();
    if (!mainPage) return;
    
    U8G2& u = display_.u8g2();
    uint8_t* dstBuf = display_.buffer();
    
    // 先渲染主界面到暂存缓冲
    u8g2_t* u8g2 = display_.raw();
    uint8_t* savedBuf = u8g2->tile_buf_ptr;
    u8g2->tile_buf_ptr = transBuf_;
    memset(transBuf_, 0, sizeof(transBuf_));
    mainPage->render(display_);
    u8g2->tile_buf_ptr = savedBuf;
    
    // 交叉过渡: step=0(全logo) → step=16(全主界面)
    const int TOTAL_STEPS = 16;
    for (int step = 0; step <= TOTAL_STEPS; ++step) {
        // 混合比例: logo 权重从 1→0, 主界面权重从 0→1
        int logoWeight = TOTAL_STEPS - step;
        int mainWeight = step;
        
        // 模糊程度: logo 逐步模糊, 主界面逐步清晰
        int logoBlur = (step * 3) / TOTAL_STEPS;      // 0→3px 扩散
        int mainBlur = ((TOTAL_STEPS - step) * 3) / TOTAL_STEPS;  // 3→0px 扩散
        
        // 亮度渐变
        int brightness = ctx_.power.brightness;
        display_.setBrightness(brightness);
        
        display_.beginFrame();
        
        // 逐字节混合两个帧缓冲
        for (int i = 0; i < 1024; ++i) {
            uint8_t logoByte = transSnap_[i];
            uint8_t mainByte = transBuf_[i];
            
            if (logoByte == 0 && mainByte == 0) continue;
            
            // 逐位混合
            for (int bit = 0; bit < 8; ++bit) {
                if ((logoByte & (1 << bit)) || (mainByte & (1 << bit))) {
                    int byteX = i % 128;
                    int byteYBase = (i / 128) * 8;
                    int y = byteYBase + bit;
                    
                    bool logoPixel = (logoByte >> bit) & 1;
                    bool mainPixel = (mainByte >> bit) & 1;
                    
                    // 根据权重决定显示哪个像素
                    bool showLogo = logoPixel && (esp_random() % TOTAL_STEPS < logoWeight);
                    bool showMain = mainPixel && (esp_random() % TOTAL_STEPS < mainWeight);
                    
                    // 模糊扩散: 在像素周围画额外点
                    if (showLogo) {
                        u.drawBox(byteX, y, 1, 1);
                        if (logoBlur > 0) {
                            for (int dx = -logoBlur; dx <= logoBlur; ++dx) {
                                for (int dy = -logoBlur; dy <= logoBlur; ++dy) {
                                    if (dx == 0 && dy == 0) continue;
                                    int px = byteX + dx;
                                    int py = y + dy;
                                    if (px >= 0 && px < 128 && py >= 0 && py < 64) {
                                        if (esp_random() % 3 != 0) {
                                            u.drawBox(px, py, 1, 1);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    if (showMain) {
                        if (mainBlur > 0) {
                            for (int dx = -mainBlur; dx <= mainBlur; ++dx) {
                                for (int dy = -mainBlur; dy <= mainBlur; ++dy) {
                                    int px = byteX + dx;
                                    int py = y + dy;
                                    if (px >= 0 && px < 128 && py >= 0 && py < 64) {
                                        if (esp_random() % 3 != 0) {
                                            u.drawBox(px, py, 1, 1);
                                        }
                                    }
                                }
                            }
                        } else {
                            u.drawBox(byteX, y, 1, 1);
                        }
                    }
                }
            }
        }
        
        display_.endFrame();
        delay(25);
    }
}

// 通知 Toast: 底部药丸浮层，2.5s 自动消失
//   进出场微动效(细节): 自底边 8px 滑入(150ms ease-out) + 末 200ms
//   按光照层半调档位淡出(50%→25%), 全程不遮两侧内容/按键提示
void PolaOS::renderToast(Display& d) {
    int tw = d.textWidth(toast_);
    int pw = (tw + 10 > 126) ? 126 : tw + 10;
    int px = 64 - pw / 2;
    uint32_t age = millis() - toastT0_;
    int y = 52;
    if (age < 150) y = 52 + 8 - (int)(age * 8 / 150);   // 自底边滑入
    d.fillRect(px, y, pw, 11, 1);
    d.setDrawColor(0);
    d.text(toast_, 64 - tw / 2, y);
    d.setDrawColor(1);
    // 出场: 对药丸区域按半调档位挖黑(淡出)
    int remain = (int)(toastUntil_ - millis());
    shade::Level lv = remain < 100 ? shade::L_DITHER25
                                   : remain < 200 ? shade::L_DITHER50
                                                  : shade::L_SOLID;
    if (lv != shade::L_SOLID) {
        for (int yy = y; yy < y + 11 && yy < 64; ++yy)
            for (int xx = px; xx < px + pw; ++xx) {
                if (xx < 0 || xx >= 128) continue;
                if (!shade::dither(xx, yy, lv)) {
                    d.setDrawColor(0);
                    d.pixel(xx, yy);
                    d.setDrawColor(1);
                }
            }
    }
}

// 增量更新进度条浮层: 开机同款点格 LOGO + 细线进度条 + 状态文字
void PolaOS::renderDeltaProgress(Display& d) {
    U8G2& u = d.u8g2();
    u.setFont(u8g2_font_wqy12_t_pola);

    uint8_t pct = deltaProgress;
    if (pct > 100) pct = 100;

    // 点格 LOGO（与开机动画同款, 一次性画满不随机）
    constexpr int CELL = 3;
    int x0 = (128 - (6 * 4 * CELL + CELL)) / 2;
    int gx = x0;
    for (int k = 0; k < 7; ++k) {
        char c = LOGO_TEXT[k];
        if (c != ' ') {
            int g = (c == 'P') ? 0 : (c == 'O') ? 1 : (c == 'L') ? 2
                  : (c == 'A') ? 3 : 4;
            for (int r = 0; r < 5; ++r)
                for (int col = 0; col < 3; ++col)
                    if (LOGO_GLYPH[g][r] & (1u << (2 - col)))
                        u.drawBox(gx + col * CELL, 6 + r * CELL, CELL - 1, CELL - 1);
        }
        gx += 4 * CELL;
    }

    // 细线进度条 (LOGO 下方, 108px, y=28, 高3px)
    int barY = 28, barH = 3, barW = 108, barX = 10;
    d.progressBar(barX, barY, barW, barH, pct);

    // 底部状态文字
    char buf[32];
    const char* sub;
    bool showWarn = false;
    if (deltaProgress >= 100 && deltaProgress < 255) {
        sub = tr("Verifying, wait...", "校验中，请稍候...");
        showWarn = true;
    } else if (deltaProgress == 255) {
        sub = tr("Restarting, do not power off", "重启中，请勿关闭设备");
        showWarn = true;
    } else {
        snprintf(buf, sizeof(buf), "%s %u%%",
                 tr("Writing", "写入中"), (unsigned)pct);
        sub = buf;
    }
    int tw = d.textWidth(sub);
    d.text(sub, 64 - tw / 2, 44);

    // 校验/重启阶段提示不关机
    if (showWarn) {
        const char* warn = tr("Please wait patiently", "请耐心等待自动重启");
        int ww = d.textWidth(warn);
        d.text(warn, 64 - ww / 2, 56);
    }
}

// ---- 3D 转场渲染原语 ----
// 帧缓冲布局: byte=(y>>3)*128+x, bit=y&7, LSB=顶部（列优先）。

// 把 page 渲染进 1024B 暂存缓冲(离屏), 供缩放/透视 blit 采样。
// tile_buf_ptr 交换法与 DeX 离屏渲染同源。
void PolaOS::renderToScratch(PolaPage* page) {
    u8g2_t* u8g2 = display_.raw();
    uint8_t* saved = u8g2->tile_buf_ptr;
    u8g2->tile_buf_ptr = transBuf_;
    memset(transBuf_, 0, sizeof(transBuf_));
    page->render(display_);
    u8g2->tile_buf_ptr = saved;
}

// 页面转场（分场景风格, 全部带 3D 透视）:
//   MORPH(页面导航, style 0): iOS 26 式打开 —— push 时桌面微缩退后,
//     新页外框从来源图标矩形(24×24)连续长到全屏(宽高非线性形变);
//     pop 时退出页外框缩回图标矩形, 下页全屏作背景。
//   RISE(浮层/弹层, style 1): 浮层从景深处放大推近(底边锚定),
//     下方旧页静止作景深参照 (HIG sheet 语义 + 深度)。
// 缓动用 Apple HIG cubic-bezier(0.42,0,0.58,1) 查表近似。
// 旧页走转场开始时的快照（见 stepFrame），新页每帧渲染进暂存缓冲。
void PolaOS::renderTransition() {
    // 用户关闭转场动画 → 页面直切(仍走正常的转场状态机, 只是渲染
    // 每帧都画当前页, 视觉上无动画)
    if (!ctx_.config.transAnim()) {
        renderFrame();
        return;
    }
    PolaPage* newP = nav_.transitionNew();
    PolaPage* oldP = nav_.transitionOld();
    if (!oldP || !newP) return;
    uint16_t p = ease(nav_.transitionProgress());
    int8_t dir = nav_.transitionDir();
    bool rise = (nav_.style() == 1);

    uint8_t* buf = display_.buffer();
    display_.beginFrame();
    if (!rise) {
        int ax = nav_.transOrgX(), ay = nav_.transOrgY();
        if (dir > 0) {
            // 打开: 桌面微缩退后; 新页外框从来源图标矩形(24×24)连续
            // 长到全屏 —— 宽高比 5.3x/2.7x 非线性形变, 中心随外框迁移
            int backS = 1024 - ((p * 140) >> 10);
            trans3d::blitZoom(buf, transSnap_, backS);
            int rx = ((ax - 12) * (1024 - p)) >> 10;     // 图标左边 → 0
            int ry = ((ay - 12) * (1024 - p)) >> 10;
            int rw = 24 + ((104 * p) >> 10);             // 24 → 128
            int rh = 24 + ((40 * p) >> 10);              // 24 → 64
            renderToScratch(newP);
            trans3d::blitRect(buf, transBuf_, rx, ry, rw, rh);
            // 开机同款模糊: 新页从模糊→清晰(0→100% 进度, 模糊 2→0px)
            int blur = (2 * (1024 - p)) >> 10;
            if (blur > 0) trans3d::blurDiffuse(buf, blur);
        } else {
            // 关闭: 下页立即全屏作背景, 退出页外框连续缩回图标矩形
            renderToScratch(newP);
            trans3d::blitSnap(buf, transBuf_);
            int rx = ((ax - 12) * p) >> 10;              // 0 → 图标左边
            int ry = ((ay - 12) * p) >> 10;
            int rw = 128 - ((104 * p) >> 10);            // 128 → 24
            int rh = 64 - ((40 * p) >> 10);              // 64 → 24
            trans3d::blitRect(buf, transSnap_, rx, ry, rw, rh);
            // 开机同款模糊: 退出页从清晰→模糊(0→100% 进度, 模糊 0→2px)
            int blur = (2 * p) >> 10;
            if (blur > 0) trans3d::blurDiffuse(buf, blur);
        }
    } else {
        // 景深升起: 推入 = 旧页静止打底, 浮层从 0.7 倍放大推近;
        // 退出 = 浮层向景深处缩回, 露出下方页面(静止)。
        // (push: 快照=下方页; pop: 快照=离开的浮层 —— 两分支对称)
        if (dir > 0) {
            trans3d::blitSnap(buf, transSnap_);
            int s = 860 + (p * 164 >> 10);       // 860→1024 推近
            trans3d::riseShadow(buf, s);         // 浮层接触影(光照层)
            renderToScratch(newP);
            trans3d::blitRise(buf, transBuf_, s);
            // 开机同款模糊: 浮层从模糊→清晰(0→100% 进度, 模糊 2→0px)
            int blur = (2 * (1024 - p)) >> 10;
            if (blur > 0) trans3d::blurDiffuse(buf, blur);
        } else {
            renderToScratch(newP);
            trans3d::blitSnap(buf, transBuf_);
            int s = 1024 - (p * 164 >> 10);      // 1024→860 退远
            trans3d::riseShadow(buf, s);
            trans3d::blitRise(buf, transSnap_, s);
            // 开机同款模糊: 浮层从清晰→模糊(0→100% 进度, 模糊 0→2px)
            int blur = (2 * p) >> 10;
            if (blur > 0) trans3d::blurDiffuse(buf, blur);
        }
    }
    display_.resetDrawOffset();
    statusBar_.render(display_);
    display_.endFrame();
}

// Apple HIG cubic-bezier(0.42, 0, 0.58, 1) 17-entry lookup ×1024
// 相比 smoothstep: 起步更快、末段更缓，符合 HIG "snappy" 动效直觉。
// index i → x = i/16, 分段 64 单位线性插值。
static const uint16_t APPLE_EASE[17] = {
       0,    8,   32,   73,  132,  208,  300,  403,
     512,  621,  724,  816,  892,  951,  992, 1016, 1024
};

uint16_t PolaOS::ease(uint16_t progress) {
    if (progress >= 1024) return 1024;
    uint8_t idx = progress >> 6;          // progress / 64, idx 0..15
    uint16_t base = (uint16_t)idx << 6;    // idx * 64
    uint16_t frac = progress - base;       // 0..63
    uint16_t lo = APPLE_EASE[idx];
    uint16_t hi = APPLE_EASE[idx + 1];
    return lo + ((hi - lo) * frac) / 64;
}

// ---------------- 睡眠（对应 _enter_sleep/_exit_sleep） ----------------
void PolaOS::enterSleep() {
    sleeping_ = true;
    sleepDrawn_ = true;
    sensorsFrozen = true;           // 核0 停止电池/环境光采样
    saver_ = false;
    Serial.println("[sleep] enter");
    // 锁屏动画·渐灭(~250ms): 亮度平滑降到 0 再关面板
    for (int s = 8; s >= 0; --s) {
        display_.setBrightness(ctx_.power.brightness * s / 8);
        delay(25);
    }
    // 记录入睡姿态（抬手亮屏基线）
    if (accel_.ok()) accel_.read(sleepPose_[0], sleepPose_[1], sleepPose_[2]);
    raiseCount_ = 0;
    accelTick_ = 0;
    display_.beginFrame();          // 画一帧空白再关面板
    display_.endFrame();
    display_.powerOff();            // setPowerSave(1): 停面板扫描，最省电
    // CPU 降频。80MHz 是 WiFi 开启时的允许下限 —— 无需判断射频状态
    uint32_t cur = getCpuFrequencyMhz();
    if (cur > cfg::SLEEP_CPU_MHZ) {
        runCpuMhz_ = (uint8_t)cur;
        setCpuFrequencyMhz(cfg::SLEEP_CPU_MHZ);
    }
    // 第8项优化: 睡眠时关闭WiFi射频(省电)
    if (WiFi.status() == WL_CONNECTED) {
        WiFi.setSleep(WIFI_PS_MAX_MODEM);  // WiFi modem sleep(最大省电)
        Serial.println("[sleep] WiFi modem sleep enabled");
    }
    // I2C总线降速(睡眠中无需高速通信)
    Wire.setClock(100000);  // 100kHz(最低功耗)
}

void PolaOS::exitSleep(bool intoSaver) {
    Serial.println("[sleep] wake");
    sleeping_ = false;
    sleepDrawn_ = false;
    sensorsFrozen = false;
    // intoSaver: 唤醒后第一帧直接是大时钟(锁屏) —— 此前唤醒先渲染
    // 一帧桌面再等空闲计时回屏保, 观感是"闪一下桌面"。
    saver_ = intoSaver;
    saverLastMin_ = 0xFFFF;             // 立即重绘首帧
    saverTimeValid_ = false;            // 重新进入不播翻分动画
    saverMs_ = 0;       // 关键: 入睡时已累计到 timeout/2, 不清零会在
                        // 唤醒后下一帧立即再睡(锁屏卡死死循环)
    wakeGraceUntil_ = 0;
    if (runCpuMhz_ > 0) {
        setCpuFrequencyMhz(runCpuMhz_);
        runCpuMhz_ = 0;
    }
    // 第8项优化: 唤醒时恢复WiFi和I2C速度
    if (WiFi.status() == WL_CONNECTED) {
        WiFi.setSleep(WIFI_PS_MIN_MODEM);  // 恢复最小modem sleep(保持连接)
        Serial.println("[wake] WiFi modem sleep set to MIN");
    }
    Wire.setClock(cfg::I2C_BUS_HZ);  // 恢复I2C总线速度(默认1MHz)
    display_.powerOn();             // poweron 复位对比度/反色 → 重放
    
    // 抬手亮屏渐亮动画(~500ms): 从 0 到目标亮度, 使用 S 形缓动曲线
    // 前段慢(暗处更柔), 中段加速, 后段减速(避免亮度过冲刺眼)
    int target = ctx_.power.brightness;
    const int FADE_STEPS = 20;
    for (int s = 0; s <= FADE_STEPS; ++s) {
        // S 形缓动: 使用平滑步进 3t²-2t³ (定点数 ×1024)
        // t = s * 1024 / FADE_STEPS
        int t = (s * 1024) / FADE_STEPS;
        int t2 = (t * t) >> 10;              // t²
        int t3 = (t2 * t) >> 10;             // t³
        int ease = ((3 * t2) - (2 * t3)) >> 10;  // 3t²-2t³, 归一化到 0..1024
        int brightness = (target * ease) >> 10;
        display_.setBrightness(brightness);
        delay(25);
    }
    display_.setBrightness(target);
    display_.setInvert(nightActive());
}

// 抬手亮屏: 睡眠中每 8 帧(~320ms)采一次加速度，姿态与入睡基线
// 的偏差连续 3 次超阈值 → 判定为"抬起手腕"，返回 true 触发唤醒。
// 阈值 24→36 / 2→3 次: 收紧误唤醒(桌面静置时温度漂移曾把设备
// 偶发"自动亮屏进桌面")。真抬腕的动作幅度远超 36, 不影响灵敏度。
bool PolaOS::pollRaiseToWake() {
    if (!accel_.ok() || !ctx_.config.raiseWake()) return false;
    if (millis() < raiseCooldownUntil_) return false;   // 冷却期
    if (++accelTick_ < 8) return false;
    accelTick_ = 0;
    int8_t now[3];
    accel_.read(now[0], now[1], now[2]);
    int8_t base[3] = {sleepPose_[0], sleepPose_[1], sleepPose_[2]};
    if (AccelSensor::delta(now, base) > 36) {
        return ++raiseCount_ >= 3;
    }
    raiseCount_ = 0;
    return false;
}

// 大时钟解锁动画: 锁屏(大时钟)整体上移滑出, 下方界面向上浮起 16px
// 归位 —— 对应 iOS 锁屏上滑的层级关系。8 步 ×~25ms ≈ 200ms。
void PolaOS::unlockAnim() {
    PolaPage* page = nav_.current();
    for (int k = 0; k <= 8; ++k) {
        display_.beginFrame();
        if (page) {
            display_.setDrawOffset(0, 16 - (16 * k / 8));
            page->render(display_);
        }
        display_.resetDrawOffset();
        display_.setDrawOffset(0, -(64 * k / 8));
        drawSaverClock();
        display_.resetDrawOffset();
        display_.endFrame();
        delay(25);
    }
}

// 屏保大时钟: 冒号每 500ms 呼吸闪烁（呼吸感动画），无其他冗余元素。
// 大号块状数字: 3×5 网格，每格 5×5 px，全高 25px，4 位数 + 冒号总宽 72px 居中。
static const uint8_t BIG_DIGIT[10][5] = {
    {0b111, 0b101, 0b101, 0b101, 0b111}, // 0
    {0b010, 0b010, 0b010, 0b010, 0b010}, // 1
    {0b111, 0b001, 0b111, 0b100, 0b111}, // 2
    {0b111, 0b001, 0b111, 0b001, 0b111}, // 3
    {0b101, 0b101, 0b111, 0b001, 0b001}, // 4
    {0b111, 0b100, 0b111, 0b001, 0b111}, // 5
    {0b111, 0b100, 0b111, 0b101, 0b111}, // 6
    {0b111, 0b001, 0b001, 0b001, 0b001}, // 7
    {0b111, 0b101, 0b111, 0b101, 0b111}, // 8
    {0b111, 0b101, 0b111, 0b001, 0b111}, // 9
};

static constexpr int DIGIT_W = 16;   // 3 格 × 5px = 15 + 1 留白
static constexpr int DIGIT_H = 26;   // 5 格 × 5px = 25 + 1 留白
static constexpr int CELL   = 5;     // 格大小 5×5（4×4 块 + 1px 间距）
static constexpr int CLOCK_Y = 19;   // (64 - DIGIT_H) / 2

void PolaOS::renderSaver() {
    bool synced = ctx_.clock.synced();
    const char* t = synced ? ctx_.clock.formatTime() : "--:--";

    // 时间文本变化(分钟跳动 / NTP 首次同步跳变) → 滑动过渡动画:
    // 旧时钟上移滑出, 新时钟自下浮入 —— 秒级/校时跳变不再生硬直切
    if (saverTimeValid_ && strcmp(t, saverLastTime_) != 0) {
        strncpy(saverPrevTime_, saverLastTime_, sizeof(saverPrevTime_) - 1);
        saverPrevTime_[sizeof(saverPrevTime_) - 1] = 0;
        saverLastTime_[0] = 0;
        strncat(saverLastTime_, t, sizeof(saverLastTime_) - 1);
        saverSlideAnim();
        saverLastMin_ = millis() / 500;
        return;
    }
    if (!saverTimeValid_) {
        saverLastTime_[0] = 0;
        strncat(saverLastTime_, t, sizeof(saverLastTime_) - 1);
        saverTimeValid_ = true;
    }
    saverLastMin_ = millis() / 500;

    display_.resetDrawOffset();
    display_.beginFrame();
    drawClockText(t, synced);
    // 锁屏通知: 最新一条通知以小字显示在大时钟下方(每 4s 轮换历史)
    if (ctx_.notify.count() > 0) {
        uint8_t idx = ctx_.notify.count() - 1
                      - (millis() / 4000) % ctx_.notify.count();
        const char* msg = ctx_.notify.at(idx);
        int w = display_.textWidth(msg);
        display_.text(msg, 64 - w / 2, 53);
        // 指示点: 多条通知时提示可等待轮换
        if (ctx_.notify.count() > 1) {
            display_.pixel(63, 62); display_.pixel(64, 62);
        }
    }
    display_.endFrame();
}

// 大时钟内容(不含帧管理): 解锁动画需带偏移重绘
void PolaOS::drawSaverClock() {
    drawClockText(ctx_.clock.synced() ? ctx_.clock.formatTime() : "--:--",
                  ctx_.clock.synced());
    display_.endFrame();
}

// 大时钟绘制本体: t="HH:MM" 或 "--:--"; synced=false 时诚实显示占位
void PolaOS::drawClockText(const char* t, bool synced) {
    // 人性化: 时钟未校时诚实显示 "--:--"(大数字渲染只认数字)
    if (!synced) {
        display_.text("--:--", 34, 26);
        return;
    }
    bool showColon = ((millis() / 500) & 1) == 0;

    int baseX = (128 - (4 * DIGIT_W + 8)) / 2;  // 4 位数字 + 8px 冒号区

    for (int pos = 0, xi = baseX; pos < 5; ++pos) {
        if (pos == 2) {
            if (showColon) {
                display_.fillRect(xi + 2, CLOCK_Y + 8,  3, 3);
                display_.fillRect(xi + 2, CLOCK_Y + 17, 3, 3);
            }
            xi += 8;
            continue;
        }
        char c = t[pos];
        if (c < '0' || c > '9') c = '0';
        const uint8_t* rows = BIG_DIGIT[(uint8_t)(c - '0')];
        for (int r = 0; r < 5; ++r) {
            for (int col = 0; col < 3; ++col) {
                if (rows[r] & (1u << (2 - col))) {
                    display_.fillRect(xi + col * CELL, CLOCK_Y + r * CELL,
                                      CELL - 1, CELL - 1);
                }
            }
        }
        xi += DIGIT_W;
    }
}

// 时钟翻分滑动过渡: 8 步 ×30ms ≈ 240ms, 旧内容上移滑出 + 新内容
// 自下浮入(锁屏解锁动画同语言, 单色屏用位移替代淡入淡出)。
// 未同步的旧屏是 "--:--" 占位 → 按占位态渲染, 不能进大数字路径。
// 优化: 动画仅作用于时钟区域(非全屏滚动), 参考iOS26时钟跳动动画。
void PolaOS::saverSlideAnim() {
    bool prevSynced = strcmp(saverPrevTime_, "--:--") != 0;
    // 时钟区域: y 从 CLOCK_Y 到 CLOCK_Y + DIGIT_H
    int clipY = CLOCK_Y - 2;
    int clipH = DIGIT_H + 4;
    for (int k = 1; k <= 8; ++k) {
        int dy = DIGIT_H * k / 8;  // 只移动时钟高度, 非全屏
        display_.beginFrame();
        // 先渲染非时钟区域(不受动画影响)
        display_.resetDrawOffset();
        // 渲染时钟区域(带裁剪)
        display_.setDrawOffset(0, -dy);         // 旧时钟上移滑出
        drawClockText(saverPrevTime_, prevSynced);
        display_.setDrawOffset(0, DIGIT_H - dy); // 新时钟自下浮入
        drawClockText(saverLastTime_, ctx_.clock.synced());
        display_.resetDrawOffset();
        display_.endFrame();
        delay(25);  // 8步 × 25ms = 200ms (比原来更快更流畅)
    }
}

// 深睡/关机共用路径: 触摸唤醒配置 + 计时 RTC 闹钟 + 渐灭 + 入睡。
// IDF 原生: 触摸 GPIO27(P) 唤醒。
// 关键: Arduino touchRead 依赖触摸驱动状态(IIR 滤波/专用量程标定),
// touch_pad_init() 会把外设复位到 IDF 默认 —— 复位后立刻 touchRead
// 读数失真(此前基线读成 0 → 阈值 0 → 触摸永远无法唤醒)。必须先按
// touchRead 的标定恢复外设并等滤波收敛, 再取基线。
void PolaOS::enterDeepSleep() {
    touch_pad_init();
    touch_pad_set_voltage(TOUCH_HVOLT_2V7, TOUCH_LVOLT_0V5,
                          TOUCH_HVOLT_ATTEN_0V);
    touch_pad_set_meas_time(0x1000, 0x1000);
    touch_pad_set_fsm_mode(TOUCH_FSM_MODE_TIMER);
    touch_pad_filter_start(10);
    delay(30);                  // IIR 滤波收敛
    uint16_t idle = (uint16_t)touchRead(cfg::PAD_PINS[PAD_P]);
    // 唤醒阈值 = 实时基线的 80%: 只认"显著下降"的真触摸
    touch_pad_config(TOUCH_PAD_NUM7, idle * 8 / 10);
    esp_sleep_enable_touchpad_wakeup();
    // 人性化: 计时运行中挂 RTC 闹钟 —— 深睡也能按时"响",
    // 中途触摸唤醒则由 restoreFromSleep 续跑
    uint32_t wakeInSec = 0;
    if (TimerPage::persistForDeepSleep(wakeInSec))
        esp_sleep_enable_timer_wakeup((uint64_t)wakeInSec * 1000000ULL);
    // 关机动画: 渐灭后进入深睡(唤醒=重启)
    for (int s = 8; s >= 0; --s) {
        display_.setBrightness(25 * s / 8);
        delay(30);
    }
    esp_deep_sleep_start();
}

// 系统级重启: 通知落屏 → 立即重启
void PolaOS::systemReboot() {
    notify(tr("Rebooting...", "重启中..."));
    Serial.println("[sys] reboot requested");
    delay(600);
    esp_restart();
}

// 系统级关机: 渐灭动画 → 深睡(触摸 P 键唤醒 = 开机)。
// ESP32 无硬件断电, 深睡(~10μA) + 全外设下电即为最接近"关机"的形态。
void PolaOS::systemPowerOff() {
    Serial.println("[sys] power off requested");
    saver_ = false;
    enterDeepSleep();
}

// BLE 通知推送（Nordic UART Service）
void PolaOS::startBle() {
    BleNotify ble;
    ble.start("Pola-OS");
    bleUp_ = true;
}

// 语音助手激活期间卸载 BLE 栈: NimBLE host+controller 合计占 ~40KB
// 堆, 是无 PSRAM 机型上 47KB 录音缓冲/TLS 握手最大的可回收项。
// 代价: 助手前台期间手机 BLE 通知暂不可达(其余通知来源不受影响),
// 退出助手页即由 resumeBle() 重建。
void PolaOS::pauseBle() {
    if (!bleUp_) return;
    NimBLEDevice::deinit(true);         // true = 释放 host 内存回堆
    bleUp_ = false;
    Serial.println("[ble] deinit (assistant memory)");
}

void PolaOS::resumeBle() {
    if (bleUp_) return;
    BleNotify ble;
    ble.start("Pola-OS");
    bleUp_ = true;
}

// OTA 空中升级（ArduinoOTA; 主机名 pola-os，密码 pola）。
// 注意: ArduinoOTA.begin() 会创建 UDP socket，必须在 TCP/IP 栈就绪
// （WiFi 已连接）之后调用 —— setup 阶段 WiFi 仍在异步连接，此处仅
// 配置，begin 推迟到 pumpOta 首次检测到连接时执行（实测提前调用会
// 触发 lwip "Invalid mbox" 断言）。
// Pro 零售版(POLA_NO_OTA)整段剔除: 设备只由持有者电脑有线刷入更新。
#if !POLA_NO_OTA
void PolaOS::startOta() {
    ArduinoOTA.setHostname("pola-os");
    ArduinoOTA.setPassword("pola");
    // 整个镜像传输在单次 handle() 内阻塞完成 (>10s), loop 喂不了狗,
    // TWDT 会 panic 重启 → OTA 中途必死。传输期间暂停看门狗,
    // 结束/出错/取消后恢复 (onStart 在 Update.begin 整片擦除之后才触发,
    // 但擦除 1.3MB 数秒内完成, 实测可过 10s 窗口)。
    ArduinoOTA.onStart([]() {
        esp_task_wdt_delete(NULL);
        Serial.println("[ota] transfer started (watchdog paused)");
    });
    ArduinoOTA.onEnd([]() {
        esp_task_wdt_add(NULL);
    });
    ArduinoOTA.onError([](ota_error_t e) {
        esp_task_wdt_add(NULL);
        Serial.printf("[ota] error %u: %s\n", e, Update.errorString());
    });
    otaUp_ = true;
}

void PolaOS::pumpOta() {
    if (!otaUp_) return;
    if (WiFi.status() != WL_CONNECTED) return;
    if (!otaBegun_) {
        ArduinoOTA.begin();
        otaBegun_ = true;
        Serial.println("[ota] ArduinoOTA ready (host: pola-os, pass: pola)");
        notify(lang::tr("OTA ready", "OTA 已就绪"));   // 屏上可见确认
        return;
    }
    ArduinoOTA.handle();
}
#endif // !POLA_NO_OTA

// NTP 校时(两版都跑): 联网即自动同步 UTC(显示时区由 ClockService 叠加)——
// 时钟/夜间主题/考试有效期/归档扫描都依赖它。原实现藏在 pumpOta 首帧,
// Pro 无 OTA 也要校时, 故独立成一次性的 ensureNtpStarted。
void PolaOS::ensureNtpStarted() {
    if (ntpStarted_) return;
    if (WiFi.status() != WL_CONNECTED) return;
    ntpStarted_ = true;
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    Serial.println("[ntp] time sync started");
}

// APP 库自动归档: 每分钟扫描一次。两级策略 ——
//   1) 时间收纳: 非核心应用 N 天(archDays)未启动 → 归档;
//   2) 额度收纳: 首页可见应用(非核心未归档)超过 HOME_MAX=7 →
//      从最不常用(启动次数最少/最久未用)开始归档, 但每轮至多 2 个
//      —— 桌面渐进瘦身, 收纳过程不打断使用连贯性(图标不会成批消失)。
// (需要 NTP 校时; 未同步时钟不归档, 避免开机即全部归档)
static constexpr uint8_t HOME_MAX_APPS = 7;

void PolaOS::archiveSweep() {
    static uint32_t persistedMask_ = 0, archivePersist_ = 0;
    uint32_t now = millis();
    if (tickDiff(now, archiveCheck_) < 60000) return;
    archiveCheck_ = now;
    if (!ctx_.clock.synced()) return;
    uint16_t today = (uint16_t)(time(nullptr) / 86400);
    uint32_t before = ctx_.archivedMask;
    for (uint8_t i = 0; i < apps_.count(); ++i) {
        if (apps_.isCore(i)) continue;
        uint16_t last = ctx_.lastDay[i];
        uint16_t days = (uint16_t)ctx_.config.archDays();
        if (last != 0 && (uint16_t)(today - last) >= days)
            ctx_.archivedMask |= (1UL << i);
    }
    // 额度收纳: 可见数超限 → 每轮归档至多 2 个最不常用应用
    uint8_t evicted = 0;
    for (;;) {
        uint8_t visible = 0;
        for (uint8_t i = 0; i < apps_.count(); ++i)
            if (!apps_.isCore(i) && !((ctx_.archivedMask >> i) & 1)) visible++;
        if (visible <= HOME_MAX_APPS || evicted >= 2) break;
        int best = -1;
        for (uint8_t i = 0; i < apps_.count(); ++i) {
            if (apps_.isCore(i) || ((ctx_.archivedMask >> i) & 1)) continue;
            if (best < 0 || ctx_.launchCount[i] < ctx_.launchCount[best]
                || (ctx_.launchCount[i] == ctx_.launchCount[best]
                    && ctx_.lastDay[i] < ctx_.lastDay[best]))
                best = i;
        }
        if (best < 0) break;
        ctx_.archivedMask |= (1UL << best);
        evicted++;
    }
    if (ctx_.archivedMask != before) {
        apps_.rebuildSorted(ctx_);
    }
    // 持久化去抖: 掩码有变化且距上次写盘 >=10 分钟才落 NVS (减磨损)
    if (ctx_.archivedMask != persistedMask_ &&
        tickDiff(now, archivePersist_) > 600000) {
        persistArchivedNames();
        ctx_.config.setInstalledMask((int32_t)ctx_.archivedMask);  // 兼容回滚
        persistFreqTable();                   // 频率统计同批落盘(名称寻址)
        // 第7项优化: 归档应用的状态数据压缩清除(释放NVS空间)
        {
            char archNames[200] = "";
            size_t off = 0;
            for (uint8_t i = 0; i < apps_.count() && off + 2 < sizeof(archNames); ++i) {
                if (!((ctx_.archivedMask >> i) & 1)) continue;
                if (off) archNames[off++] = ',';
                off += (size_t)snprintf(archNames + off, sizeof(archNames) - off, "%s",
                                        apps_.at(i).name);
            }
            ctx_.config.purgeArchivedApps(archNames);
        }
        persistedMask_ = ctx_.archivedMask;
        archivePersist_ = now;
    }
}

// 掩码 → "Chat,Timer" 名称列表写入 NVS (appName 寻址)
// 200B: 28 项全量(名字+逗号)约需 ~200 字符, 96B 会截断尾部 →
// 重启后尾部应用被静默取消归档
void PolaOS::persistArchivedNames() {
    char names[200] = "";
    size_t off = 0;
    for (uint8_t i = 0; i < apps_.count() && off + 2 < sizeof(names); ++i) {
        if (!((ctx_.archivedMask >> i) & 1)) continue;
        if (off) names[off++] = ',';
        off += (size_t)snprintf(names + off, sizeof(names) - off, "%s",
                                apps_.at(i).name);
    }
    ctx_.config.setArchNames(names);
}

// ---- 启动频率统计（名称寻址）: "Name:count:day,..." → 按名解析回索引 ----
void PolaOS::loadFreqTable() {
    char buf[384] = "";     // 28 项 "Name:count:day" 全量 ~350 字符, 160 会截断
    ctx_.config.freqTable(buf, sizeof(buf));
    for (char* p = strtok(buf, ","); p; p = strtok(nullptr, ",")) {
        char* c1 = strchr(p, ':');
        if (!c1) continue;
        *c1 = 0;
        char* c2 = strchr(c1 + 1, ':');
        int id = apps_.findName(p);
        if (id < 0) continue;                 // 应用已随 OTA 移除 → 丢弃
        ctx_.launchCount[id] = (uint16_t)atoi(c1 + 1);
        ctx_.lastDay[id] = c2 ? (uint32_t)atol(c2 + 1) : 0;
    }
}

void PolaOS::persistFreqTable() {
    char buf[384] = "";
    size_t off = 0;
    for (uint8_t i = 0; i < apps_.count() && off + 2 < sizeof(buf); ++i) {
        if (ctx_.launchCount[i] == 0) continue;
        if (off) buf[off++] = ',';
        off += (size_t)snprintf(buf + off, sizeof(buf) - off, "%s:%u:%lu",
                                apps_.at(i).name,
                                (unsigned)ctx_.launchCount[i],
                                (unsigned long)ctx_.lastDay[i]);
    }
    ctx_.config.setFreqTable(buf);
}

// ---- 渐进披露: footer 提示可见性 ----
//   0=自动: onboarding 后 7 天内显示, 之后淡出; 1=常开; 2=关闭
void PolaOS::applyHintsMode() {
    int32_t mode = ctx_.config.hintsMode();
    if (mode == 1) { glyph::g_keyHints = 1; statusBar_.setKeyLabels(true); return; }
    if (mode == 2) { glyph::g_keyHints = 0; statusBar_.setKeyLabels(false); return; }
    int32_t firstDay = 0;
    ctx_.config.firstDay(firstDay);
    time_t now = time(nullptr);
    bool fresh = (firstDay == 0) || (now < 1577836800)   // 时钟未同步视为新手
                 || ((int32_t)(now / 86400) - firstDay) < 7;
    glyph::g_keyHints = fresh ? 1 : 0;
    statusBar_.setKeyLabels(fresh);     // 顶部 PYTHON 条同样渐进披露
}

// 长按阈值自适应: 累计 5 次长按后, 若"触发后仍按住"过冲 EMA > 400ms,
// 说明该用户普遍按过头 → 自动下调阈值 20% 并持久化（每会话最多一次）
void PolaOS::holdAdaptiveMonitor() {
    static bool done = false;
    if (done || input_.holdSamples < 5) return;
    done = true;
    if (input_.holdOvershootEMA < 400) return;
    if (ctx_.config.holdAdj() <= -20) return;
    ctx_.config.setHoldAdj(-20);
    input_.setHoldScale(-20);
    notify(tr("Hold threshold -20%", "长按阈值已下调20%"));
}

// 跌落保护: 活动态每 500ms 读加速度, 三轴均接近 0g (自由落体)
// 连续 2 次 → 保存会话+Toast 警示 (加速度计复用, 零新增硬件)
void PolaOS::dropGuard() {
    if (!accel_.ok() || sleeping_) return;
    static uint32_t t0 = 0;
    static uint8_t hits = 0;
    uint32_t now = millis();
    if (tickDiff(now, t0) < 500) return;
    t0 = now;
    int8_t x, y, z;
    accel_.read(x, y, z);
    if (abs(x) < 4 && abs(y) < 4 && abs(z) < 4) {   // ≈自由落体
        if (++hits >= 2) {
            hits = 0;
            notify(lang::tr("Free fall!", "跌落!"));
            ctx_.power.activity();
        }
    } else hits = 0;
}

// ---- DeX 命令泵(核1 侧): 配对审批页推送 + 考试指令执行 ----
// DeX 网络任务(核0)只置标志, 一切页面/栈操作都在这里做(核1 拥有导航)。
void PolaOS::pumpDeXCommands() {
    // 配对审批: 有新的 WS 连接请求 → 推审批页(等同蓝牙配对模型)
    bool pending = DeXServer::instance().pairPending();
    if (pending && !pairPushed_) {
        pairPushed_ = true;
        switchPage(&DeXPairPage::instance(), TS_RISE);
    } else if (!pending && pairPushed_) {
        pairPushed_ = false;
    }

    // 考试指令: "ON <app>" / "OFF" / "PIN <4>"
    if (!DeXServer::instance().examReqFlag_) return;
    char req[24];
    strncpy(req, DeXServer::instance().examReq(), sizeof(req) - 1);
    req[sizeof(req) - 1] = 0;
    DeXServer::instance().consumeExamReq();
    processExamReq(req);
}

// 考试/锁定模式查询(社区版桩恒 false; Pro 实现见 pro/ExamCtrlImpl.cpp)
bool PolaOS::examActive() const { return exam::active(); }

void PolaOS::processExamReq(const char* req) {
    // 考试指令("ON <app>" / "OFF" / "PIN <4>")经 exam:: 接口分流:
    //   社区版 = 桩, 一律 EXAM_REJECT → 提示"仅 Pro 版提供";
    //   Pro   = 闭源实现(私有仓库 firmware/src/pro/ExamCtrlImpl.cpp),
    //           在 exam:: 命名空间内完成状态/页面操作后返回结果码。
    // 通知文案两版共用(开源), 由本函数按结果码统一发出。
    uint8_t r = exam::handle(req);
    switch (r) {
        case exam::EXAM_ENTERED: {
            const char* app = req + 3;
            while (*app == ' ') ++app;
            char msg[26];
            snprintf(msg, sizeof(msg), "%s %s",
                     tr("Exam mode:", "考试模式:"), app);
            notify(msg);
            break;
        }
        case exam::EXAM_EXITED:
            notify(tr("Exam over", "考试结束"));
            break;
        case exam::EXAM_PIN:
            notify(tr("Exam PIN set", "考试 PIN 已设置"));
            break;
        case exam::EXAM_BADAPP:
            notify(tr("Unknown app", "未知应用"));
            break;
        case exam::EXAM_NOOP:
            break;                      // 合法指令但无操作: 静默
        default:
            // 注: 文案用字须在 tools/pola.map 字库子集内(缺字显示空白),
            // 本条已核对(仅/版 均在子集中); 换文案先查码点。
            notify(tr("Pro only", "仅 Pro 版"));
            break;
    }
}

// ---- 人性化巡检(5s 周期): 让系统"主动体贴"的三件小事 ----
//   1. 夜间自动反色到点切换(免得夜里摸黑看白屏)
//   2. WiFi 断开/重连诚实提醒(静默失败最让人困惑)
//   3. 低电量一次性提醒(每开机只打扰一次)
void PolaOS::humaneSweep() {
    static uint32_t t0 = 0;
    uint32_t now = millis();
    if (tickDiff(now, t0) < 5000) return;
    t0 = now;

    // 夜间自动反色
    bool night = nightActive();
    if (night != nightApplied_) {
        nightApplied_ = night;
        display_.setInvert(night);
    }

    // WiFi 状态诚实反馈(首次连上不打扰, 只有"断过再连"才提示)
    bool up = WiFi.status() == WL_CONNECTED;
    if (up) {
        if (!wifiSeenUp_) { wifiSeenUp_ = true; wifiWasUp_ = true; }
        else if (!wifiWasUp_) {
            wifiWasUp_ = true;
            notify(tr("WiFi reconnected", "WiFi 已重连"));
        }
    } else if (wifiWasUp_) {
        wifiWasUp_ = false;
        notify(tr("WiFi disconnected", "WiFi 已断开"));
    }

    // 低电量一次性提醒
    if (!lowBattWarned_ && ctx_.battery.available()
        && ctx_.battery.percent() <= 15) {
        lowBattWarned_ = true;
        notify(tr("Low battery", "电量低, 请充电"));
    }
}

bool PolaOS::nightActive() {
    int32_t m = ctx_.config.nightMode();
    if (m == 1) return true;
    if (m != 2 || !ctx_.clock.synced()) return false;
    time_t now = time(nullptr) + ctx_.config.tzHours() * 3600;
    struct tm lt;
    gmtime_r(&now, &lt);
    return lt.tm_hour >= 22 || lt.tm_hour < 7;
}

// 计时器到点: 睡眠/屏保中也要被看到 —— 强制唤醒
void PolaOS::wakeScreen() {
    if (sleeping_) {
        exitSleep();
        input_.reset();
        events_.clear();
    }
    ctx_.power.activity();
}

// 板间通讯 UDP 接收任务 (核0)
void PolaOS::startChatTask() {
    xTaskCreatePinnedToCore(chatUdpTask, "pola_chat", 2560, nullptr, 1,
                            nullptr, 0);
}

// 温控调速: 芯片温度过高时自动降频（保护硬件+避免烫手），
//   阶梯降温: >65°C→200MHz, >75°C→160MHz, >85°C→120MHz,
//   <55°C 恢复 240MHz。5s 周期检测; 帧间执行，不打断 I2C 事务。
void PolaOS::thermalGovernor() {
    // OTA 传输期间禁止变频: setCpuFrequencyMhz 会打断核0 deltaTask
    // 正在进行的 flash 擦写 (esp_partition_erase_range 永久挂死,
    // 增量 OTA 必死)。传输结束后下个检测周期再调速。
    if (deltaActive) return;
    if (!ctx_.config.thermal()) {
        if (thermalLevel_ != 240) { thermalLevel_ = 240; setCpuFrequencyMhz(240); }
        return;
    }
    uint32_t now = millis();
    if (tickDiff(now, thermalCheck_) < 5000) return;
    thermalCheck_ = now;
    float tempC = temperatureRead();
    uint8_t want;
    if (tempC > 85)      want = 120;
    else if (tempC > 75) want = 160;
    else if (tempC > 65) want = 200;
    else if (tempC < 55) want = 240;
    else want = thermalLevel_ ? thermalLevel_ : 240;
    if (want != thermalLevel_) {
        thermalLevel_ = want;
        setCpuFrequencyMhz(want);
        ctx_.thermalThrottled = (want < 240);
        Serial.printf("[thermal] %.1fC -> %dMHz\n", tempC, want);
    }
}

// ---------------- 核0 传感器任务 ----------------
// 250ms 心跳；电池(内部1s节流)与环境光(内部500ms节流)各自限频。
// 计算出的亮度目标经 volatile 管道交内核应用 —— 本任务不触碰 I2C。
// 第8项优化: 睡眠时降低采样率(1s间隔), 减少CPU唤醒和传感器功耗
void PolaOS::sensorTaskFunc(void* arg) {
    auto* self = static_cast<PolaOS*>(arg);
    TickType_t wake = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(250);
    const TickType_t sleepPeriod = pdMS_TO_TICKS(1000);  // 睡眠时1s采样
    for (;;) {
        uint32_t now = millis();
        bool frozen = self->sensorsFrozen;
        bool sleeping = self->sleeping_;
        self->ctx_.battery.update(now, frozen);
        int32_t target = self->ctx_.ambient.update(now, frozen);
        if (target >= 0) self->pendingBrightness_ = target;
        // 睡眠时使用更长的采样间隔(省电)
        vTaskDelayUntil(&wake, sleeping ? sleepPeriod : period);
    }
}

} // namespace pola