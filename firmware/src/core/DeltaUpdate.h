// ============================================================
// 文件: firmware/src/core/DeltaUpdate.h
// 用途: 块级增量 OTA 服务（减少全量刷写对闪存的损耗）。
// 协议 (TCP :3233, 文本头 + 定长哈希流):
//   PC → "POLA\n"
//   DEV → "POLA1 <part_off> <part_size> <block=4096>\n"
//   DEV → N × 32字符MD5(目标分区每4KB块的哈希, N = part_size/4096)
//   PC → "P <差异块总数>\n"           （进度条: 设备据此显示百分比）
//   PC → 每个有差异的块: "W <off> <len>\n" + len 字节数据
//   PC → "D <镜像字节数> <整镜像32字符MD5>\n"
//   DEV → 校验整镜像后回 "OK\n"→关闭连接→delay→切换分区重启;
//         失败回 "ERR\n" 不重启。WiFi 断线自动 rebind 服务器。
//   PC → "Q\n" 放弃
// 原理: 哈希相同的块 = 内容必然一致, 完全不擦写 → 只磨损变化的扇区。
// 运行于核0独立任务; esp_partition_write 由 IDF 闪存驱动保证双核
// 缓存安全(自动挂起另一核缓存), 渲染不受影响。
// ============================================================
#pragma once
#include <Arduino.h>

namespace pola {

// 增量更新进度（核0写入, 核1只读; volatile 保证跨核可见性）
extern volatile bool  deltaActive;
extern volatile uint8_t deltaProgress;   // 0-100（传输&写入）; 100=校验中; 255=空闲

// HTTP 固件检查结果（核1写入, 核1只读; 供 UI 展示）
// 0=空闲, 1=检查中, 2=已是最新, 3=发现新版本(下载中),
// 4=未配置服务器, 5=WiFi未连接, 6=无法连接服务器, 7=响应异常,
// 8=下载失败, 9=服务器未运行,
// 10=更新日志已展示(等待用户确认), 11=用户确认(下载中)
extern volatile uint8_t fwCheckResult;

// OTA 更新日志: 服务器下发后暂存, UI 展示给用户确认
extern char g_otaChangelog[512];

// 用户确认更新: 下载固件并安装 (应在异步任务中调用)
void confirmFirmwareUpdate();

// 用户取消更新: 重置 fwCheckResult 为 0
inline void cancelFirmwareUpdate() { fwCheckResult = 0; }

// 启动增量更新服务任务 (核0, 内部自动等待 WiFi 就绪后绑定端口)
void startDeltaUpdate();

// 启动 UDP 发现监听: 接收管理器广播的更新服务器 IP (端口 3234)
void startDiscoveryListener();

// HTTP 固件检查 & 升级: 向固件服务器请求 /version 比对，
// 如有新版本则下载 /firmware 写入 OTA 分区并重启。
// 返回: true=新版本已开始应用(即将重启), false=已是最新或无网络/服务器。
// serverIp 为空字符串则使用 NVS 配置的 upd_srv。
// 注: 此为阻塞函数，手动触发请用 startFirmwareCheck()（异步版本）。
bool checkFirmwareUpdate(const char* serverIp = "");

// 异步启动固件检查（FreeRTOS 任务），UI 可观察 fwCheckResult。
void startFirmwareCheck();

// 定期自动检查: 由内核 tick 调用，满足间隔时检查一次。
// intervalMs=0 使用 NVS 配置的 upd_auto_ms(默认10分钟)。
void pumpFwCheck(uint32_t intervalMs = 0);

} // namespace pola