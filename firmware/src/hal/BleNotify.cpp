// ============================================================
// 文件: firmware/src/hal/BleNotify.cpp
// 用途: BLE NUS 服务实现（见 BleNotify.h）。
// ============================================================
#include "hal/BleNotify.h"
#include "services/Notifications.h"
#include "core/PolaOS.h"

// Nordic UART Service UUID
#define SERVICE_UUID   "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define CHAR_RX_UUID   "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"  // 手机→板
#define CHAR_TX_UUID   "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"  // 板→手机

namespace pola {

class RxCallback : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* chr) override {
        // 存储优化: 不经 std::string 转换取值, 避免 libstdc++ string/
        // 异常支撑链 (~10KB flash) 进入链接
        NimBLEAttValue v = chr->getValue();
        size_t len = v.length();
        if (len == 0) return;
        char buf[61];
        if (len > 60) len = 60;                  // 截断到通知环单条上限
        memcpy(buf, v.data(), len);
        buf[len] = 0;
        os().notify(buf);
    }
};

void BleNotify::start(const char* deviceName) {
    NimBLEDevice::init(deviceName);
    NimBLEServer* server = NimBLEDevice::createServer();
    NimBLEService* svc = server->createService(SERVICE_UUID);
    NimBLECharacteristic* rx = svc->createCharacteristic(
        CHAR_RX_UUID, NIMBLE_PROPERTY::WRITE);
    rx->setCallbacks(new RxCallback());
    NimBLECharacteristic* tx = svc->createCharacteristic(
        CHAR_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
    // 注意: NimBLE 会为 NOTIFY 特征自动创建 0x2902 CCCD，
    // 手动 createDescriptor("2902") 会触发断言崩溃（实测）。
    svc->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->addServiceUUID(SERVICE_UUID);
    adv->start();
    Serial.println("[ble] NimBLE NUS service started (notify via RX char)");
}

} // namespace pola
