// ============================================================
// 文件: firmware/src/core/Navigation.h
// 用途: 页面栈 + 滑动转场状态机（对应 core/navigation.py，逻辑 1:1 移植）。
// 差异: 栈元素是静态单例指针（不拥有对象），无需 Python 版的
//   _enforce_depth 淘汰换内存逻辑 —— 但保留深度上限防止无限嵌套。
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "core/PolaPage.h"

namespace pola {

class Navigation {
public:
    static constexpr uint8_t MAX_DEPTH = 8;
    static constexpr uint32_t TRANSITION_MS = cfg::TRANSITION_MS;
    // 转场风格: 0=横滑(默认页面导航) 1=上滑(浮层类), 与 PolaOS::TS_* 对应
    // orgX/orgY: 本页打开时的"来源图标"屏幕坐标(缩放转场的锚点,
    // 打开从图标放大, 退出缩回同一图标); 非图标入口用屏幕中心
    void push(PolaPage* page, uint8_t style = 0,
              int8_t orgX = 64, int8_t orgY = 32) {
        if (!page || depth_ >= MAX_DEPTH) return;
        PolaPage* cur = current();
        if (cur) { cur->onPause(); }
        stack_[depth_] = page;
        orgX_[depth_] = orgX;
        orgY_[depth_] = orgY;
        pageStyle_[depth_] = style;
        depth_++;
        page->onEnter();
        style_ = style;
        // TS_NONE: 页面自带入场动画(App库图标甩入), 跳过内核统一转场
        if (style != 2) startTransition(cur, page, +1, orgX, orgY);
    }

    // 弹栈：返回上一页（栈底不可弹出），启动滑出转场
    PolaPage* pop() {
        if (depth_ <= 1) return nullptr;
        PolaPage* old = stack_[--depth_];
        uint8_t st = pageStyle_[depth_];
        clearTransitionRefs(old);
        old->onExit();
        PolaPage* cur = current();
        if (cur) { cur->onResume(); }
        if (st != 2) startTransition(old, cur, -1, orgX_[depth_], orgY_[depth_]);
        return old;
    }

    // 从栈中移除指定页（保留给错误处理路径）
    void remove(PolaPage* page) {
        for (uint8_t i = 0; i < depth_; ++i) {
            if (stack_[i] == page) {
                bool wasTop = (i == depth_ - 1);
                for (uint8_t j = i; j + 1 < depth_; ++j) stack_[j] = stack_[j + 1];
                depth_--;
                clearTransitionRefs(page);
                page->onExit();
                if (wasTop) {
                    PolaPage* cur = current();
                    if (cur) { cur->onResume(); cur->markDirty(); }
                }
                return;
            }
        }
    }

    PolaPage* current() const { return depth_ ? stack_[depth_ - 1] : nullptr; }
    // 栈顶页的来源图标坐标(缩放/飞入动画锚点)
    int8_t pageOrgX() const { return depth_ ? orgX_[depth_ - 1] : 64; }
    int8_t pageOrgY() const { return depth_ ? orgY_[depth_ - 1] : 32; }
    bool canGoBack() const { return depth_ > 1; }
    uint8_t depth() const { return depth_; }

    // ---- 转场 ----
    // 推进转场动画；返回 true 表示转场仍在进行
    bool update(uint32_t deltaMs) {
        if (!transOld_) return false;
        // 能量增益上限 2x(255 满能量): 增益过大会让 220ms 转场在
        // 1 帧内走完 —— 视觉上等于动画丢失, 只剩页面跳变
        transElapsed_ += (deltaMs * (1024 + energy_ * 4)) >> 10;
        if (transElapsed_ >= TRANSITION_MS) {
            transOld_ = nullptr; transNew_ = nullptr;
            return false;
        }
        return true;
    }
    // 输入能量(0..255): 转场推进速度随之加速 —— 快而重的手势
    // (快扫/重按)得到更快的转场, 轻触则保持从容
    void setEnergy(uint8_t e) { energy_ = e; }
    // 直接推进转场时间轴(浮层被"按住"后松手, 按时长加速归位)
    void boostElapsed(uint32_t ms) { if (transOld_) transElapsed_ += ms; }

    // 0..1024 定点进度（供内核做缓动与位移）
    uint16_t transitionProgress() const {
        if (!transOld_) return 1024;
        uint32_t raw = (transElapsed_ * 1024) / TRANSITION_MS;
        if (raw >= 1024) return 1024;
        // 非线性缓动: ease-out cubic (快速启动, 平滑减速)
        // t = raw/1024, ease = 1 - (1-t)^3
        // 定点运算优化: 防止inv^3溢出(使用64位中间值)
        uint32_t inv = 1024 - raw;
        uint64_t inv3 = (uint64_t)inv * inv * inv;
        uint32_t eased = 1024 - (uint32_t)(inv3 / 1048576ULL);
        return (uint16_t)(eased > 1024 ? 1024 : eased);
    }
    int8_t transitionDir() const { return transDir_; }
    PolaPage* transitionOld() const { return transOld_; }
    PolaPage* transitionNew() const { return transNew_; }
    uint8_t style() const { return style_; }
    // 本次转场的缩放锚点(来源图标坐标)
    int8_t transOrgX() const { return transOrgX_; }
    int8_t transOrgY() const { return transOrgY_; }

private:
    void startTransition(PolaPage* oldP, PolaPage* newP, int8_t dir,
                         int8_t ox, int8_t oy) {
        if (!oldP || !newP) { transOld_ = transNew_ = nullptr; return; }
        transOld_ = oldP; transNew_ = newP;
        transElapsed_ = 0; transDir_ = dir;
        transOrgX_ = ox; transOrgY_ = oy;
    }
    void clearTransitionRefs(PolaPage* p) {
        if (transOld_ == p) transOld_ = nullptr;
        if (transNew_ == p) transNew_ = nullptr;
    }

    PolaPage* stack_[MAX_DEPTH] = {};
    uint8_t depth_ = 0;
    int8_t orgX_[MAX_DEPTH] = {};        // 每页的来源图标坐标(见 push)
    int8_t orgY_[MAX_DEPTH] = {};
    uint8_t pageStyle_[MAX_DEPTH] = {};  // 每页的转场风格(pop 时回读)
    PolaPage* transOld_ = nullptr;
    PolaPage* transNew_ = nullptr;
    uint32_t transElapsed_ = 0;
    int8_t transDir_ = 0;
    int8_t transOrgX_ = 64, transOrgY_ = 32;
    uint8_t style_ = 0;
    uint8_t energy_ = 0;
};

} // namespace pola