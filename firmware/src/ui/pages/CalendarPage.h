// ============================================================
// 文件: firmware/src/ui/pages/CalendarPage.h
// 用途: 日历(月视图) —— 本地时区(NTP 校时后准确)。
//   网格用 U8g2 内置 5x7 小字体(24 列宽 ÷ 7 列), 页头用 wqy12;
//   O/N 翻月, T+H 回到本月。月份跨 6 周时第 6 行不显示(128px 取舍)。
// ============================================================
#pragma once
#include <time.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/FontPola.h"

namespace pola {

class CalendarPage : public PolaPage {
public:
    const char* pageName() const override { return "Calendar"; }
    static CalendarPage& instance() { static CalendarPage p; return p; }

    void onEnter() override {
        jumpToday();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_NAV_NEXT || ev == EV_SELECT) {  // SELECT=下月(翻页直觉)
            if (++viewM_ > 12) { viewM_ = 1; ++viewY_; }
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS) {
            if (--viewM_ < 1) { viewM_ = 12; --viewY_; }
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_SELECT_HOLD) { jumpToday(); markDirty(); return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        U8G2& u = d.u8g2();

        // 页头: 2026年10月 (wqy12, 上移腾出网格空间)
        char head[24];
        if (lang::current) {
            snprintf(head, sizeof(head), "%d年%d月", viewY_, viewM_);
        } else {
            static const char* MON[13] = {"", "Jan", "Feb", "Mar", "Apr",
                "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            snprintf(head, sizeof(head), "%s %d", MON[viewM_], viewY_);
        }
        d.text(head, 34, 10);
        d.hline(0, 14, 128);

        // 星期行: 中文用 wqy12(一字一位), 英文用 5x7 单字母
        static const char* WD_EN[7] = {"S", "M", "T", "W", "T", "F", "S"};
        static const char* WD_ZH[7] = {"日", "一", "二", "三", "四", "五", "六"};
        if (lang::current) {
            for (int w = 0; w < 7; ++w)
                d.text(WD_ZH[w], w * 18 + 6, 19);
        } else {
            U8G2& uw = d.u8g2();
            uw.setFont(u8g2_font_5x7_tf);
            for (int w = 0; w < 7; ++w)
                uw.drawStr(w * 18 + 7, 24, WD_EN[w]);
        }

        // 日期网格: 5x7 小字体, 列宽 18px, 行距 6px, 6 行全放得下
        // (此前 5 行 + 行距 7px: 第 5 行基线 68px 越过屏底被裁,
        //  6 周月份第 6 行整行丢弃只画 "+")
        u.setFont(u8g2_font_5x7_tf);
        int firstWd = weekdayOf(viewY_, viewM_, 1);      // 0=周日
        int days = daysIn(viewY_, viewM_);
        int row = 0, col = firstWd;
        for (int day = 1; day <= days; ++day) {
            if (col > 6) { col = 0; ++row; }
            char b[4];
            snprintf(b, sizeof(b), "%d", day);
            int x = col * 18 + 12 - u.getStrWidth(b) / 2;
            int baseY = 33 + row * 6;                    // 33..63 全在屏内
            bool today = (day == todayD_ && viewM_ == todayM_
                          && viewY_ == todayY_);
            if (today) {
                u.drawBox(x - 2, baseY - 6, u.getStrWidth(b) + 4, 7);
                u.setDrawColor(0);
            }
            u.drawStr(x, baseY, b);
            if (today) u.setDrawColor(1);
            ++col;
        }
        u.setFont(u8g2_font_wqy12_t_pola);   // 恢复全局字体
        // 不画 keyHints: 6 行网格占满 64px, 底部提示条会与第 6 行重叠
    }

private:
    CalendarPage() = default;
    friend class AppRegistry;

    static int daysIn(int y, int m) {
        static const int D[13] = {0, 31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31};
        if (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0)) return 29;
        return D[m];
    }
    // Sakamoto 算法: 0=周日
    static int weekdayOf(int y, int m, int d) {
        static const int T[13] = {0, 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
        if (m < 3) --y;
        return (y + y / 4 - y / 100 + y / 400 + T[m] + d) % 7;
    }
    static int32_t tzOffsetSec() { return os().ctx().config.tzHours() * 3600; }

    void jumpToday() {
        time_t now = time(nullptr) + tzOffsetSec();
        struct tm tmv;
        gmtime_r(&now, &tmv);
        viewY_ = tmv.tm_year + 1900;
        viewM_ = tmv.tm_mon + 1;
        todayD_ = tmv.tm_mday;
        todayM_ = viewM_;
        todayY_ = viewY_;
    }

    int viewY_ = 2026, viewM_ = 1;
    int todayY_ = 0, todayM_ = 0, todayD_ = 0;
};

} // namespace pola