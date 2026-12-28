// ============================================================
// 文件: firmware/src/core/PolaOS.h
// 用途: 操作系统内核（对应 core/kernel.py Kernel + core/boot.py Boot）。
// 核心职责:
//   1. 30FPS 渲染调度（活动） / 8FPS 空闲调度 —— 全 millis() 驱动；
//   2. 事件分发与页面切换（os.switchPage / popPage 对外 API）；
//   3. 120ms 滑动转场渲染（ease 缓动 + 双页偏移绘制）；
//   4. 睡眠状态机（面板 off + CPU 降频，输入任务保持快速率以便点醒）；
//   5. 环境光自动亮度、状态栏编排。
// 双核模型（榨性能的关键）:
//   核0: 输入任务(4ms 采样触摸/按键) + 传感器低频采样；
//   核1: 本内核 loop —— 页面逻辑 + U8g2 渲染 + I2C。
//   两核间仅通过 FreeRTOS 事件队列与 volatile 快照通信，无锁、无堆。
// 帧节拍（替代 delay 的机制）:
//   tick() 在事件队列上带超时阻塞 —— 有输入立即醒，无输入精确睡到
//   下一帧截止点。这既是不用 delay() 的帧同步，也是空闲省电手段。
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "core/Events.h"
#include "core/Navigation.h"
#include "core/AppRegistry.h"
#include "core/DeltaUpdate.h"
#include "hal/Display.h"
#include "hal/Input.h"
#include "hal/AccelSensor.h"
#include "services/Context.h"
#include "ui/StatusBar.h"

namespace pola {

// 转场风格: 0=横滑(页面导航) 1=上滑(浮层: 控制中心/通知/任务)
// 2=无内核转场(页面自带动画, 如 App 库图标甩入甩出)
enum : uint8_t { TS_SLIDE = 0, TS_RISE = 1, TS_NONE = 2 };

class PolaOS {
public:
    static PolaOS& instance() { static PolaOS os; return os; }

    // 装配整个系统（setup 阶段调用一次；safeMode 来自六指开机手势）
    void setup(bool safeMode);
    // 一通电立刻亮: 显示屏初始化 + LOGO 渐亮动画 —— main.cpp 最先
    // 调用(先于安全模式检测/NVS/外设), setup 之后不再重复
    void bootSplash();
    // 主循环体（Arduino loop() 调用；内部阻塞等待事件或下一帧）
    void tick();

    // ---- 页面跳转 API（供各页面调用；页面均为静态单例，零分配） ----
    // orgX/orgY: 打开来源的图标屏幕坐标(缩放转场锚点, 默认屏幕中心;
    // 桌面启动时传中央图标位置 → "从图标放大"的 iOS 26 式转场)
    void switchPage(PolaPage* page, uint8_t style = TS_SLIDE,
                    int8_t orgX = 64, int8_t orgY = 32) {
        nav_.setEnergy(input_.takeEnergy());   // 手势能量 → 转场速度
        nav_.push(page, style, orgX, orgY);
    }
    void popPage() { nav_.pop(); }
    Navigation& nav() { return nav_; }
    PolaPage* currentPage() { return nav_.current(); }

    // ---- 子系统访问器 ----
    Display& display() { return display_; }
    SystemContext& ctx() { return ctx_; }
    AppRegistry& apps() { return apps_; }
    EventQueue& events() { return events_; }
    InputManager& input() { return input_; }

    // 通知（对应 apps.controlcenter.notify）: 入环 + 底部 Toast 浮层。
    // 人性化: 夜间免打扰期间普通通知只入通知环(控制中心可查),
    //   不弹浮层打扰 —— "到点必须被看到"的关键消息(计时/低电量/考试/
    //   OTA 回滚)由调用方以 critical=true 豁免。
    void notify(const char* msg, bool critical = false) {
        ctx_.notify.notify(msg);
        if (!critical && dndActive()) return;
        strncpy(toast_, msg, sizeof(toast_) - 1);
        toast_[sizeof(toast_) - 1] = 0;
        toastUntil_ = millis() + 2500;
        toastT0_ = toastUntil_ - 2500;
        PolaPage* page = nav_.current();
        if (page) page->markDirty();
    }

    // 免打扰生效条件: 用户开启"免扰" + 夜间主题处于自动档且当前在夜间
    // (手动开夜间主题只是视觉偏好, 不代表该安静了)
    bool dndActive() {
        return ctx_.config.dnd() && ctx_.config.nightMode() == 2
               && nightActive();
    }

    // 立即应用亮度（供设置页/控制中心）—— 300ms 平滑爬坡,
    // 突变改柔过渡(细节: 亮度调节不再"啪"地一跳)。
    // 显式手动调节同时注销本开机的低电量自动降亮(不与用户对抗)
    void applyBrightness(int percent) {
        lowBattDimmed_ = true;
        rampFrom_ = ctx_.power.brightness;
        rampTo_ = percent;
        rampT0_ = millis();
    }
    void applyInvert(bool on) { display_.setInvert(on); }
    // 渐进披露: 按 hintsMode 重算 footer 提示可见性（设置页改值后调用）
    void applyHintsMode();

    // 夜间主题是否应生效(人性化: 2=自动, 22:00-7:00 之间反色;
    // 时钟未同步时自动档不生效 —— 不做没有依据的猜测)
    bool nightActive();
    // 人性化: 计时器等"到点必须被看到"的场景强制唤醒屏幕
    void wakeScreen();
    // 系统级电源: 重启 / 关机(深睡, 触摸 P 键"开机")
    void systemReboot();
    void systemPowerOff();

    // 传感器冻结标志（睡眠时核0 停采，跨核 volatile 单字节）
    volatile bool sensorsFrozen = false;

    // ---- 扩展子系统（懒初始化，均核1 专属） ----
    void startBle();                    // BLE 通知推送（NUS）
    void pauseBle();                    // 临时卸载 BLE 栈(语音助手让内存)
    void resumeBle();                   // 助手退出后重建 BLE NUS 服务
    void ensureNtpStarted();            // 联网即 NTP 校时(两版; 原在 pumpOta 内)
#if !POLA_NO_OTA
    void startOta();                    // ArduinoOTA 空中升级(Pro 零售版无)
    void pumpOta();                     // 每帧调用（需 WiFi 已连）
#endif
    bool saverActive() const { return saver_; }

    // ---- 考试/锁定模式（模式3: 教师端经 DeX 下发, Pro 授权） ----
    // 实现为版次分流: 社区版只有桩(src/core/ExamCtrl.h, 功能不存在),
    // Pro 实现在私有仓库 pro/ 目录(闭源)。此处只暴露查询入口。
    bool examActive() const;

private:
    PolaOS() = default;

    void handleEvent(char ev);          // 单事件分发（含 GLOBAL_AB 覆盖层）
    void stepFrame(uint32_t dt);        // 一帧：电源/状态栏/页面/转场/渲染
    void renderFrame();
    void renderDeXSlots();              // 强制重绘所有 DeX 槽位
    void renderTransition();
    void renderSaver();                 // 屏保大时钟
    void drawSaverClock();              // 大时钟内容(解锁动画带偏移重绘)
    void drawClockText(const char* t, bool synced);  // 大时钟内容(不带帧管理)
    void saverSlideAnim();              // 时钟翻分滑动过渡(旧屏上移新屏浮入)
    void unlockAnim();                  // 锁屏解锁: 上移滑出 + 界面浮起
    void renderToast(Display& d);       // 通知 Toast 浮层
    void renderDeltaProgress(Display& d); // 增量更新进度条浮层
    void enterSleep();
    void exitSleep(bool intoSaver = false);  // intoSaver: 唤醒直接回大时钟
    void enterDeepSleep();              // 深睡/关机共用(渐灭+触摸唤醒配置)
    void showBootLogo();                // 开机大字 LOGO + 渐亮
    void renderBootTransition();        // 开机 logo→主界面交叉模糊过渡
    void updateRate(bool busy, bool mid, bool trans, uint32_t now);
    bool pollRaiseToWake();             // 睡眠中轮询加速度计（true=抬手）
    void thermalGovernor();             // 温控调速
    void archiveSweep();                // APP 库自动归档扫描
    void persistArchivedNames();        // 掩码 → appName 列表写 NVS
    void loadFreqTable();               // NVS "freq" → 按名解析启动频率
    void persistFreqTable();            // 频率统计 → appName 键值表
    void holdAdaptiveMonitor();         // 长按过冲 → 阈值自动下调
    void dropGuard();                   // 跌落保护
    void startChatTask();               // 板间通讯 UDP 接收
    void pumpDeXCommands();             // DeX 配对审批页 + 考试指令(核1 侧)
    void humaneSweep();                 // 人性化巡检(夜间/WiFi/低电量, 5s)
    void processExamReq(const char* req); // "ON <app>" / "OFF" / "PIN <4>"
    static uint16_t ease(uint16_t progress);   // 1024 定点 smoothstep
    static void sensorTaskFunc(void* arg);    // 核0: 电池/环境光低频采样

    // ---- 子系统（全部静态成员，无堆） ----
    Display display_;
    EventQueue events_;
    InputManager input_;
    SystemContext ctx_;
    AppRegistry apps_;
    Navigation nav_;
    StatusBar statusBar_;

    // ---- 调度状态 ----
    uint32_t lastFrameMs_ = 0;
    uint32_t frameInterval_ = 1000 / cfg::FPS_ACTIVE;
    uint32_t idleInterval_ = 1000 / cfg::FPS_IDLE;
    uint32_t busyUntil_ = 0;
    bool sleeping_ = false;
    bool sleepDrawn_ = false;
    bool bootShown_ = false;            // bootSplash 已执行(开机LOGO仅一次)
    uint8_t runCpuMhz_ = 0;             // 睡眠前的 CPU 频率（0=未记录）
    // 核0→核1 亮度管道: 传感器任务只写目标值，内核统一应用
    volatile int32_t pendingBrightness_ = -1;
    // ---- 屏保/抬手亮屏状态 ----
    bool saver_ = false;                // 屏保大时钟显示中
    uint32_t saverMs_ = 0;              // 屏保累计时长
    uint32_t saverLastMin_ = 0xFFFF;    // 屏保已绘制的分钟
    char saverLastTime_[8] = "";        // 已显示的 HH:MM(变化→滑动过渡)
    char saverPrevTime_[8] = "";        // 过渡动画的旧时间
    bool saverTimeValid_ = false;       // 首帧不播动画
    AccelSensor accel_;                 // 抬手亮屏
    int8_t sleepPose_[3] = {0, 0, 0};   // 入睡姿态基线
    uint8_t raiseCount_ = 0;            // 连续偏差命中计数
    uint8_t accelTick_ = 0;             // 睡眠轮询分频
    uint32_t wakeGraceUntil_ = 0;       // 唤醒宽限: 到点无输入自动回睡
    uint32_t raiseCooldownUntil_ = 0;   // 抬手唤醒冷却(宽限回睡后 8s,
                                        //   打断"持机姿态→醒/睡乒乓")
    uint32_t wakeInputIgnoreUntil_ = 0; // 唤醒/解锁后事件抑制窗(和弦回声)
    uint32_t slideCooldownUntil_ = 0;   // 滑动冷却窗: 一次手势只翻一页
    uint8_t rotation_ = 0;              // 当前屏幕旋转 (0=正常, 2=180°)
    uint32_t lastRotateMs_ = 0;         // 上一次旋转检测时间 ms
    // ---- OTA ----
#if !POLA_NO_OTA
    bool otaUp_ = false;                // OTA 已配置
    bool otaBegun_ = false;             // OTA 已 begin（WiFi 连接后一次性）
#endif
    bool ntpStarted_ = false;           // NTP 校时已发起(一次性, 断重连不重复)
    bool bleUp_ = false;                // BLE 栈当前是否已装载
    bool radioUp_ = false;              // BLE 延迟启动已完成(开机 2.5s)
    bool wifiUp_ = false;               // WiFi 二段延迟(开机 5s, 浪涌分批)
    bool wifiCred_ = false;             // 是否存有 WiFi 凭证
    char wifiSsid_[17] = "";            // 凭证缓存(延迟启动用)
    char wifiPass_[41] = "";
    // ---- 通知 Toast 浮层 ----
    char toast_[24] = "";
    uint32_t toastUntil_ = 0;
    uint32_t toastT0_ = 0;              // 进出场动画基准
    bool toastShowing_ = false;
    // ---- 手动亮度爬坡 ----
    int rampFrom_ = 0, rampTo_ = 0;
    uint32_t rampT0_ = 0;
    // ---- 人性化状态 ----
    bool nightApplied_ = false;       // 夜间反色当前生效态(5s 对比)
    bool wifiSeenUp_ = false;         // WiFi 首次连上过
    bool wifiWasUp_ = false;          // WiFi 当前(上次检查)是否在线
    bool lowBattWarned_ = false;      // 低电量本开机内只提醒一次
    bool lowBattDimmed_ = false;      // 低电量已自动降亮(手动调节后注销)
    uint32_t lastMoveMs_ = 0;         // 最近一次显著活动时刻(久坐检测)
    uint32_t lastSedNotify_ = 0;      // 上次久坐提醒时刻
    uint32_t battCheck_ = 0;
    uint32_t lastTouchMs_ = 0;        // 最近触摸时刻(底栏提示自动隐藏)
    uint32_t burnMs_ = 0;             // 静态画面累计(防烧屏)
    uint8_t burnPhase_ = 0;           // 防烧屏偏移相位(0..3)
    uint32_t navAnimT0_ = 0;          // 确认反馈动画起点
    int8_t navAnimDir_ = 0;           // 反馈方向(1=按下, 0=无)
    // ---- 温控 ----
    uint32_t thermalCheck_ = 0;
    bool lowBrightness_ = false;        // 低电量省电状态
    uint32_t archiveCheck_ = 0;
    uint8_t thermalLevel_ = 240;
    // 转场快照: 转场开始时旧页渲染一次存入, 转场帧位块搬移替代每帧重渲染
    uint8_t transSnap_[128 * 64 / 8] = {};
    uint8_t transBuf_[128 * 64 / 8] = {};  // 转场暂存: 新页离屏渲染
    bool transSnapValid_ = false;
    PolaPage* snapForOld_ = nullptr;       // 快照对应的来源页(防连续切换幽灵页)
    void renderToScratch(PolaPage* page);  // 页面 → transBuf_(离屏)
    // raw 应用(游戏)的和弦仲裁: P+Y 短按=退出, 长按=方向; T+H 短按=暂停/确认, 长按=方向
    bool pendingBackExit_ = false;
    bool pendingSelect_ = false;
    // ---- DeX 配对审批页状态(核1 侧防重复入栈) ----
    // (考试/锁定模式状态已移至 exam:: 命名空间, 社区版为桩/Pro 为闭源实现)
    bool pairPushed_ = false;
    bool transitionHeld_ = false;      // 浮层被 A/B 按住压在半程
    // 灵动岛 AB 待决: 有灵动岛时 EV_GLOBAL_AB 不立即弹控制中心,
    // 等松开后按 hold 时长决定跳转(短按 → 灵动岛应用, 长按 → 通知中心)
    bool abPendingIsland_ = false;
};

// 全局访问点（对应 Python 侧 os.switchPage(...) 的书写习惯）
inline PolaOS& os() { return PolaOS::instance(); }

} // namespace pola