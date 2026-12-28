// ============================================================
// 文件: firmware/src/services/Screenshot.h
// 用途: 截屏(系统功能) —— 把当前帧缓冲写成 1-bit BMP 到
//   LittleFS /s/scr_<本地时间>.bmp(控制中心→截屏 触发)。
//   BMP 行序自底向上、行内 MSB=左像素, 与 U8g2 列优先 LSB=顶
//   布局互转; 128×64 行数据 16B/行天然 32 位对齐, 无需填充。
// ============================================================
#pragma once
#include <Arduino.h>
#include <LittleFS.h>
#include "core/PolaOS.h"
#include "hal/Display.h"

namespace pola {
namespace screenshot {

// bmp: 调用方提供 ≥1078 字节缓冲; 返回写入路径, 失败返回 false
inline bool capture(Display& d, char* outPath, size_t cap) {
    if (!LittleFS.exists("/s")) LittleFS.mkdir("/s");
    // 文件名: 时间已校时用本地时间, 否则用开机毫秒
    char name[24];
    time_t now = time(nullptr) + os().ctx().config.tzHours() * 3600;
    if (now > 946684800) {
        struct tm tmv;
        gmtime_r(&now, &tmv);
        snprintf(name, sizeof(name), "scr_%02d%02d%02d%02d%02d",
                 tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
                 tmv.tm_sec);
    } else {
        snprintf(name, sizeof(name), "scr_%lu",
                 (unsigned long)millis());
    }

    // 1086 = 14 文件头 + 40 信息头 + 8 调色板 + 1024 像素(64 行×16B)。
    // 旧值 1078 少 8 字节 → y=63 行写越界静态区 8B, 且文件尾损坏
    static uint8_t bmp[14 + 40 + 8 + 1024];
    // BITMAPFILEHEADER (14B) + BITMAPINFOHEADER (40B) + 2 色调色板 (8B)
    const uint32_t dataSize = 128 * 64 / 8;          // 1024
    const uint32_t fileSize = 14 + 40 + 8 + dataSize;
    uint8_t* p = bmp;
    *p++ = 'B'; *p++ = 'M';
    auto put32 = [&p](uint32_t v) {
        *p++ = v & 0xFF; *p++ = (v >> 8) & 0xFF;
        *p++ = (v >> 16) & 0xFF; *p++ = (v >> 24) & 0xFF;
    };
    put32(fileSize);
    put32(0);                       // 保留
    put32(62);                      // 像素数据偏移
    put32(40);                      // BITMAPINFOHEADER 大小
    put32(128);
    put32(64);
    *p++ = 1; *p++ = 0;             // planes
    *p++ = 1; *p++ = 0;             // 1bpp
    put32(0);                       // BI_RGB
    put32(dataSize);
    put32(0); put32(0);             // 分辨率
    put32(2); put32(0);             // 调色板色数
    *p++ = 0; *p++ = 0; *p++ = 0; *p++ = 0;      // 色0 黑
    *p++ = 255; *p++ = 255; *p++ = 255; *p++ = 0;// 色1 白
    // 像素: 自底向上; U8g2 byte=(y>>3)*128+x, bit=y&7 (LSB=顶部)
    const uint8_t* fb = d.buffer();
    for (int y = 63; y >= 0; --y) {
        uint8_t* row = p + y * 16;
        memset(row, 0, 16);
        for (int x = 0; x < 128; ++x) {
            if ((fb[(y >> 3) * 128 + x] >> (y & 7)) & 1)
                row[x >> 3] |= 0x80 >> (x & 7);
        }
    }
    p += dataSize;

    char path[32];
    snprintf(path, sizeof(path), "/s/%s.bmp", name);
    File f = LittleFS.open(path, "w");
    if (!f) return false;
    f.write(bmp, sizeof(bmp));
    f.close();
    snprintf(outPath, cap, "%s", path);
    return true;
}

} // namespace screenshot
} // namespace pola
