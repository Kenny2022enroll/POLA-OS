// ============================================================
// 文件: firmware/src/ui/pages/MazePage.h
// 用途: 3D 迷宫(简易 raycasting, Wolfenstein 式) —— 128×64 单色
//   实时 3D 渲染: 64 条光线 DDA 网格步进, 距离→柱高投影 + 四档
//   抖动明暗。全整数定点(位置 ×256, 角度 1/256 圈), 零浮点零分配。
//   O/N 转向, T+H 前进, 到达出口格过关计时; P+Y 退出。
//   地图: 每关进入时用递归回溯算法实时生成(完美迷宫, 全连通 ——
//   数学上保证起点到出口必有路径; 此前手绘固定图曾有死图)。
// ============================================================
#pragma once
#include <esp_system.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"
#include "ui/Wire3D.h"
#include "core/Shade.h"

namespace pola {

class MazePage : public PolaPage {
public:
    const char* pageName() const override { return "Maze"; }
    static MazePage& instance() { static MazePage p; return p; }

    // 游戏需要原始事件通道: 轻触=走一步, 长按=持续行走(松开停),
    // 滑动/O/N=转向(内核对游戏页放行 O/N 且不消解长按)
    bool teachEvents() const override { return true; }
    bool highRate() const override { return state_ == RUN; }   // 游玩中 60FPS

    void onEnter() override {
        level_ = 0;
        loadLevel();
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;          // 轻触P+Y 退出
        if (state_ == RUN) {
            switch (ev) {
                case EV_SLIDE_PREVIOUS:
                case EV_NAV_PREVIOUS:  turnTarget_ -= TURN; return RESULT_REDRAW;
                case EV_SLIDE_NEXT:
                case EV_NAV_NEXT:      turnTarget_ += TURN; return RESULT_REDRAW;
                case EV_SELECT:        tryMove(STEP); return RESULT_REDRAW; // 轻触走一步
                case EV_SELECT_HOLD:   walking_ = true; walkAcc_ = 0;       // 按住持续走
                                       return RESULT_REDRAW;
                case EV_SELECT_RELEASE: walking_ = false; return RESULT_REDRAW;
                default: return RESULT_IGNORED;
            }
        }
        if (state_ == READY
            && (ev == EV_SELECT || ev == EV_SELECT_HOLD)) {   // T+H 开始
            state_ = RUN;
            runMs_ = 0;
            walking_ = (ev == EV_SELECT_HOLD);
            walkAcc_ = 0;
            return RESULT_REDRAW;
        }
        if (state_ == WIN
            && (ev == EV_SELECT || ev == EV_SELECT_HOLD)) {
            if (++level_ >= LEVELS) level_ = 0;         // 过关 → 下一关
            loadLevel();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (state_ != RUN) return false;
        runMs_ += dt;
        // 转向缓动: dir 每帧最多逼近目标 2/256 圈(60FPS 下 120°/s),
        // 事件只推进目标角 —— 转头是连续弧线而非 14° 跳变
        int8_t dturn = (int8_t)(uint8_t)(turnTarget_ - dir_);
        if (dturn > 0) dir_ += (dturn > 2) ? 2 : (uint8_t)dturn;
        else if (dturn < 0) dir_ += (dturn < -2) ? -2 : (int8_t)dturn;
        // 连续行走: 每帧按 dt 做定点累积位移(≈1.2 格/秒), 1 单位
        // 粒度逐帧推进 —— 位置每帧都在变, 而非每 45ms 跳一格
        if (walking_) {
            walkAcc_ += dt * WALK_SPEED_FP;        // 8.8 定点(单位×256/ms)
            int32_t units = walkAcc_ >> 8;
            walkAcc_ &= 255;
            while (units-- > 0 && state_ == RUN) tryMove(1);
        }
        return true;                           // 行走中持续重绘
    }

    void render(Display& d) override {
        if (state_ != RUN) {
            char b[26];
            if (state_ == READY) {
                d.text(tr("3D Maze", "3D迷宫"), 34, 14);
                d.text(tr("Slide turn  hold to walk", "滑动转向 按住行走"), 6, 30);
                snprintf(b, sizeof(b), "%s %d/%d",
                         tr("Level", "关卡"), level_ + 1, LEVELS);
                d.text(b, 30, 46);
                glyph::keyHints(d, false, true);
                return;
            }
            // WIN
            d.text(tr("Cleared!", "过关!"), 38, 14);
            snprintf(b, sizeof(b), "%s %lu.%lus",
                     tr("Time", "用时"), (unsigned long)(runMs_ / 1000),
                     (unsigned long)((runMs_ % 1000) / 100));
            d.text(b, 24, 30);
            d.text(tr("T+H next", "T+H下一关"), 22, 46);
            glyph::keyHints(d, false, true);
            return;
        }
        raycast(d);
        renderMinimap(d);
        // HUD: 关卡 + 计时
        char b[20];
        snprintf(b, sizeof(b), "L%d %lu:%02lu", level_ + 1,
                 (unsigned long)(runMs_ / 60000),
                 (unsigned long)((runMs_ / 1000) % 60));
        d.fillRect(0, 0, 46, 11, 1);
        d.setDrawColor(0);
        d.text(b, 1, 1);
        d.setDrawColor(1);
        // 指北针: 小三角指向 dir_
        int nx = 64 + (wire3d::cosI(dir_) * 6 >> 8);
        int ny = 5 + (wire3d::sinI(dir_) * 6 >> 8);
        d.line(64, 5, nx, ny);
        d.pixel(nx, ny);
    }

    // 已探索小地图(右上角 32×32, 2px/格): 走过的走廊实心, 邻接墙面
    // 用 1px 点勾轮廓, 出口(见过后)闪烁, 玩家格带黑点 —— 补足 3D
    // 第一人称缺失的"我在哪/往哪走"空间感
    void renderMinimap(Display& d) {
        d.fillRect(MINI_X - 1, 0, MAP * 2 + 2, MAP * 2 + 2, 0);
        d.rect(MINI_X - 1, 0, MAP * 2 + 2, MAP * 2 + 2);
        bool blink = (millis() >> 8) & 1;
        for (int y = 0; y < MAP; ++y)
            for (int x = 0; x < MAP; ++x) {
                int mx = MINI_X + x * 2, my = 1 + y * 2;
                if (visited_[y][x]) {
                    d.fillRect(mx, my, 2, 2);
                } else if (grid_[y][x] == 9) {
                    if (seenExit_ && blink) d.fillRect(mx, my, 2, 2);
                } else if (grid_[y][x] == 1) {
                    bool adj = (x && visited_[y][x - 1])
                            || (x < MAP - 1 && visited_[y][x + 1])
                            || (y && visited_[y - 1][x])
                            || (y < MAP - 1 && visited_[y + 1][x]);
                    if (adj) d.pixel(mx + 1, my + 1);
                }
            }
        // 玩家: 当前格 2×2 已实心 → 内部画黑点作"你在这里"
        int px = MINI_X + (px_ >> 8) * 2, py = 1 + (py_ >> 8) * 2;
        d.setDrawColor(0);
        d.pixel(px, py);
        d.pixel(px + 1, py + 1);
        d.setDrawColor(1);
    }

private:
    MazePage() = default;
    friend class AppRegistry;

    // ---- 地图: 16×16 网格, 1=墙 0=通路 9=出口 ----
    static constexpr int MAP = 16;
    static constexpr int LEVELS = 3;

    enum State : uint8_t { READY, RUN, WIN };
    State state_ = READY;
    uint8_t level_ = 0;
    uint8_t grid_[MAP][MAP] = {};
    bool visited_[MAP][MAP] = {};      // 已走过的格(小地图)
    bool seenExit_ = false;            // 出口进入过视野
    int32_t px_ = 0, py_ = 0;          // ×256 定点(格中心 = n*256+128)
    uint8_t dir_ = 0;                  // 0..255, 256=360°(渲染值, 缓动逼近)
    uint8_t turnTarget_ = 0;           // 目标角(事件推进, dir 逐帧跟随)
    uint32_t runMs_ = 0;
    bool walking_ = false;             // 按住 T+H 持续行走
    uint32_t walkAcc_ = 0;
    static constexpr int MINI_X = 96;  // 小地图左上(右上角 32×32)

    static constexpr uint8_t TURN = 10;        // ≈14°/次(事件推进目标角)
    static constexpr int32_t STEP = 44;        // 轻触一步 0.17 格
    static constexpr int32_t WALK_SPEED_FP = 77;  // 行走速度 ×256 单位/ms ≈ 1.2 格/秒
    static constexpr int32_t RADIUS = 48;      // 碰撞半径 0.19 格


    void loadLevel() {
        state_ = READY;
        runMs_ = 0;
        walking_ = false;
        seenExit_ = false;
        memset(visited_, 0, sizeof(visited_));
        generateMaze();
        px_ = 1 * 256 + 128;             // 起点固定 (1,1) 格中心
        py_ = 1 * 256 + 128;
        visited_[py_ >> 8][px_ >> 8] = true;
        dir_ = 0;
        turnTarget_ = 0;
    }

    // ---- 实时生成: 递归回溯(迭代栈)完美迷宫 ----
    // 奇数坐标(1..13)为房间格, 偶数坐标为墙槽; 每打通一个房间即与
    // 来路连通 → 生成结果是一棵以起点为根的生成树, 全连通, 起点
    // 到任意房间(含出口邻格)必有路径 —— 从根上根除"没有正确的路"。
    void generateMaze() {
        memset(grid_, 1, sizeof(grid_));
        static constexpr int8_t DX[4] = {2, -2, 0, 0};
        static constexpr int8_t DY[4] = {0, 0, 2, -2};
        constexpr int CELLS = 7;                     // 1,3..13 共 7×7 房间
        uint8_t stX[CELLS * CELLS], stY[CELLS * CELLS];
        int8_t sp = 0;
        grid_[1][1] = 0;
        stX[0] = 1; stY[0] = 1; sp = 1;
        while (sp > 0) {
            sp--;
            int x = stX[sp], y = stY[sp];
            uint8_t first = (uint8_t)(esp_random() & 3);   // 随机方向起点
            for (uint8_t k = 0; k < 4; ++k) {
                int d = (first + k) & 3;
                int nx = x + DX[d], ny = y + DY[d];
                if (nx < 1 || ny < 1 || nx > 13 || ny > 13) continue;
                if (grid_[ny][nx] != 1) continue;          // 已打通
                grid_[ny][nx] = 0;                         // 打通房间
                grid_[y + DY[d] / 2][x + DX[d] / 2] = 0;   // 打通中间墙
                stX[sp] = (uint8_t)nx; stY[sp] = (uint8_t)ny;
                if (sp < CELLS * CELLS) sp++;
            }
        }
        // 出口贴外圈(第二环), 与最近房间格直连
        switch (level_ % 3) {
            case 0: grid_[14][14] = 9; grid_[13][14] = 0; break;  // 右下
            case 1: grid_[1][14]  = 9; break;                     // 右上
            default: grid_[14][1] = 9; break;                     // 左下
        }
    }

    bool wallAt(int32_t wx, int32_t wy) const {
        int cx = wx >> 8, cy = wy >> 8;
        if (cx < 0 || cy < 0 || cx >= MAP || cy >= MAP) return true;
        return grid_[cy][cx] == 1;
    }

    void tryMove(int32_t dist) {
        if (state_ == READY) { state_ = RUN; runMs_ = 0; return; }
        int32_t nx = px_ + (wire3d::cosI(dir_) * dist >> 8);
        int32_t ny = py_ + (wire3d::sinI(dir_) * dist >> 8);
        // 圆-网格碰撞: 检查目标点±半径
        if (!wallAt(nx + RADIUS, ny) && !wallAt(nx - RADIUS, ny)
            && !wallAt(nx, ny + RADIUS) && !wallAt(nx, ny - RADIUS)) {
            px_ = nx; py_ = ny;
        } else if (!wallAt(nx, ny)) {
            px_ = nx; py_ = ny;      // 贴墙滑行
        }
        visited_[py_ >> 8][px_ >> 8] = true;
        // 出口判定
        if (grid_[py_ >> 8][px_ >> 8] == 9) { state_ = WIN; walking_ = false; }
    }

    // ---- raycasting: 平面投影法(classic Wolfenstein) ----
    // 列方向 = dir + plane×cameraX, 与屏幕横向位置线性对应 —— 消除
    // 逐列角度制的边缘拉伸畸变; 射线与视线方向点积恒为 1, t 即垂直
    // 距离, 天然无鱼眼。相机平面长度 = tan(30°)×256 ≈ 148 → FOV 60°。
    void raycast(Display& d) {
        int32_t dirX = wire3d::cosI(dir_), dirY = wire3d::sinI(dir_);
        int32_t plX = (-dirY) * 148 >> 8, plY = dirX * 148 >> 8;
        for (int col = 0; col < 64; ++col) {
            int32_t camX = (2 * col * 256) / 63 - 256;     // -256..256
            int32_t rdx = dirX + ((plX * camX) >> 8);
            int32_t rdy = dirY + ((plY * camX) >> 8);
            int mapX = px_ >> 8, mapY = py_ >> 8;
            // deltaDist: 走 1 格所需 t(单位 256=1格), rdx/rdy 任意比例
            int32_t ddx = rdx ? abs((256 * 256) / rdx) : 1 << 20;
            int32_t ddy = rdy ? abs((256 * 256) / rdy) : 1 << 20;
            int32_t sdx, sdy;
            int stX, stY;
            if (rdx < 0) { stX = -1; sdx = ((px_ & 255) * ddx) >> 8; }
            else { stX = 1; sdx = ((256 - (px_ & 255)) * ddx) >> 8; }
            if (rdy < 0) { stY = -1; sdy = ((py_ & 255) * ddy) >> 8; }
            else { stY = 1; sdy = ((256 - (py_ & 255)) * ddy) >> 8; }

            uint8_t hit = 0;
            int32_t dist = 0;
            for (int i = 0; i < 32; ++i) {   // 斜向最多 ~22 次跨格, 32 兜底
                if (sdx < sdy) { dist = sdx; sdx += ddx; mapX += stX; }
                else { dist = sdy; sdy += ddy; mapY += stY; }
                if (mapX < 0 || mapY < 0 || mapX >= MAP || mapY >= MAP) {
                    hit = 1; break;
                }
                if (grid_[mapY][mapX]) { hit = grid_[mapY][mapX]; break; }
            }
            if (!hit) continue;
            if (dist < 24) dist = 24;                      // 防除零/近墙爆顶
            int h = (int)(14336 / dist);                   // 56px @1格
            if (h > 62) h = 62;
            if (h < 2) h = 2;
            int top = 32 - h / 2;
            int x = col * 2;

            // 出口格 = 棋盘抖动, 普通墙按距离四档明暗
            if (hit == 9) {
                seenExit_ = true;
                for (int y = 0; y < h; ++y)
                    if (((x + y) & 3) < 2)
                        d.pixel(x + (y & 1), top + y);
            } else if (dist < 640) {               // < 2.5 格: 实心
                d.fillRect(x, top, 2, h);
            } else if (dist < 1280) {              // < 5 格: 半调 50%(光照层)
                for (int y = 0; y < h; ++y)
                    if (shade::dither(x, top + y, shade::L_DITHER50))
                        d.pixel(x, top + y);
            } else if (dist < 2560) {              // < 10 格: 半调 25%
                for (int y = 0; y < h; ++y)
                    if (shade::dither(x, top + y, shade::L_DITHER25))
                        d.pixel(x, top + y);
            } else {                               // 背光: 轮廓
                d.pixel(x, top + h / 2);
                d.pixel(x + 1, top + h / 2);
            }
        }
    }
};

} // namespace pola
