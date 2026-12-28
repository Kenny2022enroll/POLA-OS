// ============================================================
// 文件: firmware/src/hal/Battery.h
// 用途: 电池电压采样与百分比估算（对应 services/BatteryService）。
// 移植与优化:
//   - Python 用 adc.read()*3300/4095 估算 → C++ 改用 analogReadMilliVolts()
//     （出厂校准的真实毫伏值，消除 ESP32 ADC 的个体偏差）；
//   - 保留"诚实探测"协议: 8 采样窗口内电压既合理(3.0-4.5V)又稳定
//     (极差≤120mV) 才承认有电池，否则永久判定无电池、状态栏隐藏槽位；
//   - 放电曲线查表 + 线性插值，EMA 平滑；
//   - update() 由核0 任务低频驱动（见 AmbientLight 同款挂载方式），
//     ADC 读取不进渲染路径。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include "config.h"
#include "core/Events.h"

namespace pola {

class BatteryService {
public:
    void init() {
        analogSetPinAttenuation(cfg::PIN_BATTERY_ADC, ADC_11db);
        state_ = PROBING;
        probeCount_ = 0; probeLastMs_ = 0;
        mvEma_ = -1; lastSampleMs_ = 0;
    }

    // 低频驱动（内部自带 1s 节流与探测节奏）
    void update(uint32_t now, bool sleeping) {
        if (state_ == NONE) {
            // 拓展板可能后接/热插拔: 周期性重新探测(10s 一次)
            if (tickDiff(now, reprobeMs_) < 10000) return;
            reprobeMs_ = now;
            state_ = PROBING;
            probeCount_ = 0;
            return;
        }
        if (sleeping) return;
        if (state_ == PROBING) { probeStep(now); return; }
        if (tickDiff(now, lastSampleMs_) < 1000) return;
        lastSampleMs_ = now;
        int32_t mv = readMv();
        if (mv < 0) return;
        if (mvEma_ < 0) mvEma_ = mv;
        else mvEma_ += (mv - mvEma_) / cfg::BATT_EMA_DIV;
    }

    bool present() const { return state_ == BATTERY || extOk_; }
    bool available() const { return (extOk_ && extPct_ >= 0)
                                 || state_ == BATTERY; }
    bool charging() const { return false; }   // 无充电检测线（charge_pin=None）

    // 返回 0..100；无电池返回 -1（状态栏隐藏）。
    // 拓展板电量优先 —— 接拓展板时它才是供电来源。
    int percent() const {
        if (extOk_ && extPct_ >= 0) return extPct_;
        if (state_ != BATTERY || mvEma_ < 0) return -1;
        return curvePercent(mvEma_);
    }

    // ---- 拓展板电量(官方乐动掌控 shield) ----
    // 官方协议: 主 I2C 总线从机, 写命令 0x03 后读 1 字节 = 电量百分比。
    // 掌控板2 实测 0x11 应答不稳定(个别批次屏蔽地址/固件差异) →
    // probeExt 一次性扫描全地址空间, 对每个应答设备尝试 0x03 命令,
    // 返回值落在 0..100 即认定为电量从机(自动适配地址漂移)。
    // I2C 与 OLED 共享总线(核1 专属): probeExt 于 setup 调用一次,
    // pollExt 由内核低频驱动(热插拔重探测)。
    void probeExt() {
        extAddr_ = scanForGauge();
        extOk_ = extAddr_ >= 0 && extQuery();
        if (extOk_)
            Serial.printf("[batt] ext battery online @0x%02X: %d%%\r\n",
                          extAddr_, extPct_);
        else
            Serial.println("[batt] ext battery not found (scan done)");
    }
    void pollExt(uint32_t now) {
        if (tickDiff(now, extPollMs_) < 10000) return;
        extPollMs_ = now;
        if (extAddr_ < 0) {
            // 未找到(后接/热插拔) → 30s 一次低频重扫
            if (tickDiff(now, rescanMs_) < 30000) return;
            rescanMs_ = now;
            Serial.println("[batt] rescan for ext gauge");
            extAddr_ = scanForGauge();
            extOk_ = extAddr_ >= 0 && extQuery();
            if (extOk_)
                Serial.printf("[batt] ext battery online @0x%02X: %d%%\r\n",
                              extAddr_, extPct_);
            return;
        }
        extOk_ = extQuery();
        if (!extOk_) {
            // 从机失联(拔板/总线抖动) → 连续 3 次失联后重扫地址
            if (++extMiss_ >= 3) { extAddr_ = -1; extMiss_ = 0; }
        } else {
            extMiss_ = 0;
        }
    }
    // 拓展板供电在位(电池经拓展板供电) —— 供射频降功率等决策使用。
    // 非乐动掌控拓展板无 I2C 电量计: 若扫描未找到但从机但 ADC 已探到
    // 电池电压(state_==BATTERY), 视为拓展板供电(主板电池通常不接)。
    bool extPower() const { return extOk_ || (state_ == BATTERY && !extOk_ && extAddr_ < 0); }

private:
    enum State : uint8_t { PROBING, BATTERY, NONE };

    // 扫描: 两阶段 —— 先枚举应答地址(排除板上已知设备), 再逐个试探
    // 电量协议(写命令 0x03 → 读 1 字节百分比)。掌控板2 拓展板的电量
    // 从机地址为 0x11(官方文档), 但部分批次可能偏移 → 扫描时不排除
    // 0x11, 让 queryGauge 直接尝试。
    int8_t scanForGauge() {
        static const uint8_t SKIP[] = {0x26, 0x30, 0x3C};
        auto known = [](uint8_t a) {
            for (uint8_t k = 0; k < sizeof(SKIP); ++k)
                if (a == SKIP[k]) return true;
            return false;
        };
        Wire.setClock(400000);
        for (uint8_t a = 0x08; a <= 0x77; ++a) {
            // 不再跳过 EXT_BATT_I2C_ADDR —— 官方拓展板就在 0x11
            if (known(a)) continue;
            Wire.beginTransmission(a);
            if (Wire.endTransmission() != 0) continue;   // 地址无应答
            // 官方协议(乐动掌控, addr 0x11): writeto(0x03) 后 readfrom(1)
            int pct = queryGauge(a);
            // 变体: 写/读地址分离(部分电源管理芯片写读地址相邻)
            int split = -1;
            for (uint8_t d = 0; d < 2 && split < 0; ++d) {
                uint8_t w = a, r = a ^ 1;
                if (d == 1) { w = a ^ 1; r = a; }
                Wire.beginTransmission(w);
                if (Wire.write(0x03) && Wire.endTransmission() == 0
                    && Wire.requestFrom(r, (uint8_t)1) == 1)
                    split = Wire.read();
            }
            Serial.printf("[batt] 0x%02X ack: cmd03->%d split->%d\r\n",
                          a, pct, split);
            int hit = (pct >= 0 && pct <= 100) ? pct
                    : ((split >= 0 && split <= 100) ? split : -1);
            if (hit >= 0) return (int8_t)a;
        }
        Wire.setClock(cfg::I2C_BUS_HZ);
        return -1;
    }

    // 电量协议试探: 写 0x03 后读 1 字节。
    // 时序变体: STOP / 重复启动 × 400k / 100k(慢速 bit-bang 从机兼容)
    int queryGauge(uint8_t addr) {
        for (uint8_t speed = 0; speed < 2; ++speed) {
            Wire.setClock(speed == 0 ? 400000 : 100000);
            for (uint8_t mode = 0; mode < 2; ++mode) {
                Wire.beginTransmission(addr);
                Wire.write(0x03);
                if (Wire.endTransmission(mode == 0) != 0) continue;
                if (Wire.requestFrom(addr, (uint8_t)1) == 1) {
                    int v = Wire.read();
                    if (v >= 0) {
                        Wire.setClock(cfg::I2C_BUS_HZ);
                        return v;
                    }
                }
            }
        }
        Wire.setClock(cfg::I2C_BUS_HZ);
        return -1;
    }

    // 诊断: 不写命令直接读 2 字节(返回值低 8 位 = 第 1 字节)
    int rawRead(uint8_t addr) {
        int hi = -1, lo = -1;
        if (Wire.requestFrom(addr, (uint8_t)2) >= 1) {
            lo = Wire.read();
            hi = Wire.available() ? Wire.read() << 8 : 0;
        }
        return (lo < 0) ? -1 : (hi | lo);
    }

    int queryAt(uint8_t addr) {
        Wire.setClock(400000);
        int pct = queryGauge(addr);
        Wire.setClock(cfg::I2C_BUS_HZ);
        return pct;
    }

    // 拓展板电量查询(仅核1; 总线 1MHz 为 OLED 提速所用, 拓展板
    // 标称 400kHz —— 查询前降速, 查完恢复)
    bool extQuery() {
        if (extAddr_ < 0) return false;
        int pct = queryAt((uint8_t)extAddr_);
        if (pct >= 0) extPct_ = pct;
        return pct >= 0;
    }

    int32_t readMv() const {
        uint32_t mv = analogReadMilliVolts(cfg::PIN_BATTERY_ADC);
        if (mv < 20) return -1;              // 悬空脚兜底
        return (int32_t)mv * 2;               // 2:1 分压器
    }

    void probeStep(uint32_t now) {
        if (probeCount_ > 0 && tickDiff(now, probeLastMs_) < 120) return;
        int32_t mv = readMv();
        if (mv < 0) { state_ = NONE; return; }
        probeLastMs_ = now;
        probeBuf_[probeCount_++] = mv;
        if (probeCount_ < 8) return;
        int32_t lo = probeBuf_[0], hi = probeBuf_[0];
        for (uint8_t i = 1; i < 8; ++i) {
            if (probeBuf_[i] < lo) lo = probeBuf_[i];
            if (probeBuf_[i] > hi) hi = probeBuf_[i];
        }
        bool plausible = lo >= 3000 && hi <= 4500;
        bool stable = (hi - lo) <= 120;
        if (plausible && stable) {
            state_ = BATTERY;
            mvEma_ = (lo + hi) / 2;
        } else {
            state_ = NONE;
        }
        probeCount_ = 0;
    }

    // mV → % 分段线性插值（与 Python CURVE 一致）
    static int curvePercent(int32_t mv) {
        static const int32_t curve[10][2] = {
            {4200, 100}, {4050, 90}, {3950, 80}, {3850, 70}, {3750, 60},
            {3680, 50},  {3600, 35}, {3500, 20}, {3400, 10}, {3300, 0},
        };
        if (mv >= curve[0][0]) return curve[0][1];
        if (mv <= curve[9][0]) return curve[9][1];
        for (int i = 0; i < 9; ++i) {
            if (mv <= curve[i][0] && mv >= curve[i + 1][0]) {
                int32_t spanMv = curve[i][0] - curve[i + 1][0];
                int32_t spanPct = curve[i][1] - curve[i + 1][1];
                return curve[i + 1][1]
                     + (int)((mv - curve[i + 1][0]) * spanPct) / (int)spanMv;
            }
        }
        return 0;
    }

    State state_ = PROBING;
    uint32_t reprobeMs_ = 0;
    // 拓展板电量(I2C 自动探测地址, 核1 专属)
    bool extOk_ = false;
    int8_t extAddr_ = -1;
    int extPct_ = -1;
    uint8_t extMiss_ = 0;
    uint32_t extPollMs_ = 0;
    uint32_t rescanMs_ = 0;
    int32_t probeBuf_[8] = {};
    uint8_t probeCount_ = 0;
    uint32_t probeLastMs_ = 0;
    int32_t mvEma_ = -1;
    uint32_t lastSampleMs_ = 0;
};

} // namespace pola