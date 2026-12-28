// ============================================================
// 文件: firmware/src/core/AppRegistry.cpp
// 用途: 应用注册表实现（对应 apps/registry.py + 频率排序扩展）。
//   表项顺序 = 默认桌面 CoverFlow 顺序; nameZh 为桌面中文名。
//   Tasks 已移出桌面（并入通知中心）; 单款游戏并入"游戏"菜单,
//   桌面只保留一个游戏入口。
//   rebuildSorted(): 按使用频率(次数→最近使用)重建桌面排序视图。
// ============================================================
#include "core/AppRegistry.h"
#include "core/PolaOS.h"
#include "services/Context.h"
#if POLA_EDITION_PRO
// Pro 专属应用(闭源实现, 仅私有仓库 firmware/src/pro/ 存在)。
// 开源侧只出现这两个注册项(名称/图标/工厂) —— 与 ExamCtrl.h 同款
// "契约公开、实现闭源"模式; 社区版构建整段不存在。
#include "pro/ReactionPage.h"
#include "pro/ProCenterPage.h"
#endif
#include "ui/pages/HomePage.h"
#include "ui/pages/TimerPage.h"
#include "ui/pages/PomodoroPage.h"
#include "ui/pages/StopwatchPage.h"
#include "ui/pages/CalculatorPage.h"
#include "ui/pages/DicePage.h"
#include "ui/pages/TallyPage.h"
#include "ui/pages/ConverterPage.h"
#include "ui/pages/ChatPage.h"
#include "ui/pages/NotepadPage.h"
#include "ui/pages/GameMenuPage.h"
#include "ui/pages/WeatherPage.h"
#include "ui/pages/FileManagerPage.h"
#include "ui/pages/StorePage.h"
#include "ui/pages/SnakePage.h"
#include "ui/pages/Game2048Page.h"
#include "ui/pages/DicePage.h"
#include "ui/pages/TallyPage.h"
#include "ui/pages/ConverterPage.h"
#include "ui/pages/ChatPage.h"
#include "ui/pages/SettingsPage.h"
#include "ui/pages/AboutPage.h"
#include "ui/pages/CompassPage.h"
#include "ui/pages/MetalPage.h"
#include "ui/pages/AssistantPage.h"
#include "ui/pages/StockPage.h"
#include "ui/pages/StreetPage.h"
#include "ui/pages/CalendarPage.h"
#include "ui/pages/TodoPage.h"
#include "ui/pages/BookPage.h"
#include "ui/pages/DictPage.h"
#include "ui/pages/MazePage.h"
#include "ui/pages/TunnelPage.h"
#include "ui/pages/AstroPage.h"
#include "ui/pages/BrowserPage.h"
#include "ui/pages/MusicPage.h"

namespace pola {

// 每项: 内部名 / 中文名 / 版本 / 图标 / 工厂（返回静态单例）
// Pro 零售版: 表首追加两个社区版没有的专属应用(闭源实现) ——
//   反应大师(独占小游戏) / Pro 中心(授权与独占功能入口)。
const AppInfo g_appTable[] = {
#if POLA_EDITION_PRO
    {"Reaction",  "反应大师", "1.0", (IconId)ICON_PRO_REACTION,
     []() -> PolaPage* { return &pro::ReactionPage::instance(); }},
    {"ProCenter", "Pro 中心", "1.0", (IconId)ICON_PRO_CENTER,
     []() -> PolaPage* { return &pro::ProCenterPage::instance(); }},
#endif
    {"Timer",     "计时器", "0.3", ICON_TIMER,    []() -> PolaPage* { return &TimerPage::instance(); }},
    {"Pomo",      "专注钟", "0.1", ICON_POMO,    []() -> PolaPage* { return &PomodoroPage::instance(); }},
    {"Stopwatch", "秒表",   "0.2", ICON_STOPWATCH,[]() -> PolaPage* { return &StopwatchPage::instance(); }},
    {"Calc",      "计算器", "0.1", ICON_CALC,     []() -> PolaPage* { return &CalculatorPage::instance(); }},
    {"Notes",     "便签",   "0.2", ICON_NOTES,    []() -> PolaPage* { return &NotepadPage::instance(); }},
    {"Games",     "游戏",   "0.2", ICON_GAME,     []() -> PolaPage* { return &GameMenuPage::instance(); }},
    {"Snake",     "贪吃蛇", "0.1", ICON_SNAKE,    []() -> PolaPage* { return &SnakePage::instance(); }},
    {"2048",      "2048",   "0.1", ICON_2048,     []() -> PolaPage* { return &Game2048Page::instance(); }},
    {"Dice",      "骰子",   "0.1", ICON_DICE,     []() -> PolaPage* { return &DicePage::instance(); }},
    {"Tally",     "计数器", "0.1", ICON_TALLY,    []() -> PolaPage* { return &TallyPage::instance(); }},
    {"Convert",   "换算",   "0.1", ICON_CONVERT,  []() -> PolaPage* { return &ConverterPage::instance(); }},
    {"Weather",   "天气",   "0.1", ICON_WEATHER,  []() -> PolaPage* { return &WeatherPage::instance(); }},
    {"Files",     "文件",   "0.3", ICON_FILES,    []() -> PolaPage* { return &FileManagerPage::instance(); }},
    {"Network",   "网络",   "0.2", ICON_NETWORK,  []() -> PolaPage* { return &NetworkPage::instance(); }},
    {"Chat",      "通讯",   "0.1", ICON_CHAT,     []() -> PolaPage* { return &ChatPage::instance(); }},
    {"Stock",     "股市",   "0.1", ICON_CHART,    []() -> PolaPage* { return &StockPage::instance(); }},
    {"Street",    "家行街", "0.1", ICON_STORE,    []() -> PolaPage* { return &StreetPage::instance(); }},
    {"Calendar",  "日历",   "0.1", ICON_CAL,      []() -> PolaPage* { return &CalendarPage::instance(); }},
    {"Todo",      "待办",   "0.1", ICON_TODO,     []() -> PolaPage* { return &TodoPage::instance(); }},
    {"Book",      "书架",   "0.1", ICON_BOOK,     []() -> PolaPage* { return &BookPage::instance(); }},
    {"Dict",      "词典",   "0.1", ICON_DICT,     []() -> PolaPage* { return &DictPage::instance(); }},
    {"Maze",      "3D迷宫", "0.1", ICON_CUBE,     []() -> PolaPage* { return &MazePage::instance(); }},
    {"Tunnel",    "3D隧道", "0.1", ICON_TUNNEL,   []() -> PolaPage* { return &TunnelPage::instance(); }},
    {"Astro",     "星际",   "0.1", ICON_ROCKET,   []() -> PolaPage* { return &AstroPage::instance(); }},
    {"Browser",   "浏览器", "0.1", ICON_GLOBE,    []() -> PolaPage* { return &BrowserPage::instance(); }},
    {"Music",     "音乐",   "0.1", ICON_MUSIC,    []() -> PolaPage* { return &MusicPage::instance(); }},

    {"Settings",  "设置",   "0.5", ICON_SETTINGS, []() -> PolaPage* { return &SettingsPage::instance(); }},
    {"About",     "关于",   "0.3", ICON_ABOUT,    []() -> PolaPage* { return &AboutPage::instance(); }},
    {"Assistant", "语音助手", "0.1", ICON_ASSISTANT, []() -> PolaPage* { return &AssistantPage::instance(); }},
};
const uint8_t g_appCountAll = sizeof(g_appTable) / sizeof(g_appTable[0]);

// 全表名称查找(load 时表覆盖前调用; safe 模式下 table_ 只剩 2 项)
static int8_t findInAll(const char* name) {
    for (uint8_t i = 0; i < g_appCountAll; ++i)
        if (strcmp(g_appTable[i].name, name) == 0) return (int8_t)i;
    return -1;
}

void AppRegistry::load(bool safeMode) {
    // 特殊集合按名称解析 —— 旧版用硬编码索引, 应用表增删后曾错位
    // (商店移除后 Settings/About 被误隐藏); 名称寻址不再怕增删。
    coreMask_ = 0;
    hiddenMask_ = 0;
    for (const char* n : {"Files", "Network", "Chat"}) {
        int8_t i = findInAll(n);
        if (i >= 0) coreMask_ |= (1UL << i);
    }
    {   // 不出现在桌面的应用: About 由设置进入; 单款游戏并入"游戏"
        // 菜单(GameMenuPage 直连页面单例, 不经桌面图标); Network 并入
        // 设置→网络(桌面不再保留独立入口)
        for (const char* n : {"About", "Snake", "2048", "Dice",
                              "Maze", "Tunnel", "Astro", "Network"}) {
            int8_t i = findInAll(n);
            if (i >= 0) hiddenMask_ |= (1UL << i);
        }
    }
    // 音乐App: 仅在检测到拓展板(带扬声器)时显示
    if (!MusicPage::extBoardDetected()) {
        int8_t i = findInAll("Music");
        if (i >= 0) hiddenMask_ |= (1UL << i);
    }
    if (safeMode) {
        // 安全模式: 表覆盖为 Settings+About 两个可见项
        static AppInfo safeTable[2];
        const char* safeNames[2] = {"Settings", "About"};
        for (uint8_t i = 0; i < 2; ++i) {
            int8_t id = findInAll(safeNames[i]);
            safeTable[i] = g_appTable[id >= 0 ? id : 0];
        }
        table_ = safeTable;
        count_ = 2;
    } else {
        table_ = g_appTable;
        count_ = g_appCountAll;
    }
    rebuildSorted(os().ctx());
    HomePage::instance().bindCount(visibleCount_);
}

// 桌面排序已禁用: 始终按注册表定义顺序排列，不再根据使用频率自动重排。
bool AppRegistry::rebuildSorted(const SystemContext& ctx) {
    if (!table_) return false;
    (void)ctx;   // 保留参数兼容性
    AppInfo tmpSorted[32];
    uint8_t tmpId[32];
    uint8_t vis = 0;
    for (uint8_t i = 0; i < count_; ++i) {
        bool hidden = (hiddenMask_ >> i) & 1;
        bool archived = (!isCore(i))
                     && ((ctx.archivedMask >> i) & 1);
        if (hidden || archived) continue;   // 归档: 仅 APP 库可见
        tmpSorted[vis] = table_[i];
        tmpId[vis] = i;
        vis++;
    }
    bool changed = (vis != visibleCount_)
                || memcmp(tmpId, sortedId_, vis) != 0;
    if (changed) {
        memcpy(sorted_, tmpSorted, sizeof(AppInfo) * vis);
        memcpy(sortedId_, tmpId, vis);
        visibleCount_ = vis;
    }
    return changed;
}

} // namespace pola