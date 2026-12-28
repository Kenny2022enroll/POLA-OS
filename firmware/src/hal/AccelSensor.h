// ============================================================
// 文件: firmware/src/hal/AccelSensor.h
// 用途: 加速度计门面 —— 按 BoardDetect 的探测结果自动路由到
//   MSA300(v1.x/v2.0) 或 QMI8658C(v2.1+)。公开接口与旧版
//   AccelSensor 完全一致，调用方（PolaOS 抬手亮屏/体感游戏/
//   计步）零改动跨版本。
//   两种芯片的输出统一换算到 1LSB≈15.6mg（±2g），阈值跨版本通用。
//   仅核1 调用（I2C 归核1 所有）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/BoardDetect.h"
#include "hal/MSA300.h"
#include "hal/QMI8658.h"

namespace pola {

class AccelSensor {
public:
    bool init() {
        switch (boardCaps().accel) {
            case ACC_MSA300:   ok_ = msa_.init(); break;
            case ACC_QMI8658C: ok_ = qmi_.init(); break;
            default:           ok_ = false; break;
        }
        return ok_;
    }
    bool ok() const { return ok_; }

    // 读三轴 int8（±2g, 1LSB≈15.6mg）
    void read(int8_t& x, int8_t& y, int8_t& z) {
        if (boardCaps().accel == ACC_QMI8658C) qmi_.read(x, y, z);
        else msa_.read(x, y, z);
    }
    // 姿态变化量（睡眠唤醒判定用）
    static int32_t delta(const int8_t a[3], const int8_t b[3]) {
        return abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]);
    }

    // 屏幕方向检测: 根据 Y 轴重力分量返回建议旋转值。
    // 掌控板加速度计轴向: 正常手持(按键在下)时重力在+Y, a[1]为正值;
    // 翻转180°(按键在上)时重力在-Y, a[1]为负值。
    // 0=正常, 2=180°翻转。阈值 40≈0.625g, 滞后 8≈0.125g 防抖。
    static uint8_t orientation(const int8_t a[3], uint8_t cur) {
        int8_t th = (cur == 2) ? 32 : 40;
        if (a[1] < -th) return 2;    // 重力在-Y → 翻转180°
        if (a[1] > 40)  return 0;    // 重力在+Y → 正常
        return cur;                   // 滞后区: 保持当前方向
    }

private:
    MSA300 msa_;
    QMI8658 qmi_;
    bool ok_ = false;
};

} // namespace pola