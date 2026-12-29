// parseDecimal 宿主验证: 与 strtod 对照
#include <cstdio>
#include <cstdlib>
#include "core/MiniParse.h"
int main() {
    const char* cases[] = {"123.456", "0.5", "-12.5", "+7", "99999999",
                           "0.000001", "42", "-0.75", "3.14159", "100000.5",
                           "0.1", "-999.999", "7.0000000001"};
    int fail = 0;
    for (auto* s : cases) {
        double got = miniparse::parseDecimal(s);
        double want = strtod(s, nullptr);
        if (got != want) { printf("FAIL %s: got %.17g want %.17g\n", s, got, want); ++fail; }
    }
    printf(fail ? "PARSE FAIL\n" : "PARSE PASS\n");
    return fail;
}
