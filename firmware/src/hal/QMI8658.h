// ============================================================
// 文件: firmware/src/hal/QMI8658.h
// 用途: 掌控板 v2.1+ 板载六轴传感器 QMI8658C 的原始驱动
//   （I2C 地址 0x6B/0x6C 随 SA0 接法，由 init 双址探测）。
//   本固件仅用其加速度三轴（陀螺仪暂不启用，省电；后续姿态
//   融合功能可在此扩展 readGyro）。
// 寄存器（datasheet）: WHO_AM_I 0x00=0x05；CTRL1 0x02 bit7=ADDR_AI；
//   CTRL2 0x03 = aFS[6:4](000=±2g) + aODR[3:0]；CTRL7 0x08 bit0=aEN。
//   加速度数据 0x35..0x3A 小端 int16，±2g 16384 LSB/g。
// 输出换算: raw>>10 算术右移 → 1 LSB ≈ 15.6mg，与 MSA300 高字节
//   尺度一致，上层阈值无需按板卡区分。
//   仅核1 调用（I2C 归核1 所有）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace pola {

class QMI8658 {
public:
    bool init() {
        // 双址探测 + WHOAMI 校验（0x6B/0x6C 总线上无其他器件）
        for (uint8_t addr : {0x6B, 0x6C}) {
            Wire.beginTransmission(addr);
            if (Wire.endTransmission() != 0) continue;
            if (readReg(addr, 0x00) != 0x05) continue;  // WHO_AM_I
            addr_ = addr;
            break;
        }
        if (!addr_) return false;
        writeReg(0x02, 0x80);       // CTRL1: ADDR_AI（突发读自动递增）
        writeReg(0x03, 0x06);       // CTRL2: ±2g, ODR 码 6(≈125Hz)
        writeReg(0x08, 0x01);       // CTRL7: aEN 仅加速度
        ok_ = true;
        return true;
    }
    bool ok() const { return ok_; }

    // 读三轴 int8（±2g, 1LSB≈15.6mg，与 MSA300 门面同尺度）
    void read(int8_t& x, int8_t& y, int8_t& z) {
        uint8_t d[6];
        Wire.beginTransmission(addr_);
        Wire.write(0x35);                       // AX_L 起 6 字节
        if (Wire.endTransmission(false) != 0 ||
            Wire.requestFrom(addr_, (uint8_t)6) != 6) return;
        for (uint8_t i = 0; i < 6; ++i) d[i] = Wire.read();
        int16_t rx = (int16_t)(d[0] | (d[1] << 8));
        int16_t ry = (int16_t)(d[2] | (d[3] << 8));
        int16_t rz = (int16_t)(d[4] | (d[5] << 8));
        x = rx >> 2; y = ry >> 2; z = rz >> 2;  // >>10 等价: 高8位再>>2
    }

private:
    void writeReg(uint8_t reg, uint8_t val) {
        Wire.beginTransmission(addr_);
        Wire.write(reg); Wire.write(val);
        Wire.endTransmission();
    }
    uint8_t readReg(uint8_t addr, uint8_t reg) {
        Wire.beginTransmission(addr);
        Wire.write(reg);
        Wire.endTransmission(false);
        Wire.requestFrom(addr, (uint8_t)1);
        return Wire.available() ? Wire.read() : 0;
    }
    uint8_t addr_ = 0;
    bool ok_ = false;
};

} // namespace pola
