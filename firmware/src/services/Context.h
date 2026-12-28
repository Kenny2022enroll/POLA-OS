// ============================================================
// 文件: firmware/src/services/Context.h
// 用途: 系统上下文（对应 services/__init__.py SystemContext）。
//   聚合各服务的引用，页面通过 PolaOS::instance().ctx() 访问；
//   session 区对应 Python context.session —— RAM 级跨启动状态
//   （Tasks MRU、Timer 倒计时恢复），不落盘。
// ============================================================
#pragma once
#include "services/Config.h"
#include "services/Clock.h"
#include "services/Power.h"
#include "services/Notifications.h"
#include "hal/Battery.h"
#include "hal/AmbientLight.h"

namespace pola {

struct SystemContext {
    bool safeMode = false;
    ConfigService config;
    ClockService clock;
    PowerService power;
    BatteryService battery;
    AmbientLightService ambient;
    NotificationCenter notify;

    // ---- session（重启即失，与 Python 版语义一致） ----
    static constexpr uint8_t TASKS_MAX = 4;
    static constexpr uint8_t APP_SLOTS = 28;   // 注册表容量上界（注册表/频率/归档共用）
    // 以 appName 关联（而非注册表索引）: OTA 增删应用导致 g_appTable
    // 顺序变化时, 任务页不致启动错应用。找不到的名称视为已卸载。
    char taskNames[TASKS_MAX][12] = {};
    uint8_t taskCount = 0;
    // 使用频率统计（按 APP_SLOTS 容量）
    uint16_t launchCount[APP_SLOTS] = {};
    uint32_t lastLaunch[APP_SLOTS] = {};
    void recordTask(int8_t id, const char* name) {  // MRU 去重插头 + 频率计数
        if (id < 0 || id >= APP_SLOTS || !name || !name[0]) return;
        launchCount[id]++;
        lastLaunch[id] = millis();
        lastDay[id] = (uint16_t)(time(nullptr) / 86400);
        for (uint8_t i = 0; i < taskCount; ++i)
            if (strcmp(taskNames[i], name) == 0) {
                for (uint8_t j = i; j + 1 < taskCount; ++j)
                    strcpy(taskNames[j], taskNames[j + 1]);
                taskCount--;
            }
        if (taskCount < TASKS_MAX) taskCount++;
        for (uint8_t j = taskCount - 1; j > 0; --j) strcpy(taskNames[j], taskNames[j - 1]);
        strncpy(taskNames[0], name, sizeof(taskNames[0]) - 1);
        taskNames[0][sizeof(taskNames[0]) - 1] = 0;
    }

    // 温控降频进行中 → 状态栏常驻温度计图标
    bool thermalThrottled = false;
    // 归档位掩码 (bit i = 应用 i 已归入 APP 库); 内核每分钟重算
    volatile uint32_t archivedMask = 0;
    uint16_t lastDay[APP_SLOTS] = {};     // 每应用最近启动日 (epoch 天)

    // Timer 跨启动会话（对应 Python session["timer"]）
    int32_t timerRemainingMs = 0;
    uint8_t timerPreset = 2;      // 默认预设下标（1m）
    bool timerActive = false;     // 有会话(运行或暂停) → 重开 App 弹继续
    // 退出 App 后计时继续走(灵动岛): timerEndAt = millis() 锚点。
    // timerRunning=true 时内核每帧泵倒计时, 到点通知并清会话。
    bool timerRunning = false;
    uint32_t timerEndAt = 0;

    // Pomodoro 会话镜像(灵动岛): 运行锚点 + 阶段
    bool pomoRunning = false;
    bool pomoFocus = true;
    uint32_t pomoEndAt = 0;
    uint32_t pomoRemainMs = 0;

    // Stopwatch 会话镜像(灵动岛显示用; 页面自身持有真状态)
    bool swRunning = false;
    uint32_t swStartMs = 0;
    int32_t swBaseSec = 0;

    // 网络安全: 更新服务器变更授权窗口(millis 时间戳, 0=锁定)。
    // UDP 3234 发现广播只有在该窗口打开时才被接受 —— 局域网内
    // 任意设备无法在用户无感知的情况下把设备指到恶意更新服务器。
    volatile uint32_t updateSrvUnlockUntil = 0;
    void openUpdatePairing() { updateSrvUnlockUntil = millis() + 120000; }

};

} // namespace pola
