// ============================================================
// 文件: firmware/src/hal/BleNotify.h / .cpp
// 用途: BLE 手机通知推送 —— Nordic UART Service (NUS)。
//   手机端用任何 BLE 串口工具（nRF Connect / Serial Bluetooth
//   Terminal）向 RX 特征 (6E400002) 写文本 → 内容进入系统通知环，
//   控制中心可见。通知环本身是双生产者（内核 + BLE 任务），
//   NotificationCenter 内部用自旋锁保护。
// 栈选择: NimBLE（存储占用 ~Bluedroid 的一半，API 兼容同名类）。
// BLE 初始化在核1 setup 完成后进行（BLE 栈自带任务）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>

namespace pola {

class BleNotify {
public:
    void start(const char* deviceName);
};

} // namespace pola
