// ============================================================
// 文件: firmware/src/hal/Mic.h
// 用途: 板载模拟 MEMS 麦克风录音（对应 Python 版被裁剪的
//   devlib 声音传感器；官方 mpython.py:757 sound = ADC(Pin(36))）。
// 实现: ESP32 经典款无数字麦/无 codec → 走 I2S0 内置 ADC 模式
//   （I2S_MODE_ADC_BUILT_IN + i2s_set_adc_mode），DMA 连续采样，
//   比轮询 analogRead 抗 WiFi 任务抖动。必须用 ADC1 通道
//   （GPIO36）—— ADC2 与 WiFi 互斥。
// 硬件损耗策略（零 Flash 磨损）: 录音**只进 RAM**，不写 LittleFS
//   —— WAV 一次性 heap_caps_malloc 分配，上传后立即释放。
//   8kHz 采样 × 最长 6s ≈ 47KB（电话音质，云端/局域网 ASR 均内部
//   重采样，短命令识别足够）。
// 存储（分块链式）: 单一 47KB 连续块在碎片化堆上经常拿不到（实测
//   最大连续块仅 ~25KB）→ WAV 拆成 4KB 链式小块按需增长，把"最大
//   连续块"约束弱化为"碎片总和"约束；中途分配失败只是缩短录音，
//   不再整段作废。
// VAD（真实时钟）: 实测 I2S-ADC 数据到达速率远高于标称采样率，
//   按"每块采样数折算静音时长"会把 0.4s 真实停顿放大成 2s"静音"
//   提前切断说话 → 改为按墙钟计静音（最后一次有声至今）。
// 信号链: 12bit 原始值 → DC 跟踪去除偏置 → 块级自适应增益(AGC)
//   → 8bit unsigned PCM。
// 约束: record() 阻塞，只允许核0 worker 任务调用；录音期间置
//   PolaOS::sensorsFrozen 暂停 ADC1 上的光感/电池轮询（由页面负责）。
// ============================================================
#pragma once
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <driver/i2s.h>
#include "config.h"

namespace pola {

class MicRecorder {
public:
    // 实时状态（跨核快照，页面渲染波形用）
    volatile uint8_t level = 0;    // 实时音量 0..15
    volatile uint32_t recMs = 0;   // 已录时长
    volatile bool stopReq = false; // 外部请求停止（页面 T+H 置位）
    volatile bool noMem = false;   // 连首块都分配不到时置位

    MicRecorder() = default;
    ~MicRecorder() { freeWav(); }
    MicRecorder(const MicRecorder&) = delete;
    MicRecorder& operator=(const MicRecorder&) = delete;

    // 阻塞录音 → RAM 中的完整 WAV。返回 true=录到有效语音；
    // false=静音超时/无语音/内存不足（缓冲已释放）。
    bool record() {
        freeWav();
        recMs = 0; level = 0; noMem = false;
        // 录音时长上限按空闲堆总量收缩(500ms 档位, 最低 2s)。分块
        // 存储下约束是碎片总和而非最大连续块; 留 6KB 余量给网络/栈
        size_t avail = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        uint32_t maxMs = avail > WAV_HEADER_LEN + 6144
            ? (uint32_t)(avail - WAV_HEADER_LEN - 6144) * 1000
              / cfg::MIC_SAMPLE_HZ
            : 0;
        if (maxMs > cfg::MIC_MAX_MS) maxMs = cfg::MIC_MAX_MS;
        maxMs = maxMs / 500 * 500;

        // 首块(含 44B WAV 头); 连首块都拿不到才是真"内存不足"
        head_ = (WavBlock*)malloc(sizeof(WavBlock));
        if (!head_) { noMem = true; return false; }
        head_->next = nullptr; head_->len = 0;
        tail_ = head_;
        writeWavHeader(head_->data, 0);     // 先占位, 录完回填真实长度
        size_t filled = WAV_HEADER_LEN;     // 已写流字节(头+PCM)

        i2s_config_t icfg = {};
        icfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX
                                 | I2S_MODE_ADC_BUILT_IN);
        icfg.sample_rate = cfg::MIC_SAMPLE_HZ;
        icfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
        icfg.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
        icfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
        icfg.dma_buf_count = 8;
        icfg.dma_buf_len = 256;              // 每缓冲 256 采样（32ms@8kHz）
        icfg.use_apll = false;
        if (i2s_driver_install(I2S_NUM_0, &icfg, 0, nullptr) != ESP_OK) {
            freeWav(); return false;
        }
        i2s_set_adc_mode(ADC_UNIT_1, ADC1_CHANNEL_0);   // GPIO36 = ADC1_CH0
        i2s_adc_enable(I2S_NUM_0);

        bool got = false;
        {
            int32_t dc = 2048;               // DC 偏置跟踪（EMA）
            int32_t gain = 512;              // 定点增益 ×(gain/256)，钳位收敛
            uint16_t raw[256];
            bool hadSpeech = false;
            uint32_t t0 = millis();
            uint32_t lastLoudMs = t0;        // 最后一次有声的墙钟时刻
            bool heapOut = false;            // 追加新块失败 → 就地停录

            // 输入速率校准: ESP32 的 I2S-ADC 实际采样率与配置值严重
            // 不符(实测 ~5.4x@8kHz, 时钟分频粒度所致) → 先按 6x 假设
            // 抽点, 用开头 250ms 实测到达速率校正。校正后无论硬件以
            // 多少倍速到达, 输出恒为实时 8kHz(时长/音调均正确)。
            uint32_t inRate = (uint32_t)cfg::MIC_SAMPLE_HZ * 6;
            uint32_t calT0 = 0, calSamples = 0;
            bool calibrated = false;

            for (;;) {
                size_t br = 0;
                i2s_read(I2S_NUM_0, raw, sizeof(raw), &br,
                         pdMS_TO_TICKS(200));
                int n = (int)(br / 2);
                if (n == 0) {
                    if (millis() - t0 > maxMs + 1000) break;
                    continue;
                }
                if (!calibrated) {           // 速率校准窗口
                    if (!calT0) calT0 = millis();
                    calSamples += n;
                    uint32_t dt = millis() - calT0;
                    if (dt >= 250 && calSamples > 500) {
                        inRate = calSamples * 1000 / dt;
                        calibrated = true;
                        Serial.printf("[mic] adc in=%luHz (cfg %u)\n",
                                      inRate, cfg::MIC_SAMPLE_HZ);
                    }
                }

                // 抽点(Bresenham: 目标输出 8kHz) + DC 去偏 + 峰值统计。
                // 保留决策记录进位图, 写入趟按同一位图复现
                uint32_t acc = 0;
                uint8_t keep[32] = {};       // 256 bit
                int bmax = 1;
                for (int i = 0; i < n; ++i) {
                    acc += cfg::MIC_SAMPLE_HZ;
                    if (acc < inRate) continue;
                    acc -= inRate;
                    keep[i >> 3] |= (uint8_t)(1u << (i & 7));
                    int v = raw[i] & 0x0FFF;
                    dc += (v - dc) >> 6;
                    int d = v - dc;
                    if (d < 0) d = -d;
                    if (d > bmax) bmax = d;
                }
                // AGC: 峰值映射到 8bit ±96，增益范围 ×0.25..×16，平滑收敛
                int32_t want = (int32_t)(96 << 8) / bmax;
                if (want < 64) want = 64;
                if (want > 4096) want = 4096;
                gain += (want - gain) >> 2;
                level = (uint8_t)((bmax * gain >> 8) / 20);
                if (level > 15) level = 15;

                // VAD: 静音 = 最后一次有声以来的墙钟时长
                if (bmax > MIC_VAD_THRESH_RAW) {
                    hadSpeech = true;
                    lastLoudMs = millis();
                }
                bool longQuiet = hadSpeech
                    && (millis() - lastLoudMs >= cfg::MIC_SILENCE_MS);

                // 转换 8bit（带 AGC，削波钳位）直接写入 RAM
                for (int i = 0; i < n; ++i) {
                    if (!(keep[i >> 3] & (1u << (i & 7)))) continue;
                    int d = (int)(raw[i] & 0x0FFF) - (int)dc;
                    int32_t s = 128 + ((d * gain) >> 8);
                    if (s < 0) s = 0;
                    if (s > 255) s = 255;
                    if (tail_->len == BLK_DATA) {
                        WavBlock* nb = (WavBlock*)malloc(sizeof(WavBlock));
                        if (!nb) { heapOut = true; break; }
                        nb->next = nullptr; nb->len = 0;
                        tail_->next = nb; tail_ = nb;
                    }
                    tail_->data[tail_->len++] = (uint8_t)s;
                    ++filled;
                }
                recMs = millis() - t0;

                bool done = stopReq
                         || longQuiet
                         || heapOut
                         || recMs >= maxMs;
                if (done) break;
            }
            got = hadSpeech && filled > WAV_HEADER_LEN
                                    + cfg::MIC_SAMPLE_HZ / 2;    // ≥0.5s
            if (got) writeWavHeader(head_->data, filled - WAV_HEADER_LEN);
            // 停录原因诊断: req=用户T+H silence=静音超时 heap=堆耗尽
            // maxlen=时长上限
            Serial.printf("[mic] stop=%s rec=%ums/%ums bytes=%u got=%d\n",
                          stopReq ? "req"
                          : (hadSpeech
                             && millis() - lastLoudMs >= cfg::MIC_SILENCE_MS)
                            ? "silence"
                          : heapOut ? "heap" : "maxlen",
                          (unsigned)recMs, (unsigned)maxMs,
                          (unsigned)(filled - WAV_HEADER_LEN), got);
        }
        filled_ = filled;
        i2s_adc_disable(I2S_NUM_0);
        i2s_driver_uninstall(I2S_NUM_0);
        level = 0;
        if (!got) { freeWav(); }
        return got;
    }

    // 录音结果（record() 返回 true 后有效；纯 RAM, 上传完即释放）
    size_t totalLen() const { return head_ ? filled_ : 0; }

    // 跨块顺序读取 min(len, 可用-off) 字节到 dst, 返回实际字节数。
    // （上传流式发送用, 数据不再要求连续存储）
    size_t read(size_t off, uint8_t* dst, size_t len) const {
        size_t got = 0, base = 0;
        for (WavBlock* b = head_; b && got < len; b = b->next) {
            if (off < base + b->len) {
                size_t skip = off - base;
                size_t k = b->len - skip;
                if (k > len - got) k = len - got;
                memcpy(dst + got, b->data + skip, k);
                off += k; got += k;
            }
            base += b->len;
        }
        return got;
    }

    void freeWav() {
        WavBlock* b = head_;
        while (b) { WavBlock* nx = b->next; free(b); b = nx; }
        head_ = tail_ = nullptr;
        filled_ = 0;
    }

private:
    // 44 字节标准 PCM WAV 头（8bit mono; dataSize=0 时作占位）
    void writeWavHeader(uint8_t* h, uint32_t dataSize) {
        uint32_t rate = cfg::MIC_SAMPLE_HZ;
        uint32_t chunk = 36 + dataSize;
        uint32_t fmtLen = 16, byteRate = rate;
        uint16_t fmt = 1, ch = 1, align = 1, bits = 8;
        memcpy(h, "RIFF", 4); memcpy(h + 4, &chunk, 4);
        memcpy(h + 8, "WAVEfmt ", 8);
        memcpy(h + 16, &fmtLen, 4); memcpy(h + 20, &fmt, 2);
        memcpy(h + 22, &ch, 2);     memcpy(h + 24, &rate, 4);
        memcpy(h + 28, &byteRate, 4); memcpy(h + 32, &align, 2);
        memcpy(h + 34, &bits, 2);
        memcpy(h + 36, "data", 4); memcpy(h + 40, &dataSize, 4);
    }

    static constexpr int MIC_VAD_THRESH_RAW = 30;  // 原始 12bit 域有声阈值
                                                   // (偏灵敏: 宁可录满上限
                                                   // 也不许句间停顿切断说话)
    static constexpr size_t WAV_HEADER_LEN = 44;
    static constexpr size_t BLK_DATA = 4096;       // 链式块数据容量
    struct WavBlock {
        WavBlock* next;
        size_t len;                                // 本块有效字节数
        uint8_t data[BLK_DATA];
    };
    WavBlock* head_ = nullptr;
    WavBlock* tail_ = nullptr;
    size_t filled_ = 0;                            // 流总字节(头+PCM)
};

} // namespace pola
