// ============================================================
// 文件: firmware/src/services/Heartbeat.h
// 用途: 匿名舰队遥测心跳(模式5) —— 订阅计费与活跃设备数的依据。
// 隐私约束(教育市场红线):
//   * 默认关闭(config "telemetry"), 须用户在 设置→高级→Beat 显式打开
//   * 不发送原始 MAC —— 发送 SHA-256(MAC) 前 8 字节的十六进制,
//     不可逆推设备; 不含位置/文件/应用内容
//   * 目标 URL 由用户配置(自建/托管均可), 6 小时一跳, 仅开机 60s 后
// 数据形态: POST <url>  JSON {"id","v","b","up_h","beat"}
// ============================================================
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include "core/Crypto.h"
#include "core/PolaOS.h"
#include "config.h"

namespace pola {
namespace heartbeat {

static const uint32_t FIRST_DELAY_MS = 60000;        // 开机 60s 后第一跳
static const uint32_t INTERVAL_MS    = 6UL * 3600UL * 1000UL;

// 解析 "http://host:port/path" / "host:port/path"
inline bool parseUrl(const char* url, char* host, size_t hcap,
                     uint16_t& port, char* path, size_t pcap) {
    if (strncmp(url, "http://", 7) == 0) url += 7;
    const char* slash = strchr(url, '/');
    const char* colon = strchr(url, ':');
    size_t hlen = slash ? (size_t)(slash - url) : strlen(url);
    if (hlen == 0 || hlen >= hcap) return false;
    memcpy(host, url, hlen);
    host[hlen] = 0;
    port = 80;
    if (colon && colon < url + hlen)
        port = (uint16_t)atoi(colon + 1);
    snprintf(path, pcap, "%s", slash ? slash : "/");
    return true;
}

// 核0 后台任务: 组包 + POST, 失败静默(遥测绝不能打扰用户)
inline void beatTask(void*) {
    SystemContext& c = PolaOS::instance().ctx();
    char url[80] = "";
    c.config.telemetryUrl(url, sizeof(url));
    char host[48];
    uint16_t port;
    char path[32];
    if (!parseUrl(url, host, sizeof(host), port, path, sizeof(path)))
        vTaskDelete(nullptr);

    uint8_t mac[6], idHash[32];
    crypto::deviceIdBytes(mac);
    crypto::sha256(mac, 6, idHash);
    char idHex[17];
    crypto::bytesToHex(idHash, 8, idHex);

    char body[128];
    snprintf(body, sizeof(body),
             "{\"id\":\"%s\",\"v\":\"%s\",\"b\":\"%s\",\"up_h\":%lu}",
             idHex, cfg::VERSION, cfg::BUILD,
             (unsigned long)(millis() / 3600000UL));

    WiFiClient cl;
    cl.setTimeout(8);
    if (!cl.connect(host, port)) vTaskDelete(nullptr);
    cl.printf("POST %s HTTP/1.0\r\nHost: %s:%u\r\n"
              "Content-Type: application/json\r\n"
              "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
              path, host, port, (int)strlen(body), body);
    cl.flush();
    delay(200);                       // 留出响应时间即可, 不读不校验
    cl.stop();
    vTaskDelete(nullptr);
}

// 内核每帧调用; 内部节流, 实际工作丢给核0 一次性任务
inline void pump() {
    static uint32_t nextBeat = FIRST_DELAY_MS;
    SystemContext& c = PolaOS::instance().ctx();
    if (!c.config.telemetry()) return;
    if (WiFi.status() != WL_CONNECTED) return;
    uint32_t now = millis();
    if ((int32_t)(now - nextBeat) < 0) return;
    nextBeat = now + INTERVAL_MS;
    xTaskCreatePinnedToCore(beatTask, "pola_beat", 4096, nullptr,
                            1, nullptr, 0);
}

} // namespace heartbeat
} // namespace pola
