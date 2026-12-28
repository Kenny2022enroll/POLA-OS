// ============================================================
// 文件: firmware/src/hal/Display.h
// 用途: U8g2 显示适配层（对应 MicroPython drivers.Display）。
// 职责:
//   1. 封装 U8g2 全缓冲（F 模式，1KB framebuffer），整帧 sendBuffer；
//   2. 提供 Python 版同款"左上角原点"文字坐标 —— U8g2 的 drawUTF8
//      以基线定位，这里自动换算 (y += ascent)，移植的页面无需改坐标语义；
//   3. 转场偏移 setDrawOffset()（对应 Python Display.set_offset），
//      供内核滑动转场时平移绘制两幅页面；
//   4. 亮度(setContrast)/反色(setInvertDisplay)/面板电源(setPowerSave)。
// 线程约束: 仅核1（渲染任务）访问；核0 严禁触碰（I2C 非线程安全）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include "config.h"
#include "ui/FontPola.h"

namespace pola {

class Display {
public:
    static const int WIDTH = 128;
    static const int HEIGHT = 64;

    void init() {
        // 先以标准 400kHz 起总线并做全地址扫描（诊断 + 供校准引脚），
        // 再提速到目标频率。U8g2 的 HW_I2C 变体在 ESP32 上会用构造参数
        // 引脚自行 Wire.begin（无频率参数 → 回落默认速率），故最后 setClock。
        Wire.begin(cfg::PIN_OLED_SDA, cfg::PIN_OLED_SCL, 400000);
        scanBus();
        Wire.setClock(cfg::I2C_BUS_HZ);
        u8g2_.setBusClock(cfg::I2C_BUS_HZ);
        u8g2_.begin();
        // 字体规范：全局统一 wqy12（12px，GB2312 全覆盖，drawUTF8 输入 UTF-8）
        setMainFont();
        u8g2_.setContrast(cfg::BRIGHTNESS_DEFAULT * 255 / 100);
        forceFullFrame();
    }

    // 全总线扫描: 打印所有应答地址（OLED 应为 0x3C）
    void scanBus() {
        Serial.printf("[boot] I2C scan (SDA=%d SCL=%d) devices:",
                      cfg::PIN_OLED_SDA, cfg::PIN_OLED_SCL);
        bool any = false;
        for (uint8_t addr = 1; addr < 127; ++addr) {
            Wire.beginTransmission(addr);
            if (Wire.endTransmission() == 0) {
                Serial.printf(" 0x%02X", addr);
                any = true;
            }
        }
        Serial.println(any ? "" : " NONE");
    }

    // ---- 帧管理 ----
    void beginFrame() { u8g2_.clearBuffer(); dirty_ = true; }
    // 脏条带局部刷新（脏矩形合并的落地形式）:
    //   帧缓冲按 8px 高的条带与上一帧比对, 仅回传变化的条带
    //   (updateDisplayArea) —— 静态页面单帧 I2C 从 1KB 降到 0,
    //   时钟页每分钟只发 1-2 条带。整帧回传仅在必要时(首次/受控)发生。
    void endFrame() {
        if (!dirty_) return;
        uint8_t* buf = (uint8_t*)u8g2_.getBufferPtr();
        if (fullSend_) {
            u8g2_.sendBuffer();
            memcpy(prev_, buf, sizeof(prev_));
            fullSend_ = false;
        } else {
            for (uint8_t b = 0; b < HEIGHT / 8; ++b) {
                uint8_t* p = buf + b * WIDTH;
                if (memcmp(prev_ + b * WIDTH, p, WIDTH) != 0) {
                    u8g2_.updateDisplayArea(0, b, WIDTH / 8, 1);
                    memcpy(prev_ + b * WIDTH, p, WIDTH);
                }
            }
        }
        dirty_ = false;
    }
    // 面板状态可能失同步时(上电/唤醒/反色切换)调用 → 下一帧整帧回传
    void forceFullFrame() { fullSend_ = true; }
    // 直接访问帧缓冲（转场快照/DeX 离屏渲染用; 布局: 列优先字节,
    // byte=(y>>3)*128+x, bit=y&7, LSB=顶部）
    uint8_t* buffer() { return (uint8_t*)u8g2_.getBufferPtr(); }

    // ---- 转场偏移（加在所有原语坐标上，对应 Python offset_x/y） ----
    void setDrawOffset(int x, int y) { offX_ = x; offY_ = y; }
    void resetDrawOffset() { offX_ = offY_ = 0; }

    // ---- 文字（y 为字符框顶部；内部换算为 U8g2 基线坐标） ----
    void text(const char* s, int x, int y) {
        u8g2_.drawUTF8(x + offX_, y + offY_ + ascent_, s);
        dirty_ = true;
    }
    // 小字体别名：本设计按规范统一 wqy12，保留接口名以兼容移植代码
    void textSmall(const char* s, int x, int y) { text(s, x, y); }
    int textWidth(const char* s) { return u8g2_.getUTF8Width(s); }
    int fontAscent() const { return ascent_; }
    int fontHeight() const { return 12; }

    // ---- 原语（全部转发 U8g2 原生 API，color: 1 白 0 黑） ----
    void pixel(int x, int y, uint8_t color = 1) {
        u8g2_.drawPixel(x + offX_, y + offY_);
        dirty_ = true;
    }
    void hline(int x, int y, int w, uint8_t color = 1) {
        setDrawColor(color); u8g2_.drawHLine(x + offX_, y + offY_, w);
        setDrawColor(1); dirty_ = true;
    }
    void vline(int x, int y, int h, uint8_t color = 1) {
        setDrawColor(color); u8g2_.drawVLine(x + offX_, y + offY_, h);
        setDrawColor(1); dirty_ = true;
    }
    void rect(int x, int y, int w, int h, uint8_t color = 1) {
        setDrawColor(color); u8g2_.drawFrame(x + offX_, y + offY_, w, h);
        setDrawColor(1); dirty_ = true;
    }
    void fillRect(int x, int y, int w, int h, uint8_t color = 1) {
        setDrawColor(color); u8g2_.drawBox(x + offX_, y + offY_, w, h);
        setDrawColor(1); dirty_ = true;
    }
    // 直线（Bresenham，转场偏移生效）
    void line(int x0, int y0, int x1, int y1) {
        int dx = abs(x1 - x0), dy = -abs(y1 - y0);
        int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            pixel(x0, y0);
            if (x0 == x1 && y0 == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
    // XBM 位图（LSB-first，U8g2 原生格式）—— 图标统一走这里
    void drawXBM(int x, int y, int w, int h, const uint8_t* bits) {
        u8g2_.drawXBM(x + offX_, y + offY_, w, h, bits);
        dirty_ = true;
    }
    void setDrawColor(uint8_t c) { u8g2_.setDrawColor(c); }

    // 进度条: x,y=左上角, w=总宽, h=高, pct=0~100
    void progressBar(int x, int y, int w, int h, uint8_t pct) {
            if (pct > 100) pct = 100;
            // 外框
            rect(x, y, w, h, 1);
            // 填充: 内外各留 2px 间距；最小 1px 避免 0% 像 bug
            int innerW = w - 4;
            int fill = (pct > 0) ? (innerW * pct / 100) : 0;
            if (pct > 0 && fill < 1) fill = 1;
            if (fill > 0) fillRect(x + 2, y + 2, fill, h - 4, 1);
        }

    // ---- 面板控制 ----
    void setBrightness(int percent) {
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;
        u8g2_.setContrast(percent * 255 / 100);
    }
    // 整屏反色（夜间主题）。U8g2 C++ 绑定没有 setInvertDisplay，
    // 直接向 SSD1106/SH1106 发送单字节命令: 0xA6 正常 / 0xA7 反相。
    void setInvert(bool on) {
        u8g2_.sendF("c", on ? 0xA7 : 0xA6);
    }
    void powerOff() { u8g2_.setPowerSave(1); }
    void powerOn()  { u8g2_.setPowerSave(0); forceFullFrame(); }

    // 屏幕旋转: 仅支持 0°(R0) 和 180°(R2)，保持 128×64 几何不变
    void setRotation(uint8_t r) {
        if (rotation_ == r) return;
        rotation_ = r;
        u8g2_.setDisplayRotation(r == 2 ? U8G2_R2 : U8G2_R0);
        forceFullFrame();
    }
    uint8_t getRotation() const { return rotation_; }

    U8G2& u8g2() { return u8g2_; }
    // 底层句柄 (最近任务截图读取 framebuffer 用)
    u8g2_t* raw() { return u8g2_.getU8g2(); }

private:
    void setMainFont() {
        // 存储优化: wqy12 子集字库（1120 字形，28.8KB；原 gb2312a 全量
        // 109KB）—— 覆盖本项目全部 UI 文案用字 + ASCII。字形清单见
        // tools/pola.map；新增文案用到清单之外的字会显示为空白，
        // 重新生成方法见 src/ui/FontPola.h 头注释。
        u8g2_.setFont(u8g2_font_wqy12_t_pola);
        ascent_ = u8g2_.getAscent();   // wqy12 ≈ 12，含上部留白
    }
    // U8g2 构造参数: (旋转回调, reset, clock, data)
    U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2_{U8G2_R0,
                                             U8X8_PIN_NONE,
                                             cfg::PIN_OLED_SCL,
                                             cfg::PIN_OLED_SDA};
    int offX_ = 0, offY_ = 0;
    int ascent_ = 12;
    bool dirty_ = false;
    bool fullSend_ = true;
    uint8_t rotation_ = 0;
    uint8_t prev_[WIDTH * HEIGHT / 8] = {};   // 上一帧快照（条带比对基准）
};

} // namespace pola