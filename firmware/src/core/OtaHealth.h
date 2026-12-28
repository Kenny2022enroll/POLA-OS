// ============================================================
// 文件: firmware/src/core/OtaHealth.h
// 用途: OTA 启动健康检查 + 自动回滚(模式4)。
//   现有引导器为 Arduino 预编译 bootloader, 未开
//   CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE, 故在应用层实现等价语义:
//   1. 切槽前 markSwitch() 记录目标槽地址 + 清零启动计数
//   2. 每次启动 bootCheck(): 新槽上第 3 次启动仍未见 confirmHealthy()
//      → 判定新固件坏 → 切回另一槽 + 重启
//   3. 运行满 60s(复用 main.cpp 的稳定性窗口) → confirmHealthy() 清除
//      挂起标记 —— 之后掉电/重启不再回滚
// 全部走 NVS "pola" 命名空间, 与 ConfigService 同库(原子写, 磨损均衡)。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>

namespace pola {
namespace otahealth {

static const uint32_t CONFIRM_AFTER_MS = 60000;  // 与 main.cpp 60s 窗口一致
static const uint8_t  MAX_TRIES = 3;             // 新槽最多尝试 3 次启动

inline void markSwitch(uint32_t newSlotAddr) {
    Preferences p;
    p.begin("pola", false);
    p.putUInt("ota_pend", newSlotAddr);
    p.putUChar("ota_boots", 0);
    p.end();
}

// 启动早期调用(PolaOS::setup 最前)。返回 true = 已切回旧槽, 调用方重启。
inline bool bootCheck() {
    Preferences p;
    p.begin("pola", true);
    uint32_t pend = p.getUInt("ota_pend", 0);
    p.end();
    if (pend == 0) return false;

    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running->address != pend) {
        // 当前不在挂起槽上(用户手动刷写/切槽) → 清除挂起
        Preferences w;
        w.begin("pola", false);
        w.putUInt("ota_pend", 0);
        w.end();
        return false;
    }

    Preferences w;
    w.begin("pola", false);
    uint8_t boots = w.getUChar("ota_boots", 0) + 1;
    if (boots >= MAX_TRIES) {
        // 连续 3 次启动未见健康确认 → 回滚到另一 OTA 槽
        const esp_partition_t* other =
            esp_ota_get_next_update_partition(running);
        w.putUInt("ota_pend", 0);
        w.putUChar("ota_boots", 0);
        w.putBool("ota_rb", true);      // 下次启动通知用户
        w.end();
        if (!other) return false;
        esp_ota_set_boot_partition(other);
        return true;
    }
    w.putUChar("ota_boots", boots);
    w.end();
    return false;
}

// 每帧轻量调用(内部缓存, 只在首帧读一次 NVS; 运行满 60s 落一次清除写)
inline void confirmHealthy() {
    static uint8_t state = 0;           // 0=未初始化 1=无挂起 2=挂起中 3=已确认
    if (state == 0) {
        Preferences p;
        p.begin("pola", true);
        state = p.getUInt("ota_pend", 0) != 0 ? 2 : 1;
        p.end();
        return;
    }
    if (state != 2) return;
    if (millis() < CONFIRM_AFTER_MS) return;
    state = 3;
    Preferences w;
    w.begin("pola", false);
    w.putUInt("ota_pend", 0);
    w.putUChar("ota_boots", 0);
    w.end();
}

// 开机通知: 上一次启动发生了回滚(PolaOS::setup 在桌面入栈后调用)
inline bool consumeRollbackNotice() {
    Preferences p;
    p.begin("pola", true);
    bool rb = p.getBool("ota_rb", false);
    p.end();
    if (!rb) return false;
    Preferences w;
    w.begin("pola", false);
    w.putBool("ota_rb", false);
    w.end();
    return true;
}

} // namespace otahealth
} // namespace pola
