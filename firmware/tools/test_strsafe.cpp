// StrSafe 宿主端单测: 安全追加原语的越界/终止/容量语义。
// 编译: c++ -std=c++17 -Ifirmware/src firmware/tools/test_strsafe.cpp
#include <cstdio>
#include <cstring>
#include <cstdint>
#include "core/StrSafe.h"

using pola::strsafe::safeAppend;
using pola::strsafe::safeAppendN;

static int fails = 0;
static void check(const char* name, bool ok) {
    printf("%s %s\n", ok ? "  ok " : "FAIL ", name);
    if (!ok) fails++;
}

int main() {
    // 1. 常规追加
    char buf[8] = "";
    safeAppend(buf, sizeof(buf), "ab");
    check("basic append", strcmp(buf, "ab") == 0);

    // 2. 超容量: 截断到 cap-1 并保证终止(旧 strncat 写穿点)
    char buf2[8] = "123456";               // 6 字符 + \0, 只剩 1 房间
    safeAppend(buf2, sizeof(buf2), "abcdefg");
    check("overflow clipped", strcmp(buf2, "123456a") == 0);
    bool terminated = true;
    for (size_t i = strlen(buf2) + 1; i < sizeof(buf2); ++i)
        if (buf2[i] != 0) terminated = false;
    check("terminated", terminated);

    // 3. 分段追加累计不越界(网页转文本的真实模式: 数百次 emit)
    char line[16] = "";
    for (int i = 0; i < 500; ++i) safeAppend(line, sizeof(line), "xy");
    check("500 appends capped", strlen(line) == 15);
    // 越界哨兵
    char guard[8] = "GUARD";
    char tight[12] = "";
    safeAppend(tight, sizeof(tight), "0123456789ABCDEF");
    check("guard intact", strcmp(guard, "GUARD") == 0);

    // 4. safeAppendN: UTF-8 分片 + 截断(容量 8: "中"3B+\0 → 剩 4 房间)
    char u[8] = "中";
    safeAppendN(u, sizeof(u), "\xE6\x96\x87\xE5\xAD\x97", 6);  // "文字"
    check("appendN utf8 clip", strlen(u) == 7
        && memcmp(u, "中\xE6\x96\x87\xE5", 7) == 0);

    // 5. 空 cap / 空串防御
    char e[4] = "abc";
    safeAppend(e, 0, "x");                 // cap=0 不写
    check("cap0 no-op", strcmp(e, "abc") == 0);
    char z[4] = "";
    safeAppend(z, sizeof(z), "");
    check("empty src", z[0] == 0 && z[1] == 0 && z[2] == 0 && z[3] == 0);

    printf(fails ? "FAILED %d\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
