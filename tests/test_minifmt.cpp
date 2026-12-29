// MiniFmt 宿主对照测试: 将项目内真实格式串与随机值喂给迷你实现与
// 系统 libc, 输出逐字节比对。用法: c++ -DMINIFMT_HOST_TEST test_minifmt.cpp
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <cctype>
#include <vector>

// 重命名迷你实现, 避免与系统 libc 冲突
#define printf     mini_printf
#define vprintf    mini_vprintf
#define fprintf    mini_fprintf
#define sprintf    mini_sprintf
#define snprintf   mini_snprintf
#define vsnprintf  mini_vsnprintf
#define sscanf     mini_sscanf

// dtoa 垫片: 用系统 printf 的正确舍十进制数字串模拟 newlib dtoa
// (mode 3: 小数点后 nd 位; mode 2: nd 位有效数字)
extern "C" char* _dtoa_r(void*, double v, int mode, int nd,
                         int* decpt, int* sign, char** rve) {
    // 与固件侧约定一致: 返回值不归还(无 free) —— newlib dtoa 结果由
    // 内部缓存复用, 这里用静态缓冲模拟同样的"调用方不释放"语义
    static char digits[512];
    char* p = digits;
    *sign = 0;
    if (v == 0) { p[0] = '0'; p[1] = 0; *decpt = 1; if (rve) *rve = p + 1; return digits; }
    if (mode == 3) {
        // %.*f 即 "小数点后 nd 位的正确舍入" —— 与 dtoa mode 3 等价
        char buf[600];
#undef snprintf
        snprintf(buf, sizeof buf, "%.*f", nd, v);
#define snprintf   mini_snprintf
        const char* q = buf;
        if (*q == '-') { *sign = 1; ++q; }
        int dpos = -1;
        while (*q) {
            if (*q == '.') { dpos = (int)(p - digits); ++q; continue; }
            if (*q >= '0' && *q <= '9') *p++ = *q;
            ++q;
        }
        *p = 0;
        // 去前导零: "01" -> "1", decpt 相应调整
        char* t = digits;
        int dec = (dpos >= 0) ? dpos : (int)(p - digits);
        while (*t == '0' && t < digits + dpos) { ++t; --dec; }
        if (t > digits) memmove(digits, t, (size_t)(p - t) + 1);
        *decpt = dec;
        if (rve) *rve = digits + strlen(digits);
        return digits;
    }
    // mode 2: nd 位有效数字
    char buf[512];
#undef snprintf
    snprintf(buf, sizeof buf, "%.*e", nd - 1, v);
#define snprintf   mini_snprintf
    const char* q = buf;
    if (*q == '-') { *sign = 1; ++q; }
    while (*q && *q != 'e') { if (*q >= '0' && *q <= '9') *p++ = *q; ++q; }
    *p = 0;
    if (rve) *rve = p;
    *decpt = 1 + atoi(strchr(q, 'e') ? strchr(q, 'e') + 1 : q);
    return digits;
}
extern "C" void _freedtoa_r(void*, char* s) { free(s); }

#include "../src/core/MiniFmt.cpp"
#undef printf
#undef vprintf
#undef fprintf
#undef sprintf
#undef snprintf
#undef vsnprintf
#undef sscanf

static int g_fail = 0;

static void check(const char* fmt, ...) {
    char got[512], want[512];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int rg = mini_vsnprintf(got, sizeof got, fmt, ap);
    va_end(ap);
    int rw = vsnprintf(want, sizeof want, fmt, ap2);
    va_end(ap2);
    if (rg != rw || strcmp(got, want) != 0) {
        ++g_fail;
        printf("MISMATCH fmt=[%s]\n  mini=%d [%s]\n  libc=%d [%s]\n",
               fmt, rg, got, rw, want);
    }
}

static void checkS(const char* fmt, const char* arg) { check(fmt, arg); }
static void checkD(const char* fmt, int v) { check(fmt, v); }
static void checkL(const char* fmt, long v) { check(fmt, v); }
static void checkLL(const char* fmt, long long v) { check(fmt, v); }
static void checkU(const char* fmt, unsigned v) { check(fmt, v); }
static void checkUL(const char* fmt, unsigned long v) { check(fmt, v); }
static void checkF(const char* fmt, double v) { check(fmt, v); }

int main() {
    // ---- 项目真实格式串 ----
    checkS("%s", "POLA-OS");
    checkS("%s", "Ver %%s build");
    checkD("CPU %dMHz", 240);
    checkD("%d", -42);
    checkD("%+d", 8);                       // UTC%+d
    checkD("%+d", -5);
    checkD("UTC%+d", 0);
    check("%s  %u%%", "Batt", 85u);                  // 组合在下面单独测
    checkD("(%d)", 3);
    checkD("-%d-", 2);
    checkD("%d found", 0);
    checkU("%u", 12345);
    checkU("%u", 0);
    check("F%u S%d", 7u, -1);                   // 占位: 两个参数版本单独测
    checkUL("%luK", 1024UL);
    checkUL("%luB", 0UL);
    checkUL("%luM", 3UL);
    checkUL("Flash %lu%%", 70UL);
    check("%luh%02lum", 3UL, 7UL);
    check("%02d:%02d", 9, 5);                 // 两参数
    checkLL("%lld", -9223372036854775807LL);
    checkLL("%lld", 0LL);
    checkL("%ld", -123456L);
    checkF("%.1f", 26.5);
    checkF("%.1f", -0.05);
    checkF("%.0f", 12345.6);
    checkF("%.0f", 0.5);                    // 平局舍入
    checkF("%.0f", 1.5);
    checkF("%.0f", 2.5);
    checkF("%.0fmG", 987.6);
    checkF("%.1fC", 37.25);
    checkF("%g", 0.0);
    checkF("%g", 123456.0);
    checkF("%g", 1234567.0);                // 触发 e 风格
    checkF("%g", 1e20);
    checkF("%g", 1e-7);
    checkF("%g", 0.5);
    checkF("%g", 1.0 / 3.0);
    checkF("%g", -1.0 / 3.0);
    checkF("%g", 2.0 / 7.0);
    checkF("%g", 1e15 + 0.5);
    check("%.10s", "abcdefghijk");
    check("%.5s", "20261003");
    check("%.13s%s", "hello world, long", "!");
    check("%.16s", "0123456789abcdefg");
    check("%.24s", "short");
    check("%.*s", 3, "abcdef");
    check("[%.*s_]", 4, "chat");
    checkU("%02x", 0xAB);
    checkU("%02x", 0x0);
    checkU("0x%02X", 0x1F);
    check("%s:%u", "192.168.1.1", 45680u);
    check("%s:%u:%lu", "ip", 7u, 42UL);
    check("%s>%s R%d", "me", "you", 2);
    check("%s:1-%d", "app", 5);
    check("%s/%lu_%s", "dir", 12UL, "pack");
    check("%s/%s", "a", "b");
    check("%s%.*s", "x", 2, "yz");
    check("%s%d", "n", 1);
    check("%s%s %s", "a", "b", "c");
    check("%u(%s)", 3u, "app");
    checkU("%ud", 7);
    check("appv_%.10s", "snake.pack");
    check("chat-%04d%02d%02d-%02d%02d%02d.txt", 2026, 10, 3, 7, 8, 9);
    check("chat-%04d%02d%02d-%02d%02d%02d.txt", 999, 1, 2, 3, 4, 5);
    check("[%02d-%02d %s", 31, 12, "dec");
    check("%c%s", 'A', "bc");
    check("我: %s", "\xe4\xbd\xa0\xe5\xa5\xbd");
    check("%s %luh", "Up", 5UL);
    check("%s %luK", "Free", 99UL);
    check("%s %d!", "Score", 100);
    check("%s %d", "Msg", -3);
    check("%s %u/%u", "Page", 2u, 5u);
    check("%11s %11s", "left", "right");
    check("%31s %lu", "pad", 8UL);
    checkU("ih%u", 4);
    check("pn%s", "tag");
    check("~%.15s", "01234567890123456789");
    check("[%s_]", "nick");
    checkU(" %u", 9);
    check("%d/%d %s", 1, 2, "pg");
    check("%d/%d O/N page P+Y exit", 3, 8);
    check("%d:%02d", 1, 2);
    check("%s:45680", "10.0.0.2");
    check("%s \"%s\"", "q", "inner");      // %s\" 路径
    check("[thermal] %.1fC -> %dMHz", -3.75, 160);
    check("POLA1 %u %u %u\n", 1u, 2u, 3u);
    check("POLACHAT%d \xe6\x9d\xbf-%s %s", 1, "dev", "hi");
    check("%d %15s", -2, "appid_long_name");
    check("%s  %%", "pct");                // %% 字面
    checkF("%-8d|", 42);                    // 左对齐(防御)
    checkF("%08d", -123);                   // 0填充(防御)
    check("%p", (void*)0x3ff12345UL);      // 指针(防御)
    check("%c", 'Z');
    check("%5.2f|%-9.3f|", 3.14159, 2.71828);
    checkF("%.20f", 0.1);                   // 长小数
    checkF("%f", 1.0);                      // 默认精度
    checkF("%e", 12345.678);
    checkF("%E", 0.000123);
    checkF("%g", 100000.0);                 // X=5 < P=6 -> f 风格
    checkF("%g", 1000000.0);                // X=6 >= 6 -> e 风格
    checkF("%g", 999999.5);
    checkF("%g", 999999.4);

    // ---- 随机压测: 整数/浮点 ----
    srand(1234);
    for (int i = 0; i < 3000; ++i) {
        long r = random();
        double f = (double)random() / (double)random() * (random() % 2 ? 1e9 : 1e-9);
        checkF("%.1f", f);
        checkF("%.0f", f);
        checkF("%g", f);
        checkF("%.3g", f);
        checkF("%.9g", f);
        checkD("%d", (int)r);
        checkU("%u", (unsigned)r);
        checkUL("%lu", (unsigned long)r);
        checkLL("%lld", (long long)r * 1000000LL);
        checkF("%02x", (unsigned)(r & 0xff));
    }
    // ---- sscanf 语义 ----
    {
        unsigned a[6];
        int n = mini_sscanf("aa:bb:cc:dd:ee:ff", "%x:%x:%x:%x:%x:%x",
                            &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]);
        if (n != 6 || a[0] != 0xaa || a[5] != 0xff) { ++g_fail; printf("sscanf hex FAIL %d\n", n); }
    }
    {
        unsigned v = 0;
        int n = mini_sscanf("P 1234", "P %u", &v);
        if (n != 1 || v != 1234) { ++g_fail; printf("sscanf P FAIL\n"); }
        n = mini_sscanf("P", "P %u", &v);           // 解析失败: 保持原值
        if (n != 0 || v != 1234) { ++g_fail; printf("sscanf P2 FAIL\n"); }
    }
    {
        char tok[40] = {};
        unsigned v = 0;
        int n = mini_sscanf("D 123456 abcdef0123456789", "D %u %39s", &v, tok);
        if (n != 2 || v != 123456 || strcmp(tok, "abcdef0123456789") != 0)
            { ++g_fail; printf("sscanf D FAIL\n"); }
        n = mini_sscanf("D abc def", "D %u %39s", &v, tok);
        if (n != 0) { ++g_fail; printf("sscanf D2 FAIL\n"); }
    }
    {
        int slot = 0; char key = 0;
        int n = mini_sscanf("3 A", "%d %c", &slot, &key);
        if (n != 2 || slot != 3 || key != 'A') { ++g_fail; printf("sscanf K FAIL\n"); }
        slot = 9; key = 0;
        n = mini_sscanf("abc", "%d %c", &slot, &key);
        if (n != 0 || slot != 9 || key != 0) { ++g_fail; printf("sscanf K2 FAIL\n"); }
        // %c 不跳空白: "3  A" 第二段跳过后仍取 'A'
        n = mini_sscanf("3  A", "%d %c", &slot, &key);
        if (n != 2 || key != 'A') { ++g_fail; printf("sscanf K3 FAIL\n"); }
    }
    {
        char t1[16] = {}, t2[16] = {};
        unsigned long sz = 0;
        int n = mini_sscanf("file.bin 4096", "%31s %lu", t1, &sz);
        if (n != 2 || sz != 4096 || strcmp(t1, "file.bin") != 0)
            { ++g_fail; printf("sscanf S FAIL\n"); }
        n = mini_sscanf("n1 v1 extra", "%11s %11s", t1, t2);
        if (n != 2 || strcmp(t1, "n1") || strcmp(t2, "v1"))
            { ++g_fail; printf("sscanf S2 FAIL\n"); }
        // %11s 截断
        n = mini_sscanf("averylongname v2", "%11s %11s", t1, t2);
        if (n != 2 || strcmp(t1, "averylongna") != 0 || strcmp(t2, "me") != 0)
            { ++g_fail; printf("sscanf S3 FAIL [%s][%s]\n", t1, t2); }
    }

    if (g_fail == 0) printf("ALL PASS\n");
    else printf("FAILURES: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
