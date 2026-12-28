// ============================================================
// 文件: firmware/src/core/ExamCtrl.h
// 用途: 考试/锁定模式(模式3)控制器的**开源契约 + 社区版桩**。
//
// 双版次架构(见 docs/版本体系.md)在本文件的落实:
//   社区版 = 完全开源。考试/锁定模式是 Pro 专属功能, 公开仓库只提供
//     本文件(契约与桩), 不含任何实现 —— 社区版二进制中不存在该功能。
//   Pro   = 完全闭源。实现(定义 + 状态)位于私有仓库
//     firmware/src/pro/ExamCtrlImpl.cpp, 整个文件被
//     #if POLA_EDITION_PRO 包裹; 公开仓库没有该文件, 社区版构建
//     走下方 #else 桩分支, 结构上不可能引用闭源代码。
//   两个仓库中本文件逐字节相同 —— 契约公开, 实现闭源。
//
// 调用约定:
//   - 调用方: 内核 PolaOS.cpp(processExamReq / handleEvent)与
//     控制中心(ControlCenterPage PIN 退出);
//   - 实现方只做状态与页面操作, **不弹通知** —— 通知文案两版共用
//     (开源), 由调用方按返回值发出, 保证社区版与 Pro 提示一致;
//   - 实现方只使用 PolaOS 公开 API, 不需要友元, 不触碰内核私有成员;
//   - 实现方的可变状态放在 .cpp 的静态存储期对象中(单一定义),
//     不得以头文件内联变量扩散到多个编译单元。
// ============================================================
#pragma once
#include "config.h"     // → edition.h(POLA_EDITION_PRO / POLA_PRELICENSED)

namespace pola {
namespace exam {

// handle() 返回值 —— 调用方据此发通知(实现方不弹通知)
enum : uint8_t {
    EXAM_REJECT  = 0,   // 社区版无此功能 / Pro 未授权
    EXAM_ENTERED = 1,   // 已进入考试(调用方提示 "考试模式: <app>")
    EXAM_EXITED  = 2,   // 已退出考试(调用方提示 "考试结束")
    EXAM_PIN     = 3,   // 退出 PIN 已设置(调用方提示 "考试 PIN 已设置")
    EXAM_NOOP    = 4,   // 指令合法但无操作(如未在考试中收到 OFF)
    EXAM_BADAPP  = 5,   // 未知应用名(调用方提示 "未知应用")
};

#if POLA_EDITION_PRO
// ---------------- Pro: 声明(实现在私有仓库, 闭源) ----------------
// 定义与状态: firmware/src/pro/ExamCtrlImpl.cpp(仅私有仓库存在)
bool    active();                 // 考试锁定中?
uint8_t lockedDepth();            // 锁定时的页面栈深(不得弹到该层以下)
uint8_t handle(const char* req);  // "ON <app>" / "OFF" / "PIN <4>"
bool    exit();                   // 退出考试; 返回是否此前处于考试态
#else
// ---------------- 社区版桩: 功能不存在, 一律拒绝 ----------------
// (社区版二进制由本桩构成: 无考试状态、无页面操作、无授权检查。)
inline bool    active()      { return false; }
inline uint8_t lockedDepth() { return 0; }
inline uint8_t handle(const char* req) { (void)req; return EXAM_REJECT; }
inline bool    exit()        { return false; }
#endif

} // namespace exam
} // namespace pola
