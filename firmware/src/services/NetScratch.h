// ============================================================
// 文件: firmware/src/services/NetScratch.h
// 用途: 共享网络暂存区 —— 单块 4KB 静态缓冲, 供天气/股市/云服务等
//   HTTP 响应体分时复用。
// 背景: 此前各页自备常驻缓冲(Weather 2KB .bss + AiCloud 3.5KB 静态
//   + Stock 每次抓取 malloc 2.8KB), DRAM 余量仅 ~1KB。收编到单一
//   暂存区后净省 ~2.5KB 静态 RAM, 并消除抓取期堆分配碎片。
// 并发: 全部调用方都在核1 内核帧循环内串行执行, busy_ 防御性互斥
//   仅作断言用途 —— acquire 失败调用方应回"忙"而非等待。
// ============================================================
#pragma once
#include <Arduino.h>

namespace pola {

class NetScratch {
public:
    static constexpr size_t CAP = 4096;
    static NetScratch& instance() { static NetScratch s; return s; }

    char* acquire() {
        if (busy_) return nullptr;
        busy_ = true;
        return buf_;
    }
    void release() { busy_ = false; }

private:
    char buf_[CAP] = {};
    bool busy_ = false;
};

} // namespace pola
