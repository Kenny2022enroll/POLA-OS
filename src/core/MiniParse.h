// 存储优化: 用 ~0.5KB 的定点解析替代 newlib scanf 家族（省 ~19KB flash）。
// 仅覆盖本项目 5 处 sscanf 调用所需的整数/空白/单词语义，与 sscanf 对齐：
//   - %u/%d 跳过前导空白；解析失败时保持目标值不变（sscanf 行为）
//   - %ns 读最多 n-1 个非空白字符，遇空白或结尾停止
//   - 格式串中的空格匹配任意长度空白（含 0 个）
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace miniparse {

inline const char* skipWs(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    return p;
}

// %u 语义（十进制无符号）；失败返回 false 且不动 *out
inline bool parseUInt(const char*& p, uint32_t* out) {
    p = skipWs(p);
    if (*p < '0' || *p > '9') return false;
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10u + (uint32_t)(*p++ - '0'); }
    *out = v;
    return true;
}

// %d 语义（可选 +/-）；失败返回 false 且不动 *out
inline bool parseInt(const char*& p, int32_t* out) {
    p = skipWs(p);
    bool neg = false;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); ++p; }
    if (*p < '0' || *p > '9') return false;
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10u + (uint32_t)(*p++ - '0'); }
    *out = neg ? -(int32_t)v : (int32_t)v;
    return true;
}

// %ns 语义：最多 cap-1 个非空白字符，NUL 收尾；失败（一个字符都没读到）返回 false
inline bool parseToken(const char*& p, char* out, size_t cap) {
    p = skipWs(p);
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
        if (n + 1 < cap) out[n++] = *p;
        ++p;
    }
    out[n] = 0;
    return n > 0;
}

// [+-]digits[.digits] 十进制转 double（计算器输入即此字符集）。
// 与 strtod 对该字符集的输出一致：整数部分、小数部分均为精确整数,
// 除法一次舍入; 计算器缓冲不超过 15 位有效数字, 不存在双舍入边界。
// 超过 15 位小数时截断（float 运算精度远低于此, 结果不可区分）。
inline double parseDecimal(const char* p) {
    bool neg = false;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); ++p; }
    uint64_t ip = 0;
    while (*p >= '0' && *p <= '9') { ip = ip * 10u + (uint64_t)(*p++ - '0'); }
    double v = (double)ip;
    if (*p == '.') {
        ++p;
        uint64_t fp = 0, scale = 1;
        while (*p >= '0' && *p <= '9') {
            if (scale < 1000000000000000ULL) { fp = fp * 10u + (uint64_t)(*p++ - '0'); scale *= 10u; }
            else { ++p; }
        }
        if (scale > 1) v += (double)fp / (double)scale;
    }
    return neg ? -v : v;
}

// 格式串里的空白：匹配任意长度空白
inline bool matchWs(const char*& f, const char*& s) {
    bool sawWs = false;
    while (*f == ' ' || *f == '\t') { ++f; sawWs = true; }
    if (sawWs) s = skipWs(s);
    return sawWs;
}

}  // namespace miniparse
