// ============================================================
// 文件: firmware/src/hal/BoardDetect.h
// 用途: 掌控板板卡代际自动识别（v1 → v3 各版本通用）。
// 原理: 各代板卡差异集中在传感器换型上（见 mPython 官方变更记录），
//   开机直接探测 I2C 器件并反推代际，无需用户选择或烧录变体:
//     v1.x      MSA300 三轴(0x26)          + 无磁力计
//     v2.0      MSA300 + MMC5983MA(0x30)   + 麦克风/Type-C
//     v2.1      QMI8658C 六轴(0x6B/0x6C)  + MMC5983MA
//     v2.2+     QMI8658C + MMC5603NJ(0x30)
//     v3.x      ESP32-S3 主控（芯片级差异 → 需独立构建目标，见
//               include/config.h 目标分支；传感器同 v2.2 探测路径）
// 约束: 首次调用需在 Wire.begin() 之后（本固件中 Display::init 完成），
//   之后结果缓存为单例。仅核1 调用（I2C 归核1 所有）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace pola {

enum AccelModel : uint8_t { ACC_NONE = 0, ACC_MSA300, ACC_QMI8658C };
enum MagModel : uint8_t { MAG_NONE = 0, MAG_MMC5983MA, MAG_MMC5603NJ };

struct BoardCaps {
    AccelModel accel = ACC_NONE;
    MagModel mag = MAG_NONE;
    const char* gen = "?";     // 代际标签（Health/About 展示 + 启动日志）
    uint8_t qmiAddr = 0;       // QMI8658C 实际应答地址（SA0 各批次不同；0=非 QMI）
};

inline const char* accelName(AccelModel m) {
    switch (m) {
        case ACC_MSA300:    return "MSA300";
        case ACC_QMI8658C:  return "QMI8658C";
        default:            return "none";
    }
}
inline const char* magName(MagModel m) {
    switch (m) {
        case MAG_MMC5983MA: return "MMC5983MA";
        case MAG_MMC5603NJ: return "MMC5603NJ";
        default:            return "none";
    }
}

// 探测单个地址是否应答
inline bool busProbe(uint8_t addr) {
    Wire.beginTransmission(addr);
    return Wire.endTransmission() == 0;
}
inline uint8_t busReadReg(uint8_t addr, uint8_t reg) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.endTransmission(false);            // repeated start
    Wire.requestFrom(addr, (uint8_t)1);
    return Wire.available() ? Wire.read() : 0;
}

inline const BoardCaps& boardCaps() {
    static BoardCaps caps;
    static bool done = false;
    if (done) return caps;

    // ---- 加速度计: MSA300(0x26) 优先，其次 QMI8658C(0x6B/0x6C) ----
    if (busProbe(0x26)) {
        caps.accel = ACC_MSA300;
    } else {
        // QMI8658C WHO_AM_I(0x00)=0x05；SA0 接法各批次可能不同，双址探测
        for (uint8_t addr : {0x6B, 0x6C}) {
            if (busProbe(addr) && busReadReg(addr, 0x00) == 0x05) {
                caps.accel = ACC_QMI8658C;
                caps.qmiAddr = addr;
                break;
            }
        }
    }

    // ---- 磁力计: 同址 0x30 两种芯片，靠产品 ID 寄存器区分 ----
    if (busProbe(0x30)) {
        if (busReadReg(0x30, 0x39) == 0x10) caps.mag = MAG_MMC5603NJ;
        else caps.mag = MAG_MMC5983MA;      // 产品ID 0x2F=0x30；未知批次按旧芯片处理
    }

    // ---- 代际推断（依据官方变更记录的换型顺序） ----
    if (caps.accel == ACC_MSA300)
        caps.gen = (caps.mag == MAG_NONE) ? "v1.x" : "v2.0";
    else if (caps.accel == ACC_QMI8658C)
        caps.gen = (caps.mag == MAG_MMC5603NJ) ? "v2.2+"
                 : (caps.mag == MAG_NONE) ? "v2.1+?" : "v2.1";
    else
        caps.gen = "unknown";               // 总线异常（Health 页可见）

    done = true;
    return caps;
}

} // namespace pola
