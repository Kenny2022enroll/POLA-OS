// ============================================================
// 文件: firmware/include/config.h
// 用途: 集中管理引脚定义、FPS、时序阈值、颜色常量等全部硬件/系统参数。
//       对应 MicroPython 版 drivers/__init__.py 顶部的常量区 +
//       services/__init__.py 的 DEFAULTS + core/kernel.py 的节奏参数。
// 原则: 改板子只改这里；代码里禁止出现裸数字引脚。
// ============================================================
#pragma once
#include <Arduino.h>
#include "edition.h"   // 版次宏(POLA_EDITION_PRO 等), 必须先于版本常量

namespace pola {
namespace cfg {

// ---------------- OLED（SH1106 128x64，掌控板丝印 P19/P20） ----------------
// 官方映射（labplus mpython 固件 port/builtins/machine_pin.c）:
//   P19(SCL)=GPIO22, P20(SDA)=GPIO23
// 触摸金手指: P23..P28 = GPIO 27/14/12/13/15/4（见下方 PAD_PINS）
static const int PIN_OLED_SCL = 22;
static const int PIN_OLED_SDA = 23;
// 原项目 devlib 将 I2C 超频到 1.25MHz 且稳定；U8g2 默认 400kHz。
// 实测 SH1106 在掌控板上 1MHz 稳定（整帧 sendBuffer ≈ 10ms，30FPS 富余）。
static const uint32_t I2C_BUS_HZ = 1000000;
// 亮度映射: setContrast(0..255)
static const int BRIGHTNESS_DEFAULT = 80;

// ---------------- 触摸金手指（顺序 P Y T H O N，物理从左到右） ----------------
// devlib: P=27 Y=14 T=12 H=13 O=15 N=4（均为 ESP32 touch 通道）
static const uint8_t PAD_PINS[6] = {27, 14, 12, 13, 15, 4};
static const int PAD_COUNT = 6;
// 触摸阈值: Arduino touchRead 的数值尺度与 MicroPython TouchPad.read
// 不同（实测掌控板未触摸基线约 65-93，MicroPython 约 400-600），固定
// 阈值不可移植。改为开机自适应: 每指采基线，按下/松开按基线比例判定。
static const int TOUCH_PRESS_NUM   = 3;   // 按下: 读数 < 基线 * 3/4
static const int TOUCH_PRESS_DEN   = 4;
static const int TOUCH_RELEASE_NUM = 7;   // 松开: 读数 >= 基线 * 7/8
static const int TOUCH_RELEASE_DEN = 8;

// ---------------- 物理 A/B 按键（低电平有效，内部上拉） ----------------
static const int PIN_BUTTON_A = 0;    // 对应 MicroPython 版 drivers.BUTTON_A_PIN
static const int PIN_BUTTON_B = 2;    // 对应 drivers.BUTTON_B_PIN

// ---------------- RGB 状态灯 (WS2812 ×3) ----------------
// 引脚已确认 (labplus 官方固件 mpython.py:1258):
//   rgb = NeoPixel(Pin(17, Pin.OUT), 3)  → GPIO 17, 3 颗
// 状态: 低电量=红 / 充电=绿呼吸 / 正常=熄灭 (最近一颗)
static const int PIN_RGB = 17;

// ---------------- 传感器 ----------------
static const int PIN_LIGHT_SENSOR  = 39;   // ADC1: 环境光（devlib.light）
static const int PIN_BATTERY_ADC   = 35;   // ADC1: 电池分压 2:1
static const int PIN_CHARGE_DETECT = -1;   // -1 = 无充电检测线（永不显示闪电）

// ---------------- 拓展板（乐动掌控 shield）电池 ----------------
// 官方固件 labplus/mpython boards/labplus-experiment-box-2024:
// 拓展板电量不走 ADC —— 主 I2C(P19/P20) 0x11 从机, 写命令 0x03
// 后读 1 字节 = 电量百分比 0..100。主板电池仍走 GPIO35 分压探测。
static const uint8_t EXT_BATT_I2C_ADDR = 0x11;
// 板载 MEMS 麦克风（官方 mpython.py:757 sound = ADC(Pin(36))）。
// 必须是 ADC1 通道 —— 录音期间 WiFi 开启（ADC2 与 WiFi 互斥）。
static const int PIN_MIC_ADC       = 36;   // ADC1_CH0（模拟输出, 无 I2S 数字麦）

// ---------------- 语音助手（O+N 长按唤起, 局域网本地服务, 不出外网） ----------------
// 硬件损耗策略: 录音零 Flash 磨损 —— WAV 只进 RAM（~47KB 上限,
// 临时 malloc, 上传完释放）, 不写 LittleFS。
static const uint32_t MIC_SAMPLE_HZ   = 8000;  // 电话音质; ASR 端内部重采样
static const uint32_t MIC_MAX_MS      = 6000;  // 单次录音上限（8kHz×6s≈47KB）
static const uint32_t MIC_SILENCE_MS  = 2000;  // 说话后静音自动停止(容忍句间停顿)
static const uint32_t ON_HOLD_MS      = 500;   // O+N 同时按住 → 唤起助手
// 局域网 AI 服务器（tools/lan_assistant_server.py）: 纯 HTTP, 密钥可选。
// 地址必须在使用前经助手设置页写入 NVS（默认无内置服务地址）。
// 模型按"够用就行"选小杯: qwen2.5:3b ≈1.9GB, 意图输出单行 JSON 绰绰
// 有余; 设备端设置页可改。识别端 faster-whisper base ≈145MB。
static const char AI_DEFAULT_MODEL[] = "qwen2.5:3b";  // Ollama 模型名

// ---------------- 帧调度（对应 Python Scheduler/Kernel 常量） ----------------
static const uint32_t FPS_ACTIVE = 30;        // 活动帧率（30FPS 渲染调度）
static const uint32_t FPS_TRANS  = 60;        // 超帧率: 仅 220ms 转场期间
                                              // 提到 60FPS —— 整帧 I2C≈10.7ms,
                                              // 16.6ms 预算可行, 功耗可忽略
static const uint32_t FPS_MID    = 16;        // 中间档（仅状态栏动效: 闪烁/Toast）
static const uint32_t FPS_IDLE   = 8;         // 静止帧率（省电）
static const uint32_t BUSY_HOLD_MS = 500;     // 事件/动画后再保持快速率 500ms
static const uint32_t TRANSITION_MS = 220;    // 页面转场时长（HIG: 200-250ms 舒适区）

// ---------------- 输入手势时序 ----------------
static const uint32_t CHORD_WINDOW_MS    = 260;  // 双指和弦配对窗口
static const uint32_t SELECT_HOLD_MS     = 250;  // T+H 长按 → 打开/确认
static const uint32_t GRID_HOLD_MS       = 250;  // P+Y 长按 → 返回/App库
static const uint32_t SLIDE_WINDOW_MS    = 180;  // 相邻指滑动判定窗口(220→180, 选项卡滑动更跟手)
static const uint32_t AB_CHORD_WINDOW_MS = 300;  // A+B 和弦窗口
static const uint32_t IME_HOLD_MS        = 400;  // Y+T/H+O 长按 → 输入法字母组
static const uint32_t SAFE_MODE_HOLD_MS  = 2000; // 开机六指同按 → 安全模式

// ---------------- 电源 ----------------
static const uint32_t WAKE_CONFIRM_MS = 30;   // 唤醒确认时长
static const uint32_t WAKE_GRACE_MS   = 3000; // 唤醒宽限: 抬手唤醒后无输入自动回睡
static const uint32_t HINTS_HIDE_MS   = 5000; // 底栏提示: 无触摸自动隐藏时长
static const uint32_t SLEEP_CPU_MHZ   = 80;   // 睡眠时降频（WiFi 开启时跳过）

// ---------------- 电池估算曲线（mV → %，与 Python 版一致） ----------------
static const int BATT_EMA_DIV = 4;
static const int BATT_MIN_PERCENT_BLINK = 10; // 低于此值状态栏闪烁

// ---------------- 版本与版次（双版次体系, 见 docs/版本体系.md） ----------------
// 主版本号: 社区版与 Pro **共用同一世代号** —— 同一源代码基线、同步发布,
//   版本号不区分版次; 版次由构建宏注入(唯一事实来源 include/edition.h):
//     社区版(默认, 开源):  EDITION="Community"  BUILD="cpp-community"
//                          → 完整标识 "0.8.0 社区版" / 0.8.0-community
//     Pro(私有仓库构建):   EDITION="Pro"        BUILD="cpp-pro"
//                          → 完整标识 "0.8.0 Pro" / 0.8.0-pro
//   Pro 零售包在版本号外另带打包日期(见 POLA-OS-PRO/tools/package_pro.sh)。
static const char  VERSION[] = "0.8.0";
static const char* EDITION   = POLA_EDITION_EN;
static const char* BUILD     = POLA_EDITION_PRO ? "cpp-pro" : "cpp-community";

} // namespace cfg
} // namespace pola
