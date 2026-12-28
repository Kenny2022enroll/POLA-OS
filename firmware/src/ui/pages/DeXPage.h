// ============================================================
// 文件: firmware/src/ui/pages/DeXPage.h
// 用途: DeX 模式板端显示 —— 粒子动画（数据上云特效）。
//
// 视觉效果:
//   暗色背景上，粒子从屏幕顶部中心区域（x=32~96, y=0~8）涌现，
//   向外侧和下方飘散，逐渐透明消失。象征画面数据正在向浏览器"云端"传输。
//
// 性能约束:
//   16 粒子，4 位定点坐标（4.4），仅整数加减法 + 像素绘制，
//   不涉及浮点 / sin / cos，帧耗时 < 0.5ms。
//   渲染间隔 2 帧（~15FPS）进一步降低 CPU 占用。
//
// 交互:
//   T+H 长按 → 退出 DeX 模式（返回设置页）
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/PolaPage.h"
#include "hal/Display.h"
#include "core/Events.h"
#include "core/PolaOS.h"
#include "services/DeXServer.h"

namespace pola {

class DeXPage : public PolaPage {
public:
    static constexpr uint8_t MAX_P = 16;

    static DeXPage& instance() { static DeXPage p; return p; }
    const char* pageName() const override { return "DeX"; }
    bool isApp() const override { return true; }

    void onEnter() override {
        frameSkip_ = 0;
        for (uint8_t i = 0; i < MAX_P; ++i) {
            particles_[i].life = 0;
            particles_[i].x = particles_[i].y = 0;
            particles_[i].vx = particles_[i].vy = 0;
        }
        // 启动 DeX 服务（如果尚未运行）
        if (!DeXServer::instance().active()) {
            DeXServer::instance().start(&os().events(), &os().display());
            char url[48];
            DeXServer::instance().url(url, sizeof(url));
            char msg[30];
            snprintf(msg, sizeof(msg), "DeX %s", url);
            os().notify(msg);
        }
        markDirty();
    }

    void onExit() override {
        // 离开 DeXPage 时关闭服务
        DeXServer::instance().stop();
    }

    bool update(uint32_t deltaMs) override {
        (void)deltaMs;
        ++frameSkip_;
        if (!(frameSkip_ & 1)) return false; // 每 2 帧更新一次
        if (!DeXServer::instance().active()) return false;

        // 更新现有粒子
        for (uint8_t i = 0; i < MAX_P; ++i) {
            auto& p = particles_[i];
            if (p.life == 0) continue;
            p.x += p.vx;
            p.y += p.vy;
            // 轻微重力
            if (p.vy < 4) p.vy += 1;
            if (p.life > 0) --p.life;
            // 边界裁剪
            if (p.x < 0 || p.x > 2040 || p.y < 0 || p.y > 1008) {
                // 2040 = (127<<4)+8, 1008 = (63<<4)
                p.life = 0;
            }
        }

        // 生成新粒子（每帧 1~3 个，顶部中心涌现）
        uint8_t spawn = 1 + (random(3));
        for (uint8_t s = 0; s < spawn; ++s) {
            int slot = -1;
            for (uint8_t i = 0; i < MAX_P; ++i) {
                if (particles_[i].life == 0) { slot = i; break; }
            }
            if (slot < 0) break;
            auto& p = particles_[slot];
            p.x = 512 + (random(64) << 4);          // 512~1520 → 32~95
            p.y = random(8) << 4;                    // 0~112
            // 速度：向外扩散 + 向下
            int8_t sx = (int8_t)(random(32) - 16);   // -16..15
            p.vx = sx;
            p.vy = (int8_t)(2 + random(4));          // 2..5
            p.life = 20 + random(30);                // 20..49 帧寿命
        }

        markDirty();
        return true;
    }

    void render(Display& d) override {
        // 暗背景
        d.setDrawColor(0);
        d.fillRect(0, 0, 128, 64, 0);
        d.setDrawColor(1);

        // 顶部标题
        const char* title = "POLA DeX";
        int tw = d.textWidth(title);
        d.text(title, 64 - tw / 2, 2);

        // 粒子
        for (uint8_t i = 0; i < MAX_P; ++i) {
            const auto& p = particles_[i];
            if (p.life == 0) continue;
            // 亮度随生命衰减
            uint8_t px = (uint8_t)(p.x >> 4);
            uint8_t py = (uint8_t)(p.y >> 4);
            if (px >= 128 || py >= 64) continue;

            if (p.life > 10) {
                d.pixel(px, py);
                // 亮粒子加一点闪烁拖尾
                if ((p.life & 2) && px < 127 && py < 63)
                    d.pixel(px + 1, py);
            } else if (p.life > 3) {
                d.pixel(px, py);
            }
        }

        // 底部: URL + 诊断(帧数/槽位)
        char url[48];
        DeXServer::instance().url(url, sizeof(url));
        d.text(url, 2, 55);
        char stat[20];
        snprintf(stat, sizeof(stat), "F%u S%d", DeXServer::instance().framesSent(),
                 (int)DeXServer::instance().slotsActive());
        d.text(stat, 96, 55);

        // 状态指示器：闪烁的圆点表示活跃槽位
        uint8_t activeCount = 0;
        for (uint8_t i = 0; i < DeXServer::MAX_SLOTS; ++i) {
            if (DeXServer::instance().slot(i).active) ++activeCount;
        }
        if (activeCount > 0) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%u app(s) running", activeCount);
            int bw = d.textWidth(buf);
            d.text(buf, 64 - bw / 2, 44);
        } else {
            const char* hint = "Open browser to start";
            int hw = d.textWidth(hint);
            d.text(hint, 64 - hw / 2, 44);
        }
    }

    PageResult onKeyPressed(char key) override {
        // 退出 DeX: A+B / 长按T+H / 长按P+Y
        if (key == EV_GLOBAL_AB || key == EV_SELECT_HOLD
            || key == EV_PY_HOLD) {
            return RESULT_POP;
        }
        // 真实键盘映射: 设备键直译为 DeX 槽位应用的标准事件
        // (与浏览器端键盘映射同表) —— P+Y=Esc返回 T+H=Enter
        // O/N=←→方向 A/B 键跟随 NAV。长按语义由各应用自解释。
        char ev = 0;
        switch (key) {
            case EV_BACK:            ev = EV_BACK;          break;  // Esc
            case EV_SELECT:
            case EV_SELECT_RELEASE:
            case EV_CONFIRM:         ev = EV_SELECT;        break;  // Enter
            case EV_NAV_NEXT:
            case EV_SLIDE_NEXT:      ev = EV_NAV_NEXT;      break;  // →
            case EV_NAV_PREVIOUS:
            case EV_SLIDE_PREVIOUS:  ev = EV_NAV_PREVIOUS;  break;  // ←
            default: return RESULT_IGNORED;
        }
        bool handled = false;
        for (uint8_t i = 0; i < DeXServer::MAX_SLOTS; ++i) {
            auto& s = DeXServer::instance().slot(i);
            if (s.active && s.page) {
                s.page->onKeyPressed(ev);
                s.dirty = true;
                handled = true;
            }
        }
        return handled ? RESULT_REDRAW : RESULT_IGNORED;
    }

private:
    DeXPage() = default;

    struct Particle {
        int16_t x, y;   // 4.4 定点坐标（val >> 4 = 像素坐标）
        int8_t  vx, vy; // 速度
        uint8_t life;   // 剩余帧寿命
    };
    Particle particles_[MAX_P];
    uint8_t  frameSkip_ = 0;
};

} // namespace pola