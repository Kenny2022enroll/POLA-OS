// ============================================================
// 文件: firmware/src/core/StrSafe.h
// 用途: 安全字符串追加原语(纯逻辑, 宿主端可单测)。
//   背景: strncat(dst, src, n) 的语义是"最多从 src 取 n 字符",
//   不保证 (strlen(dst) + n) < sizeof(dst) —— 逐字符/分段追加
//   场景(网页转文本/折行/词条详情)会写穿缓冲区。所有"往定长
//   缓冲累积内容"的调用点必须走这里, 禁用 strncat。
// ============================================================
#pragma once
#include <stdint.h>
#include <string.h>

namespace pola {
namespace strsafe {

// 追加 src(全量), 永不写超 cap(含 '\0'); dst 必须已 '\0' 终止
inline void safeAppend(char* dst, size_t cap, const char* src) {
    if (cap == 0) return;
    size_t len = strnlen(dst, cap - 1);
    dst[len] = 0;                       // 防御: 保证终止
    size_t room = cap - 1 - len;
    size_t n = strlen(src);
    if (n > room) n = room;
    memcpy(dst + len, src, n);
    dst[len + n] = 0;
}

// 追加 src 的前 n 字节(UTF-8 分片), 同样永不越界
inline void safeAppendN(char* dst, size_t cap, const char* src, size_t n) {
    if (cap == 0) return;
    size_t len = strnlen(dst, cap - 1);
    dst[len] = 0;
    size_t room = cap - 1 - len;
    if (n > room) n = room;
    memcpy(dst + len, src, n);
    dst[len + n] = 0;
}

} // namespace strsafe
} // namespace pola
