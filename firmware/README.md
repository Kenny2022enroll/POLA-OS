# Pola OS C++ (PlatformIO + Arduino + U8g2)

MicroPython 版 [Pola-OS](../README.md) 的完整 C++ 重写，目标：掌控板 2.0.3
（ESP32-WROOM-32 + SH1106 128x64 OLED + 六触摸金手指），榨干双核实现丝滑 30FPS。

## 构建

```bash
cd firmware
pio run                 # 编译
pio run -t upload       # 烧录（串口自动识别）
pio device monitor      # 串口 115200
```

首次编译会自动下载 ESP32 工具链与 U8g2 库。

## 版本体系(社区版 / Pro)

本仓库是 **社区版(Community Edition, MIT, 完全开源)**;Pro 版为独立的
**闭源零售发行版**(预刷掌控板销售), 在私有仓库 `POLA-OS-PRO` 构建。
两版同一源代码基线、同一主版本号(`0.8.0`), 仅版次与构建标识不同:

| | 社区版(本仓库) | Pro(私有仓库) |
| --- | --- | --- |
| 版次标识 | `EDITION="Community"`, `BUILD="cpp-community"` | `EDITION="Pro"`, `BUILD="cpp-pro"` |
| 构建环境 | `pio run -e mpython`(默认) | `-DPOLA_EDITION_PRO=1 -DPOLA_PRELICENSED=1` |
| 发布包 | `dist/pola-os-<版本>-community.zip`(`tools/package_community.sh`) | `pola-os-<版本>-pro-<日期>.zip`(私有打包脚本) |
| 授权 | 无 Pro 功能可激活 | 出厂预授权, 开箱即 Pro |

版次开关的单一事实来源是 `include/edition.h`;Pro 专属功能按
"开源接口 + 闭源实现"组织(见 `src/core/ExamCtrl.h` 注释范式),
公开仓库不含任何 Pro 实现。完整架构、同步机制与防泄漏校验见
[docs/版本体系.md](../docs/版本体系.md)。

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
│   └── AppRegistry.h/.cpp   应用表（flash 常量 + 静态单例工厂）
├── hal/
│   ├── Display.h            U8g2 适配: 左上角原点文字、转场偏移、亮度/反色
│   ├── Input.h/.cpp         手势状态机(核0, 4ms): 和弦/滑动/长按/A+B/O+N
│   ├── Mic.h                板载模拟麦(GPIO36) I2S-ADC 录音 → LittleFS WAV
│   ├── Battery.h            电压探测(诚实协议)+ 放电曲线
│   └── AmbientLight.h       环境光 EMA + 滞回自动亮度
├── services/
│   ├── Context.h            系统上下文 + session(MRU/计时器恢复)
│   ├── Config.h/.cpp        NVS 持久化（替代 config.json）
│   ├── Clock.h              分钟缓存 + 软件时区
│   ├── Power.h              ACTIVE/SLEEP 状态机
│   ├── AiCloud.h            语音助手局域网链路: ASR 上传 + chat 意图(本地服务器)
│   └── Notifications.h      通知环形缓冲(8×32B)
└── ui/
    ├── Theme.h / Icons.h / IconsData.h(生成) 
    ├── StatusBar.h          顶部系统条: 时钟/触摸指示/电量
    ├── CoverFlow.h          Cover Flow 轮播（1024 定点 + 透视侧视）
    ├── AppGrid.h            2×4 平铺网格（P+Y 按住）
    ├── WheelInput.h         字符轮盘（Network/Notes 共用）
    ├── Dialog.h             对话框
    └── pages/               15 个页面（静态单例）:
        HomePage / OnboardingPage / ControlCenterPage /
        Timer / Stopwatch / Calculator / Notepad / Game /
        Weather / FileManager / Network / Tasks / Settings / About /
        Assistant（语音助手: O+N 长按全局唤起）
```

## 双核分工

| 核 | 任务 | 周期 | 职责 |
|---|---|---|---|
| 0 | `pola_input` | 4ms | touchRead×6 + 按键 + 手势 FSM → 事件队列 |
| 0 | `pola_sens` | 250ms | 电池 ADC + 环境光（内部再限频） |
| 1 | `loopTask` | 30FPS/8FPS | 页面逻辑 + U8g2 渲染 + I2C |

跨核通信只有两个通道：FreeRTOS 静态事件队列（零拷贝）与 `volatile`
单字快照（触摸位图/活动标志/亮度管道）。无锁、无堆、无 `delay()`。

## 帧同步机制（不使用 delay）

`PolaOS::tick()` 在事件队列上**带超时阻塞**：有输入立即醒，无输入精确睡到
下一帧截止点（`xQueueReceive` 内部让出 CPU）。帧率由 `busyUntil_` 在
30FPS（活动）与 8FPS（空闲 500ms 无事件）间切换。

## 四条硬约束的落实

1. **无 delay()**：全项目 grep 可验证（唯一网络收包等待用 `vTaskDelay`）。
2. **无全局裸变量**：一切状态在类中，`PolaOS` 单例 + 各服务封装。
3. **无热路径堆分配**：页面全部静态单例；对话框/轮盘用 placement-new
   复用静态槽位；图标为编译期常量（`tools/gen_icons.py` 生成）。
   `String` 仅出现在用户触发的低频文件/配置路径（可后续替换）。
4. **U8g2 原生 API + wqy12**：`drawUTF8/drawBox/drawXBM/drawHLine` 等；
   全局唯一字体 `u8g2_font_wqy12_t_gb2312`，中文用 UTF-8 直出。

## 与 MicroPython 版的行为差异（有意为之）

| 项 | Python 版 | C++ 版 | 原因 |
|---|---|---|---|
| 配置存储 | data/config.json | NVS(Preferences) | 原子写/磨损均衡，免掉电损坏 |
| 通知持久化 | JSON 文件 | RAM 环（重启清空） | 免 NVS 磨损；通知是会话级信息 |
| 应用加载 | 运行时 import + 卸载 | 编译期静态单例 | C++ 无解释器；flash 直接常驻 |
| 插件目录 | plugins/ 动态装载 | 注册表数组 | 同上；新增应用 = 表加一行 |
| I2C 时钟 | 1.25MHz 超频 | 1MHz（config.h 可调） | U8g2 上限内保守值，实测稳定 |
| 帧率 | 25/10 FPS | **30**/8 FPS | 双核渲染预算充足 |

## 新增一个应用（3 步）

1. `src/ui/pages/XxxPage.h`：继承 `PolaPage`，私有构造 + `instance()`；
2. `AppRegistry.cpp` 的 `g_appTable` 加一行 `{name, ver, icon, factory}`；
3. 需要图标时在 `tools/gen_icons.py` 加绘制函数并重新生成 `IconsData.h`。

## 电脑端 OTA（命令行）

```bash
python3 tools/ota.py                        # 更新最新构建固件 (mDNS 自动找板)
python3 tools/ota.py --ip 192.168.3.226     # 指定板 IP
python3 tools/ota.py --file fw.bin          # 指定固件文件
python3 tools/ota.py --spiffs --file fs.bin # 更新 FS 分区
python3 tools/ota.py --full                 # 跳过增量直接全量
```

GUI 已取消。默认走**块级增量**（只写差异块，典型省 90%+ 擦写），失败自动回退全量 espota。

| 功能 | 前提 |
|---|---|
| 设备发现 | 板子与电脑同一 WiFi（mDNS 解析 `pola-os.local`，也可手动填 IP） |
| OTA 系统更新 | WiFi 已连 → 上传 `firmware/.pio/build/mpython/firmware.bin`（ArduinoOTA, 密码 `pola`） |
| OTA 应用/资源上传 | 选本地目录 → 自动打包 LittleFS 镜像（对应 424KB FS 分区）→ OTA 写入 FS 分区，板子重启即生效 |
| USB 全量刷机 | 数据线；使用最新构建的 bootloader/partitions/firmware 三件套，也可指定外部 .bin |
| 串口监视 | 提示使用 `pio device monitor`（避免与刷机争抢串口） |

## Flash 存储优化（70.6% → 58.7%，不改功能）

固件 1,296KB → 1,077KB（app 槽 1.835MB 的 70.6% → 58.7%）。全部改动以
"零功能变化"为前提；唯一被保留未裁的是 mDNS（tools/ota.py 靠
`pola-os.local` 发现设备，属文档化功能）。

| 优化 | 节省 | 说明 |
|---|---|---|
| `-fno-exceptions` | ~17KB | 全项目无 try/catch；OOM 等异常路径桩化为 abort() |
| wqy12 字库子集化 | ~80KB | `tools/pola.map` = 全部 UI 文案用字+ASCII（1118 字形, 28.7KB；原 gb2312a 109KB）。bdfconv 重生成方法见 `src/ui/FontPola.h`；新增文案缺字会显示空白，需先补 map |
| printf/scanf 家族迷你实现 | ~56KB | `src/core/MiniFmt.cpp` 覆盖全项目格式串（含 %f/%g，经 `_dtoa_r` 与 newlib 逐字节一致）；宿主机对照测试 `tools/test_minifmt.cpp`（3000+ 随机用例 ALL PASS） |
| sscanf/atof 定点替换 | ~21KB | `src/core/MiniParse.h`（5 处 sscanf + 计算器 atof，含与 libc 行为对齐的失败语义；`tools/test_parse.cpp` 对照 strtod PASS） |
| newlib tzset/lcltime 链 | ~11KB | `src/core/MiniTime.cpp` 迷你 localtime_r（本机 TZ 固定 "UTC0DST0"）+ tzset 空桩 |
| NimBLE vendor + 裁剪 | ~14KB | `lib/NimBLE-Arduino`（见 VENDORED.md）：移除中央角色 client/scan/remote、std::string API 面、init(const char*)；`-DCONFIG_BT_NIMBLE_ROLE_CENTRAL/OBSERVER_DISABLED` |
| libstdc++ 异常链桩化 | ~11KB | `src/core/FlashStubs.cpp`：`__throw_*` 全集、operator new（OOM→abort）、personality 桩；string-inst/eh_* 不再进链接 |
| ArduinoOTA 关 mDNS | (0) | 曾可省 26KB，但破坏 ota.py 的 pola-os.local 发现，已回退保留 |

**为什么到不了 50%**：预编译无线栈不可裁 —— WiFi（net80211+pp+phy+wpa）
256KB + 蓝牙控制器 112KB + lwIP 105KB + mbedcrypto 42KB = 515KB（占槽
28%），再加 IDF 核心（FreeRTOS/NVS/LittleFS/driver 等）~210KB（11.5%），
固定地板已达 39.5%；余下为 NimBLE 主机栈、U8g2、字库与应用代码。要低于
50% 只能砍掉 WiFi 或 BLE 功能本身。


## 增量 OTA（默认启用，减少闪存损耗）

OTA 系统更新自动走两阶段：先尝试**块级增量**（TCP :3233），失败自动回退全量 espota（:3232）。

- 原理：设备上报运行分区每 4KB 块的 MD5 → 电脑只下发有差异的块 → 设备仅擦写这些 64KB 扇区 → 整镜像 MD5 校验通过才切换启动分区，校验失败保持旧固件不动；
- 典型小改动只写 5~30 个块（<5% 的分区），擦写损耗等比下降；
- 哈希校验用内置 MiniMD5（预编译 mbedtls 已裁掉 MD5），正确性经宿主机对照 hashlib 验证。

## 商业化能力(0.5.0)

对应 docs/commercial-roadmap.md 的 8 个模式,固件侧已全部落地:

| 模式 | 实现 |
| --- | --- |
| 设备授权 | `services/License.h` — eFuse 设备号 + 23 字符离线授权码(HMAC-SHA256),设置→高级→授权 激活 |
| 签名信任链 | `core/Crypto.h` — ECDSA P-256(mbedtls):增量 OTA `S` 行 / HTTP `/firmware.sig` / 应用包 `SIG` 行,三通道验签 |
| OTA 自动回滚 | `core/OtaHealth.h` — 挂起槽 3 次启动未见 60s 健康确认自动切回 |
| DeX 配对审批 | WS 升级前设备端物理确认(`DeXPairPage`,T+H/P+Y,60s 超时) |
| 考试/锁定模式 | DeX `EXAM ON/OFF/PIN` 指令(需授权 FEAT_MDM),返回锁死 + 控制中心 PIN 退出 |
| 遥测心跳 | `services/Heartbeat.h` — 默认关,匿名哈希 ID,6h 一跳 |
| 传感器内容 | `StepPage` 计步(峰值检测)+ Game 体感挡板(MSA300) |
| 多语言/深睡 | `core/Lang.h` 双语 + 触摸唤醒真深睡(既有能力) |

工具链:`tools/polasign.py`(密钥/签名)、`tools/license_gen.py`(授权码)、
`tools/ota.py --sign`、`tools/app_pack.py --sign`。密钥更换见 `tools/keys/README.md`。

## 0.6.0 新增应用与系统功能

| 项 | 实现 |
| --- | --- |
| 股市 | `StockPage` — 腾讯行情纯 HTTP,定点解析,增量式非阻塞请求 |
| 日历 | `CalendarPage` — 月视图,Sakamoto 星期,5x7 网格 + wqy12 页头 |
| 待办 | `TodoPage` — `/todo.txt`([ ]/[x] 行格式),勾选/添加/删除 |
| 电子书 | `BookPage` — `/books/*.txt` UTF-8 流式分页,NVS 断点续读 |
| 词典 | `DictPage` — `/apps/Dict/words.txt` 词库包 + 内置回退词表 |
| 3D 迷宫 | `MazePage` — raycasting:64 光线 DDA、定点三角表、3 关计时 |
| 截屏 | 控制中心→截屏:当前帧 → `/s/*.bmp`(1-bit BMP 自绘头) |
| 屏幕共享 | DeX WebSocket 伪槽 0xFE → 浏览器"板载屏幕"镜像窗口 |

字库子集 1024 → 1165 字形(tools/pola.map;注意 bdfconv 遇到
无法解析的行会静默提前终止,改动 map 后核对生成头部的 Glyphs 数)。

## 0.7.0 新增:浏览器与 3D 扩展

| 项 | 实现 |
| --- | --- |
| 浏览器 | `BrowserPage` — HTTP/HTTPS 文本网页阅读器:实体解码、块级标签转换行、宽度折行;DDG Lite 搜索;增量收包可中止 |
| 3D 隧道 | `TunnelPage` — 伪 3D 弯道线框跑酷,定点正弦弯道 |
| 星际 | `AstroPage` — 真 3D 透视投影射击(偏移=x·256/z),激光命中判定 |
| 3D 效果 | `ui/Wire3D.h` 共享定点线框:开机旋转立方(触摸唤醒跳过)+ 屏保缓转立方 |

注意:HTTPS 使用 `setInsecure()`(设备无 CA 存储),仅建议用于阅读类站点;
浏览器/词典等网络应用依赖 UTF-8 站点,GBK 页面会显示乱码。

### 3D 动效与光照(0.7.0, 融入系统而非额外图形)

- **翻牌转场**(页面导航):绕垂直中轴的轻透视旋转(梯形 taper=10);
  明暗不由全局变暗, 而由光照层按卡面法线逐列计算 —— 受光侧保持实心,
  背光侧先隐入抖动。
- **景深升起**(浮层):0.84 倍沿底边轻缩放推近/缩回, 下方页面静止;
  浮层未贴合时在其左右边缘投 1px 抖动接触影(贴合即无影)。
- **CoverFlow**:侧位图标梯形透视 + 向灭点轻抬升 + 侧位倒影;
  第二排远景图标 50% 抖动(光照距离衰减)。
- **系统级光照 `core/Shade.h`**:单光源 + 法线 lambert + 有序抖动半调,
  全系统唯一明暗语言(转场/浮层影/图标衰减/Maze 墙面共用);
  换灯位 = 改 LIGHT_X/LIGHT_Z 两个常量。
- 几何原语在 `core/Trans3D.h`(纯位运算, 宿主单测 test_trans3d.cpp 16 项)。
  动效调性: 3D 是"可感知的深度", 幅度全部收敛(taper≤10、缩放≥0.84)。
- **超帧率**:转场 220ms 窗口内调度器自动 60FPS(`FPS_TRANS`)。
- **超分辨率**:转场采样保留 10 位小数, 2-tap 覆盖率 + Bayer 阈值重建
  亚像素边缘, 光照亮度因子与覆盖率同阈值折算(单管线)。
- **UX 微交互**:桌面端点弹性回弹(180ms 半正弦);Toast 滑入 +
  半调淡出;手动亮度 300ms 爬坡;唤醒渐亮 250ms;DeX 配对 60s
  倒计时条;统一 spinner;选中框 1px 削角 + 呼吸脉冲;
  Todo 列表边缘渐隐。
- **APP 库**:2×4 网格为默认界面(PY_HOLD 进入);轻点=移回桌面,
  长按=启动,滑动=翻格;空库长按调归档阈值。
- **输入能量驱动动画**:滑动能量(速度×触摸深度)→ 轮播/转场加速;
  A/B 按住把浮层"按"在半程, 松手按时长加速归位。
- **人性化**:计时器到点唤醒屏幕;深睡挂 RTC 闹钟到点也"响"
  (中途唤醒断点续跑);未校时显示 `--:--`;夜间主题自动档
  (22:00–7:00);WiFi 断连/重连提醒;低电量一次性提醒。
- **系统输入法**:全屏 T9 六键拼音(P/Y/T/H=字母组、A=第五组、
  B=退格、T+H 上屏、屏幕下沿键位图例),1500 高频字候选,
  jieba 词频+pypinyin 生成(`tools/gen_pinyin.py` 可重生成);
  便签正文/待办已接入。
