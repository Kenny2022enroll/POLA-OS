// ============================================================
// 文件: firmware/src/services/WifiScan.h
// 用途: 共享 WiFi 扫描 —— 异步扫描 + 去重(保留最强 RSSI) + 信号降序。
//   从 NetworkPage 抽出, 供 Network 与首启引导(OnboardingPage)复用。
// 异步化(修复"扫描卡死"): 同步 scanNetworks() 会阻塞内核 1-3s(全信
//   道), 且旧版扫描前先 WiFi.disconnect() 会杀掉当前连接、与开机自
//   动重连互相打架 —— 表现为扫描时系统卡死。现改为 startAsync() 启动
//   + poll() 每帧收割, 超时兜底; 扫描期间不再主动断开连接。
// ============================================================
#pragma once
#include <Arduino.h>
#include <WiFi.h>

namespace pola {
namespace wifiscan {

static constexpr uint8_t MAX_RESULTS = 12;
static constexpr uint32_t SCAN_TIMEOUT_MS = 9000;

struct ScanItem { char ssid[14]; int32_t rssi; bool secured; };

// 启动异步扫描(立即返回, 不阻塞内核)
inline void startAsync() {
    WiFi.scanDelete();
    WiFi.scanNetworks(true /*async*/);
}

// 收割扫描结果: -1=仍在进行, -2=超时, >=0=完成(已去重降序填充)
inline int poll(ScanItem* results, uint8_t maxResults, uint32_t t0) {
    int n = WiFi.scanComplete();
    if (n < 0) {                            // RUNNING / FAILED / IDLE
        return (millis() - t0 > SCAN_TIMEOUT_MS) ? -2 : -1;
    }
    uint8_t count = 0;
    for (int i = 0; i < n && count < maxResults; ++i) {
        String ssid = WiFi.SSID(i);
        if (!ssid.length()) continue;               // 跳过隐藏网络
        int32_t rssi = WiFi.RSSI(i);
        int8_t found = -1;
        for (uint8_t j = 0; j < count; ++j)
            if (!strcmp(results[j].ssid, ssid.c_str())) { found = j; break; }
        if (found >= 0) {
            if (rssi > results[found].rssi) {
                results[found].rssi = rssi;
                results[found].secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
            }
        } else {
            ScanItem& it = results[count];
            strncpy(it.ssid, ssid.c_str(), sizeof(it.ssid) - 1);
            it.ssid[sizeof(it.ssid) - 1] = 0;
            it.rssi = rssi;
            it.secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
            count++;
        }
    }
    WiFi.scanDelete();
    // 插入排序按 RSSI 降序
    for (uint8_t i = 1; i < count; ++i) {
        ScanItem key = results[i];
        int8_t j = i - 1;
        while (j >= 0 && results[j].rssi < key.rssi) {
            results[j + 1] = results[j]; --j;
        }
        results[j + 1] = key;
    }
    return count;
}

// RSSI → 信号格数(1..4), 供列表右侧 signalBars 绘制
inline int signalBars(int32_t rssi) {
    return rssi >= -50 ? 4 : rssi >= -60 ? 3
         : rssi >= -70 ? 2 : rssi >= -80 ? 1 : 0;
}

} // namespace wifiscan
} // namespace pola
