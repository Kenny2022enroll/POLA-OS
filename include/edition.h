// ============================================================
// 文件: include/edition.h
// 用途: 版本显示名与许可信息。
// ============================================================
#pragma once

// 统一构建常量（保留宏名以兼容各模块条件编译）
#ifndef POLA_EDITION_PRO
#define POLA_EDITION_PRO 0
#endif
#ifndef POLA_PRELICENSED
#define POLA_PRELICENSED 0
#endif
#ifndef POLA_NO_OTA
#define POLA_NO_OTA 0
#endif

// ---- 显示名（中英一对，供 tr() 调用点使用） ----
#define POLA_EDITION_EN "MIT License"
#define POLA_EDITION_ZH "MIT 许可"

// ---- 版权/许可行（About 页展示） ----
#define POLA_LICENSE_LINE_EN "(c) 2025 Kenny - MIT"
#define POLA_LICENSE_LINE_ZH "(c) 2025 Kenny - MIT"
