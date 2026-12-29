// ============================================================
// 文件: src/core/ExamCtrl.h
// 用途: 考试/锁定模式控制器接口。
// 调用约定:
//   - 调用方: 内核 PolaOS.cpp(processExamReq / handleEvent)与
//     控制中心(PIN 退出);
//   - 控制器只做状态与页面操作, 不弹通知 —— 通知文案由调用方按
//     返回值发出。
// ============================================================
#pragma once
#include "config.h"

namespace pola {
namespace exam {

// handle() 返回值 —— 调用方据此发通知
enum : uint8_t {
    EXAM_REJECT  = 0,   // 功能不可用 / 未授权
    EXAM_ENTERED = 1,   // 已进入考试(调用方提示 "考试模式: <app>")
    EXAM_EXITED  = 2,   // 已退出考试(调用方提示 "考试结束")
    EXAM_PIN     = 3,   // 退出 PIN 已设置(调用方提示 "考试 PIN 已设置")
    EXAM_NOOP    = 4,   // 指令合法但无操作(如未在考试中收到 OFF)
    EXAM_BADAPP  = 5,   // 未知应用名(调用方提示 "未知应用")
};

// 当前构建的默认实现: 不启用考试锁定。
inline bool    active()      { return false; }
inline uint8_t lockedDepth() { return 0; }
inline uint8_t handle(const char* req) { (void)req; return EXAM_REJECT; }
inline bool    exit()        { return false; }

} // namespace exam
} // namespace pola
