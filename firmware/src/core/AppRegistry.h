// ============================================================
// 文件: firmware/src/core/AppRegistry.h
// 用途: 应用注册表（对应 core/app_manager.py + apps/registry.py）。
// 转换思路（这是 Python→C++ 最关键的一处架构替换）:
//   Python 版靠运行时 import + 模块卸载做"按需加载省 RAM"；
//   C++ 编译型固件里所有页面直接编进 flash（静态单例），
//   AppRegistry 退化为一张 flash 常量表 + 工厂函数指针：
//     - create(i) 返回单例指针，零堆分配、零泄漏（满足约束3）；
//     - 安全模式仅暴露 Settings/About（与 _SAFE_APPS 一致）；
//     - 图标在编译期生成（IconsData.h），不再运行时绘制。
// ============================================================
#pragma once
#include <Arduino.h>
#include "ui/Icons.h"
#include "core/PolaPage.h"
#include "core/Lang.h"

namespace pola {

struct AppInfo {
    const char* name;            // 内部名(英文, 用于事件/匹配)
    const char* nameZh;          // 桌面显示名(中文, 当前语言为中文时显示)
    const char* version;
    IconId icon;
    PolaPage* (*factory)();      // 返回静态单例
};

// 完整应用表（定义于 AppRegistry.cpp；extern 声明使其具外部链接，
// 供 HomePage 等需要遍历全部应用的模块使用）
extern const AppInfo g_appTable[];
extern const uint8_t g_appCountAll;

// 应用显示名（跟随语言: 中文显示 nameZh, 英文显示 name）
inline const char* appName(const AppInfo& info) {
    return lang::current ? info.nameZh : info.name;
}

class AppRegistry {
public:
    // safeMode=true 时只装载 Settings + About（对应 load_safe_apps）
    void load(bool safeMode);

    uint8_t count() const { return count_; }
    const AppInfo& at(uint8_t i) const { return table_[i]; }
    PolaPage* create(uint8_t i) const {
        return (i < count_) ? table_[i].factory() : nullptr;
    }
    int8_t findName(const char* name) const {
        for (uint8_t i = 0; i < count_; ++i)
            if (strcmp(table_[i].name, name) == 0) return (int8_t)i;
        return -1;
    }

    // 按使用频率重建排序视图; 内部节流: 顺序未变化时不改写
    // (避免每次退出应用都抖动桌面)。返回顺序是否实际变化。
    bool rebuildSorted(const struct SystemContext& ctx);
    const AppInfo* sortedTable() const { return sorted_; }
    const AppInfo& sorted(uint8_t k) const { return sorted_[k]; }
    uint8_t sortedId(uint8_t k) const { return sortedId_[k]; }
    uint8_t sortedCount() const { return visibleCount_; }
    // 核心应用: 基础固件集, 恒可见(掩码由 load() 按名称解析)
    bool isCore(uint8_t i) const { return (coreMask_ >> i) & 1; }
    PolaPage* createSorted(uint8_t k) const {
        return (k < count_) ? sorted_[k].factory() : nullptr;
    }

    // 应用懒加载: 归档应用首次启动时才初始化(省RAM/Flash访问)
    bool isArchived(uint8_t i) const { return (archivedMask_ >> i) & 1; }
    void setArchivedMask(uint32_t mask) { archivedMask_ = mask; }
    // 标记应用为已访问(从归档中恢复)
    void markAccessed(uint8_t i) { archivedMask_ &= ~(1UL << i); }

private:
    const AppInfo* table_ = nullptr;
    uint8_t count_ = 0;
    AppInfo sorted_[32] = {};
    uint8_t sortedId_[32] = {};
    uint8_t visibleCount_ = 0;   // 非 hidden 应用数(桌面数量)
    uint32_t coreMask_ = 0;      // bit i = 核心应用(永不归档)
    uint32_t hiddenMask_ = 0;    // bit i = 不出现在桌面(About 等)
    uint32_t archivedMask_ = 0;  // bit i = 已归档(懒加载)
};

} // namespace pola