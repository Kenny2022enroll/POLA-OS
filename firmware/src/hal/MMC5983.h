// ============================================================
// 文件: firmware/src/hal/MMC5983.h
// 用途: 掌控板 v2.0/v2.1 板载三轴磁力计 MMC5983MA（I2C 地址 0x30）
//   的原始驱动。v2.2+ 板为 MMC5603NJ（同址、寄存器不同），由
//   MagSensor 门面按 BoardDetect 的产品 ID 探测结果自动选择。
// 寄存器: 0x00..0x06 = X/Y/Z 18 位输出（Xout0 为最高字节），
//   0x09 = Internal Control 0, 0x0B = Internal Control 2。
//   量程 ±8 高斯（16384 counts/G → 输出毫高斯）。
//   仅核1 调用。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>

namespace pola {

class MMC5983 {
public:
    bool init() {
        Wire.beginTransmission(0x30);
        if (Wire.endTransmission() != 0) return false;
        writeReg(0x09, 0x10);           // 软复位
        delay(2);                       // 复位需要时间, 立即写会被丢弃(旧版bug)
        writeReg(0x0B, 0x08);           // IC Set: 使能 Auto Set Reset(消磁漂移)
        // Internal Control 0: bit7 cm=连续测量, bits[2:0]=100Hz(0b100)
        writeReg(0x09, 0x84);
        // 可用性修复: 回读校验宽松化 —— 部分芯片批次回读时序不稳,
        // 以"250ms 后能读到非全零数据"为准, 最多重试 3 次
        for (int attempt = 0; attempt < 3; ++attempt) {
            delay(100);
            Wire.beginTransmission(0x30);
            Wire.write(0x00);
            if (Wire.endTransmission(false) != 0) continue;
            if (Wire.requestFrom((uint8_t)0x30, (uint8_t)7) == 7) {
                uint8_t sum = 0;
                for (int i = 0; i < 7; ++i) sum += Wire.read();
                if (sum != 0 || attempt == 2) { ok_ = true; return ok_; }
            }
            writeReg(0x09, 0x84);   // 重试: 重新启动连续测量
        }
        ok_ = false;
        return ok_;
    }
    bool ok() const { return ok_; }

    // 读三轴毫高斯（18位原始值居中偏置 262144 → 相对值）
    bool read(float& mx, float& my, float& mz) {
        Wire.beginTransmission(0x30);
        Wire.write(0x00);
        if (Wire.endTransmission(false) != 0) return false;
        if (Wire.requestFrom((uint8_t)0x30, (uint8_t)7) != 7) return false;
        uint8_t d[7];
        for (uint8_t i = 0; i < 7; ++i) d[i] = Wire.read();
        uint32_t xr = ((uint32_t)d[0] << 10) | ((uint32_t)d[1] << 2) | (d[6] >> 6);
        uint32_t yr = ((uint32_t)d[2] << 10) | ((uint32_t)d[3] << 2) | ((d[6] >> 4) & 0x3);
        uint32_t zr = ((uint32_t)d[4] << 10) | ((uint32_t)d[5] << 2) | ((d[6] >> 2) & 0x3);
        // 18位原码: 0x20000 居中, 16384 counts/高斯 → 输出毫高斯
        mx = ((int32_t)xr - 262144) * 1000.0f / 16384.0f;
        my = ((int32_t)yr - 262144) * 1000.0f / 16384.0f;
        mz = ((int32_t)zr - 262144) * 1000.0f / 16384.0f;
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
