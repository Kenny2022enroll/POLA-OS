// ============================================================
// 文件: firmware/src/ui/pages/MusicPage.h
// 用途: 音乐播放器 —— 仅在检测到拓展板(带扬声器)时显示。
//   通过拓展板扬声器播放音频(蜂鸣器PWM/LEDC驱动), 支持播放/暂停、
//   上下曲切换内置旋律。
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "services/Context.h"

namespace pola {

// 内置旋律: 每个音符 = {频率(Hz), 时长(帧, 1帧≈40ms)}
struct Note { uint16_t freq; uint8_t dur; };

// 小星星
static const Note MELODY_TWINKLE[] = {
    {262,4},{262,4},{392,4},{392,4},{440,4},{440,4},{392,8},
    {349,4},{349,4},{330,4},{330,4},{294,4},{294,4},{262,8},
    {392,4},{392,4},{349,4},{349,4},{330,4},{330,4},{294,8},
    {392,4},{392,4},{349,4},{349,4},{330,4},{330,4},{294,8},
    {262,4},{262,4},{392,4},{392,4},{440,4},{440,4},{392,8},
    {349,4},{349,4},{330,4},{330,4},{294,4},{294,4},{262,8},
    {0,0}  // 结束标记
};

// 欢乐颂
static const Note MELODY_JOY[] = {
    {330,4},{330,4},{349,4},{392,4},{392,4},{349,4},{330,4},{294,4},
    {262,4},{262,4},{294,4},{330,4},{330,4},{294,4},{294,8},
    {330,4},{330,4},{349,4},{392,4},{392,4},{349,4},{330,4},{294,4},
    {262,4},{262,4},{294,4},{330,4},{294,4},{262,4},{262,8},
    {0,0}
};

// 两只老虎
static const Note MELODY_TIGER[] = {
    {262,4},{294,4},{330,4},{262,4},{262,4},{294,4},{330,4},{262,4},
    {330,4},{349,4},{392,8},{330,4},{349,4},{392,8},
    {392,4},{440,4},{392,4},{349,4},{330,4},{262,4},
    {392,4},{440,4},{392,4},{349,4},{330,4},{262,4},
    {294,4},{196,4},{262,8},{294,4},{196,4},{262,8},
    {0,0}
};

static const Note* const MELODIES[] = { MELODY_TWINKLE, MELODY_JOY, MELODY_TIGER };
static const char* const MELODY_NAMES[] = {
    "Twinkle", "Joy", "Tiger"
};
static const char* const MELODY_NAMES_ZH[] = {
    "小星星", "欢乐颂", "两只老虎"
};
static const uint8_t MELODY_COUNT = 3;

class MusicPage : public PolaPage {
public:
    const char* pageName() const override { return "Music"; }
    static MusicPage& instance() { static MusicPage p; return p; }

    void onEnter() override {
        if (!everEntered_) {
            everEntered_ = true;
            melodyIdx_ = 0;
            playing_ = false;
        }
        noteIdx_ = 0;
        frameInNote_ = 0;
        markDirty();
    }

    void onExit() override {
        stopTone();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) {
            stopTone();
            return RESULT_POP;
        }
        if (ev == EV_SELECT) {
            if (playing_) {
                stopTone();
                playing_ = false;
            } else {
                playing_ = true;
                noteIdx_ = 0;
                frameInNote_ = 0;
            }
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT) {
            stopTone();
            playing_ = false;
            melodyIdx_ = (melodyIdx_ + 1) % MELODY_COUNT;
            noteIdx_ = 0;
            frameInNote_ = 0;
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_PREVIOUS) {
            stopTone();
            playing_ = false;
            melodyIdx_ = (melodyIdx_ + MELODY_COUNT - 1) % MELODY_COUNT;
            noteIdx_ = 0;
            frameInNote_ = 0;
            markDirty();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        if (!playing_) return false;
        const Note* mel = MELODIES[melodyIdx_];
        if (!mel || mel[noteIdx_].freq == 0) {
            // 播放完毕, 循环
            stopTone();
            noteIdx_ = 0;
            frameInNote_ = 0;
            playing_ = true;
            markDirty();
            return true;
        }
        if (frameInNote_ >= mel[noteIdx_].dur) {
            stopTone();
            noteIdx_++;
            frameInNote_ = 0;
            if (!mel[noteIdx_].freq) {
                // 播放完毕, 循环
                noteIdx_ = 0;
                markDirty();
                return true;
            }
        }
        if (frameInNote_ == 0) {
            playTone(mel[noteIdx_].freq);
        }
        frameInNote_++;
        return true;
    }

    void render(Display& d) override {
        d.text(tr("Music", "音乐"), 0, 0);
        
        // 旋律名称
        const char* name = lang::current ? MELODY_NAMES_ZH[melodyIdx_]
                                         : MELODY_NAMES[melodyIdx_];
        char line[24];
        snprintf(line, sizeof(line), "%s %d/%d", name, melodyIdx_ + 1, MELODY_COUNT);
        d.text(line, 0, 14);
        
        // 播放状态
        if (playing_) {
            d.text(tr("> Playing", "> 播放中"), 0, 28);
            // 简单的进度条
            const Note* mel = MELODIES[melodyIdx_];
            int total = 0;
            for (int i = 0; mel[i].freq; i++) total += mel[i].dur;
            int played = 0;
            for (int i = 0; i < noteIdx_; i++) played += mel[i].dur;
            played += frameInNote_;
            int barW = 100;
            int fill = (total > 0) ? (played * barW / total) : 0;
            d.rect(12, 42, barW, 4);
            if (fill > 0) d.fillRect(12, 42, fill, 4);
        } else {
            d.text(tr("T+H play  O/N switch", "T+H播放  O/N切换"), 0, 28);
        }
        glyph::keyHints(d, false, true);
    }

    // 拓展板在位检测(供AppRegistry调用)
    static bool extBoardDetected() {
        return os().ctx().battery.extPower();
    }

private:
    MusicPage() = default;
    friend class AppRegistry;

    void playTone(uint16_t freq) {
        if (freq == 0) return;
        // 使用LEDC PWM驱动蜂鸣器(拓展板扬声器)
        // GPIO16 = 无源蜂鸣器引脚
        ledcSetup(0, freq, 8);
        ledcAttachPin(16, 0);
        ledcWrite(0, 128);  // 50%占空比
    }

    void stopTone() {
        ledcWrite(0, 0);
        ledcDetachPin(16);
    }

    uint8_t melodyIdx_ = 0;
    uint8_t noteIdx_ = 0;
    uint8_t frameInNote_ = 0;
    bool playing_ = false;
    bool everEntered_ = false;
};

} // namespace pola