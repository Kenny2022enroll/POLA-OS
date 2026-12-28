// ============================================================
// 文件: firmware/src/ui/pages/AssistantPage.h
// 用途: 端侧 AI 语音助手（O+N 长按全局唤起，也可从桌面进入）。
// 流程: 长按唤起 → 自动开始录音(板载麦克风, MicRecorder) →
//   云端 ASR(AiCloud.transcribe) → LLM 意图解析(chat) →
//   执行设备动作(打开应用/发通知/调亮度/夜间模式) → 屏显回复。
// 云服务: OpenAI 兼容接口，基地址+Key 存 NVS（Config ai_url/ai_key），
//   首次使用进入设置页（WheelInput 逐字输入）。
// 并发模型: 网络/录音在核0 worker 任务阻塞执行，页面（核1）只轮询
//   phase_ 状态位渲染 —— 渲染帧永不卡顿；动作执行仍在核1。
// 内存: 全静态缓冲，无 String；worker 栈 14KB（含 TLS 握手余量），
//   退出即自删。
// ============================================================
#pragma once
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/WheelInput.h"
#include "hal/Mic.h"
#include "services/AiCloud.h"

namespace pola {

class AssistantPage : public PolaPage {
public:
    const char* pageName() const override { return "Assistant"; }
    static AssistantPage& instance() { static AssistantPage p; return p; }

    void onEnter() override {
        wheel_ = nullptr;
        userText_[0] = reply_[0] = actionArg_[0] = err_[0] = 0;
        if (configured()) startListen();          // 唤起即听
        else { phase_ = PH_SETUP; sel_ = 0; markDirty(); }
    }

    void onExit() override {
        // 页面被弹出 → 请求 worker 尽快收尾（录音即停即弃, 网络跑完为止）
        cancelReq_ = true;
        mic_.stopReq = true;
        os().sensorsFrozen = false;
        os().resumeBle();               // 归还助手期间卸载的 BLE 栈
    }

    PageResult onKeyPressed(char ev) override {
        // ---- 设置模式: 轮盘输入 URL/Key ----
        if (phase_ == PH_SETUP && wheel_) {
            if (ev == EV_SELECT_HOLD) {           // 补全
                const char* sg = wheel_->suggest();
                if (sg) wheel_->appendStr(sg);
                return RESULT_REDRAW;
            }
            char r = wheel_->handleEvent(ev);
            if (r == 0) return RESULT_REDRAW;
            if (r == 'D') {                       // 提交
                if (sel_ == SU_URL) {
                    os().ctx().config.setAiUrl(wheel_->text());
                    if (configured()) startListen();   // 地址就绪 → 开听
                } else if (sel_ == SU_KEY) {
                    os().ctx().config.setAiKey(wheel_->text());
                    os().notify(tr("Saved", "已保存"));
                } else {
                    os().ctx().config.setAiModel(wheel_->text());
                    os().notify(tr("Saved", "已保存"));
                }
            }
            wheel_ = nullptr;
            markDirty();
            return RESULT_REDRAW;
        }

        if (ev == EV_BACK) {                      // P+Y: 取消+退出
            if (phase_ == PH_LISTEN || phase_ == PH_ASR
                || phase_ == PH_THINK) {
                cancelReq_ = true;
                mic_.stopReq = true;
            }
            return RESULT_POP;
        }

        switch (phase_) {
            case PH_SETUP: {
                if (ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {
                    sel_ = (uint8_t)((sel_ + 1) % SETUP_N);
                    return RESULT_REDRAW;
                }
                if (ev == EV_SELECT) {
                    char cur[49] = "";
                    const char* charset;
                    if (sel_ == SU_URL) {
                        os().ctx().config.aiUrl(cur, sizeof(cur));
                        charset = urlChars();
                        // 易上手: 空值预填协议头 —— 少轮 7 个字符
                        if (!cur[0]) strncpy(cur, "http://", sizeof(cur) - 1);
                    } else if (sel_ == SU_KEY) {
                        charset = keyChars();            // 密钥不回显
                    } else {
                        os().ctx().config.aiModel(cur, sizeof(cur));
                        if (!cur[0]) strncpy(cur, cfg::AI_DEFAULT_MODEL,
                                             sizeof(cur) - 1);
                        charset = modelChars();
                    }
                    wheel_ = new (&wheelBuf_) WheelInput(setupTitle(),
                                                         charset, 48, cur);
                    return RESULT_REDRAW;
                }
                break;
            }
            case PH_LISTEN:
                if (ev == EV_SELECT) mic_.stopReq = true;   // T+H 结束录音
                break;
            case PH_IDLE:
            case PH_ERR:
            case PH_SHOW:
                if (ev == EV_SELECT) startListen();          // T+H 再说一次
                break;
            default: break;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        if (phase_ != lastPhase_) {
            lastPhase_ = phase_;
            if (phase_ == PH_SHOW && !actionDone_) execAction();
            return true;
        }
        if (phase_ == PH_LISTEN) {                // 波形历史滚动
            hist_[histPos_ & (HIST - 1)] = mic_.level;
            histPos_++;
            return true;
        }
        if (phase_ == PH_ASR || phase_ == PH_THINK) {
            uint8_t dots = (uint8_t)((millis() / 400) & 3);
            if (dots != dots_) { dots_ = dots; return true; }
        }
        return false;
    }

    void render(Display& d) override {
        if (wheel_) { wheel_->render(d); return; }
        switch (phase_) {
            case PH_SETUP: {
                d.text(tr("AI Service", "语音助手设置"), 0, 13);
                char row[22];
                char url[16];
                os().ctx().config.aiUrl(url, sizeof(url));
                snprintf(row, sizeof(row), "%c %s %s", sel_ == SU_URL ? '>' : ' ',
                         tr("URL", "地址"),
                         url[0] ? url : "-");
                d.text(row, 0, 24);
                char key[8];
                os().ctx().config.aiKey(key, sizeof(key));
                snprintf(row, sizeof(row), "%c %s %s", sel_ == SU_KEY ? '>' : ' ',
                         tr("Key", "密钥"), key[0] ? "****" : "-");
                d.text(row, 0, 34);
                char model[14];
                os().ctx().config.aiModel(model, sizeof(model));
                if (!model[0]) strncpy(model, cfg::AI_DEFAULT_MODEL,
                                       sizeof(model) - 1);
                snprintf(row, sizeof(row), "%c %s %s", sel_ == SU_MODEL ? '>' : ' ',
                         tr("Model", "模型"), model);
                d.text(row, 0, 44);
                d.text(tr("O/N move T+H edit P+Y back",
                          "O/N选 T+H改 P+Y返回"), 0, 54);
                break;
            }
            case PH_LISTEN: {
                d.text(tr("Listening...", "聆听中..."), 0, 14);
                char t[8];
                snprintf(t, sizeof(t), "%lus", (unsigned long)(mic_.recMs / 1000));
                d.text(t, 104, 14);
                for (uint8_t i = 0; i < 24; ++i) {    // 音量波形（最右最新）
                    uint8_t lv = hist_[(histPos_ - 24 + i) & (HIST - 1)];
                    uint8_t h = (uint8_t)(lv * 20 / 15);
                    if (h) d.fillRect(2 + i * 5, 46 - h, 3, h, 1);
                }
                glyph::keyHints(d, true, true);        // T+H停 P+Y取消
                break;
            }
            case PH_ASR:
                d.text(tr("Recognizing", "识别中"), 0, 26);
                d.text(dots(), 64, 40);
                break;
            case PH_THINK:
                d.text(tr("Thinking", "思考中"), 0, 26);
                d.text(dots(), 64, 40);
                break;
            case PH_ERR:
                d.text(err_, 0, 26);
                glyph::keyHints(d, true, true);        // T+H重试 P+Y返回
                break;
            case PH_IDLE:
                d.text(tr("T+H to speak", "T+H说话"), 0, 26);
                break;
            case PH_SHOW: {
                d.text(userText_, 0, 13);              // 溢出部分 U8g2 自动裁边
                char line1[44], line2[44];
                int n = wrapText(reply_, d, 126, line1, sizeof(line1),
                                 line2, sizeof(line2));
                d.text("AI:", 0, 26);
                d.text(line1, 18, 26);
                if (n > 1) d.text(line2, 0, 38);
                char act[26];
                actionLabel(act, sizeof(act));
                if (act[0]) d.text(act, 0, 52);
                else glyph::keyHints(d, true, true);   // T+H再说 P+Y返回
                break;
            }
        }
    }

private:
    AssistantPage() = default;
    friend class AppRegistry;

    // ---- 阶段机（worker 与核1 页面共享, 单字节 volatile） ----
    enum Phase : uint8_t {
        PH_SETUP, PH_LISTEN, PH_ASR, PH_THINK, PH_ERR, PH_SHOW, PH_IDLE,
    };
    enum Action : uint8_t { A_NONE, A_OPEN, A_NOTIFY, A_BRIGHT, A_NIGHT };
    static const char* dots() {
        static const char* const D[4] = {"", ".", "..", "..."};
        return D[(uint8_t)(millis() / 400) & 3];
    }

    static constexpr const char* ASR_MODEL = "whisper-1";

    MicRecorder mic_;
    volatile uint8_t phase_ = PH_SETUP;
    volatile bool cancelReq_ = false;
    volatile bool actionDone_ = true;
    uint8_t lastPhase_ = 255;
    uint8_t dots_ = 0;
    // 结果缓冲（worker 写, 核1 读; worker 只在切 phase 前写完 → 单写者序）
    char userText_[80] = "";
    char reply_[88] = "";
    char actionArg_[48] = "";
    char err_[32] = "";
    uint8_t actionNum_ = A_NONE;
    // 系统提示词（worker 启动前由核1 构建好）
    char sys_[1080] = "";
    // 录音波形（容量取 2 的幂, 便于掩码取模; 绘制最近 24 格）
    static constexpr uint8_t HIST = 32;
    uint8_t hist_[HIST] = {};
    uint16_t histPos_ = 0;
    // 设置页（SU_* 项 + 轮盘字符集; 函数内静态避免 C++11 odr 问题）
    enum : uint8_t { SU_URL, SU_KEY, SU_MODEL, SETUP_N };
    static const char* urlChars() {
        static const char C[] = "abcdefghijklmnopqrstuvwxyz0123456789:.-_/";
        return C;
    }
    static const char* keyChars() {
        static const char C[] =
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
        return C;
    }
    static const char* modelChars() {
        static const char C[] = "abcdefghijklmnopqrstuvwxyz0123456789:.-";
        return C;
    }
    const char* setupTitle() const {
        switch (sel_) {
            case SU_URL:   return tr("Server URL", "服务地址");
            case SU_KEY:   return tr("API Key", "密钥");
            default:       return tr("Model", "模型");
        }
    }
    WheelInput* wheel_ = nullptr;
    alignas(WheelInput) uint8_t wheelBuf_[sizeof(WheelInput)];
    uint8_t sel_ = 0;

    // 已配置 = 局域网服务地址已写入（密钥对局域网服务器可选）
    bool configured() {
        char u[8];
        os().ctx().config.aiUrl(u, sizeof(u));
        return u[0] != 0;
    }

    // ---- 系统提示词: 设备能力 + 可用应用 + 实时状态 ----
    void buildPrompt() {
        char appList[400] = "";
        size_t off = 0;
        for (uint8_t i = 0; i < os().apps().count(); ++i) {
            const AppInfo& a = os().apps().at(i);
            int w = snprintf(appList + off, sizeof(appList) - off,
                             "%s(%s) ", a.name, a.nameZh);
            if (w < 0 || off + w >= sizeof(appList) - 1) break;
            off += w;
        }
        char state[80];
        char t[6];
        strncpy(t, os().ctx().clock.formatTime(), sizeof(t) - 1);
        t[sizeof(t) - 1] = 0;
        snprintf(state, sizeof(state), "%d%%,%s,wifi%d",
                 os().ctx().battery.available() ? os().ctx().battery.percent() : -1,
                 t, WiFi.status() == WL_CONNECTED);
        snprintf(sys_, sizeof(sys_),
            "You are the voice assistant of POLA-OS watch. "
            "Convert the user command into ONE line JSON only: "
            "{\"action\":\"...\",\"arg\":\"...\",\"reply\":\"...\"}. "
            "Output the JSON object ONLY: no markdown, no code fence, "
            "no explanation, use ASCII double quotes. "
            "Example: {\"action\":\"open_app\",\"arg\":\"Timer\","
            "\"reply\":\"好的\"}. "
            "Actions: open_app(arg=app name, apps: %s); "
            "notify(arg=notification text); "
            "set_brightness(arg=0-100 number); night(arg=on or off); "
            "none(no device action). "
            "%s Reply within 16 chars. "
            "Device state(battery,time,wifi): %s",
            appList,
            lang::current ? "reply in Chinese." : "reply in English.",
            state);
    }

    void startListen() {
        if (WiFi.status() != WL_CONNECTED) {
            strncpy(err_, tr("Need WiFi", "请先连WiFi"), sizeof(err_) - 1);
            err_[sizeof(err_) - 1] = 0;
            phase_ = PH_ERR;
            markDirty();
            return;
        }
        buildPrompt();
        cancelReq_ = false;
        actionDone_ = false;
        actionNum_ = A_NONE;
        mic_.stopReq = false;
        os().sensorsFrozen = true;      // 录音独占 ADC1（暂停光感/电池采样）
        phase_ = PH_LISTEN;
        histPos_ = 0;
        memset(hist_, 0, sizeof(hist_));
        markDirty();
        os().pauseBle();                // 卸载 BLE 栈(释放量有限但无害)
        // worker 栈按服务分级: https 的 TLS 握手需要 ~14KB; 局域网
        // http 无握手开销, 8KB 足够 —— 省下的 6KB 直接变成录音余量
        char u[16];
        os().ctx().config.aiUrl(u, sizeof(u));
        uint32_t stack = (strncmp(u, "https", 5) == 0) ? 14336 : 8192;
        Serial.printf("[ai] heap free=%u maxblk=%u stack=%u\n",
                      (unsigned)ESP.getFreeHeap(),
                      (unsigned)ESP.getMaxAllocHeap(), (unsigned)stack);
        if (xTaskCreatePinnedToCore(workerFunc, "pola_ai", stack, this, 2,
                                    nullptr, 0) != pdPASS) {
            // 连 worker 栈都拿不到 → 堆确实见底, 明确报错不再干等
            os().resumeBle();
            os().sensorsFrozen = false;
            strncpy(err_, tr("Out of memory", "内存不足"), sizeof(err_) - 1);
            err_[sizeof(err_) - 1] = 0;
            phase_ = PH_ERR;
            markDirty();
        }
    }

    static void workerFunc(void* arg) {
        auto* self = static_cast<AssistantPage*>(arg);
        self->runPipeline();
        vTaskDelete(nullptr);
    }

    // ---- 核0 worker: 录音 → ASR → LLM（全程阻塞, 页面只轮询 phase_） ----
    void runPipeline() {
        bool got = mic_.record();
        os().sensorsFrozen = false;
        if (!got || cancelReq_) {
            mic_.freeWav();
            phase_ = cancelReq_ ? PH_IDLE : PH_ERR;
            if (!cancelReq_)
                strncpy(err_, mic_.noMem ? tr("Out of memory", "内存不足")
                                         : tr("No speech", "未检测到语音"),
                        sizeof(err_) - 1);
            err_[sizeof(err_) - 1] = 0;
            return;
        }
        char url[80], key[80], model[24];
        os().ctx().config.aiUrl(url, sizeof(url));
        if (!url[0]) {
            strncpy(err_, tr("No server set", "未配置服务器"),
                    sizeof(err_) - 1);
            err_[sizeof(err_) - 1] = 0;
            phase_ = PH_ERR;
            return;
        }
        os().ctx().config.aiKey(key, sizeof(key));
        os().ctx().config.aiModel(model, sizeof(model));
        if (!model[0]) strncpy(model, cfg::AI_DEFAULT_MODEL,
                               sizeof(model) - 1);

        // 1) 语音转文字（WAV 在 RAM, 上传完立即释放 —— 零 Flash 写入）
        phase_ = PH_ASR;
        char text[96] = "";
        int asrStatus = 0;
        bool ok = ai::transcribe(url, key, mic_, ASR_MODEL, text,
                                 sizeof(text), &asrStatus);
        mic_.freeWav();
        if (cancelReq_) { phase_ = PH_IDLE; return; }
        if (!ok || !text[0]) {
            // 屏显带 HTTP 状态码 —— 上传/服务端问题一眼可辨(H0=连不上)
            snprintf(err_, sizeof(err_), "%s(H%d)",
                     tr("ASR failed", "识别失败"), asrStatus);
            phase_ = PH_ERR;
            return;
        }
        strncpy(userText_, text, sizeof(userText_) - 1);
        userText_[sizeof(userText_) - 1] = 0;

        // 2) LLM 意图 + 回复
        phase_ = PH_THINK;
        char raw[300] = "";
        int chatStatus = 0;
        ok = ai::chat(url, key, model, sys_, userText_, raw, sizeof(raw),
                      &chatStatus);
        if (cancelReq_) { phase_ = PH_IDLE; return; }
        if (!ok) {
            snprintf(err_, sizeof(err_), "%s(H%d)",
                     tr("Network error", "网络错误"), chatStatus);
            err_[sizeof(err_) - 1] = 0;
            phase_ = PH_ERR;
            return;
        }
        // 剥掉可能的 ```json 围栏 → 取首尾大括号之间的单行 JSON。
        // 容错: 小模型偶尔输出全角引号/冒号/逗号 —— 先归一为 ASCII
        const char* l = nullptr;
        const char* r = nullptr;
        char norm[300];
        {
            size_t o = 0;
            for (const char* q = raw; *q && o + 1 < sizeof(norm); ++q) {
                unsigned char c0 = (unsigned char)q[0];
                unsigned char c1 = (unsigned char)q[1];
                unsigned char c2 = (unsigned char)q[2];
                if (c0 == 0xE2 && c1 == 0x80
                    && (c2 == 0x9C || c2 == 0x9D)) {     // “ ” → "
                    norm[o++] = '"'; q += 2;
                } else if (c0 == 0xEF && c1 == 0xBC && c2 == 0x9A) {
                    norm[o++] = ':'; q += 2;             // ：→ :
                } else if (c0 == 0xEF && c1 == 0xBC && c2 == 0x8C) {
                    norm[o++] = ','; q += 2;             // ，→ ,
                } else {
                    norm[o] = *q;
                    if (*q == '{' && !l) l = norm + o;
                    if (*q == '}') r = norm + o;
                    ++o;
                }
            }
            norm[o] = 0;
        }
        actionNum_ = A_NONE;
        if (l && r && r > l) {
            char tmp[300];
            size_t n = (size_t)(r - l + 1);
            if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
            memcpy(tmp, l, n); tmp[n] = 0;
            char act[16] = "";
            ai::jsonStr(tmp, "action", act, sizeof(act));
            ai::jsonStr(tmp, "arg", actionArg_, sizeof(actionArg_));
            ai::jsonStr(tmp, "reply", reply_, sizeof(reply_));
            if (!strcmp(act, "open_app") || !strcmp(act, "open")
                || !strcmp(act, "launch")) actionNum_ = A_OPEN;
            else if (!strcmp(act, "notify") || !strcmp(act, "remind"))
                actionNum_ = A_NOTIFY;
            else if (!strcmp(act, "set_brightness") || !strcmp(act, "brightness"))
                actionNum_ = A_BRIGHT;
            else if (!strcmp(act, "night")) actionNum_ = A_NIGHT;
        } else {
            strncpy(reply_, raw, sizeof(reply_) - 1);   // 模型没给 JSON → 当纯回复
        }
        reply_[sizeof(reply_) - 1] = 0;
        for (char* p = reply_; *p; ++p)                 // 屏显不换行
            if (*p == '\n' || *p == '\r') *p = ' ';
        phase_ = PH_SHOW;
    }

    // 大小写不敏感子串查找
    static const char* ciStr(const char* hay, const char* needle) {
        if (!*needle) return nullptr;
        for (; *hay; ++hay) {
            const char* h = hay; const char* nd = needle;
            while (*h && *nd && tolower((unsigned char)*h)
                                     == tolower((unsigned char)*nd)) {
                ++h; ++nd;
            }
            if (!*nd) return hay;
        }
        return nullptr;
    }

    // 应用名容错匹配: 精确英文 → 忽略大小写 → 双向子串 → 中文名。
    // (LLM 返回的 arg 常是 "timer"/"打开计算器" 这类非精确形式)
    int8_t matchApp(const char* arg) const {
        char key[48];
        strncpy(key, arg, sizeof(key) - 1);
        key[sizeof(key) - 1] = 0;
        char* e = key + strlen(key);
        while (e > key && (e[-1] == ' ' || e[-1] == '\n' || e[-1] == '\r'))
            *--e = 0;
        char* s = key;
        while (*s == ' ') ++s;
        if (!*s) return -1;
        auto& apps = os().apps();
        int8_t id = apps.findName(s);
        if (id >= 0) return id;
        for (uint8_t pass = 1; pass <= 3; ++pass) {
            for (uint8_t i = 0; i < apps.count(); ++i) {
                const AppInfo& a = apps.at(i);
                bool hit = false;
                if (pass == 1) hit = strcasecmp(a.name, s) == 0;
                else if (pass == 2)
                    hit = ciStr(a.name, s) || ciStr(s, a.name);
                else if (a.nameZh[0])
                    hit = strstr(a.nameZh, s) || strstr(s, a.nameZh);
                if (hit) return (int8_t)i;
            }
        }
        return -1;
    }

    // ---- 核1: 执行 LLM 动作（I2C/导航只能在核1） ----
    void execAction() {
        actionDone_ = true;
        switch (actionNum_) {
            case A_OPEN: {
                int8_t id = matchApp(actionArg_);
                if (id >= 0) {
                    PolaPage* p = os().apps().create((uint8_t)id);
                    if (p) {
                        os().ctx().recordTask(id, os().apps().at(id).name);
                        os().switchPage(p, TS_SLIDE);   // 返回时回到助手
                    }
                } else {
                    os().notify(tr("No such app", "未找到应用"));
                }
                break;
            }
            case A_NOTIFY:
                if (actionArg_[0]) os().notify(actionArg_);
                break;
            case A_BRIGHT: {
                int v = atoi(actionArg_);
                if (v < 5) v = 5;
                if (v > 100) v = 100;
                os().ctx().config.setBrightness(v);
                os().applyBrightness(v);
                break;
            }
            case A_NIGHT: {
                bool on = strncmp(actionArg_, "on", 2) == 0
                       || strstr(actionArg_, tr("kai", "开")) != nullptr;
                os().ctx().config.setNightMode(on ? 1 : 0);
                os().applyInvert(on);
                break;
            }
            default: break;
        }
    }

    void actionLabel(char* out, size_t len) {
        switch (actionNum_) {
            case A_OPEN: {
                char name[14];
                int8_t id = matchApp(actionArg_);
                if (id >= 0) strncpy(name, appName(os().apps().at(id)),
                                     sizeof(name) - 1);
                else strncpy(name, actionArg_, sizeof(name) - 1);
                name[sizeof(name) - 1] = 0;
                snprintf(out, len, "-> %s %s", tr("Open", "打开"), name);
                break;
            }
            case A_NOTIFY:  snprintf(out, len, "-> %s", tr("Notified", "通知已发")); break;
            case A_BRIGHT:  snprintf(out, len, "-> %s %s%%", tr("Bri", "亮度"),
                                     actionArg_); break;
            case A_NIGHT:   snprintf(out, len, "-> %s",
                                     tr("Night mode", "夜间模式")); break;
            default: out[0] = 0; break;
        }
    }

    // 贪心换行（按像素宽度, UTF-8 字符边界对齐）; 返回行数(最多2)
    static int wrapText(const char* s, Display& d, int maxW,
                        char* l1, size_t c1, char* l2, size_t c2) {
        l1[0] = 0; l2[0] = 0;
        int line = 1;
        size_t o1 = 0, o2 = 0;
        const char* p = s;
        while (*p) {
            const char* q = p + 1;
            if ((*q & 0xC0) == 0x80) q++;               // 2字节 UTF-8
            if ((*q & 0xC0) == 0x80) q++;
            if ((*q & 0xC0) == 0x80) q++;
            char ch[5];
            size_t cl = (size_t)(q - p);
            memcpy(ch, p, cl); ch[cl] = 0;
            char* dst = (line == 1) ? l1 : l2;
            size_t cap = (line == 1) ? c1 : c2;
            size_t off = (line == 1) ? o1 : o2;
            if (off + cl >= cap - 1) break;
            memcpy(dst + off, ch, cl + 1);
            if (d.textWidth(dst) > maxW && line == 1) {  // 超宽 → 换行重放
                l1[off] = 0;
                line = 2;
                o2 = 0;
                memcpy(l2, ch, cl + 1); o2 = cl;
            } else {
                if (line == 1) o1 += cl; else o2 += cl;
            }
            p = q;
        }
        return line;
    }
};

} // namespace pola
