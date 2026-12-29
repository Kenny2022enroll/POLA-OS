# Vendored NimBLE-Arduino 1.4.3（存储裁剪版）

来源: https://github.com/h2zero/NimBLE-Arduino/tree/1.4.3
（原 `lib_deps = h2zero/NimBLE-Arduino@^1.4.3`，为应用固件存储优化
改为 vendored 维护。恢复官方版: 删除本目录并恢复 lib_deps 条目，
但以下裁剪会随之失效，固件将增大 ~15KB。）

## 与上游的差异（全部不影响本机 BLE 功能：NUS 通知外围设备）

1. **移除中央/观察者角色源码**（本机只作外围广播，无扫描/主动连接）:
   删除 NimBLEClient / NimBLEScan / NimBLERemote* / NimBLEAdvertisedDevice
   的 .h/.cpp；NimBLEDevice 中移除 createClient/getScan/deleteClient/
   getClient* / getClientList(Size) 及 m_pScan/m_cList 成员与相关代码块。
2. **`NimBLEDevice::init(const char*)`** —— 原签名 `const std::string&`
   会把 newlib std::string 支撑链拉进链接。
3. **NimBLEUUID 增加 `NimBLEUUID(const char*)`** —— 避免 char* →
   std::string → UUID 隐式转换（原路径引用 string 分配符号）。
4. **`NimBLECharacteristic::notify()` 改调 `ble_gatts_notify_custom`**
   （原调用的 `ble_gattc_notify_custom` 是已废弃转发壳，且会拉入
   GATT client 代码）。
5. **删除未被调用的 std::string 包装**: Address/UUID/Descriptor/
   Characteristic/Service/Device 的 toString / operator std::string /
   setValue(std::string) / setDeviceName(string) / fromString 等
   （保留 NimBLEUUID(const std::string&) 构造与 AdvertisementData
   的 getPayload 链，因内部仍在使用）。
6. **`NimBLEService::dump()` 置空** —— 仅调试日志（日志宏已被
   CORE_DEBUG_LEVEL=0 关闭）。
7. Server.cpp 中两处重复服务 UUID 警告日志的 uuid 字符串省略
   （日志参数桩化为 ""）。

平台角色开关（platformio.ini）:
`-DCONFIG_BT_NIMBLE_ROLE_CENTRAL_DISABLED` / `-DCONFIG_BT_NIMBLE_ROLE_OBSERVER_DISABLED`
