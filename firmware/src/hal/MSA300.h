// ============================================================
// 文件: firmware/src/hal/MSA300.h
// 用途: 掌控板 v1.x / v2.0 板载三轴加速度计 MSA300（I2C 地址 0x26）
//   的原始驱动。v2.1+ 板为 QMI8658C，由 AccelSensor 门面按
//   BoardDetect 结果自动选择，调用方无感知。
// 寄存器: 0x01/0x03/0x05 = X/Y/Z 高 8 位（14 位模式取 MSB，int8，
//   ±2g 量程下 1 LSB ≈ 15.6mg —— 与 QMI8658 门面的换算尺度一致）。
//   仅核1 调用（I2C 归核1 所有）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace pola {

class MSA300 {
public:
    bool init() {
        // 宽松探测: 0x26 能 ACK 即视为本芯片（总线上无其他 0x26 器件；
        // WHOAMI 各批次读数不一，不作为判定依据）。
        Wire.beginTransmission(0x26);
        if (Wire.endTransmission() != 0) return false;
        writeReg(0x11, 0x03);       // PWR_REG: 正常模式
        writeReg(0x10, 0x0B);       // ODR: 500Hz（睡眠轮询远低于此）
        ok_ = true;
        return true;
    }
    bool ok() const { return ok_; }

    // 读三轴 int8（±2g, 1LSB≈15.6mg）
    void read(int8_t& x, int8_t& y, int8_t& z) {
        x = readReg(0x01);
        y = readReg(0x03);
        z = readReg(0x05);
    }

private:
    void writeReg(uint8_t reg, uint8_t val) {
        Wire.beginTransmission(0x26);
        Wire.write(reg); Wire.write(val);
        Wire.endTransmission();
    }
    uint8_t readReg(uint8_t reg) {
        Wire.beginTransmission(0x26);
        Wire.write(reg);
        Wire.endTransmission(false);    // repeated start
        Wire.requestFrom((uint8_t)0x26, (uint8_t)1);
        return Wire.available() ? Wire.read() : 0;
    }
    bool ok_ = false;
};

} // namespace pola
