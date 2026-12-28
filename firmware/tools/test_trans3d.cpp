// Trans3D 宿主端单测: 验证 3D 转场原语的数学性质。
// 与 firmware/src/core/Trans3D.h 一一对应, CI 中随宿主测试运行。
// 编译: c++ -std=c++17 -Ifirmware/src firmware/tools/test_trans3d.cpp -o /tmp/t3d
#include <cstdio>
#include <cstring>
#include <cstdint>
#include "core/Trans3D.h"

using pola::trans3d::blitFlip;
using pola::trans3d::blitRise;
using pola::trans3d::blitSnap;

static uint8_t src[1024], dst[1024];
static int fails = 0;

static void check(const char* name, bool ok) {
    printf("%s %s\n", ok ? "  ok " : "FAIL ", name);
    if (!ok) fails++;
}

// 读像素(列优先, bit=y&7)
static bool px(const uint8_t* buf, int x, int y) {
    return (buf[(y >> 3) * 128 + x] >> (y & 7)) & 1;
}
static void setpx(uint8_t* buf, int x, int y) {
    buf[(y >> 3) * 128 + x] |= 1u << (y & 7);
}
static void fillRandom() {
    for (int i = 0; i < 1024; ++i) src[i] = (uint8_t)(i * 2654435761u >> 24);
}

int main() {
    // 1. blitSnap: 全帧拷贝恒等
    fillRandom();
    memset(dst, 0, sizeof(dst));
    blitSnap(dst, src);
    check("blitSnap identity", memcmp(dst, src, 1024) == 0);

    // 2. blitFlip c=1024(正对): 恒等投影(中轴对称采样应覆盖全帧)
    memset(dst, 0, sizeof(dst));
    blitFlip(dst, src, 1024);
    bool id = true;
    for (int y = 0; y < 64 && id; ++y)
        for (int x = 0; x < 128 && id; ++x)
            if (px(src, x, y) != px(dst, x, y)) id = false;
    check("blitFlip c=1024 identity", id);

    // 3. blitFlip c=512(半旋转): 内容收缩到中央 64px 列带, 外侧为空
    memset(dst, 0, sizeof(dst));
    blitFlip(dst, src, 512);
    bool outsideEmpty = true, insideSome = false;
    for (int y = 20; y < 44; ++y) {          // 中线附近行(未被梯形裁掉)
        for (int x = 0; x < 128; ++x) {
            bool on = px(dst, x, y);
            if (x < 30 || x > 97) { if (on) outsideEmpty = false; }
            else if (on) insideSome = true;
        }
    }
    check("blitFlip c=512 outside empty", outsideEmpty);
    check("blitFlip c=512 inside has content", insideSome);

    // 4. blitFlip c=0(侧立): 全黑
    memset(dst, 0, sizeof(dst));
    blitFlip(dst, src, 0);
    bool allZero = true;
    for (int i = 0; i < 1024; ++i) if (dst[i]) allZero = false;
    check("blitFlip c=0 black", allZero);

    // 5. blitFlip 越界安全 + 单调性: 任意 c 下输出不超出屏界(循环本身保证,
    //    此处跑全范围防 UB/崩溃), 且 c 越小可见行带越窄(用全亮源避免
    //    随机稀疏 + 抖动造成的测量噪声); 从 c=1024 向 0 递减遍历
    {
        memset(src, 0xFF, sizeof(src));
        int prevRows = 999;
        bool monotonic = true;
        for (int c = 1024; c >= 0; c -= 64) {
            memset(dst, 0, sizeof(dst));
            blitFlip(dst, src, c);
            int miny = 64, maxy = -1;
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 128; ++x)
                    if (px(dst, x, y)) { if (y < miny) miny = y; if (y > maxy) maxy = y; }
            if (maxy < 0) continue;              // 全黑(侧立附近)
            int rows = maxy - miny;
            if (rows > prevRows) monotonic = false;   // 行带随 c 减小而收窄
            prevRows = rows;
        }
        check("blitFlip row-band monotonic", monotonic);
    }

    // 6. blitRise s=1024: 恒等
    memset(dst, 0, sizeof(dst));
    blitRise(dst, src, 1024);
    check("blitRise s=1024 identity", memcmp(dst, src, 1024) == 0);

    // 7. blitRise s=716: 底边锚定(最底行有内容), 顶部留空
    memset(dst, 0, sizeof(dst));
    blitRise(dst, src, 716);
    bool bottomHas = false, topEmpty = true;
    for (int x = 0; x < 128; ++x) {
        if (px(dst, x, 63)) bottomHas = true;
        for (int y = 0; y < 16; ++y) if (px(dst, x, y)) topEmpty = false;
    }
    check("blitRise s=716 bottom anchored", bottomHas);
    check("blitRise s=716 top empty", topEmpty);

    // 8. blitRise 越界安全: 全范围跑一遍
    for (int s = 256; s <= 1024; s += 64) {
        memset(dst, 0, sizeof(dst));
        blitRise(dst, src, s);
    }
    check("blitRise full range no crash", true);

    // ---- 系统级光照(shade) ----
    using pola::shade::lambert;
    using pola::shade::L_SOLID;
    // 9. lambert 单调: 转过面后(nz 小), 面向光(左)比背光(右)亮
    //    (全正对 nz=256 时两侧都在强光档 —— 物理正确, 不测它)
    check("lambert light-side brighter",
          lambert(-256, 96) < lambert(256, 96));
    check("lambert facing > edge-on",
          lambert(0, 256) < lambert(0, 64));

    // 10. blitFlip 光照不对称: c=512 时受光侧(左半)像素数 > 背光侧
    {
        memset(src, 0xFF, sizeof(src));
        memset(dst, 0, sizeof(dst));
        blitFlip(dst, src, 512);
        int left = 0, right = 0;
        for (int y = 24; y < 40; ++y) {
            for (int x = 32; x < 64; ++x) if (px(dst, x, y)) left++;
            for (int x = 64; x < 96; ++x) if (px(dst, x, y)) right++;
        }
        check("blitFlip light asymmetry", left > right);
    }

    // 11. riseShadow: 只落在浮层边缘外侧, 完全贴合(s=1024)时无影
    {
        memset(src, 0, sizeof(src));
        memset(dst, 0, sizeof(dst));
        pola::trans3d::riseShadow(dst, 860);
        int w = (128 * 860) >> 10;
        int xL = 64 - w / 2, xR = xL + w - 1;
        bool onlyEdges = true, any = false;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 128; ++x) {
                if (!px(dst, x, y)) continue;
                any = true;
                if (x >= xL && x <= xR) onlyEdges = false;   // 影不入浮层
                if (x < xL - 2 || x > xR + 2) onlyEdges = false;
            }
        check("riseShadow on edges", any && onlyEdges);
        memset(dst, 0, sizeof(dst));
        pola::trans3d::riseShadow(dst, 1024);
        bool flushNoShadow = true;
        for (int i = 0; i < 1024; ++i) if (dst[i]) flushNoShadow = false;
        check("riseShadow none at s=1024", flushNoShadow);
    }

    // 12. 超分辨率: 亚像素覆盖率重建 —— 单列源在旋转中呈现部分密度
    //     (Bayer 时间抖动 + 逐行透视相位差), 而非最近邻的 100% 硬边;
    //     对照 c=1024 恒等(100% 实心)已在测试 2 覆盖
    {
        memset(src, 0, sizeof(src));
        for (int y = 0; y < 64; ++y) setpx(src, 65, y);   // 单列白
        memset(dst, 0, sizeof(dst));
        blitFlip(dst, src, 768);
        int on = 0;
        for (int x = 63; x <= 68; ++x)
            for (int y = 0; y < 64; ++y)
                if (px(dst, x, y)) on++;
        check("supersample partial coverage", on > 0 && on < 6 * 64 / 4);
    }

    printf(fails ? "FAILED %d\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
