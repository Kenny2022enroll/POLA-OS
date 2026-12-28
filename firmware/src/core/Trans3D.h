// ============================================================
// 文件: firmware/src/core/Trans3D.h
// 用途: 3D 转场渲染原语(纯位运算, 无硬件依赖 —— 宿主端可单测,
//   见 tools/test_trans3d.cpp)。由 PolaOS::renderTransition 调用:
//   blitFlip —— 页面导航的"翻牌": 绕垂直中轴旋转的透视投影,
//              明暗由 shade 光照层按法线逐列计算(非全局减淡)
//   blitRise —— 浮层的"景深升起": 底边锚定缩放推近/退远
//   riseShadow —— 浮层悬停时投在下方页面上的柔和接触影
// 克制原则(动效调性): 梯形透视与缩放幅度都收小 —— 3D 是"可感知
//   的深度", 不是"夸张的变形"; 明暗交给光照层, 原语不做全局变暗。
// 帧缓冲布局(与 U8g2 全缓冲一致, 列优先):
//   byte = (y>>3)*128 + x, bit = y&7, LSB = 顶部。
// 全整数: 每行一次除法, 逐像素位采样, 8192 px/帧 ≈ 0.5ms @240MHz。
// ============================================================
#pragma once
#include <stdint.h>
#include <string.h>
#include "core/Shade.h"

namespace pola {
namespace trans3d {

static const int W = 128;
static const int H = 64;

// 全帧拷贝
inline void blitSnap(uint8_t* dst, const uint8_t* src) {
    memcpy(dst, src, W * H / 8);
}

// 整数平方根(牛顿法, 0..1048576), 供 sinθ 推导
inline int isqrt(int v) {
    int r = v, s = v;
    if (v <= 0) return 0;
    do { s = r; r = (s + v / s) >> 1; } while (r < s);
    return s;
}

// 翻牌 blit: c = cosθ×1024 (1024=正对, 0=侧立)。
// 几何: X 按 c 压缩 + 行级轻梯形(taper=10, 边缘透视但不夸张)。
// 超分辨率: 采样保留 10 位小数(2-tap 覆盖率) —— 目标像素对源像素的
//   覆盖率 cov 与 Bayer 2×2 有序阈值比较, 亚像素边缘被重建为抖动过渡;
//   运动中人眼跨帧积分 → 边缘看起来比 128px 物理分辨率更细。
// 光照: 卡面法线 = (sinθ·水平渐变, cosθ), 逐列过 shade::lambert
//   得亮度因子并乘进覆盖率 —— 受光侧实心更久, 背光侧先隐入抖动。
inline void blitFlip(uint8_t* dst, const uint8_t* src, int c) {
    if (c < 0) c = 0;
    if (c > 1024) c = 1024;
    const int taper = ((1024 - c) * 10) >> 10;      // 行透视 0..10(轻)
    const int nz = c >> 2;                          // 法线朝观者分量(×256)
    const int sin256 = (isqrt((1024 - c) * (1024 + c)) * 256) >> 10;
    // 逐列亮度因子 ×1024(1024=实心, 512=半, 256=四分之一, 0=背光)
    int lum[W];
    for (int x = 0; x < W; ++x) {
        // 光从左上: 左侧列法线朝向光源(nx<0)更亮, 右侧渐背光
        int nx = (sin256 * (x - 64)) >> 6;
        static const int LUM[4] = {1024, 512, 256, 0};
        lum[x] = LUM[shade::lambert(nx, nz)];
    }
    for (int y = 0; y < H; ++y) {
        int yc = y - 32;
        if (yc < 0) yc = -yc;
        int rowScaleY = 1024 - taper * yc;
        if (rowScaleY <= 320) continue;             // 该行已翻出屏外
        int sy = 32 + ((y - 32) << 10) / rowScaleY;
        if (sy < 0 || sy > 63) continue;
        int rowScale = (c * (1024 - taper * yc)) >> 10;
        if (rowScale <= 4) continue;
        int inv = (1024 << 10) / rowScale;          // 每行一次除法
        const uint8_t* srow = src + (sy >> 3) * W;
        const uint8_t sbit = sy & 7;
        uint8_t* drow = dst + (y >> 3) * W;
        const uint8_t dbit = 1u << (y & 7);
        for (int x = 0; x < W; ++x) {
            int sxNum = 64 * 1024 + (x - 64) * inv; // 10 位小数采样点
            int sx = sxNum >> 10;
            if (sx < 0 || sx > 127) continue;
            // 2-tap 覆盖率: 本像素覆盖的源区间内"亮"的占比
            int frac = sxNum & 1023;
            int cov = 0;
            if (srow[sx] & (1u << sbit)) cov += 1024 - frac;
            if (sx + 1 <= 127 && (srow[sx + 1] & (1u << sbit))) cov += frac;
            // 亮度折算 + Bayer 有序阈值重建
            int th = (((x & 1) * 2 + (y & 1)) * 256) + 128;  // 128..896
            if (((cov * lum[x]) >> 10) > th)
                drow[x] |= dbit;
        }
    }
}

// 景深升起 blit: s = 缩放×1024(860→1024 推近 / 1024→860 退远),
// 底边锚定屏幕底; 幅度收敛(0.84 倍起步, 原 0.7), 梯形极轻。
inline void blitRise(uint8_t* dst, const uint8_t* src, int s) {
    if (s < 256) s = 256;
    if (s > 1024) s = 1024;
    int h = (H * s) >> 10;
    int yTop = H - h;
    int taper = ((1024 - s) * 8) >> 10;
    for (int y = yTop; y < H; ++y) {
        int sy = ((y - yTop) << 10) / s;
        const uint8_t* srow = src + (sy >> 3) * W;
        const uint8_t sbit = sy & 7;
        int yc = y - 32;
        if (yc < 0) yc = -yc;
        int rowScale = s * (1024 - (taper * yc >> 1)) >> 10;
        if (rowScale <= 4) continue;
        int inv = (1024 << 10) / rowScale;
        uint8_t* drow = dst + (y >> 3) * W;
        const uint8_t dbit = 1u << (y & 7);
        for (int x = 0; x < W; ++x) {
            int sxNum = 64 * 1024 + (x - 64) * inv;  // 超分: 2-tap 覆盖率
            int sx = sxNum >> 10;
            if (sx < 0 || sx > 127) continue;
            int frac = sxNum & 1023;
            int cov = 0;
            if (srow[sx] & (1u << sbit)) cov += 1024 - frac;
            if (sx + 1 <= 127 && (srow[sx + 1] & (1u << sbit))) cov += frac;
            int th = (((x & 1) * 2 + (y & 1)) * 256) + 128;
            if (cov > th) drow[x] |= dbit;
        }
    }
}

// App 打开/关闭的中心缩放 blit(iOS 26 式打开动画):
//   s = 缩放×1024(≤1024); ax/ay = 锚点(源图坐标, 缩放前后重合 ——
//   传图标坐标即"从图标放大/缩回图标", 默认屏幕中心);
//   alpha = 覆盖率×1024(1024 实心, 递减经 Bayer 抖动淡出)。
//   缩小方向按 span 做盒式覆盖率统计(真降采样)。
inline void blitZoom(uint8_t* dst, const uint8_t* src, int s,
                     int ax = 64, int ay = 32, int alpha = 1024) {
    if (s < 128) s = 128;
    if (s > 1024) s = 1024;
    if (alpha < 0) alpha = 0;
    else if (alpha > 1024) alpha = 1024;
    if (alpha == 0) return;
    int w = (W * s) >> 10;
    int h = (H * s) >> 10;
    int x0 = ax - ((ax * s) >> 10);      // 锚点在缩放前后位置不变
    int y0 = ay - ((ay * s) >> 10);
    int span = 1024 / s;                 // 缩小: 1 目标像素覆盖 span 源像素
    if (span < 1) span = 1;
    int per = 1024 / span;
    for (int y = 0; y < h; ++y) {
        int dy = y0 + y;
        if (dy < 0 || dy > 63) continue;
        int sy = (y * 1024) / s;
        const uint8_t* srow = src + (sy >> 3) * W;
        const uint8_t sbit = 1u << (sy & 7);
        uint8_t* drow = dst + (dy >> 3) * W;
        const uint8_t dbit = 1u << (dy & 7);
        int thY = (dy & 1) * 512;
        for (int x = 0; x < w; ++x) {
            int dx = x0 + x;
            if (dx < 0 || dx > 127) continue;
            int sx = (x * 1024) / s;
            int cov = 0;
            for (int k = 0; k < span && sx + k <= 127; ++k)
                if (srow[sx + k] & sbit) cov += per;
            int th = thY + (dx & 1) * 256 + 128;   // Bayer 2×2, 128..896
            if (((cov * alpha) >> 10) > th) drow[dx] |= dbit;
        }
    }
}

// App 打开/关闭的"外框连续形变" blit(iOS 26 式): 把整屏页面采样进
// 目标矩形 rx,ry,rw,rh。打开时矩形从图标尺寸连续长到全屏 —— 宽高
// 比例全程非线性变化、形变中心随外框迁移, 不是绕定点的等比缩放;
// 关闭反向缩回图标。rw≤128/rh≤64 恒为降采样 → 盒式覆盖率统计。
inline void blitRect(uint8_t* dst, const uint8_t* src,
                     int rx, int ry, int rw, int rh) {
    if (rw < 2) rw = 2;
    if (rh < 2) rh = 2;
    for (int y = 0; y < rh; ++y) {
        int dy = ry + y;
        if (dy < 0 || dy > 63) continue;
        int sy0 = (y * 64) / rh, sy1 = ((y + 1) * 64) / rh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        uint8_t* drow = dst + (dy >> 3) * W;
        const uint8_t dbit = 1u << (dy & 7);
        int thY = (dy & 1) * 512;
        for (int x = 0; x < rw; ++x) {
            int dx = rx + x;
            if (dx < 0 || dx > 127) continue;
            int sx0 = (x * 128) / rw, sx1 = ((x + 1) * 128) / rw;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            int cov = 0, tot = 0;
            for (int sy = sy0; sy < sy1 && sy <= 63; ++sy) {
                const uint8_t* srow = src + (sy >> 3) * W;
                const uint8_t sbit = 1u << (sy & 7);
                for (int sx = sx0; sx < sx1 && sx <= 127; ++sx) {
                    ++tot;
                    if (srow[sx] & sbit) ++cov;
                }
            }
            int th = thY + (dx & 1) * 256 + 128;   // Bayer 2×2, 128..896
            if (tot && ((cov * 1024) / tot) > th) drow[dx] |= dbit;
        }
    }
}

// 浮层接触影: 浮层小于全屏时, 在其左右边缘外 1px 画竖向抖动影
// (50% 内圈 + 25% 外圈)。s=1024(完全贴合)时无影 —— 物理一致。
inline void riseShadow(uint8_t* dst, int s) {
    if (s >= 1024) return;
    if (s < 256) s = 256;
    int w = (W * s) >> 10;
    int xL = 64 - w / 2, xR = xL + w - 1;
    int h = (H * s) >> 10;
    int yTop = H - h;
    for (int y = yTop + 2; y < H; ++y) {
        for (int k = 0; k < 2; ++k) {
            int xl = xL - 1 - k, xr = xR + 1 + k;
            shade::Level lv = k == 0 ? shade::L_DITHER50 : shade::L_DITHER25;
            if (xl >= 0 && shade::dither(xl, y, lv))
                dst[(y >> 3) * W + xl] |= 1u << (y & 7);
            if (xr < W && shade::dither(xr, y, lv))
                dst[(y >> 3) * W + xr] |= 1u << (y & 7);
        }
    }
}

// 开机同款模糊扩散: 对帧缓冲中的每个亮像素, 在周围画额外点
// 实现模糊效果。blur=0 无模糊, blur=1..3 扩散范围。
// 使用随机采样避免全像素扩散导致的性能问题(与开机动画同源)。
inline void blurDiffuse(uint8_t* dst, int blur) {
    if (blur <= 0) return;
    // 先拷贝到临时缓冲避免读写冲突
    uint8_t temp[W * H / 8];
    memcpy(temp, dst, W * H / 8);
    
    for (int i = 0; i < W * H / 8; ++i) {
        uint8_t byte = temp[i];
        if (byte == 0) continue;
        
        for (int bit = 0; bit < 8; ++bit) {
            if (!(byte & (1 << bit))) continue;
            
            int byteX = i % W;
            int byteYBase = (i / W) * 8;
            int y = byteYBase + bit;
            
            // 在像素周围随机扩散
            for (int dx = -blur; dx <= blur; ++dx) {
                for (int dy = -blur; dy <= blur; ++dy) {
                    if (dx == 0 && dy == 0) continue;
                    int px = byteX + dx;
                    int py = y + dy;
                    if (px >= 0 && px < W && py >= 0 && py < H) {
                        // 随机采样: 约 2/3 概率画扩散点
                        if ((px * 7 + py * 13 + dx * 3 + dy * 5) % 3 != 0) {
                            dst[(py >> 3) * W + px] |= 1u << (py & 7);
                        }
                    }
                }
            }
        }
    }
}

} // namespace trans3d
} // namespace pola