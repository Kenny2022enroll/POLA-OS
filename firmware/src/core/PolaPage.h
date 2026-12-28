// ============================================================
// 文件: firmware/src/core/PolaPage.h
// 用途: 页面基类（对应 core/page.py 的 Page + core/app.py 的 App）。
// 按目标架构规范定义: onEnter() / update() / render(Display&) /
//   onKeyPressed(char)。生命周期钩子与 Python 版一一对应:
//   on_enter→onEnter, on_leave→onExit, on_resume→onResume,
//   on_pause→onPause, update(dt)→update(dt), on_event→onKeyPressed。
// 内存模型（与 Python 最大的差异）:
//   Python 每次启动 new 一个页面实例、退出卸载模块回收；
//   C++ 版所有页面为静态单例（见各页面 instance()），切换零分配，
//   状态复位统一放在 onEnter() 里（等价于 Python 的 open()）。
// 脏标记:
//   保留 Python 的 invalidate/dirty 思想，但 C++ 版 U8g2 全缓冲整帧
//   刷新，脏矩形仅用于"是否需要重绘"的门控（省 I2C 总线时间）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/Display.h"

namespace pola {

// onKeyPressed 返回值（对应 Python on_event 返回 None/True/BACK）
enum PageResult : uint8_t {
    RESULT_IGNORED = 0,   // 事件未处理，无重绘
    RESULT_REDRAW  = 1,   // 事件已处理，请求重绘
    RESULT_POP     = 2,   // 请求弹栈返回（P+Y 语义）
};

class PolaPage {
public:
    virtual ~PolaPage() = default;

    virtual const char* pageName() const { return "Page"; }

    // ---- 生命周期（由 Navigation/PolaOS 调用） ----
    virtual void onEnter() { markDirty(); }     // 进入：等价 Python open()+invalidate
    virtual void onExit() {}                    // 离开：等价 close()+资源清理
    virtual void onResume() { markDirty(); }    // 从上层页面返回
    virtual void onPause() {}                   // 被上层页面覆盖

    // ---- 每帧逻辑（30FPS 调度；返回 true 表示有变化需重绘） ----
    virtual bool update(uint32_t deltaMs) { (void)deltaMs; return false; }

    // 特殊应用(游戏等)豁免统一操作逻辑翻译层, 收到原始手势事件
    virtual bool rawEvents() const { return false; }
    // 教学页(引导/手势练习)豁免: 原始手势直通且不做游戏消解 ——
    // 教的正是原始手势本身(T+H/P+Y 长按与短按的区分), 游戏路径的
    // "长按弹栈/短按悬置"会破坏教学判定
    virtual bool teachEvents() const { return false; }
    // 标记为"应用"页面 → 渲染帧会被截图到最近任务
    virtual bool isApp() const { return false; }
    // 全屏页面: 顶栏/状态栏不绘制，让页面独占顶部区域
    virtual bool hidesStatusBar() const { return false; }
    // 中文输入法接管 O+N 长按(字母组 4) —— 活动时不触发语音助手
    virtual bool imeChord() const { return false; }
    // 高帧率请求(如 3D 游戏): 页面活动期间内核以 FPS_TRANS(60) 驱动
    virtual bool highRate() const { return false; }

    // ---- 渲染（内容区从 theme::STRIP_H 开始，状态条由内核绘制） ----
    virtual void render(Display& d) = 0;

    // ---- 按键/手势事件（事件码见 core/Events.h） ----
    virtual PageResult onKeyPressed(char key) { (void)key; return RESULT_IGNORED; }

    // ---- 脏标记 API ----
    void markDirty() { dirty_ = true; full_ = true; rx_ = ry_ = rw_ = rh_ = 0; }
    void markDirtyRect(int x, int y, int w, int h) {
        dirty_ = true;
        if (full_) return;
        rx_ = x; ry_ = y; rw_ = w; rh_ = h;
    }
    // 消费脏状态：返回是否需要重绘
    bool consumeDirty() {
        bool need = dirty_;
        dirty_ = false; full_ = false;
        return need;
    }
    bool isDirty() const { return dirty_; }

protected:
    PolaPage() = default;
    bool everEntered_ = false;   // false=首次进入(重置状态), true=保持

private:
    bool dirty_ = true;
    bool full_ = true;
    int rx_ = 0, ry_ = 0, rw_ = 0, rh_ = 0;   // 预留：脏矩形合并
};

} // namespace pola