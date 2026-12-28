// ============================================================
// 文件: firmware/src/main.cpp
// 用途: 固件入口（对应 main.py + boot.py 的 Boot 装配）。
//   1. 六指开机手势检测 → 安全模式（对应 drivers.detect_safe_mode）；
//   2. 装配 PolaOS 内核并进入主循环。
// 双核布局:
//   setup/loop 运行于核1（Arduino 默认）→ 渲染+页面逻辑；
//   核0: pola_input(4ms 输入采样, prio3) + pola_sens(250ms 传感器)；
//   loopTask 优先级 1 —— 输入永远抢占渲染侧采样，渲染自身在
//   PolaOS::tick 的事件等待中让出 CPU（空闲即省电）。
// ============================================================
#include <Arduino.h>
#include <LittleFS.h>
#include <esp_task_wdt.h>
#include "core/PolaOS.h"
#include "services/Screenshot.h"
#include "config.h"

// 崩溃计数: 存 RTC 慢速内存, 跨重启保留 (深度睡眠/软复位不清零)。
// 启动时若 >=3 → 判定连续崩溃, 自动进入安全模式; 运行满 60s 清零。
// 注意: RTC NOINIT 区在冷启动/刷机后是残留的任意值, 不可直接使用 ——
//   用魔数标记"计数已初始化", 魔数不符即清零重建, 否则刷入固件后
//   第一次开机就会因残留值 >=3 误入安全模式。
RTC_NOINIT_ATTR uint8_t crashCount;
RTC_NOINIT_ATTR uint32_t crashMagic;
static const uint32_t CRASH_MAGIC = 0x504F4C41;   // "POLA"

using namespace pola;

// 开机安全模式检测（对应 detect_safe_mode）:
// 上电 2s 内六指全按 → 安全模式。用 millis() 轮询，不用 delay()。
// 阈值自适应: 先采每指未触摸基线，"按住" = 读数 < 基线*3/4。
static bool detectSafeMode() {
    // 预热 + 基线（与 InputManager::calibrate 同规则）
    for (int round = 0; round < 8; ++round) {
        for (int i = 0; i < cfg::PAD_COUNT; ++i)
            (void)touchRead(cfg::PAD_PINS[i]);
        delayMicroseconds(2000);
    }
    uint16_t baseline[cfg::PAD_COUNT];
    Serial.print("[boot] touch baseline:");
    for (int i = 0; i < cfg::PAD_COUNT; ++i) {
        uint16_t lo = 0xFFFF;
        for (int k = 0; k < 4; ++k) {
            uint16_t v = (uint16_t)touchRead(cfg::PAD_PINS[i]);
            if (v && v < lo) lo = v;
            delayMicroseconds(1000);
        }
        baseline[i] = (lo == 0xFFFF) ? 100 : lo;
        Serial.printf(" %u", baseline[i]);
    }
    Serial.println();

    uint32_t start = millis();
    while (millis() - start < cfg::SAFE_MODE_HOLD_MS) {
        for (int i = 0; i < cfg::PAD_COUNT; ++i) {
            uint16_t v = (uint16_t)touchRead(cfg::PAD_PINS[i]);
            // 无效读数或未显著低于基线 → 非安全模式手势
            if (v == 0
                || v >= baseline[i] * cfg::TOUCH_PRESS_NUM / cfg::TOUCH_PRESS_DEN)
                return false;
        }
        delayMicroseconds(6250);
    }
    return true;
}

// ---- 串口控制台（装机 / 自测）--------------------------------
// 装机/换机时用串口下发家行街服务器地址与本人 API Key：
//   POLA-STREET host 192.168.3.122
//   POLA-STREET port 8443
//   POLA-STREET key sk_street_xxxx
// 只写 NVS，不回显 Key（串口日志里不落密钥）。
// 自测通道（无触摸硬件时也能验收界面）：
//   POLA-KEY s|b|n|p  注入按键（s=确认 b=返回 n=下 p=上）
//   POLA-SHOT        把当前屏幕以 1-bit BMP 吐到串口
// 注入的按键事件延迟投递：唤醒瞬间内核仍处于 sleeping_ 会把事件丢掉，
// 且内核在唤醒后有 600ms 的「输入抑制窗」（防唤醒触摸回声误开应用），
// 转场（90ms）期间也不宜投递 —— 统一延后 800ms。
static char g_pendingEv = 0;
static uint32_t g_pendingAt = 0;

static void consoleKey(char c) {
    os().wakeScreen();      // 睡眠态下事件会被内核丢弃；唤醒顺带重置空闲计时
    // 注入内核事件（走与真实手势同一条翻译路径：长按 T+H / 长按 P+Y）
    char ev = 0;
    switch (c) {
        case 's': case 'S': ev = EV_SELECT_HOLD; break;
        case 'b': case 'B': ev = EV_PY_HOLD; break;
        case 'n': case 'N': ev = EV_NAV_NEXT; break;
        case 'p': case 'P': ev = EV_NAV_PREVIOUS; break;
        case '>': ev = EV_SLIDE_NEXT; break;      // 桌面: 下一张
        case '<': ev = EV_SLIDE_PREVIOUS; break;  // 桌面: 上一张
        default: return;
    }
    g_pendingEv = ev;
    g_pendingAt = millis() + 800;   // > 唤醒抑制窗 600ms
    Serial.println("[key] queued");
}

static void consoleFlushKey() {
    if (!g_pendingEv) return;
    if ((int32_t)(millis() - g_pendingAt) < 0) return;
    char ev = g_pendingEv;
    g_pendingEv = 0;
    os().events().push(ev);
    Serial.println("[key] injected");
}

static void consoleShot() {
    os().wakeScreen();
    char path[40];
    if (!screenshot::capture(os().display(), path, sizeof(path))) {
        Serial.println("[shot] capture failed");
        return;
    }
    File f = LittleFS.open(path, "r");
    if (!f) {
        Serial.println("[shot] open failed");
        return;
    }
    Serial.println("[shot] begin");
    uint8_t chunk[64];
    size_t n;
    while ((n = f.read(chunk, sizeof(chunk))) > 0) Serial.write(chunk, n);
    Serial.println("[shot] end");
    f.close();
    LittleFS.remove(path);
}

// 按名字打开应用（自测/装机用；内部名，如 Street / Timer / Settings）
static void consoleOpen(const char* name) {
    os().wakeScreen();
    AppRegistry& reg = os().apps();
    int8_t id = reg.findName(name);
    if (id < 0) {
        Serial.printf("[open] no app '%s'\n", name);
        return;
    }
    PolaPage* p = reg.create(id);
    if (!p) {
        Serial.println("[open] create failed");
        return;
    }
    os().switchPage(p);
    Serial.printf("[open] %s\n", name);
}

static void streetConfigSerial() {
    static char line[128];
    static size_t n = 0;
    consoleFlushKey();
    while (Serial.available()) {
        const char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (n) {
                line[n] = 0;
                char* v = strstr(line, "POLA-STREET ");
                if (v) {
                    v += 12;   // 跳过 "POLA-STREET "（12 字符）
                    char* sp = strchr(v, ' ');
                    if (sp) {
                        *sp = 0;
                        const char* val = sp + 1;
                        auto& cfg = os().ctx().config;
                        if (!strcmp(v, "url")) {
                            cfg.setStreetUrl(val);
                            Serial.printf("[street] url = %s\n", val);
                        } else if (!strcmp(v, "key")) {
                            cfg.setStreetKey(val);
                            Serial.printf("[street] key saved (%d chars)\n", (int)strlen(val));
                        }
                    }
                } else if (!strncmp(line, "POLA-KEY ", 9)) {
                    consoleKey(line[9]);
                } else if (!strcmp(line, "POLA-SHOT")) {
                    consoleShot();
                } else if (!strncmp(line, "POLA-OPEN ", 10)) {
                    consoleOpen(line + 10);
                }
                n = 0;
            }
            continue;
        }
        if (n < sizeof(line) - 1) line[n++] = c;
    }
}

void setup() {
    Serial.begin(115200);
    // 最高 CPU 频率（榨性能；睡眠时内核会降回 80MHz）
    setCpuFrequencyMhz(240);
    Serial.printf("\n[boot] POLA-OS C++ %s starting...\n", cfg::VERSION);

    // 一通电立刻亮: 屏幕 + LOGO 渐亮动画最优先(先于安全模式检测/
    // NVS/传感器/网络), 之后再加载其它服务
    os().bootSplash();

    bool safeMode = detectSafeMode();
    Serial.printf("[boot] safe mode detect done: %d (%lums)\n",
                  safeMode, (unsigned long)millis());

    // 高级技术1: 连续崩溃自恢复 —— 短时间内反复重启(看门狗/panic)
    // 达到 3 次则本次以安全模式启动 (只装载核心应用), 防止坏应用
    // 把系统锁死在崩溃循环里; 正常运行 60s 后计数清零。
    if (crashMagic != CRASH_MAGIC) {
        crashMagic = CRASH_MAGIC;
        crashCount = 0;
    }
    esp_reset_reason_t rr = esp_reset_reason();
    if (rr == ESP_SLEEP_WAKEUP_TOUCHPAD || rr == ESP_SLEEP_WAKEUP_TIMER) {
        crashCount = 0;    // 深睡唤醒 = 上一轮健康运行至主动入睡, 不计崩溃
    } else if (rr == ESP_RST_BROWNOUT) {
        // 欠压复位是供电瞬态(拓展板电池电压暂降)而非软件崩溃 ——
        // 计入会让电池供电设备在几次欠压后误入安全模式
        crashCount = 0;
    } else {
        crashCount++;
    }
    Serial.printf("[boot] crash count: %u\n", crashCount);
    if (crashCount >= 3) {
        Serial.println("[boot] 3 次连续崩溃 → 强制安全模式");
        safeMode = true;
    }

    // 存储挂载（Notes/Files 使用；失败不阻塞系统启动）
    if (!LittleFS.begin(true)) {
        Serial.println("[boot] LittleFS mount FAILED (files apps disabled)");
    } else {
        Serial.println("[boot] LittleFS mounted");
    }

    os().setup(safeMode);
    Serial.println("[boot] kernel running");
    // 深睡唤醒标识: 提示用户这是触摸唤醒的重启而非冷启动
    if (esp_reset_reason() == ESP_SLEEP_WAKEUP_TOUCHPAD)
        os().notify(tr("Touch wakeup", "触摸唤醒"));

    // 高级技术2: 硬件看门狗 —— loop 任务 10s 无喂狗即自动重启,
    // 兜底任何渲染死锁; tick() 每帧喂狗 (帧间隔最大 125ms, 余量 80 倍)
    esp_task_wdt_init(10, true);
    esp_task_wdt_add(NULL);
    // IDLE0 退出看门狗: 核0 常驻长任务(语音助手 TLS 握手/ASR 上传、
    // OTA flash 擦写)会连续 >10s 让不出 CPU, IDLE0 饿死触发 panic
    // 重启 —— "语音助手识别未完成即重启"的根因。渲染死锁兜底由
    // loopTask 看门狗承担, IDLE0 监视是 arduino 默认配置的误伤。
    esp_task_wdt_delete(xTaskGetIdleTaskHandleForCPU(0));
}

void loop() {
    streetConfigSerial();   // 家行街配置通道（串口）
    os().tick();
    esp_task_wdt_reset();       // 喂狗
    // 运行满 60s 证明系统稳定 → 清零崩溃计数
    static bool stable = false;
    if (!stable && millis() > 60000) {
        crashCount = 0;
        stable = true;
        Serial.println("[boot] 60s 稳定运行, 崩溃计数清零");
    }
}
