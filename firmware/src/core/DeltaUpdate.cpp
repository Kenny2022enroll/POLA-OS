// ============================================================
// 文件: firmware/src/core/DeltaUpdate.cpp
// 用途: 块级增量 OTA 服务实现（协议见 DeltaUpdate.h）。
// ============================================================
#include "core/DeltaUpdate.h"
#include "core/PolaOS.h"
#include "core/Crypto.h"
#include "core/OtaHealth.h"
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include "core/MiniMD5.h"
#include "core/MiniParse.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>

namespace pola {

// 增量更新进度 —— 核0 deltaTask 写入, 核1 渲染循环读取
volatile bool  deltaActive   = false;
volatile uint8_t deltaProgress = 255;   // 255=空闲, 0-100=进度
volatile uint8_t fwCheckResult = 0;     // 0=空闲, 1=检查中, 2=已最新, 3=有新版本, 10=等确认
char g_otaChangelog[512] = {};          // OTA 更新日志(服务器下发, UI展示)

// 暂存待确认的服务器地址, confirmFirmwareUpdate 使用
static char g_pendingSrv[64] = {};

namespace {

constexpr uint32_t BLOCK = 4096;
constexpr uint16_t LISTEN_PORT = 3233;

void md5_hex(const uint8_t* data, size_t len, char out[33]) {
    unsigned char digest[16];
    MiniMD5::compute(data, len, digest);
    for (int i = 0; i < 16; ++i) sprintf(out + i * 2, "%02x", digest[i]);
    out[32] = 0;
}

// 目标分区每块哈希流式发送
void sendHashes(WiFiClient& c, const esp_partition_t* part, uint32_t blocks) {
    static uint8_t buf[BLOCK];
    char hex[33];
    for (uint32_t i = 0; i < blocks; ++i) {
        esp_partition_read(part, i * BLOCK, buf, BLOCK);
        md5_hex(buf, BLOCK, hex);
        c.print(hex);
    }
}

// 读一行文本命令 (以\n结束, 最长 64)。
// 注意: WiFiServer::accept 出来的 socket 是非阻塞模式 —— 无数据时
// read() 立即返回 -1, 不代表断连, 必须在线时自旋等待; timeoutMs 是
// 唯一真正的退出条件 (另外 WiFiClient::setTimeout 参数是秒, 不能用
// 它实现毫秒级超时)。
bool readLine(WiFiClient& c, char* out, size_t cap, uint32_t timeoutMs) {
    uint32_t start = millis();
    size_t n = 0;
    while (n < cap - 1) {
        int b = c.read();
        if (b < 0) {
            if (!c.connected() || millis() - start >= timeoutMs)
                return false;
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        if (b == '\n') { out[n] = 0; return true; }
        out[n++] = (char)b;
    }
    out[n] = 0;
    return true;
}

// 并发OTA客户端处理: 每个连接独立任务, 支持多设备同时升级
static void handleDeltaClient(void* arg) {
    WiFiClient* pc = (WiFiClient*)arg;
    if (!pc) { vTaskDelete(nullptr); return; }

    char line[64];
    if (!readLine(*pc, line, sizeof(line), 15000) || strcmp(line, "POLA") != 0) {
        pc->stop(); delete pc; vTaskDelete(nullptr); return;
    }

    const esp_partition_t* running = esp_ota_get_running_partition();
    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    if (!target || target == running) { pc->print("ERR\n"); pc->flush(); pc->stop(); delete pc; vTaskDelete(nullptr); return; }

    pc->printf("POLA1 %u %u %u\n", (unsigned)target->address,
              (unsigned)target->size, (unsigned)BLOCK);
    uint32_t blocks = target->size / BLOCK;
    sendHashes(*pc, running, blocks);

    // 已写块位图: 1bit/块, D 校验前将未写块从 running 复制到 target
    uint32_t bitmapWords = (blocks + 31) / 32;
    uint32_t* writtenMap = (uint32_t*)malloc(bitmapWords * 4);
    if (!writtenMap) { pc->stop(); delete pc; vTaskDelete(nullptr); return; }
    memset(writtenMap, 0, bitmapWords * 4);

    // 接收差分块
    bool dirty = false;
    bool abort_ = false;
    uint32_t totalChanged = 0;
    uint32_t receivedBlocks = 0;
    uint8_t imageSig[64];
    bool haveSig = false;
    deltaActive = true;
    deltaProgress = 0;
    while (!abort_) {
        if (!readLine(*pc, line, sizeof(line), 30000)) {
            Serial.printf("[delta] t=%lu session abort: peer closed or "
                          "command timeout (connected=%d)\n",
                          (unsigned long)millis(), (int)pc->connected());
            break;
        }
        if (line[0] == 'Q') { abort_ = true; break; }
        if (line[0] == 'P') {
            const char* q = miniparse::skipWs(line + 1);
            miniparse::parseUInt(q, &totalChanged);
            continue;
        }
        if (line[0] == 'L') {
            // 接收更新日志: "L <日志内容>" (换行符转义为\\n)
            const char* p = miniparse::skipWs(line + 1);
            if (p && *p) {
                // 先存到RAM(供当前会话UI展示)
                strncpy(g_otaChangelog, p, sizeof(g_otaChangelog) - 1);
                g_otaChangelog[sizeof(g_otaChangelog) - 1] = 0;
                // 转义还原: \\n → \n
                for (int i = 0; g_otaChangelog[i]; ++i) {
                    if (g_otaChangelog[i] == '\\' && g_otaChangelog[i+1] == 'n') {
                        memmove(g_otaChangelog + i, g_otaChangelog + i + 2,
                                strlen(g_otaChangelog) - i - 1);
                        g_otaChangelog[i] = '\n';
                    }
                }
                // 保存到NVS(重启后可读)
                os().ctx().config.setString("ota_log", g_otaChangelog);
                Serial.printf("[delta] changelog received (%d bytes)\n",
                              (int)strlen(g_otaChangelog));
            }
            continue;
        }
        if (line[0] == 'S') {
            haveSig = crypto::hexToBytes(miniparse::skipWs(line + 1),
                                         imageSig, 64);
            if (!haveSig) { abort_ = true; break; }
            continue;
        }
        if (line[0] == 'D') {
            deltaProgress = 100;
            char want[33];
            strncpy(want, line + 2, 32); want[32] = 0;
            uint32_t imgSize = 0;
            char md5s[40] = {};
            {
                const char* q = line + 1;
                bool ok = miniparse::matchWs(q, q);
                ok = miniparse::parseUInt(q, &imgSize) && ok;
                ok = miniparse::matchWs(q, q) && ok;
                ok = miniparse::parseToken(q, md5s, sizeof(md5s)) && ok;
                if (!ok) {
                    pc->print("ERR\n"); pc->flush(); free(writtenMap); writtenMap = nullptr; break;
                }
            }
            // 使用动态分配代替static, 避免DRAM溢出
            uint8_t* vbuf = (uint8_t*)malloc(BLOCK);
            if (!vbuf) { pc->print("ERR\n"); pc->flush(); free(writtenMap); writtenMap = nullptr; break; }
            {
                uint32_t imgBlocks = imgSize / BLOCK;
                if (imgBlocks > blocks) imgBlocks = blocks;
                uint32_t copied = 0;
                for (uint32_t i = 0; i < imgBlocks; ++i) {
                    if (!(writtenMap[i / 32] & (1u << (i & 31)))) {
                        esp_partition_read(running, i * BLOCK, vbuf, BLOCK);
                        if (esp_partition_erase_range(target, i * BLOCK, BLOCK) != ESP_OK) {
                            Serial.printf("[delta] erase fail at blk=%u\n", i);
                            pc->print("ERR\n"); pc->flush();
                            abort_ = true; break;
                        }
                        if (esp_partition_write(target, i * BLOCK, vbuf, BLOCK) != ESP_OK) {
                            Serial.printf("[delta] write fail at blk=%u\n", i);
                            pc->print("ERR\n"); pc->flush();
                            abort_ = true; break;
                        }
                        ++copied;
                    }
                }
                if (abort_) { free(vbuf); vbuf = nullptr; free(writtenMap); writtenMap = nullptr; break; }
                if (copied > 0)
                    Serial.printf("[delta] copied %u unchanged blocks from running\r\n", copied);
            }
            MiniMD5::Ctx ctx;
            MiniMD5::start(ctx);
            for (uint32_t off = 0; off < imgSize; off += BLOCK) {
                uint32_t n = (imgSize - off > BLOCK) ? BLOCK : imgSize - off;
                esp_partition_read(target, off, vbuf, n);
                MiniMD5::update(ctx, vbuf, n);
            }
            unsigned char digest[16]; char got[33];
            MiniMD5::finish(ctx, digest);
            for (int i = 0; i < 16; ++i) sprintf(got + i * 2, "%02x", digest[i]);
            got[32] = 0;
            bool verified = (strcmp(got, md5s) == 0);
            if (verified && haveSig) {
                uint8_t hash[32];
                crypto::Sha256Ctx sha;
                sha.start();
                for (uint32_t off = 0; off < imgSize; off += BLOCK) {
                    uint32_t n = (imgSize - off > BLOCK) ? BLOCK
                                                         : imgSize - off;
                    esp_partition_read(target, off, vbuf, n);
                    sha.update(vbuf, n);
                }
                sha.finish(hash);
                verified = crypto::ecdsaVerifyP256(
                    crypto::OTA_SIGN_PUBKEY, hash, imageSig);
            }
            if (verified) {
                pc->print("OK\n");
                pc->flush();
                pc->stop();
                deltaProgress = 255;
                delay(1500);
                otahealth::markSwitch(target->address);
                esp_ota_set_boot_partition(target);
                esp_restart();
            } else {
                pc->print("ERR\n"); pc->flush();
            }
            free(vbuf); vbuf = nullptr;
            break;
        }
        if (line[0] != 'W') { abort_ = true; break; }
        uint32_t off = 0, len = 0;
        {
            const char* q = line + 1;
            miniparse::matchWs(q, q);
            miniparse::parseUInt(q, &off);
            miniparse::matchWs(q, q);
            miniparse::parseUInt(q, &len);
        }
        if (len == 0 || len > BLOCK || off + len > target->size) {
            Serial.printf("[delta] bad W off=%u len=%u, abort\n", off, len);
            abort_ = true; break;
        }
        // 动态分配写缓冲, 避免static占用DRAM
        uint8_t* wbuf = (uint8_t*)malloc(BLOCK);
        if (!wbuf) { Serial.println("[delta] malloc wbuf fail"); abort_ = true; break; }
        if ((uint32_t)pc->readBytes(wbuf, len) != len) {
            Serial.printf("[delta] payload short at off=%u, abort\n", off);
            free(wbuf); abort_ = true; break;
        }
        if (esp_partition_erase_range(target, off, BLOCK) != ESP_OK) {
            Serial.printf("[delta] erase fail at off=%u, abort\n", off);
            pc->print("ERR\n"); pc->flush(); free(wbuf); break;
        }
        if (esp_partition_write(target, off, wbuf, len) != ESP_OK) {
            Serial.printf("[delta] write fail at off=%u, abort\n", off);
            pc->print("ERR\n"); pc->flush(); free(wbuf); break;
        }
        free(wbuf);
        dirty = true;
        ++receivedBlocks;
        {
            uint32_t blkIdx = off / BLOCK;
            writtenMap[blkIdx / 32] |= (1u << (blkIdx & 31));
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        if (totalChanged > 0) {
            uint8_t pct = (uint8_t)(receivedBlocks * 100 / totalChanged);
            if (pct > 100) pct = 100;
            deltaProgress = pct;
        }
    }
    deltaActive = false;
    deltaProgress = 255;
    (void)dirty;
    if (writtenMap) { free(writtenMap); writtenMap = nullptr; }
    pc->stop();
    delete pc;
    vTaskDelete(nullptr);
}

void deltaTask(void*) {
    WiFiServer server(LISTEN_PORT);
    bool bound = false;
    uint32_t lastWifiCheck = 0;
    for (;;) {
        // 周期性检测 WiFi 状态: 断线后重置 bound，等重连后重新 bind。
        // 同 Wi-Fi 下 ESP32 偶发断连，若不 rebind 则旧 socket 作废，
        // server.available() 永远返回空 —— 增量更新彻底失效。
        if (bound && (millis() - lastWifiCheck > 3000)) {
            lastWifiCheck = millis();
            if (WiFi.status() != WL_CONNECTED) {
                server.stop();
                bound = false;
            }
        }
        // 等待网络就绪再绑定 (OTA/增量更新都依赖 WiFi)
        if (!bound) {
            if (WiFi.status() == WL_CONNECTED) {
                server.begin();
                bound = true;
                lastWifiCheck = millis();
            }
            if (!bound) { vTaskDelay(pdMS_TO_TICKS(5000)); continue; }
        }
        WiFiClient* pc = new (std::nothrow) WiFiClient(server.available());
        if (!pc || !*pc) {
            if (pc) delete pc;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        pc->setTimeout(30);

        // 为每个连接创建独立处理任务(并发支持)
        // 优先级2(与主任务相同), 栈6KB, 绑定到核0
        BaseType_t created = xTaskCreatePinnedToCore(
            handleDeltaClient, "pota_client", 6144,
            (void*)pc, 2, nullptr, 0);

        if (created != pdPASS) {
            Serial.println("[delta] fail to create client task");
            pc->stop();
            delete pc;
        }
        // 主任务立即返回, 继续accept下一个连接
    }
}

} // namespace

void startDeltaUpdate() {
    xTaskCreatePinnedToCore(deltaTask, "pola_delta", 6144, nullptr, 2, nullptr, 0);
}

// ---- UDP 发现服务: 接收管理器广播的更新服务器 IP ----
#include <WiFiUdp.h>
#include "services/Context.h"
#include "core/Lang.h"

namespace {

constexpr uint16_t DISCOVERY_PORT = 3234;

void discoveryTask(void*) {
    WiFiUDP udp;
    uint32_t lastBindAttempt = 0;
    bool bound = false;
    for (;;) {
        if (!bound) {
            if (WiFi.status() == WL_CONNECTED && millis() - lastBindAttempt > 3000) {
                if (udp.begin(DISCOVERY_PORT)) {
                    bound = true;
                }
                lastBindAttempt = millis();
            }
            if (!bound) { vTaskDelay(pdMS_TO_TICKS(3000)); continue; }
        }
        if (WiFi.status() != WL_CONNECTED) {
            udp.stop();
            bound = false;
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        int sz = udp.parsePacket();
        if (sz <= 0) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        char buf[64] = {};
        int n = udp.read(buf, sizeof(buf) - 1);
        if (n <= 0) continue;
        buf[n] = 0;

        if (strncmp(buf, "POLASRV ", 8) == 0) {
            const char* ip = buf + 8;
            while (*ip == ' ') ++ip;
            for (int i = strlen(ip) - 1; i >= 0 && isspace(ip[i]); --i)
                ((char*)ip)[i] = 0;
            // 网络安全: 仅在"更新服务器授权窗口"内接受广播。
            // 窗口只在用户于 高级→固件更新 主动录入地址时打开 2 分钟 ——
            // 否则局域网内任何人都能把本机指向恶意固件服务器。
            if (millis() >= os().ctx().updateSrvUnlockUntil) {
                Serial.println("[upd] POLASRV rejected (pairing locked)");
                continue;
            }
            os().ctx().config.setUpdateServer(ip);
            char msg[48];
            snprintf(msg, sizeof(msg), "Update server: %s", ip);
            os().notify(msg);
        }
    }
}

} // namespace

void startDiscoveryListener() {
    xTaskCreatePinnedToCore(discoveryTask, "pola_disc", 4096,
                            nullptr, 1, nullptr, 0);
}

// ---- HTTP 固件检查 & 全量升级（设备主动拉取） ----
#include "services/Context.h"
#include "core/PolaOS.h"
#include <WiFiClient.h>

namespace {

// 简单 HTTP GET: 连接 server:8080, 发送 GET /path, 读取响应体到 buf。
// 返回: >=0=响应体长度, -1=TCP连接超时/不可达, -2=端口拒绝(服务器未运行), -3=HTTP响应异常
int httpGet(const char* server, const char* path, char* buf, size_t bufCap,
            uint32_t timeoutMs = 10000) {
    WiFiClient c;
    c.setTimeout(timeoutMs / 1000);

    // 重试 3 次（WiFi 偶发抖动 / 服务器瞬时繁忙）
    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0) delay(500);

        int connResult = c.connect(server, 8080);
        if (!connResult) {
            // connect() 返回 0 = 失败。进一步区分:
            // 端口拒绝会很快返回; 超时则需要完整的 TCP 超时（~5s）。
            // 简单启发式: 如果 1.5s 内就返回了 = 被拒绝
            continue;  // 外层循环捕获, 最后一次失败后统一判断
        }

        c.printf("GET %s HTTP/1.0\r\nHost: %s:8080\r\nConnection: close\r\n\r\n",
                 path, server);
        c.flush();

        // 跳过 HTTP 头（到 \r\n\r\n）
        bool headerDone = false;
        uint32_t start = millis();
        while (millis() - start < timeoutMs) {
            if (!c.connected() && !c.available()) break;
            if (c.available()) {
                if (!headerDone) {
                    String line = c.readStringUntil('\n');
                    if (line.length() <= 2) headerDone = true;
                } else {
                    break;
                }
            }
        }
        if (!headerDone) { c.stop(); continue; }

        // 读取响应体
        size_t total = 0;
        while (c.connected() || c.available()) {
            if (c.available()) {
                int b = c.read();
                if (b < 0) break;
                if (total < bufCap - 1) buf[total++] = (char)b;
            }
            if (millis() - start > timeoutMs) break;
        }
        buf[total] = 0;
        c.stop();
        return (int)total;
    }

    // 3 次重试均失败 → 判定失败原因
    c.stop();

    // 快速试探: 用短超时再连一次，看是"拒绝"还是"无响应"
    WiFiClient probe;
    uint32_t t0 = millis();
    int r = probe.connect(server, 8080, 2000);  // 2s 超时
    uint32_t elapsed = millis() - t0;
    probe.stop();

    if (r == 0 && elapsed < 1800) {
        return -2;  // 快速拒绝 → 服务器未运行
    }
    return -1;  // 超时/不可达
}

// 流式 HTTP GET: 下载固件, 每 4KB 写入 OTA 分区, 最后校验 MD5。
// fwSize=0 则从 Content-Length 头读取实际大小。
// 返回 true=成功(即将重启), false=失败。
bool httpDownloadFirmware(const char* server, int32_t& fwSize,
                          const char* expectMd5, uint32_t& lastProgress) {
    WiFiClient c;
    c.setTimeout(30);

    // 3 次重试连接
    for (uint8_t attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0) delay(500);
        if (c.connect(server, 8080)) break;
        if (attempt == 2) return false;
    }

    c.printf("GET /firmware HTTP/1.0\r\nHost: %s:8080\r\nConnection: close\r\n\r\n",
             server);
    c.flush();

    uint32_t start = millis();
    int32_t contentLen = -1;
    while (millis() - start < 10000) {
        if (!c.connected() && !c.available()) break;
        if (c.available()) {
            String line = c.readStringUntil('\n');
            line.trim();
            if (line.length() == 0) break;  // 空行 = 头结束
            if (line.startsWith("Content-Length:")) {
                contentLen = line.substring(15).toInt();
            }
        }
    }
    if (contentLen <= 0 && fwSize <= 0) { c.stop(); return false; }
    if (fwSize <= 0) fwSize = contentLen;

    const esp_partition_t* target = esp_ota_get_next_update_partition(nullptr);
    if (!target) { c.stop(); return false; }

    // 栈缓冲: 仅在 fwchk 任务(9KB 栈)中运行 —— pumpFwCheck 已改走
    // 异步路径, 内核 loopTask 不再承载本帧; DRAM 静态区紧张故不入 .bss
    uint8_t buf[4096];
    uint32_t written = 0;
    uint32_t sectorErased = 0xFFFFFFFF;
    lastProgress = 0;

    // MiniMD5 流式校验
    MiniMD5::Ctx md5Ctx;
    MiniMD5::start(md5Ctx);

    while (written < fwSize) {
        if (millis() - start > 120000) { c.stop(); return false; }  // 2分钟超时
        size_t toRead = (fwSize - written > sizeof(buf)) ? sizeof(buf) : fwSize - written;
        size_t got = 0;
        while (got < toRead) {
            if (!c.connected() && !c.available()) break;
            int n = c.read(buf + got, toRead - got);
            if (n < 0) break;
            got += n;
        }
        if (got == 0) break;

        // 写前擦除 64KB 扇区
        uint32_t sector = written / 0x10000;
        if (sector != sectorErased) {
            esp_partition_erase_range(target, sector * 0x10000, 0x10000);
            sectorErased = sector;
        }

        esp_partition_write(target, written, buf, got);
        MiniMD5::update(md5Ctx, buf, got);
        written += got;

        // 更新进度
        if (fwSize > 0) {
            uint8_t pct = (uint8_t)(written * 100 / fwSize);
            if (pct > 100) pct = 100;
            lastProgress = pct;
            deltaProgress = pct;  // 同步到全局变量供 UI 显示
        }
    }
    c.stop();

    if (written < fwSize) return false;

    // 校验 MD5
    if (expectMd5 && expectMd5[0]) {
        unsigned char digest[16]; char gotMd5[33];
        MiniMD5::finish(md5Ctx, digest);
        for (int i = 0; i < 16; ++i) sprintf(gotMd5 + i * 2, "%02x", digest[i]);
        gotMd5[32] = 0;
        if (strcmp(gotMd5, expectMd5) != 0) return false;
    }

    // 镜像验签(模式4): 服务器同时提供 /firmware.sig 时强制验证,
    // 验证失败不切换。老服务器无 .sig → 维持原行为(仅 md5);
    // 但 otaRequireSig 开启后无签名 = 拒绝切换(供应链防护)。
    {
        char sigBuf[160] = {};
        int sl = httpGet(server, "/firmware.sig", sigBuf, sizeof(sigBuf));
        bool sigValid = false;
        if (sl > 0) {
            const char* p = sigBuf;
            while (*p == ' ' || *p == '\n' || *p == '\r') ++p;
            uint8_t sig[64], hash[32];
            if (crypto::hexToBytes(p, sig, 64)) {
                crypto::Sha256Ctx sha;
                sha.start();
                static uint8_t vb[4096];
                for (uint32_t off = 0; off < fwSize; off += sizeof(vb)) {
                    uint32_t n = (fwSize - off > sizeof(vb)) ? sizeof(vb)
                                                             : fwSize - off;
                    esp_partition_read(target, off, vb, n);
                    sha.update(vb, n);
                }
                sha.finish(hash);
                if (!crypto::ecdsaVerifyP256(crypto::OTA_SIGN_PUBKEY,
                                             hash, sig))
                    return false;
                sigValid = true;
            }
        }
        if (os().ctx().config.otaRequireSig() && !sigValid) {
            Serial.println("[upd] signature required but missing");
            return false;
        }
    }

    otahealth::markSwitch(target->address);   // 启动健康挂起(自动回滚)
    esp_ota_set_boot_partition(target);
    return true;
}

} // namespace

bool checkFirmwareUpdate(const char* serverIp) {
    fwCheckResult = 1;  // 检查中
    char srv[64] = {};
    if (serverIp && serverIp[0]) {
        strncpy(srv, serverIp, sizeof(srv) - 1);
    } else {
        os().ctx().config.updateServer(srv, sizeof(srv));
    }
    if (!srv[0]) { fwCheckResult = 4; return false; }

    if (WiFi.status() != WL_CONNECTED) { fwCheckResult = 5; return false; }

    char verLine[128] = {};
    int len = httpGet(srv, "/version", verLine, sizeof(verLine));
    if (len < 0) {
        // -2 = 端口拒绝(服务器未运行) → 试探 3233 端口是否可达
        if (len == -2) {
            WiFiClient probe;
            if (probe.connect(srv, 3233, 2000)) {
                probe.stop();
                fwCheckResult = 9;  // 服务器未运行(3233可达 → 请启动固件服务器)
            } else {
                probe.stop();
                fwCheckResult = 6;  // 均不可达
            }
        } else {
            fwCheckResult = 6;  // 超时/不可达
        }
        return false;
    }

    char remoteVer[64] = {};
    if (strncmp(verLine, "POLA ", 5) == 0) {
        strncpy(remoteVer, verLine + 5, sizeof(remoteVer) - 1);
        for (int i = strlen(remoteVer) - 1; i >= 0 && isspace(remoteVer[i]); --i)
            remoteVer[i] = 0;
    } else {
        fwCheckResult = 7; return false;
    }

    if (strcmp(remoteVer, cfg::BUILD) == 0) { fwCheckResult = 2; return false; }

    // 发现新版本: 先拉取 /changelog 展示给用户, 等确认后再下载
    fwCheckResult = 10;
    strncpy(g_pendingSrv, srv, sizeof(g_pendingSrv) - 1);
    g_pendingSrv[sizeof(g_pendingSrv) - 1] = 0;

    int clLen = httpGet(srv, "/changelog", g_otaChangelog, sizeof(g_otaChangelog));
    if (clLen <= 0) {
        snprintf(g_otaChangelog, sizeof(g_otaChangelog), "%s %s -> %s",
                 tr("New version available", "发现新版本"), cfg::BUILD, remoteVer);
    }
    return true;
}

void confirmFirmwareUpdate() {
    if (!g_pendingSrv[0]) { fwCheckResult = 0; return; }
    fwCheckResult = 11;
    deltaActive = true;
    deltaProgress = 0;

    xTaskCreatePinnedToCore(
        +[](void*) {
            int32_t fwSize = 0;
            uint32_t progress = 0;
            bool ok = httpDownloadFirmware(g_pendingSrv, fwSize, nullptr, progress);
            g_pendingSrv[0] = 0;

            if (ok) {
                deltaProgress = 255;  // 显示 Restarting...
                delay(1500);          // 给渲染帧时间展示提示，请勿关机
                deltaActive = false;
                esp_restart();
            } else {
                deltaActive = false;
                deltaProgress = 255;
            }
            fwCheckResult = 8;
            vTaskDelete(nullptr);
        },
        "fwdl", 9216, nullptr, 1, nullptr, 1);
}

void startFirmwareCheck() {
    static volatile bool busy = false;
    if (busy) return;
    // 12KB: httpDownloadFirmware 的下载循环帧 + String 头解析余量
    busy = true;
    if (xTaskCreatePinnedToCore(
            +[](void*) {
                checkFirmwareUpdate();
                busy = false;
                vTaskDelete(nullptr);
            },
            "fwchk", 9216, nullptr, 1, nullptr, 1) != pdPASS) {
        busy = false;   // 创建失败不占锁
    }
}

void pumpFwCheck(uint32_t intervalMs) {
    static uint32_t lastCheck = 0;
    if (intervalMs == 0)
        intervalMs = (uint32_t)os().ctx().config.updateAutoMs();
    if (intervalMs == 0) return;  // 0=禁用自动检查
    uint32_t now = millis();
    if ((int32_t)(now - lastCheck) < (int32_t)intervalMs) return;
    lastCheck = now;

    // 必须走异步任务: 下载路径有 4KB 级栈帧, 在内核 loopTask(8KB)上
    // 直接跑会击穿内核栈 —— 手动入口(Settings)本就走 startFirmwareCheck
    startFirmwareCheck();
}

} // namespace pola