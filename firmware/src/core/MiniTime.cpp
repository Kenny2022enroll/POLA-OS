// 存储优化: 迷你 localtime_r —— 替代 newlib 的 lcltime_r+tzset_r+siscanf
// 链条（省 ~11KB flash，其中大头是 tzset_r 经 siscanf 拉入的 svfiscanf 家族）。
//
// 行为范围: 本机由 configTime(0,0,...) 固定设置 TZ="UTC0DST0"（无 DST 规则、
// 标准/夏令时偏移相同），因此只需解析 POSIX TZ 的 "标准名±时[:分[:秒]]"
// 前缀并应用标准偏移；DST 名及其偏移按 0 处理（与本机配置等价）。
// gmtime_r/mktime/strftime 仍用 libc。
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/reent.h>

// POSIX: TZ="STD+hh" 表示 UTC-hh（偏移方向与直觉相反）
static long tzOffsetSeconds() {
    const char* tz = getenv("TZ");
    if (!tz || !*tz) return 0;
    const char* p = tz;
    while ((char)((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) && *p) ++p;
    if (p == tz) return 0;                       // 无标准名 -> UTC
    if (*p != '+' && *p != '-' && (*p < '0' || *p > '9')) return 0;
    bool neg = (*p == '-');
    if (*p == '+' || *p == '-') ++p;
    long h = 0, m = 0, s = 0;
    h = atol(p);
    while (*p >= '0' && *p <= '9') ++p;
    if (*p == ':') {
        m = atol(++p);
        while (*p >= '0' && *p <= '9') ++p;
        if (*p == ':') {
            s = atol(++p);
        }
    }
    long off = h * 3600 + m * 60 + s;
    return neg ? off : -off;
}

// tzset 系列: 空实现 —— 本文件的 localtime_r 每次调用直接读 TZ 环境变量,
// 不依赖 newlib tzset 预解析状态。此空实现切断 tzset_r->siscanf->
// svfiscanf (~11KB) 的链接链。Arduino setTimeZone() 会调用 tzset()。
extern "C" void _tzset_unlocked_r(struct _reent*) {}
extern "C" void _tzset_unlocked(void) {}
extern "C" void _tzset_r(struct _reent*) {}
extern "C" void tzset(void) {}

extern "C" struct tm* localtime_r(const time_t* timep, struct tm* result) {
    long off = tzOffsetSeconds();
    time_t t = *timep + (time_t)off;
    time_t days = t / 86400;
    time_t rem = t % 86400;
    if (rem < 0) { rem += 86400; --days; }

    result->tm_hour = (int)(rem / 3600);
    result->tm_min = (int)((rem % 3600) / 60);
    result->tm_sec = (int)(rem % 60);

    // civil_from_days (Howard Hinnant 算法), days 自 1970-01-01
    long z = (long)days + 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long y = yoe + era * 400;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    long d = doy - (153 * mp + 2) / 5 + 1;
    long mth = mp < 10 ? mp + 3 : mp - 9;
    y += (mth <= 2);
    result->tm_year = (int)(y - 1900);
    result->tm_mon = (int)(mth - 1);
    result->tm_mday = (int)d;

    result->tm_wday = (int)((days + 4) % 7);     // 1970-01-01 = 周四
    if (result->tm_wday < 0) result->tm_wday += 7;
    // yday: 从当年 1 月 1 日
    static const int cum[13] = {0,31,59,90,120,151,181,212,243,273,304,334,365};
    bool leap = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
    int yd = cum[mth - 1] + (int)d - 1 + ((leap && mth > 2) ? 1 : 0);
    result->tm_yday = yd;
    result->tm_isdst = 0;
    return result;
}
