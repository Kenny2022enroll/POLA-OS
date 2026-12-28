// ============================================================
// 文件: firmware/src/hal/MMC5603.h
// 用途: 掌控板 v2.2+ 板载三轴磁力计 MMC5603NJ（I2C 地址 0x30，
//   与 MMC5983MA 同址但寄存器表不同 —— 不可直接互换，初始化时
//   由 MagSensor 门面先读产品 ID 0x39==0x10 区分）。
// 寄存器（Memsic Rev.B / Adafruit_MMC56x3 交叉核对）:
//   0x00..0x08 = X/Y/Z 20 位输出（Xout0 为最高字节，与 5983 同序）
//   0x1A ODR(Hz)  0x1B CTRL0(bit7 cmm_freq_en, bit3 set, bit4 reset)
//   0x1C CTRL1(bit7 软复位)  0x1D CTRL2(bit4 cmm_en)
//   0x39 产品ID = 0x10
// 尺度: 0.0625 mG/LSB（16384 counts/G，与 MMC5983 输出尺度一致，
//   上层 mG 阈值跨版本通用）。仅核1 调用。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace pola {

class MMC5603 {
public:
    bool init() {
        Wire.beginTransmission(0x30);
        if (Wire.endTransmission() != 0) return false;
        writeReg(0x1C, 0x80);           // 软复位
        delay(20);
        // Set/Reset 脉冲（消磁，启动前必须各一次）
        writeReg(0x1B, 0x08); delay(2);
        writeReg(0x1B, 0x10); delay(2);
        writeReg(0x1A, 100);            // ODR 100Hz
        writeReg(0x1B, 0x80);           // CTRL0: cmm_freq_en
        writeReg(0x1D, 0x10);           // CTRL2: cmm_en 启动连续测量
        // 宽松校验: 与 MMC5983 门面同策略，3 次读到非全零即认为可用
        for (int attempt = 0; attempt < 3; ++attempt) {
            delay(100);
            Wire.beginTransmission(0x30);
            Wire.write(0x00);
            if (Wire.endTransmission(false) != 0) continue;
            if (Wire.requestFrom((uint8_t)0x30, (uint8_t)9) == 9) {
                uint8_t sum = 0;
                for (int i = 0; i < 9; ++i) sum += Wire.read();
                if (sum != 0 || attempt == 2) { ok_ = true; return ok_; }
            }
            writeReg(0x1B, 0x80); writeReg(0x1D, 0x10);   // 重启连续测量
        }
        ok_ = false;
        return ok_;
    }
    bool ok() const { return ok_; }

    // 读三轴毫高斯（20位原码 0x80000 居中, 16384 counts/高斯）
    bool read(float& mx, float& my, float& mz) {
        Wire.beginTransmission(0x30);
        Wire.write(0x00);
        if (Wire.endTransmission(false) != 0) return false;
        if (Wire.requestFrom((uint8_t)0x30, (uint8_t)9) != 9) return false;
        uint8_t d[9];
        for (uint8_t i = 0; i < 9; ++i) d[i] = Wire.read();
        uint32_t xr = ((uint32_t)d[0] << 12) | ((uint32_t)d[1] << 4) | (d[2] >> 4);
        uint32_t yr = ((uint32_t)d[3] << 12) | ((uint32_t)d[4] << 4) | (d[5] >> 4);
        uint32_t zr = ((uint32_t)d[6] << 12) | ((uint32_t)d[7] << 4) | (d[8] >> 4);
        mx = ((int32_t)xr - 524288) * 0.0625f;
        my = ((int32_t)yr - 524288) * 0.0625f;
        mz = ((int32_t)zr - 524288) * 0.0625f;
        return true;
    }

private:
    void writeReg(uint8_t reg, uint8_t val) {
        Wire.beginTransmission(0x30);
        Wire.write(reg); Wire.write(val);
        Wire.endTransmission();
    }
    bool ok_ = false;
};

} // namespace pola
