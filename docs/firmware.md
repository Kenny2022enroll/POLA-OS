# POLA-OS 固件

面向 mPython 掌控板 2.0.3（ESP32-WROOM-32 + SH1106 128×64 OLED + 六触摸金手指）的 C++ 固件：PlatformIO + Arduino + U8g2，双核调度，目标 30FPS。

## 构建

```bash
pio run                 # 编译
pio run -t upload       # 烧录（串口自动识别）
pio device monitor      # 串口 115200
```

首次编译会自动下载 ESP32 工具链与 U8g2 库。

## 架构

```
src/
├── main.cpp                 入口: 安全模式检测 + 内核启动
├── core/
│   ├── PolaOS.h/.cpp        内核: 30FPS/8FPS 双速调度、事件分发、
│   │                        120ms 滑动转场、睡眠状态机、双核装配
│   ├── PolaPage.h           页面基类: onEnter/update/render/onKeyPressed
│   ├── Navigation.h         页面栈 + 转场状态机（上限 8 层）
│   ├── Events.h             事件码 + FreeRTOS 静态队列（跨核）
│   ├── AppRegistry.h/.cpp   应用表（flash 常量 + 静态单例工厂）
│   ├── Crypto.h             SHA-256 / HMAC / ECDSA P-256 验签
│   ├── OtaHealth.h          OTA 启动健康检查与自动回滚
│   └── DeltaUpdate.h/.cpp   块级增量 OTA
├── hal/
│   ├── Display.h            U8g2 适配: 左上角原点文字、转场偏移、亮度/反色
│   ├── Input.h/.cpp         手势状态机(核0, 4ms): 和弦/滑动/长按/A+B/O+N
│   ├── Mic.h                板载模拟麦(GPIO36) I2S-ADC 录音 → LittleFS WAV
│   ├── Battery.h            电压探测 + 放电曲线
│   ├── AmbientLight.h       环境光 EMA + 滞回自动亮度
│   ├── MSA300.h / QMI8658.h / MMC5983.h / MMC5603.h   加速度计/地磁传感器
│   └── BleNotify.h/.cpp     NimBLE 外设通知（Nordic UART）
├── services/
│   ├── Context.h            系统上下文 + session(MRU/计时器恢复)
│   ├── Config.h/.cpp        NVS 持久化
│   ├── Clock.h              分钟缓存 + 软件时区
│   ├── Power.h              ACTIVE/SLEEP 状态机
│   ├── License.h            设备授权码
│   ├── AppSync.h            应用包同步
│   ├── DeXServer.h/.cpp     浏览器多窗口桌面（WebSocket）
│   ├── AiCloud.h            语音助手局域网链路
│   ├── StreetApi.h          家行街客户端 HTTP/JSON
│   └── Notifications.h      通知环形缓冲
└── ui/
    ├── Theme.h / Icons.h / IconsData.h
    ├── StatusBar.h          顶部系统条: 时钟/触摸指示/电量
    ├── CoverFlow.h          Cover Flow 轮播（1024 定点 + 透视侧视）
    ├── AppGrid.h            2×4 平铺网格（P+Y 按住）
    ├── WheelInput.h         字符轮盘
    ├── PinyinInput.h        T9 六键拼音输入法
    ├── Dialog.h             对话框
    ├── Shade.h / Trans3D.h  统一光照层与 3D 变换原语
    └── pages/               各应用页面（静态单例）
```

## 双核分工

| 核 | 任务 | 周期 | 职责 |
|---|---|---|---|
| 0 | `pola_input` | 4ms | touchRead×6 + 按键 + 手势 FSM → 事件队列 |
| 0 | `pola_sens` | 250ms | 电池 ADC + 环境光（内部再限频） |
| 1 | `loopTask` | 30FPS/8FPS | 页面逻辑 + U8g2 渲染 + I2C |

跨核通信只有两个通道：FreeRTOS 静态事件队列（零拷贝）与 `volatile` 单字快照（触摸位图/活动标志/亮度管道）。无锁、无堆、无 `delay()`。

## 帧同步机制

`PolaOS::tick()` 在事件队列上**带超时阻塞**：有输入立即醒，无输入精确睡到下一帧截止点（`xQueueReceive` 内部让出 CPU）。帧率由 `busyUntil_` 在 30FPS（活动）与 8FPS（空闲 500ms 无事件）间切换；转场期间自动提升到 60FPS。

## 约束

1. **无 delay()**：除网络收包等待用 `vTaskDelay` 外，全项目不使用 `delay()`。
2. **无全局裸变量**：状态封装在类中，`PolaOS` 单例 + 各服务。
3. **无热路径堆分配**：页面静态单例；对话框/轮盘用 placement-new 复用静态槽位；图标为编译期常量。
4. **U8g2 原生 API + wqy12**：`drawUTF8/drawBox/drawXBM/drawHLine` 等；全局字体为文泉驿子集（见 `src/ui/FontPola.h`）。

## 新增一个应用

1. `src/ui/pages/XxxPage.h`：继承 `PolaPage`，私有构造 + `instance()`；
2. `src/core/AppRegistry.cpp` 的 `g_appTable` 加一行 `{name, nameZh, ver, icon, factory}`；
3. 如新增图标，在 `src/ui/IconsData.h` 添加位图与列掩码，并在 `src/ui/Icons.h` 登记。

## 电脑端 OTA

```bash
python3 tools/ota.py                        # 更新最新构建固件 (mDNS 自动找板)
python3 tools/ota.py --ip 192.168.3.226     # 指定板 IP
python3 tools/ota.py --file fw.bin          # 指定固件文件
python3 tools/ota.py --spiffs --file fs.bin # 更新 FS 分区
python3 tools/ota.py --full                 # 跳过增量直接全量
```

默认走**块级增量**（只写差异块），失败自动回退全量 espota。

- 原理：设备上报运行分区每 4KB 块的 MD5 → 电脑只下发有差异的块 → 设备仅擦写这些 64KB 扇区 → 整镜像 MD5 校验通过才切换启动分区，校验失败保持旧固件不动；
- 典型小改动只写 5~30 个块（<5% 的分区），擦写损耗等比下降；
- 哈希校验用内置 MiniMD5，正确性经宿主机对照 hashlib 验证。

## 安全与授权

| 能力 | 实现 |
| --- | --- |
| 设备授权 | `services/License.h` — eFuse 设备号 + 23 字符离线授权码（HMAC-SHA256），设置→高级→授权 激活 |
| 签名信任链 | `core/Crypto.h` — ECDSA P-256：增量 OTA `S` 行 / HTTP `/firmware.sig` / 应用包 `SIG` 行，三通道验签 |
| OTA 自动回滚 | `core/OtaHealth.h` — 挂起槽 3 次启动未见 60s 健康确认自动切回 |
| DeX 配对审批 | WS 升级前设备端物理确认（`DeXPairPage`，T+H/P+Y，60s 超时） |
| 考试/锁定 | DeX `EXAM ON/OFF/PIN` 指令，返回锁死 + 控制中心 PIN 退出 |
| 遥测心跳 | `services/Heartbeat.h` — 默认关，匿名哈希 ID，6h 一跳 |

工具链：`tools/polasign.py`（密钥/签名）、`tools/license_gen.py`（授权码）、`tools/ota.py --sign`、`tools/app_pack.py --sign`。密钥更换见 `tools/keys/README.md`。

## 存储优化

当前构建约 1.55MB（app 槽 1.835MB 的 86.3%，含 WiFi/BLE/OTA/全部应用）。优化项：

| 优化 | 节省 | 说明 |
| --- | --- | --- |
| `-fno-exceptions` | ~17KB | 全项目无 try/catch；异常路径桩化为 abort() |
| wqy12 字库子集化 | ~80KB | `tools/pola.map` = UI 文案用字 + ASCII。重生成方法见 `src/ui/FontPola.h`；新增文案缺字会显示空白，需先补 map |
| printf/scanf 迷你实现 | ~56KB | `src/core/MiniFmt.cpp`；宿主测试 `tests/test_minifmt.cpp` |
| sscanf/atof 定点替换 | ~21KB | `src/core/MiniParse.h`；宿主测试 `tests/test_parse.cpp` |
| newlib tzset/lcltime 链 | ~11KB | `src/core/MiniTime.cpp` 迷你 localtime_r |
| NimBLE vendor + 裁剪 | ~14KB | `lib/NimBLE-Arduino`（见 VENDORED.md） |
| libstdc++ 异常链桩化 | ~11KB | `src/core/FlashStubs.cpp` |

## 浏览器与 3D

- **浏览器**（`BrowserPage`）：HTTP/HTTPS 文本网页阅读器，实体解码、块级标签转换行、宽度折行；DDG Lite 搜索；增量收包可中止。HTTPS 使用 `setInsecure()`（无 CA 存储）；GBK 页面会显示乱码。
- **3D**：`MazePage`（raycasting 定点 DDA）、`TunnelPage`（伪 3D 弯道）、`AstroPage`（透视投影射击）、`Wire3D.h` 共享定点线框。
- **转场与光照**：翻牌转场、景深升起、CoverFlow 侧位倒影；`core/Shade.h` 单光源 lambert + 有序抖动半调；转场窗口 60FPS 与亚像素采样。
- **输入法**：全屏 T9 六键拼音（P/Y/T/H 字母组、A 第五组、B 退格、T+H 上屏、O/N 移候选），1500 高频字候选，`tools/gen_pinyin.py` 可重生成。
