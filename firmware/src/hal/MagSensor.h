// ============================================================
// 文件: firmware/src/hal/MagSensor.h
// 用途: 磁力计门面 —— 按 BoardDetect 的产品 ID 探测结果自动路由:
//   MMC5983MA(v2.0/v2.1) / MMC5603NJ(v2.2+) / 无(v1.x → ok()=false,
//   指南针/金属检测等页面已有 "未检测到磁力计" 的诚实降级)。
//   公开接口与旧版 MagSensor 完全一致，调用方零改动。
//   两芯片输出统一为毫高斯（0.0625 mG/LSB），上层阈值跨版本通用。
//   仅核1 调用（I2C 归核1 所有）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/BoardDetect.h"
#include "hal/MMC5983.h"
#include "hal/MMC5603.h"

namespace pola {

class MagSensor {
public:
    bool init() {
        switch (boardCaps().mag) {
            case MAG_MMC5983MA: ok_ = mmc5983_.init(); break;
            case MAG_MMC5603NJ: ok_ = mmc5603_.init(); break;
            default:            ok_ = false; break;
        }
        return ok_;
    }
    bool ok() const { return ok_; }

    // 读三轴毫高斯（两芯片同尺度）
    bool read(float& mx, float& my, float& mz) {
        if (boardCaps().mag == MAG_MMC5603NJ) return mmc5603_.read(mx, my, mz);
        if (boardCaps().mag == MAG_MMC5983MA) return mmc5983_.read(mx, my, mz);
        return false;
    }

private:
    MMC5983 mmc5983_;
    MMC5603 mmc5603_;
    bool ok_ = false;
};

} // namespace pola
