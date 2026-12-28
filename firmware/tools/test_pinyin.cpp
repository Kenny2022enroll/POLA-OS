// PinyinData 匹配器宿主单测: 声母+韵母+声调匹配/联想词/筛选。
// 编译: c++ -std=c++17 -Ifirmware/src firmware/tools/test_pinyin.cpp
#include <cstdio>
#include <cstring>
#include "ui/PinyinData.h"
namespace pinyin = pola::pinyin;

static int fails = 0;
static void check(const char* name, bool ok) {
    printf("%s %s\n", ok ? "  ok " : "FAIL ", name);
    if (!ok) fails++;
}

// 给定 (声母名, 韵母名, 声调), 查 UTF-8 汉字是否在前 K 候选
static bool candidateContains(const char* utf8, const char* initName,
                              const char* finalName, uint8_t tone, int topK=16) {
    uint8_t init = 0xFF, fin = 0xFF;
    for (uint8_t i = 0; i < pinyin::INITIAL_N; ++i)
        if (strcmp(pinyin::INITIALS[i], initName) == 0) { init = i; break; }
    for (uint8_t i = 0; i < pinyin::FINAL_N; ++i)
        if (strcmp(pinyin::FINALS[i], finalName) == 0) { fin = i; break; }
    if (init == 0xFF || fin == 0xFF) return false;

    int k = 0;
    for (uint16_t i = 0; i < pinyin::CHAR_N && k < topK; ++i) {
        const auto& pc = pinyin::CHARS[i];
        if (!pinyin::syllExact(pc.syll, init, fin, tone)) continue;
        if (pc.utf8[0] == (uint8_t)utf8[0] && pc.utf8[1] == (uint8_t)utf8[1]
            && pc.utf8[2] == (uint8_t)utf8[2]) return true;
        k++;
    }
    return false;
}

int main() {
    // ---- 1. 数据表完整性 ----
    check("INITIAL_N > 0", pinyin::INITIAL_N > 0);
    check("FINAL_N > 0", pinyin::FINAL_N > 0);
    check("SYLL_N > 0", pinyin::SYLL_N > 0);
    check("CHAR_N >= 500", pinyin::CHAR_N >= 500);

    // ---- 2. 声母覆盖 ----
    bool allInit = true;
    for (uint16_t i = 0; i < pinyin::SYLL_N; ++i) {
        if (pinyin::SYLLS[i].init >= pinyin::INITIAL_N) allInit = false;
        if (pinyin::SYLLS[i].final >= pinyin::FINAL_N) allInit = false;
    }
    check("SYLL indices in bounds", allInit);

    // ---- 3. 韵母筛选位图: 至少 b-a 有效 ----
    uint8_t bIdx = 0, aIdx = 0;
    for (uint8_t i = 0; i < pinyin::INITIAL_N; ++i)
        if (strcmp(pinyin::INITIALS[i], "b") == 0) bIdx = i;
    for (uint8_t i = 0; i < pinyin::FINAL_N; ++i)
        if (strcmp(pinyin::FINALS[i], "a") == 0) aIdx = i;
    check("b + a is valid", pinyin::finalValid(bIdx, aIdx));

    // ---- 4. 精确匹配: "我" = w + o + 3 ----
    check("wo3 -> \u6211", candidateContains("\u6211", "w", "o", 3));

    // ---- 5. 精确匹配: "你" = n + i + 3 ----
    check("ni3 -> \u4F60", candidateContains("\u4F60", "n", "i", 3));

    // ---- 6. 精确匹配: "好" = h + ao + 3 ----
    check("hao3 -> \u597D", candidateContains("\u597D", "h", "ao", 3));

    // ---- 7. 精确匹配: "中" = zh + ong + 1 ----
    check("zhong1 -> \u4E2D", candidateContains("\u4E2D", "zh", "ong", 1));

    // ---- 8. 无声调回退: 任意声调能找到 "中" ----
    bool anyTone = false;
    for (uint8_t t = 0; t <= 4; ++t)
        if (candidateContains("\u4E2D", "zh", "ong", t)) anyTone = true;
    check("zh+ong any tone -> 中 reachable", anyTone);

    // ---- 9. 联想词: 高频字"一"(yi1)应有联想 ----
    uint16_t yiIdx = 0xFFFF;
    for (uint16_t i = 0; i < pinyin::CHAR_N; ++i) {
        const auto& pc = pinyin::CHARS[i];
        if (pc.utf8[0] == 0xE4 && pc.utf8[1] == 0xB8 && pc.utf8[2] == 0x80) {
            yiIdx = i; break;
        }
    }
    if (yiIdx != 0xFFFF) {
        check("yi1 has links", pinyin::CHARS[yiIdx].linkN > 0);
        // 验证第一条联想词索引在字表范围内
        uint16_t lk = pinyin::linkChar(yiIdx, 0);
        check("yi1 first link valid", lk < pinyin::CHAR_N);
    } else {
        printf("SKIP  yi1 not in table\n");
    }

    // ---- 10. 零声母: "爱" = (empty) + ai + 4 ----
    uint8_t zeroInit = 0xFF;
    for (uint8_t i = 0; i < pinyin::INITIAL_N; ++i)
        if (pinyin::INITIALS[i][0] == 0) { zeroInit = i; break; }
    if (zeroInit != 0xFF) {
        uint8_t aiFin = 0xFF;
        for (uint8_t i = 0; i < pinyin::FINAL_N; ++i)
            if (strcmp(pinyin::FINALS[i], "ai") == 0) aiFin = i;
        check("zero + ai is valid", pinyin::finalValid(zeroInit, aiFin));
        check("ai4 -> \u7231", candidateContains("\u7231", "", "ai", 4));
    }

    // ---- 11. ü 系: "女" = n + v(ü) + 3 ----
    check("nv3 -> \u5973", candidateContains("\u5973", "n", "v", 3));

    // ---- 12. 旧版兼容: syllMatch T9 ----
    uint8_t t9[8];
    auto seq = [&](const char* letters, uint8_t* out) {
        uint8_t n = 0;
        for (const char* p = letters; *p; ++p) out[n++] = pinyin::groupOf(*p);
        return n;
    };
    uint8_t nn = seq("ni", t9);
    int t9cnt = 0;
    for (uint16_t i = 0; i < pinyin::CHAR_N; ++i)
        if (pinyin::syllMatch(pinyin::CHARS[i].syll, t9, nn)) t9cnt++;
    check("T9 ni -> candidates > 0", t9cnt > 0);

    // ---- 13. 旧版兼容: syllPrefix ----
    int pfxCnt = 0;
    for (uint16_t i = 0; i < pinyin::CHAR_N; ++i)
        if (pinyin::syllPrefix(pinyin::CHARS[i].syll, "ni", 2)) pfxCnt++;
    check("prefix ni -> candidates > 0", pfxCnt > 0);

    // ---- 14. 细化越精确 ----
    auto countEx = [&](const char* init, const char* fin, uint8_t t) {
        uint8_t ii = 0xFF, ff = 0xFF;
        for (uint8_t x = 0; x < pinyin::INITIAL_N; ++x)
            if (strcmp(pinyin::INITIALS[x], init) == 0) ii = x;
        for (uint8_t x = 0; x < pinyin::FINAL_N; ++x)
            if (strcmp(pinyin::FINALS[x], fin) == 0) ff = x;
        int c = 0;
        for (uint16_t i = 0; i < pinyin::CHAR_N; ++i)
            if (pinyin::syllExact(pinyin::CHARS[i].syll, ii, ff, t)) c++;
        return c;
    };
    int cNT = 0;
    for (uint16_t i = 0; i < pinyin::CHAR_N; ++i) {
        uint8_t ii2 = 0xFF, ff2 = 0xFF;
        for (uint8_t x = 0; x < pinyin::INITIAL_N; ++x)
            if (strcmp(pinyin::INITIALS[x], "zh") == 0) ii2 = x;
        for (uint8_t x = 0; x < pinyin::FINAL_N; ++x)
            if (strcmp(pinyin::FINALS[x], "ong") == 0) ff2 = x;
        if (pinyin::syllNoTone(pinyin::CHARS[i].syll, ii2, ff2)) cNT++;
    }
    int cEx = countEx("zh", "ong", 1);
    check("zh+ong no-tone more than exact", cNT > cEx);
    check("zhong1 exact has result", cEx > 0);

    printf(fails ? "\nFAILED %d\n" : "\nALL PASS\n", fails);
    return fails ? 1 : 0;
}