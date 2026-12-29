# POLA-OS 刷机指南

把 POLA-OS 固件刷进掌控板(mPython,ESP32-WROOM-32 + SH1106 OLED)。全程约 3 分钟,无需焊接。

## 0. 准备

- 掌控板一块 + 数据线(Micro USB,必须是**数据线**,纯充电线不识别)
- 电脑(macOS / Windows / Linux 均可)
- USB 串口驱动:多数系统免驱;若找不到串口,安装 [CH340](https://www.wch.cn/downloads/CH341SER_ZIP.html) 或 CP210x 驱动

## 1. 获取固件

两种方式任选:

- **下载 Release 包**(推荐):到 [Releases 页面](https://github.com/Kenny2022enroll/POLA-OS/releases) 下载 `pola-os-vX.Y.Z.zip` 并解压,内含 `bootloader.bin`、`partitions.bin`、`firmware.bin`。
- **自己编译**(开发者):

  ```bash
  git clone https://github.com/Kenny2022enroll/POLA-OS.git
  cd POLA-OS && pio run
  # 产物在 .pio/build/mpython/
  ```

  (部分 PlatformIO 版本的构建目录不含 `bootloader.bin`,`flash.py` 会自动回退到框架内置的预编译 bootloader,无需手动处理。)

## 2. 安装烧录工具

```bash
pip install esptool
```

## 3. 一键烧录

```bash
python3 tools/flash.py                       # 自动探测串口,烧录构建目录
python3 tools/flash.py --dir ~/Downloads/pola-os-0.8.0   # 烧录 Release 解压包
```

脚本会按分区表把 bootloader(0x1000)、分区表(0x8000)、固件(0x10000)依次写入。烧完设备自动重启,进入首次开机引导。

**完全擦除 / 恢复出厂**:

```bash
python3 tools/flash.py --erase
```

## 3'. 手动命令(等价,不想用脚本时)

```bash
python -m esptool --chip esp32 --port <你的串口> --baud 921600 \
  write_flash -z --flash_mode dio --flash_freq 40m --flash_size detect \
  0x1000 bootloader.bin 0x8000 partitions.bin 0x10000 firmware.bin
```

串口名:macOS 形如 `/dev/cu.usbserial-021A7367`;Linux 形如 `/dev/ttyUSB0`;Windows 形如 `COM3`。

## 4. 烧录失败排查

| 现象 | 处理 |
| --- | --- |
| 找不到串口 | 换数据线;装 CH340/CP210x 驱动;macOS 检查「系统设置→隐私与安全性」是否拦截 |
| `Failed to connect` | 按住板上 **B 键**(GPIO0)再插 USB,强制进入下载模式后重试 |
| 烧到一半断开 | 换短一点的 USB 线,或降到 `--baud 460800` |
| 刷完后白屏/花屏 | 确认刷的是掌控板专用包;重新 `--erase` 后再刷 |

## 5. 首次开机

1. 出现分页引导页,`O`/`N` 翻页,`T+H` 完成(`P+Y` 跳过)
2. 进 `Network` 应用配置 WiFi(轮盘输入 SSID/密码),连上后 `Sync time` 校时
3. 任何时刻出问题:开机瞬间按住全部六个金手指 2 秒进入**安全模式**;或用 `--erase` 重刷

## 6. 升级已有设备(不重刷)

已装 POLA-OS 的设备连上 WiFi 后,可用增量 OTA 只传输差异块:

```bash
python3 tools/ota.py --ip <设备IP> --file firmware.bin
```

详见 `tools/ota.py` 头部注释。
