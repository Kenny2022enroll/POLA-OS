#!/usr/bin/env python3
"""从 POLA-OS 的 apps/registry.py 图标绘制函数离线生成 C++ 位图常量。

复用 ui/icons.py 的 _Canvas 逻辑（纯计算，不依赖硬件），
输出：
  1. XBM 字节（U8g2 drawXBM 原生格式，LSB-first）
  2. CoverFlow 侧视渲染用的列掩码 uint32_t[24]
写入 firmware/src/ui/IconsData.h
"""
import os, sys

ROOT = "/Users/a0000/Desktop/AI的中转/POLA-OS"
sys.path.insert(0, ROOT)

ICON_SIZE = 24

# ---- 纯 Python 版 _Canvas（与 ui/icons.py 逐行等价）----
class Canvas:
    def __init__(self, size=ICON_SIZE):
        self.size = size
        self.rows = [0] * size

    def pixel(self, x, y):
        if 0 <= x < self.size and 0 <= y < self.size:
            self.rows[y] |= 1 << (self.size - 1 - x)

    def hline(self, x, y, w):
        for i in range(w):
            self.pixel(x + i, y)

    def vline(self, x, y, h):
        for i in range(h):
            self.pixel(x, y + i)

    def rect(self, x, y, w, h):
        self.hline(x, y, w)
        self.hline(x, y + h - 1, w)
        self.vline(x, y, h)
        self.vline(x + w - 1, y, h)

    def line(self, x0, y0, x1, y1):
        dx = abs(x1 - x0); dy = -abs(y1 - y0)
        sx = 1 if x0 < x1 else -1
        sy = 1 if y0 < y1 else -1
        err = dx + dy
        while True:
            self.pixel(x0, y0)
            if x0 == x1 and y0 == y1:
                break
            e2 = 2 * err
            if e2 >= dy:
                err += dy; x0 += sx
            if e2 <= dx:
                err += dx; y0 += sy

    def circle(self, cx, cy, r):
        x = r; y = 0; err = 1 - r
        while x >= y:
            self.pixel(cx + x, cy + y); self.pixel(cx + y, cy + x)
            self.pixel(cx - y, cy + x); self.pixel(cx - x, cy + y)
            self.pixel(cx - x, cy - y); self.pixel(cx - y, cy - x)
            self.pixel(cx + y, cy - x); self.pixel(cx + x, cy - y)
            y += 1
            if err < 0:
                err += 2 * y + 1
            else:
                x -= 1
                err += 2 * (y - x) + 1

    def fill_circle(self, cx, cy, r):
        r2 = r * r
        for dy in range(-r, r + 1):
            for dx in range(-r, r + 1):
                if dx * dx + dy * dy <= r2:
                    self.pixel(cx + dx, cy + dy)

    def clear_circle(self, cx, cy, r):
        r2 = r * r
        for dy in range(-r, r + 1):
            for dx in range(-r, r + 1):
                if dx * dx + dy * dy <= r2:
                    if 0 <= cx + dx < self.size and 0 <= cy + dy < self.size:
                        self.rows[cy + dy] &= ~(1 << (self.size - 1 - (cx + dx)))

    def hlsb_bytes(self):
        out = bytearray()
        for row in self.rows:
            out.append((row >> 16) & 0xFF)
            out.append((row >> 8) & 0xFF)
            out.append(row & 0xFF)
        return bytes(out)

# ---- 从 registry.py 提取图标绘制函数（手工内联，与源文件逐行一致）----
def timer_icon(c):
    c.circle(12, 12, 9)
    c.vline(12, 3, 2); c.vline(12, 19, 2)
    c.hline(3, 12, 2); c.hline(19, 12, 2)
    c.line(12, 12, 12, 6); c.line(12, 12, 16, 12)
    c.pixel(12, 12)

def stopwatch_icon(c):
    c.circle(12, 13, 8)
    c.vline(11, 3, 2); c.vline(12, 3, 2)
    c.hline(9, 2, 6)
    c.line(18, 6, 20, 4); c.line(12, 13, 15, 9)
    c.pixel(12, 13)

def files_icon(c):
    c.rect(3, 5, 9, 5); c.rect(3, 9, 18, 10)

def settings_icon(c):
    c.fill_circle(12, 12, 7); c.clear_circle(12, 12, 3)
    for dx, dy in ((8,0),(6,6),(0,8),(-6,6),(-8,0),(-6,-6),(0,-8),(6,-6)):
        cx = 12 + dx; cy = 12 + dy
        for ty in range(cy - 1, cy + 2):
            for tx in range(cx - 1, cx + 2):
                c.pixel(tx, ty)

def about_icon(c):
    c.rect(4, 3, 16, 18)
    c.hline(6, 4, 12); c.hline(6, 19, 12)
    c.vline(11, 9, 8); c.vline(12, 9, 8)
    c.pixel(11, 6); c.pixel(12, 6)

def calc_icon(c):
    c.rect(4, 2, 16, 20)
    c.hline(6, 5, 12); c.hline(6, 6, 12)
    for yy in (10, 14, 18):
        for xx in (7, 12, 17):
            c.pixel(xx, yy); c.pixel(xx + 1, yy)

def notes_icon(c):
    c.rect(4, 3, 16, 18)
    c.hline(7, 7, 10); c.hline(7, 11, 10); c.hline(7, 15, 7)

def game_icon(c):
    c.hline(6, 19, 12); c.hline(6, 20, 12)
    c.fill_circle(12, 7, 2)
    c.pixel(9, 12); c.pixel(10, 13); c.pixel(11, 14)

def weather_icon(c):
    c.circle(12, 12, 4); c.fill_circle(12, 12, 2)
    c.vline(12, 4, 3); c.vline(12, 19, 3)
    c.hline(4, 12, 3); c.hline(19, 12, 3)
    c.pixel(7, 7); c.pixel(17, 7); c.pixel(7, 17); c.pixel(17, 17)

def network_icon(c):
    c.vline(12, 8, 14); c.hline(8, 21, 9)
    c.line(12, 8, 7, 3); c.line(12, 8, 17, 3)
    c.pixel(4, 6); c.pixel(20, 6); c.pixel(3, 9); c.pixel(21, 9)

def tasks_icon(c):
    c.rect(3, 4, 13, 10); c.rect(8, 10, 13, 10)


def compass_icon(c):
    # 圆盘 + 指北针（N 极实心三角 + S 极描边三角）+ 中心点
    c.circle(12, 12, 10)
    c.circle(12, 12, 1)
    for i in range(6):                 # 指北实心三角（顶点朝上）
        c.hline(12 - i, 5 + i, i * 2)
    for i in range(6):                 # 指南描边三角
        c.pixel(12 - i, 19 - i)
        c.pixel(12 + i, 19 - i)
    c.pixel(12, 19)


def snake_icon(c):
    # S 形蛇身 + 蛇头点 + 食物点
    c.hline(5, 5, 14)
    c.vline(18, 5, 6)
    c.hline(5, 10, 14)
    c.vline(5, 10, 6)
    c.hline(5, 15, 14)
    c.fill_circle(19, 17, 2)      # 蛇头
    c.pixel(3, 20)                # 食物

def game2048_icon(c):
    # 2x2 方块格 + 角落数字块反色
    c.rect(4, 4, 16, 16)
    c.hline(4, 12, 16)
    c.vline(12, 4, 16)
    for yy in range(5, 11):       # 一块反色示意
        for xx in range(5, 11):
            c.pixel(xx, yy)
    c.pixel(15, 9); c.pixel(16, 9); c.pixel(17, 8); c.pixel(17, 9)


def dice_icon(c):
    c.rect(3, 3, 18, 18)
    c.fill_circle(8, 8, 1); c.fill_circle(16, 16, 1)
    c.fill_circle(12, 12, 1); c.fill_circle(8, 16, 1); c.fill_circle(16, 8, 1)

def tally_icon(c):
    c.rect(3, 3, 18, 18)
    for i in range(4):
        c.vline(6 + i * 4, 6, 12)
    c.line(5, 16, 18, 7)   # 斜杠第五笔

def convert_icon(c):
    c.rect(2, 8, 18, 8)
    c.vline(8, 6, 12)
    c.pixel(7, 7); c.pixel(8, 6); c.pixel(9, 7)
    c.pixel(7, 17); c.pixel(8, 18); c.pixel(9, 17)


def store_icon(c):
    c.rect(4, 9, 16, 11)          # 袋身
    c.hline(7, 9, 10)             # 袋盖
    c.pixel(4, 8); c.pixel(19, 8)
    c.rect(8, 4, 8, 5)            # 提手
    c.pixel(10, 14); c.pixel(14, 14)  # 装饰点


def chat_icon(c):
    c.rect(3, 5, 14, 10)          # 气泡
    c.pixel(6, 15); c.pixel(6, 16); c.pixel(7, 15)
    c.rect(19, 10, 2, 5)          # 第二气泡边
    c.pixel(18, 15); c.pixel(19, 16)
    for x in range(6, 15, 3):     # 省略号点
        c.pixel(x, 10)


def assistant_icon(c):
    c.rect(9, 2, 6, 11)           # 麦克风话筒外框
    for y in range(4, 12):        # 内部网纹点
        c.pixel(11, y)
    c.line(6, 7, 6, 11)           # 左弧
    c.line(6, 11, 12, 15)         # 底弧
    c.line(18, 7, 18, 11)         # 右弧
    c.line(12, 15, 18, 11)
    c.vline(12, 16, 3)            # 支杆
    c.hline(8, 20, 8)             # 底座

ICONS = [
    ("TIMER",      timer_icon),
    ("STOPWATCH",  stopwatch_icon),
    ("CALC",       calc_icon),
    ("NOTES",      notes_icon),
    ("GAME",       game_icon),
    ("WEATHER",    weather_icon),
    ("FILES",      files_icon),
    ("NETWORK",    network_icon),
    ("TASKS",      tasks_icon),
    ("SETTINGS",   settings_icon),
    ("ABOUT",      about_icon),
    ("COMPASS",    compass_icon),
    ("SNAKE",      snake_icon),
    ("2048",       game2048_icon),
    ("DICE",       dice_icon),
    ("TALLY",      tally_icon),
    ("CONVERT",    convert_icon),
    ("STORE",      store_icon),
    ("CHAT",       chat_icon),
    ("ASSISTANT",  assistant_icon),
]

def hlsb_to_xbm(hlsb):
    """MONO_HLSB(MSB=最左像素) -> XBM(LSB=最左像素)：按位反转每个字节。"""
    out = bytearray(len(hlsb))
    for i, b in enumerate(hlsb):
        r = 0
        for k in range(8):
            if b & (1 << k):
                r |= 0x80 >> k
        out[i] = r
    return bytes(out)

def columns_from_hlsb(hlsb):
    """uint32_t 列掩码：bit(23-y) 置位表示像素(x,y)为黑。与 get_columns() 一致。"""
    cols = []
    for x in range(ICON_SIZE):
        col = 0
        for y in range(ICON_SIZE):
            byte = hlsb[y * 3 + (x >> 3)]
            if byte & (0x80 >> (x & 7)):
                col |= 1 << (ICON_SIZE - 1 - y)
        cols.append(col)
    return cols

def main():
    lines = []
    lines.append("// ============================================================")
    lines.append("// 文件: firmware/src/ui/IconsData.h")
    lines.append("// 用途: 11 个 24x24 应用图标的编译期位图（XBM）与 CoverFlow 列掩码。")
    lines.append("//       由 tools/gen_icons.py 从 MicroPython 版 registry.py 的")
    lines.append("//       Canvas 绘制函数离线生成，请勿手改；改图标请改脚本后重新生成。")
    lines.append("// ============================================================")
    lines.append("#pragma once")
    lines.append("#include <Arduino.h>")
    lines.append("")
    lines.append("namespace pola {")
    lines.append("")
    for name, builder in ICONS:
        c = Canvas()
        builder(c)
        hlsb = c.hlsb_bytes()
        xbm = hlsb_to_xbm(hlsb)
        cols = columns_from_hlsb(hlsb)
        lines.append(f"// {name} icon")
        lines.append(f"static const uint8_t XBM_{name}[72] = {{")
        for row in range(0, 72, 8):
            chunk = ", ".join(f"0x{b:02X}" for b in xbm[row:row+8])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append(f"static const uint32_t COL_{name}[24] = {{")
        for row in range(0, 24, 6):
            chunk = ", ".join(f"0x{v:06X}" for v in cols[row:row+6])
            lines.append(f"    {chunk},")
        lines.append("};")
        lines.append("")
    lines.append("} // namespace pola")
    lines.append("")
    out = os.path.join(os.path.dirname(__file__), "IconsData.h")
    out = "/Users/a0000/Desktop/AI的中转/POLA-OS/firmware/src/ui/IconsData.h"
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w") as f:
        f.write("\n".join(lines))
    print("written:", out)

if __name__ == "__main__":
    main()
