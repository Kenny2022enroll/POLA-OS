# POLA-OS

运行在 **mPython 掌控板 2.0.3** 上的掌上桌面系统：双核 C++ 固件驱动 128×64 OLED 屏与六点触摸，提供桌面、应用、设置、OTA 升级与局域网服务。

[![CI](https://github.com/Kenny2022enroll/POLA-OS/actions/workflows/ci.yml/badge.svg)](https://github.com/Kenny2022enroll/POLA-OS/actions/workflows/ci.yml)
![Version](https://img.shields.io/badge/version-0.8.0-blue)
![Platform](https://img.shields.io/badge/platform-ESP32%20(mPython%20掌控板)-blue)
![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)

---

## 简介

POLA-OS 最初是一个 MicroPython 桌面原型，现已发展为以 `firmware/` 为主线的 C++ 固件：核 0 负责 4ms 触摸采样与传感器，核 1 负责 30FPS 界面渲染，支持块级增量 OTA、应用包同步、BLE 通知、局域网 AI 语音助手与浏览器多窗口桌面。

根目录仍保留一份 MicroPython 参考实现（`apps/`、`core/`、`ui/` 等），用于行为对照与教学。

## 功能

- **桌面与交互**：Cover Flow 轮播、2×4 网格快选、翻牌转场、A+B 通知与控制中心、六指安全模式、首次开机引导
- **效率**：文件管理、便签（T9 拼音输入）、待办、日历、电子书、词典、计算器、计时器、专注钟、秒表、换算、计数器、骰子
- **网络**：Wi-Fi 配置、NTP 校时、天气、股市、浏览器、局域网通讯（UDP 多房间）、BLE 通知（Nordic UART）、AppSync 应用包同步
- **语音助手**：板载麦克风录音 → 局域网电脑（faster-whisper + Ollama）→ 打开应用、发通知、调亮度，录音不出内网
- **DeX 浏览器桌面**：浏览器实时镜像、键盘事件回传、多窗口
- **游戏与 3D**：贪吃蛇、2048、3D 迷宫、3D 隧道、星际、体感挡板；带扬声器的扩展板自动出现音乐应用
- **系统与安全**：块级增量 OTA、ECDSA P-256 验签、启动失败自动回滚、离线授权码、截屏、通知历史
- **扩展**：应用为独立页面，可按手册接入新应用

## 技术概况

| 项目 | 说明 |
| --- | --- |
| 代码规模 | C++ 固件 28,000+ 行、29 个应用、45 个页面；MicroPython 参考实现 6,000+ 行 |
| 调度 | 双核 FreeRTOS：核 0 输入 + 传感器，核 1 渲染；30FPS 常驻，转场 60FPS；零 `delay()` |
| 内存 | 页面静态单例、图标编译期常量、热路径无堆分配 |
| 安全 | ECDSA P-256 验签（OTA / 应用包 / HTTP）、HMAC-SHA256 离线授权码、OTA 3 次启动失败回滚、六指安全模式 |
| 存储 | 双 OTA 槽 1.835MB × 2 + LittleFS 424KB，配置存 NVS |
| 测试 | 220+ Python 宿主断言 + 5 套 C++ 单测 + ESP32 固件编译，全部由 CI 执行 |

## 硬件

- **必需**：mPython 掌控板 2.0.3（ESP32-WROOM-32 + SH1106 128×64 OLED + `P Y T H O N` 六触摸 + A/B 键）
- **可选**：带扬声器的扩展板、传感器扩展板
- 其他 ESP32 开发板需自行适配 `firmware/src/hal/` 与引脚配置

## 刷机

**源码编译并烧录**

```bash
git clone https://github.com/Kenny2022enroll/POLA-OS.git
cd POLA-OS/firmware && pio run && cd ..
pip install esptool
python3 tools/flash.py
```

**Release 刷机包**（每个 `v*` tag 由 CI 自动产出）

```bash
# 从 Releases 下载 pola-os-<版本>.zip 并解压后：
python3 tools/flash.py --dir pola-os-0.8.0
```

详细步骤见 [刷机指南](docs/flash-guide.md)。

**手势速查**

| 操作 | 功能 |
| --- | --- |
| 相邻手指快速滑动 | 桌面切换应用 / 列表翻页 |
| `T+H` 单击 / 按住 | 确认 / 桌面打开应用 |
| `P+Y` 单击 / 按住 | 返回 / 进入 2×4 桌面网格 |
| `A+B` | 通知与控制中心 |
| `O+N` 按住 | 全局唤起语音助手（需局域网服务） |
| 六指按住 2 秒 | 安全模式（仅设置与关于） |

## 已知限制

- 仅适配掌控板 2.0.3；其他硬件需修改 HAL 与引脚配置
- 浏览器 HTTPS 使用 `setInsecure()`（无 CA 存储），仅适合阅读类站点；GBK 页面会乱码
- 字库为文泉驿子集，新增 UI 文案缺字需更新 `firmware/tools/pola.map` 并重新生成，见 [FontPola.h](firmware/src/ui/FontPola.h)

## 开发

```bash
# 固件编译
cd firmware && pio run

# 宿主测试（与 CI 一致）
python3 tests/smoke.py && python3 tests/test_filemanager.py
for t in minifmt parse trans3d strsafe pinyin; do
  g++ -std=c++17 -Ifirmware/src firmware/tools/test_$t.cpp -o /tmp/t_$t && /tmp/t_$t
done
```

| 文档 | 内容 |
| --- | --- |
| [firmware/README.md](firmware/README.md) | 固件架构与模块说明 |
| [docs/design-iteration.md](docs/design-iteration.md) | 设计迭代记录 |
| [third_party/POLA-OS应用开发手册.md](third_party/POLA-OS应用开发手册.md) | 应用与插件开发 |
| [docs/flash-guide.md](docs/flash-guide.md) | 烧录与故障排查 |
| [CHANGELOG.md](CHANGELOG.md) | 版本变更 |
| [CONTRIBUTING.md](CONTRIBUTING.md) | 贡献流程 |

提交前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md)，CI 会自动运行测试与固件编译。

## 许可与第三方组件

本项目代码采用 [MIT License](LICENSE)。随仓库分发的第三方组件保留各自声明：

| 组件 | 许可 | 位置 |
| --- | --- | --- |
| devlib | MIT © 2025 emofalling | `third_party/devlib/` |
| NimBLE-Arduino（已裁剪） | Apache-2.0 | `firmware/lib/NimBLE-Arduino/` |
| U8g2 | BSD-2-Clause | PlatformIO 依赖 |
| arduino-esp32 | LGPL-2.1 | PlatformIO 依赖 |
| mbedTLS | Apache-2.0 | 随框架引入 |
| 文泉驿点阵宋子集 | GPL-3.0-or-later WITH Font-exception-2.0 | `firmware/src/ui/FontPola.{h,cpp}` |
