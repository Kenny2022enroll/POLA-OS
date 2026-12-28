// 存储优化: 迷你 stdio 格式化引擎 —— 替代 newlib 的 vfprintf/svfprintf/
// vfiprintf/svfiprintf/svfscanf 家族（合计 ~50KB flash）。
//
// 覆盖面（以全项目格式串盘点为准）:
//   printf / vprintf / fprintf / sprintf / snprintf / vsnprintf / sscanf
//   旗标 [-+0 #空格]、宽度/精度(含 *)、hh/h/l/ll/z 长度、
//   d i u o x X c s p % 与 f e g 浮点。
// 浮点直接调用 newlib 的 _dtoa_r（与 newlib vfprintf 相同的 mode/位数），
// 输出与原 printf 逐字节一致；strtod/atof/gmtime_r 仍用 libc。
// 注意: _dtoa_r 的返回值是 newlib 在 per-reent 里缓存复用的 Bigint 块
//   （头部是 freelist 指针，不是 malloc 块头），调用方绝不能 free ——
//   newlib 自己的 vfprintf 也从不 free。free 它会破坏堆，
//   在下一次 free 时以 CORRUPT HEAP 崩溃重启。
//
// 已知偏差（本项目不可达路径）:
//   - 单次输出 >512B 截断（项目内最长日志行 <200B）
//   - sscanf 不支持 %[ 扫描集 / %n（调用方仅 NimBLEAddress 的 %x）
#include "core/MiniFmt.h"
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#ifdef MINIFMT_HOST_TEST
// 宿主测试: 用系统 snprintf 实现 dtoa 垫片(同为对精确二进制值的
// 正确舍入, 数字串与 newlib dtoa 一致)
extern "C" char* _dtoa_r(void*, double, int, int, int*, int*, char**);

typedef void reent_t;
static reent_t* kReent = nullptr;
#else
#include <sys/reent.h>
extern "C" char* _dtoa_r(struct _reent*, double, int, int, int*, int*, char**);

typedef struct _reent reent_t;
// 每任务 reent（与 newlib printf 内部一致, dtoa 状态可并发安全）
extern "C" reent_t* __getreent(void);
#define kReent (__getreent())
#endif

namespace minifmt {

enum : uint32_t {
    F_LEFT = 1 << 0, F_PLUS = 1 << 1, F_SPACE = 1 << 2,
    F_ZERO = 1 << 3, F_HASH = 1 << 4,
};

// ---------------- 输出目标 ----------------
struct Out {
    char* buf = nullptr;   // 字符串目标缓冲；null = 流模式
    size_t cap = 0;
    size_t len = 0;        // 已写字节数
    size_t would = 0;      // 不截断时的总长度（vsnprintf 返回值）
    FILE* fp = nullptr;
    char streamBuf[512];

    void put(char c) {
        ++would;
        if (buf) {
            if (len + 1 < cap) buf[len] = c;
            ++len;
        } else if (len + 1 < sizeof(streamBuf)) {
            streamBuf[len++] = c;
        } else {
            ++len;         // 流模式超限: 截断
        }
    }
    void write(const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i) put(s[i]);
    }
    void flushStream() {
        if (!buf && fp && len) fwrite(streamBuf, 1, (len < sizeof(streamBuf)) ? len : sizeof(streamBuf) - 1, fp);
    }
    static Out stream(FILE* f) { Out o; o.fp = f; return o; }
    static Out str(char* b, size_t c) {
        Out o; o.buf = b; o.cap = c;
        if (b && c) b[0] = 0;
        return o;
    }
};

// ---------------- 整数 ----------------
static size_t u2dec(uint64_t v, char* out) {          // 逆序, 返回位数
    size_t n = 0;
    do { out[n++] = char('0' + (v % 10)); v /= 10; } while (v);
    return n;
}
static size_t u2hex(uint64_t v, char* out, bool upper) {
    const char* d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t n = 0;
    do { out[n++] = d[v & 0xf]; v >>= 4; } while (v);
    return n;
}
static size_t u2oct(uint64_t v, char* out) {
    size_t n = 0;
    do { out[n++] = char('0' + (v & 7)); v >>= 3; } while (v);
    return n;
}

static void emitDigits(Out& o, bool neg, const char* digits, size_t nd,
                       bool upper, const char* prefix,
                       int width, int prec, uint32_t flags) {
    char buf[32];
    size_t n = 0;
    size_t zeros = (prec >= 0 && nd < (size_t)prec) ? (size_t)prec - nd : 0;
    while (zeros--) buf[n++] = '0';          // 精度补零在最高位一侧
    for (size_t i = 0; i < nd; ++i) buf[n++] = digits[nd - 1 - i];  // LSB-first -> 正序
    size_t total = n + (neg ? 1u : 0u) + (prefix ? strlen(prefix) : 0u);
    if ((flags & F_ZERO) && !(flags & F_LEFT) && width > 0 &&
        (size_t)width > total) {
        if (neg) o.put('-');
        else if (flags & F_PLUS) o.put('+');
        else if (flags & F_SPACE) o.put(' ');
        if (prefix) o.write(prefix, strlen(prefix));
        for (size_t i = total; i < (size_t)width; ++i) o.put('0');
        o.write(buf, n);
        return;
    }
    size_t pad = (width > 0 && (size_t)width > total) ? (size_t)width - total : 0;
    if (!(flags & F_LEFT)) while (pad--) o.put(' ');
    if (neg) o.put('-');
    else if (flags & F_PLUS) o.put('+');
    else if (flags & F_SPACE) o.put(' ');
    if (prefix) o.write(prefix, strlen(prefix));
    o.write(buf, n);
    if (flags & F_LEFT) while (pad--) o.put(' ');
}

static void emitInt(Out& o, int64_t v, int base, bool upper, int width,
                    int prec, uint32_t flags) {
    char digits[24];
    size_t nd;
    bool neg = v < 0;
    uint64_t uv = neg ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;
    if (base == 10) nd = u2dec(uv, digits);
    else if (base == 16) nd = u2hex(uv, digits, upper);
    else nd = u2oct(uv, digits);
    const char* prefix = ((flags & F_HASH) && base == 16 && uv)
                             ? (upper ? "0X" : "0x") : nullptr;
    emitDigits(o, neg && base == 10, digits, nd, upper, prefix, width, prec, flags);
}
static void emitUint(Out& o, uint64_t v, int base, bool upper, int width,
                     int prec, uint32_t flags) {
    char digits[24];
    size_t nd;
    if (base == 10) nd = u2dec(v, digits);
    else if (base == 16) nd = u2hex(v, digits, upper);
    else nd = u2oct(v, digits);
    const char* prefix = nullptr;
    if ((flags & F_HASH) && base == 16 && v) prefix = upper ? "0X" : "0x";
    else if ((flags & F_HASH) && base == 8 && digits[nd - 1] != '0') prefix = "0";
    emitDigits(o, false, digits, nd, upper, prefix, width, prec, flags);
}

// ---------------- 浮点 ----------------
// newlib vfprintf 的 dtoa 用法:
//   %f: mode 3, ndigits=prec;  %e: mode 2, ndigits=prec+1;
//   %g: mode 2, ndigits=prec, 再按规则选 f/e 形式并去尾零
static void emitDec(Out& o, const char* s, int nd,
                    int decpt, bool sign, int width, uint32_t flags,
                    bool stripTrail) {
    char tmp[420];
    size_t n = 0;
    if (sign) tmp[n++] = '-';
    else if (flags & F_PLUS) tmp[n++] = '+';
    else if (flags & F_SPACE) tmp[n++] = ' ';
    if (decpt <= 0) {
        tmp[n++] = '0';
        if (nd > 0) {
            tmp[n++] = '.';
            for (int i = 0; i < -decpt && nd > 0; ++i) tmp[n++] = '0';
            for (int i = 0; i < nd; ++i) tmp[n++] = s[i];
        }
    } else {
        for (int i = 0; i < decpt; ++i) tmp[n++] = i < nd ? s[i] : '0';
        if (nd > decpt) {
            tmp[n++] = '.';
            for (int i = decpt; i < nd; ++i) tmp[n++] = s[i];
        }
    }
    if (stripTrail) {                    // %g: 仅当存在小数部分才去尾零
        bool hasDot = memchr(tmp, '.', n) != nullptr;
        if (hasDot) {
            while (n > 0 && tmp[n - 1] == '0' && tmp[n - 1] != '.') --n;
            if (n > 0 && tmp[n - 1] == '.') --n;
        }
    }
    tmp[n] = 0;
    size_t pad = (width > 0 && (size_t)width > n) ? (size_t)width - n : 0;
    if (!(flags & F_LEFT)) while (pad--) o.put(' ');
    o.write(tmp, n);
    if (flags & F_LEFT) while (pad--) o.put(' ');
}

static void emitExp(Out& o, const char* s, int nd,
                    int decpt, bool sign, int width, uint32_t flags,
                    bool upper, bool stripTrail) {
    char tmp[64];
    size_t n = 0;
    if (sign) tmp[n++] = '-';
    else if (flags & F_PLUS) tmp[n++] = '+';
    else if (flags & F_SPACE) tmp[n++] = ' ';
    tmp[n++] = nd > 0 ? s[0] : '0';
    if (nd > 1) {
        tmp[n++] = '.';
        for (int i = 1; i < nd; ++i) tmp[n++] = s[i];
    }
    if (stripTrail) {                    // %g e 风格: 去小数尾零
        bool hasDot = memchr(tmp, '.', n) != nullptr;
        if (hasDot) {
            while (n > 0 && tmp[n - 1] == '0' && tmp[n - 1] != '.') --n;
            if (n > 0 && tmp[n - 1] == '.') --n;
        }
    }
    int expo = decpt - 1;
    tmp[n++] = upper ? 'E' : 'e';
    tmp[n++] = expo < 0 ? '-' : '+';
    char eb[4];
    size_t en = u2dec((uint64_t)(expo < 0 ? -expo : expo), eb);
    while (en < 2) eb[en++] = '0';
    while (en) tmp[n++] = eb[--en];
    tmp[n] = 0;
    size_t pad = (width > 0 && (size_t)width > n) ? (size_t)width - n : 0;
    if (!(flags & F_LEFT)) while (pad--) o.put(' ');
    o.write(tmp, n);
    if (flags & F_LEFT) while (pad--) o.put(' ');
}

static void emitFloatAny(Out& o, double v, char spec, int prec, int width,
                         uint32_t flags) {
    bool upper = (spec == 'F' || spec == 'E' || spec == 'G');
    if (isnan(v)) {
        o.write(upper ? "NAN" : "nan", 3);
        return;
    }
    if (isinf(v)) {
        if (v < 0) o.write("-", 1);
        else if (flags & F_PLUS) o.write("+", 1);
        o.write(upper ? "INF" : "inf", 3);
        return;
    }
    reent_t* r = kReent;
    if (spec == 'f' || spec == 'F') {
        if (prec < 0) prec = 6;
        int decpt = 0, sign = 0;
        char* rve = nullptr;
        char* s = _dtoa_r(r, v, 3, prec, &decpt, &sign, &rve);
        emitDec(o, s, (int)(rve - s), decpt, sign, width, flags, false);
        return;
    }
    if (spec == 'e' || spec == 'E') {
        if (prec < 0) prec = 6;
        int decpt = 0, sign = 0;
        char* rve = nullptr;
        char* s = _dtoa_r(r, v, 2, prec + 1, &decpt, &sign, &rve);
        emitExp(o, s, (int)(rve - s), decpt, sign, width, flags, upper, false);
        return;
    }
    // g/G: C99 —— prec(默认6,0则1) 位有效数字; X=decpt-1,
    // X<-4 || X>=prec 走 e(精度 prec-1), 否则 f(精度 prec-1-X); 去尾零
    if (prec < 0) prec = 6;
    if (prec == 0) prec = 1;
    int decpt = 0, sign = 0;
    char* rve = nullptr;
    char* s = _dtoa_r(r, v, 2, prec, &decpt, &sign, &rve);
    int nd = (int)(rve - s);
    int X = decpt - 1;
    if (X < -4 || X >= prec)
        emitExp(o, s, nd, decpt, sign, width, flags, upper, true);
    else
        emitDec(o, s, nd, decpt, sign, width, flags, true);
}

// ---------------- 主引擎 ----------------
static void format(Out& o, const char* fmt, va_list ap) {
    for (const char* p = fmt; *p; ++p) {
        if (*p != '%') { o.put(*p); continue; }
        ++p;
        uint32_t flags = 0;
        for (;; ++p) {
            if (*p == '-') flags |= F_LEFT;
            else if (*p == '+') flags |= F_PLUS;
            else if (*p == ' ') flags |= F_SPACE;
            else if (*p == '0') flags |= F_ZERO;
            else if (*p == '#') flags |= F_HASH;
            else break;
        }
        int width = 0;
        if (*p == '*') {
            ++p; width = va_arg(ap, int);
            if (width < 0) { flags |= F_LEFT; width = -width; }
        } else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        int prec = -1;
        if (*p == '.') {
            ++p; prec = 0;
            if (*p == '*') { ++p; prec = va_arg(ap, int); }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }
        enum { L_NON, L_HH, L_H, L_L, L_LL, L_Z } len = L_NON;
        switch (*p) {
            case 'h': ++p; len = (*p == 'h') ? (++p, L_HH) : L_H; break;
            case 'l': ++p; len = (*p == 'l') ? (++p, L_LL) : L_L; break;
            case 'z': ++p; len = L_Z; break;
            case 'j': case 't': ++p; len = L_LL; break;
            default: break;
        }
        char spec = *p;                      // 循环尾部的 ++p 负责前进
        if (!spec) break;
        switch (spec) {
            case '%': o.put('%'); break;
            case 'd': case 'i': {
                int64_t v;
                if (len == L_HH) v = (signed char)va_arg(ap, int);
                else if (len == L_H) v = (short)va_arg(ap, int);
                else if (len == L_L) v = va_arg(ap, long);
                else if (len == L_LL) v = va_arg(ap, long long);
                else if (len == L_Z) v = (int64_t)va_arg(ap, size_t);
                else v = va_arg(ap, int);
                emitInt(o, v, 10, false, width, prec, flags);
                break;
            }
            case 'u': case 'o': case 'x': case 'X': {
                uint64_t v;
                if (len == L_HH) v = (unsigned char)va_arg(ap, unsigned);
                else if (len == L_H) v = (unsigned short)va_arg(ap, unsigned);
                else if (len == L_L) v = va_arg(ap, unsigned long);
                else if (len == L_LL) v = va_arg(ap, unsigned long long);
                else if (len == L_Z) v = va_arg(ap, size_t);
                else v = va_arg(ap, unsigned);
                int base = (spec == 'u') ? 10 : (spec == 'o') ? 8 : 16;
                emitUint(o, v, base, spec == 'X', width, prec, flags);
                break;
            }
            case 'c': {
                char c = (char)va_arg(ap, int);
                int pad = (width > 1) ? width - 1 : 0;
                if (!(flags & F_LEFT)) while (pad--) o.put(' ');
                o.put(c);
                if (flags & F_LEFT) while (pad--) o.put(' ');
                break;
            }
            case 's': {
                const char* s = va_arg(ap, const char*);
                if (!s) s = "(null)";
                size_t n = (prec >= 0) ? strnlen(s, (size_t)prec) : strlen(s);
                size_t pad = (width > 0 && (size_t)width > n) ? (size_t)width - n : 0;
                if (!(flags & F_LEFT)) while (pad--) o.put(' ');
                o.write(s, n);
                if (flags & F_LEFT) while (pad--) o.put(' ');
                break;
            }
            case 'p': {
                uintptr_t v = (uintptr_t)va_arg(ap, void*);
                if (!v) { o.write("(nil)", 5); break; }
                char digits[16];
                size_t nd = u2hex((uint64_t)v, digits, false);
                char buf[20];
                size_t n = 0;
                buf[n++] = '0'; buf[n++] = 'x';
                while (nd) buf[n++] = digits[--nd];
                size_t pad = (width > 0 && (size_t)width > n) ? (size_t)width - n : 0;
                if (!(flags & F_LEFT)) while (pad--) o.put(' ');
                o.write(buf, n);
                if (flags & F_LEFT) while (pad--) o.put(' ');
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
                emitFloatAny(o, va_arg(ap, double), spec, prec, width, flags);
                break;
            default:
                o.put('%'); o.put(spec);
                break;
        }
    }
    o.flushStream();
}

// ---------------- sscanf ----------------
// 支持: 空白匹配、字面字符、%[*][宽度][h hh l ll]d i u o x X c s
static int scan(const char* src, const char* fmt, va_list ap) {
    const char* s = src;
    int assigned = 0;
    auto isws = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    for (const char* f = fmt; *f; ) {
        if (isws(*f)) {
            while (isws(*f)) ++f;
            while (isws(*s)) ++s;
            continue;
        }
        if (*f != '%') {
            if (*s != *f) return assigned;
            ++f; ++s;
            continue;
        }
        ++f;
        bool suppress = (*f == '*');
        if (suppress) ++f;
        int width = -1;
        if (*f >= '0' && *f <= '9') {
            width = 0;
            while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        }
        enum { L_NON, L_HH, L_H, L_L, L_LL } len = L_NON;
        if (*f == 'h') { ++f; if (*f == 'h') { ++f; len = L_HH; } else len = L_H; }
        else if (*f == 'l') { ++f; if (*f == 'l') { ++f; len = L_LL; } else len = L_L; }
        char spec = *f;
        if (!spec) break;
        ++f;
        if (spec != '%' && spec != 'c') while (isws(*s)) ++s;
        switch (spec) {
            case '%':
                if (*s != '%') return assigned;
                ++s;
                break;
            case 'c': {
                if (!*s) return assigned;
                if (!suppress) {
                    *va_arg(ap, char*) = *s;
                    ++assigned;
                }
                ++s;
                break;
            }
            case 's': {
                if (!*s) return assigned;
                int max = (width < 0) ? 0x7ffffff : width;
                if (!suppress) {
                    char* out = va_arg(ap, char*);
                    int k = 0;
                    while (*s && !isws(*s) && k < max) out[k++] = *s++;
                    out[k] = 0;
                    ++assigned;
                } else {
                    while (*s && !isws(*s)) ++s;
                }
                break;
            }
            case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
                bool neg = false;
                if (spec == 'd' || spec == 'i') {
                    if (*s == '+' || *s == '-') { neg = (*s == '-'); ++s; }
                }
                int base = (spec == 'x' || spec == 'X') ? 16 :
                           (spec == 'o') ? 8 : 10;
                if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
                uint64_t v = 0;
                int digits = 0;
                int max = (width < 0) ? 0x7ffffff : width;
                for (int k = 0; k < max; ++k, ++s) {
                    int d;
                    char c = *s;
                    if (c >= '0' && c <= '9') d = c - '0';
                    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                    else break;
                    if (d >= base) break;
                    v = v * (uint64_t)base + (uint64_t)d;
                    ++digits;
                }
                if (!digits) return assigned;
                if (suppress) break;
                int64_t sv = neg ? -(int64_t)v : (int64_t)v;
                if (len == L_HH) *va_arg(ap, signed char*) = (signed char)sv;
                else if (len == L_H) *va_arg(ap, short*) = (short)sv;
                else if (len == L_L) *va_arg(ap, long*) = (long)sv;
                else if (len == L_LL) *va_arg(ap, long long*) = (long long)sv;
                else if (spec == 'u') *va_arg(ap, unsigned*) = (unsigned)v;
                else *va_arg(ap, int*) = (int)sv;
                ++assigned;
                break;
            }
            default:
                return assigned;
        }
    }
    return assigned;
}

}  // namespace minifmt

// ---------------- C 接口 ----------------
extern "C" {

int vsnprintf(char* buf, size_t size, const char* fmt, va_list ap) {
    minifmt::Out o = minifmt::Out::str(buf, size);
    minifmt::format(o, fmt, ap);
    if (buf && size) buf[(o.len < size) ? o.len : size - 1] = 0;
    return (int)o.would;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char* buf, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vsnprintf(buf, (size_t)-1 / 2, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char* fmt, va_list ap) {
    minifmt::Out o = minifmt::Out::stream(stdout);
    minifmt::format(o, fmt, ap);
    return (int)o.would;
}

int printf(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE* fp, const char* fmt, va_list ap) {
    minifmt::Out o = minifmt::Out::stream(fp);
    minifmt::format(o, fmt, ap);
    return (int)o.would;
}

int fprintf(FILE* fp, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = vfprintf(fp, fmt, ap);
    va_end(ap);
    return r;
}

int sscanf(const char* src, const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = minifmt::scan(src, fmt, ap);
    va_end(ap);
    return r;
}

}  // extern "C"
