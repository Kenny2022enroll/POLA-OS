// ============================================================
// 文件: firmware/include/edition.h
// 用途: 版次(edition)体系的**单一事实来源** —— 社区版 / Pro 双版次。
//
// 体系(详见 docs/版本体系.md):
//   社区版(Community): 完全开源, MIT 许可, 由公开仓库默认构建。
//     本仓库(公开)中所有代码都属于社区版; 不含任何 Pro 实现。
//   Pro: 完全闭源, 商业许可, 由私有仓库 POLA-OS-PRO 构建,
//     用于刷入掌控板后零售(闲鱼等渠道)。Pro = 社区版同一源代码
//     基线 + pro/ 私有源码 + 构建宏 + 生产密钥。
//
// 两个仓库中本文件逐字节相同; 全部差异来自:
//   1. 构建宏(本文件): POLA_EDITION_PRO / POLA_PRELICENSED
//   2. pro/ 目录(仅私有仓库存在): 闭源实现, 见各 #if 汇入点
//   3. 生产密钥(仅私有仓库): 授权秘密 + ECDSA 公钥
//
// 防泄漏约定:
//   - 公开仓库永远不存在 pro/ 目录, 社区版构建不可能引用闭源代码;
//   - Pro 产物经 -ffile-prefix-map 重映射路径 + 无调试信息,
//     二进制中不含源码路径/文件名(见 tools/package_pro.sh 校验)。
// ============================================================
#pragma once

// ---- 构建宏(由 platformio build_flags 注入; 缺省 = 社区版) ----
#ifndef POLA_EDITION_PRO
#define POLA_EDITION_PRO 0
#endif

// 出厂预授权(仅 Pro): 零售设备开箱即 Pro, 无需输入授权码。
// 授权码激活通道仍然保留(私有构建可关掉本宏做开发/试用版)。
#ifndef POLA_PRELICENSED
#define POLA_PRELICENSED 0
#endif

// Pro 零售版"无远程基础设施"开关(仅 Pro 构建置 1):
//   Pro 设备只由持有者用电脑**有线刷入**更新, 固件不含任何远程更新/
//   批量管理/遥测通道。置 1 时编译期剔除:
//     - ArduinoOTA 空中升级 / 块级增量 OTA(:3233) / OTA 自动回滚
//     - 应用资源包同步(AppSync sync) / 固件检查与下载
//     - 更新服务器发现(:3234) / 匿名遥测心跳
//     - 高级设置里的"固件更新/应用同步/遥测"三行
//   社区版恒为 0(功能完整保留)。注意: WiFi 本身保留 —— 浏览器/天气/
//   股市/语音助手/DeX 等局域网功能与更新通道无关, 不受影响。
#ifndef POLA_NO_OTA
#define POLA_NO_OTA 0
#endif

// ---- 版次显示名(中英一对, 供 tr() 调用点使用) ----
#define POLA_EDITION_EN (POLA_EDITION_PRO ? "Pro" : "Community")
#define POLA_EDITION_ZH (POLA_EDITION_PRO ? "Pro" : "社区版")

// ---- 版权/许可行(About 页与开机信息展示) ----
#define POLA_LICENSE_LINE_EN \
    (POLA_EDITION_PRO ? "(c) 2025 Kenny - Proprietary" : "(c) 2025 Kenny - MIT")
#define POLA_LICENSE_LINE_ZH \
    (POLA_EDITION_PRO ? "(c) 2025 Kenny - 专有许可" : "(c) 2025 Kenny - MIT 开源")

// 编译期断言: 社区版构建不允许带预授权(无 Pro 功能可授权)
#if POLA_PRELICENSED && !POLA_EDITION_PRO
#error "POLA_PRELICENSED 仅允许用于 Pro 构建(POLA_EDITION_PRO=1)"
#endif

// 编译期断言: "无远程基础设施"是 Pro 零售版策略, 社区版必须保留 OTA
// (tools/ota.py 增量更新依赖); 误置会静默砍掉社区版更新通道, 直接报错
#if POLA_NO_OTA && !POLA_EDITION_PRO
#error "POLA_NO_OTA 仅允许用于 Pro 构建(POLA_EDITION_PRO=1)"
#endif
