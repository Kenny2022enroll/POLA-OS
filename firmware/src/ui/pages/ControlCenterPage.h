// ============================================================
// 文件: firmware/src/ui/pages/ControlCenterPage.h
// 用途: 通知/控制中心覆盖层（对应 apps/controlcenter.py，HIG 布局）。
//   全局 A+B 打开；A+B 或 P+Y 关闭。四行快捷控制（无标题行，
//   从状态条正下方开始，避免与系统条重叠）:
//   Auto-brt / Bright / Night / Msgs(打开通知历史)。
//   配置即时写 NVS。
// 布局: 行 y = 12/24/36/48，全部位于 12..64 内容区。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/ExamCtrl.h"    // 考试模式 PIN 退出(社区版桩 / Pro 闭源实现)
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/WheelInput.h"
#include "services/Screenshot.h"
#include "ui/pages/NotificationsPage.h"
#include "ui/pages/TasksPage.h"
#include "ui/pages/ChatPage.h"

namespace pola {

// 与设置页同步 8 档亮度(底段加密贴合暗部感知)
static const int32_t kCcBrightSteps[8] = {10, 20, 30, 45, 60, 75, 90, 100};

class ControlCenterPage : public PolaPage {
public:
    const char* pageName() const override { return "ControlCenter"; }
    static ControlCenterPage& instance() { static ControlCenterPage p; return p; }

    void onEnter() override { index_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        // A+B 再按或 P+Y → 关闭覆盖层
        if (ev == EV_BACK || ev == EV_GLOBAL_AB) return RESULT_POP;
        // 考试模式: 输入 PIN 中交给轮盘
        if (wheel_) {
            char r = wheel_->handleEvent(ev);
            if (r == 'D') {
                char pin[8] = "";
                os().ctx().config.examPin(pin, sizeof(pin));
                if (strcmp(wheel_->text(), pin) == 0) {
                    wheel_ = nullptr;
                    // 退出考试(社区版恒 false; Pro 为闭源实现)
                    if (exam::exit())
                        os().notify(tr("Exam over", "考试结束"));
                    return RESULT_POP;
                }
                wheel_ = nullptr;
                os().notify(tr("Wrong PIN", "PIN 错误"));
                return RESULT_REDRAW;
            }
            if (r == 'C') { wheel_ = nullptr; return RESULT_REDRAW; }
            return RESULT_REDRAW;
        }
        switch (ev) {
            case EV_NAV_NEXT:
                index_ = (index_ + 1) % ROW_COUNT; return RESULT_REDRAW;
            case EV_NAV_PREVIOUS:
                index_ = (index_ + ROW_COUNT - 1) % ROW_COUNT; return RESULT_REDRAW;
            case EV_SELECT:
                activate(); return RESULT_REDRAW;
            default:
                return RESULT_IGNORED;
        }
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        // 考试锁定中: 控制中心只渲染"考试关闭"一行(其余功能全部隐藏,
        // 防止考试期间改亮度/看通知/开任务), PIN 正确方可解除
        if (os().examActive()) {
            int y = 12;
            glyph::rowBg(d, y, true);
            d.setDrawColor(0);
            char v[12];
            snprintf(v, sizeof(v), "%s", tr("PIN", "输PIN"));
            glyph::rowValue(d, y, true, v);
            d.text(tr("Exam: turn off", "考试模式: 关闭"), 20, y);
            d.setDrawColor(1);
            glyph::keyHints(d, true, true);
            return;
        }
        // 图形化: 每行 = 图标 + 右对齐值；选中行整行反色（HIG 风格）
        // 最多 4 行可见, 5 项 → index_==4 时显示项1..4
        static const char* rows_zh[ROW_COUNT] =
            {"自动亮度", "亮度", "夜间", "通知", "任务", "聊天导出", "截屏"};
        int start = (index_ >= 3) ? index_ - 3 : 0;   // 滚动窗: 4 行可见
        SystemContext& c = os().ctx();
        for (int i = 0; i < ROW_COUNT; ++i) {
            int vi = i - start; if (vi < 0 || vi >= 4) continue;
            int y = 12 + vi * 12;
            bool sel = (i == index_);
            glyph::rowBg(d, y, sel);
            d.setDrawColor(sel ? 0 : 1);
            switch (i) {
                case 0: glyph::sun(d, 3, y + 1); break;
                case 1: glyph::bars(d, 3, y); break;
                case 2: glyph::moon(d, 3, y + 1); break;
                case 3: glyph::bell(d, 3, y); break;
            }
            char value[12];
            if (i == 0) snprintf(value, sizeof(value), "%s",
                                 tr(c.config.autoBrightness() ? "on" : "off",
                                    c.config.autoBrightness() ? "开" : "关"));
            else if (i == 1) {
                if (c.config.autoBrightness())
                    snprintf(value, sizeof(value), "%s", tr("auto", "自动"));
                else
                    snprintf(value, sizeof(value), "%d",
                             (int)c.config.brightness());
            } else if (i == 2)
                snprintf(value, sizeof(value), "%s",
                         c.config.nightMode() == 2 ? tr("auto", "自动")
                       : c.config.nightMode() == 1 ? tr("on", "开")
                                                   : tr("off", "关"));
            else if (i == 3)
                snprintf(value, sizeof(value), "(%d)", c.notify.count());
            else if (i == 5)
                snprintf(value, sizeof(value), "%s",
                         tr(ChatPage::exportActive() ? "on" : "off",
                            ChatPage::exportActive() ? "开" : "关"));
            else {
                value[0] = 0;
            }
            glyph::rowValue(d, y, sel, value);   // 每行都要画值区(含空值)
            d.text(rows_zh[i], 20, y);        // 图标右侧短标签
            d.setDrawColor(1);
        }
        glyph::keyHints(d, true, true);
    }

private:
    ControlCenterPage() = default;
    friend class AppRegistry;

    static constexpr int ROW_COUNT = 7;

    void activate() {
        SystemContext& c = os().ctx();
        if (os().examActive()) {   // 考试中唯一动作: 输 PIN 关闭
            wheel_ = new (&wheelBuf_) WheelInput(
                tr("Exam PIN", "考试PIN"), "0123456789", 4);
            return;
        }
        switch (index_) {
            case 0: {   // Auto-brt 开关；关掉时立即套用手动亮度
                bool on = !c.config.autoBrightness();
                c.config.setAutoBrightness(on);
                if (!on) os().applyBrightness(c.config.brightness());
                break;
            }
            case 1: {   // 手动亮度循环 8 档（auto 时不可调）
                if (c.config.autoBrightness()) break;
                int32_t cur = c.config.brightness();
                int idx = 4;
                for (int i = 0; i < 8; ++i)
                    if (kCcBrightSteps[i] == cur) { idx = i; break; }
                int32_t next = kCcBrightSteps[(idx + 1) % 8];
                c.config.setBrightness(next);
                os().applyBrightness((int)next);
                break;
            }
            case 2: {   // 夜间主题: 关→开→自动 三态循环
                int32_t m = (c.config.nightMode() + 1) % 3;
                c.config.setNightMode(m);
                os().applyInvert(os().nightActive());
                break;
            }
            case 3:     // 打开通知历史页
                os().switchPage(&NotificationsPage::instance(), TS_RISE);
                break;
            case 4:     // 最近任务（图标网格）
                os().switchPage(&TasksPage::instance(), TS_RISE);
                break;
            case 5:     // 聊天导出: 开启 45680 HTTP 下载(时间戳文件名)
                if (ChatPage::exportActive()) {
                    ChatPage::stopExport();
                    os().notify(tr("Export off", "导出已关"));
                } else {
                    ChatPage::startExport();
                }
                break;
            case 6: {   // 截屏: 当前帧 → LittleFS /s/*.bmp
                char path[32];
                if (screenshot::capture(os().display(), path, sizeof(path))) {
                    char msg[36];
                    snprintf(msg, sizeof(msg), "%s %s",
                             tr("Saved", "已保存"), path);
                    os().notify(msg);
                } else {
                    os().notify(tr("Save failed", "保存失败"));
                }
                break;
            }
        }
    }

    uint8_t index_ = 0;
    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t wheelBuf_[sizeof(WheelInput)];
};


} // namespace pola