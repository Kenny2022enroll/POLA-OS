// ============================================================
// 文件: firmware/src/services/Config.h
// 用途: 系统配置持久化（对应 services/__init__.py ConfigService）。
// 转换说明: MicroPython 版存 data/config.json；ESP32 Arduino 下改用
//   NVS(Preferences) —— 原子写入、磨损均衡、上电校验，彻底消除
//   "掉电写坏 JSON" 这一 Python 版需要 try/except 兜底的故障模式。
//   键名与语义与原版一致。
// ============================================================
#pragma once
#include <Arduino.h>
#include <Preferences.h>

namespace pola {

class ConfigService {
public:
    void init() { prefs_.begin("pola", false); }
    void factoryReset() { prefs_.clear(); }

    // 注意: Preferences 的 getter 非常量成员，故本类 getter 不加 const
    bool getBool(const char* key, bool def) {
        return prefs_.getBool(key, def);
    }
    int32_t getInt(const char* key, int32_t def) {
        return prefs_.getInt(key, def);
    }
    // 字符串读入调用方缓冲区（禁止 String 类，见内存约束）
    void getString(char* buf, size_t len, const char* key, const char* def) {
        String s = prefs_.getString(key, String(def));
        strncpy(buf, s.c_str(), len - 1);
        buf[len - 1] = 0;
    }
    void setBool(const char* key, bool v) { prefs_.putBool(key, v); }
    void setInt(const char* key, int32_t v) { prefs_.putInt(key, v); }
    void setString(const char* key, const char* v) { prefs_.putString(key, v); }

    // ---- 语义化访问器（键集中在这一处；Preferences getter 非 const） ----
    bool autoBrightness() { return getBool(K_AUTO_BRT, true); }
    void setAutoBrightness(bool on) { setBool(K_AUTO_BRT, on); }
    int32_t brightness() { return getInt(K_BRIGHTNESS, 80); }
    void setBrightness(int32_t pct) { setInt(K_BRIGHTNESS, pct); }
    int32_t sleepTimeout() { return getInt(K_SLEEP, 60); }
    void setSleepTimeout(int32_t s) { setInt(K_SLEEP, s); }
    int32_t tzHours() { return getInt(K_TZ, 8); }
    void setTzHours(int32_t h) { setInt(K_TZ, h); }
    // 夜间主题三态: 0=关 1=开 2=自动(22:00-7:00, 见 PolaOS::nightActive)
    // 旧版本存的是 bool(0/1), getInt 读回天然兼容
    int32_t nightMode() { return getInt(K_NIGHT, 0); }
    void setNightMode(int32_t m) { setInt(K_NIGHT, m); }
    // 夜间免打扰(配合夜间主题自动档, 见 PolaOS::dndActive)
    bool dnd() { return getBool(K_DND, false); }
    void setDnd(bool on) { setBool(K_DND, on); }
    // 转场动画开关(关闭 = 页面切换直切, 省电/低帧率偏好)
    bool transAnim() { return getBool(K_TRANS, true); }
    void setTransAnim(bool on) { setBool(K_TRANS, on); }
    bool onboarded() { return getBool(K_ONBOARDED, false); }
    void setOnboarded() { setBool(K_ONBOARDED, true); }
    int32_t lang() { return getInt(K_LANG, 1); }   // 0=English 1=中文(默认,首启可选)
    void setLang(int32_t lang) { setInt(K_LANG, lang); }
    bool raiseWake() { return getBool(K_RAISE, true); }
    void setRaiseWake(bool on) { setBool(K_RAISE, on); }
    bool saver() { return getBool(K_SAVER, true); }
    void setSaver(bool on) { setBool(K_SAVER, on); }
    bool thermal() { return getBool(K_THERMAL, true); }
    int32_t xKey() { return getInt(K_XKEY, 0); }
    int32_t archDays() { return getInt(K_ARCHD, 7); }
    bool deepSleep() { return getBool(K_DSLEEP, false); }
    bool ecoMode() { return getBool(K_ECO, false); }
    void setEcoMode(bool on) { setBool(K_ECO, on); }
    void setDeepSleep(bool on) { setBool(K_DSLEEP, on); }
    void setArchDays(int32_t d) { setInt(K_ARCHD, d); }
    void setXKey(int32_t v) { setInt(K_XKEY, v); }
    int32_t installedMask() { return getInt(K_INSTALLED, 0); }
    void setInstalledMask(int32_t mask) { setInt(K_INSTALLED, mask); }
    // 归档应用名称列表（逗号分隔，"Chat,Timer"）—— 名称寻址替代
    // 位掩码, OTA 增删应用后不再错位; 首次升级由内核按旧掩码迁移
    void archNames(char* buf, size_t len) { getString(buf, len, K_ARCHN, ""); }
    void setArchNames(const char* v) { setString(K_ARCHN, v); }
    bool hasArchNames() { return prefs_.isKey(K_ARCHN); }
    // 启动频率统计（按 appName 寻址: "Name:count:day,..."）——
    // OTA 增删应用后逐名解析回索引, 顺序变化不再错位
    void freqTable(char* buf, size_t len) { getString(buf, len, "freq", ""); }
    void setFreqTable(const char* v) { setString("freq", v); }
    // 底部按键提示（渐进披露）: 0=自动(新手期显示,7天后淡出) 1=常开 2=关闭
    int32_t hintsMode() { return getInt(K_HINTS, 0); }
    void setHintsMode(int32_t m) { setInt(K_HINTS, m); }
    // 屏幕自动旋转: 根据加速度计 180°翻转屏幕
    bool autoRotate() { return getBool(K_AROT, true); }
    void setAutoRotate(bool on) { setBool(K_AROT, on); }
    void firstDay(int32_t& day) { day = getInt(K_FDAY, 0); }
    void setFirstDay(int32_t day) { setInt(K_FDAY, day); }
    // 长按阈值缩放(百分数偏移, -30..0): 自适应"触发后仍长按不放"的用户
    int32_t holdAdj() { return getInt(K_HADJ, 0); }
    void setHoldAdj(int32_t pct) { setInt(K_HADJ, pct); }
    void setThermal(bool on) { setBool(K_THERMAL, on); }
    void wifiSsid(char* buf, size_t len) { getString(buf, len, K_SSID, ""); }
    void wifiPass(char* buf, size_t len) { getString(buf, len, K_PASS, ""); }
    void setWifiSsid(const char* v) { setString(K_SSID, v); }
    void setWifiPass(const char* v) { setString(K_PASS, v); }
    void updateServer(char* buf, size_t len) { getString(buf, len, K_UP_SRV, ""); }
    void setUpdateServer(const char* v) { setString(K_UP_SRV, v); }
    int32_t updateAutoMs() { return getInt(K_UP_AUTO, 600000); }  // 默认10分钟自动检查
    void setUpdateAutoMs(int32_t ms) { setInt(K_UP_AUTO, ms); }
    // 网络安全: 强制固件签名 —— 开启后全量/增量升级都必须携带有效的
    // ECDSA P-256 签名才切槽(默认关, 兼容无 .sig 的旧更新服务器)
    bool otaRequireSig() { return getBool("ota_sig", false); }
    void setOtaRequireSig(bool on) { setBool("ota_sig", on); }
    // AI 语音助手: 局域网服务基地址（必填, 如 http://192.168.1.7:8090）、
    // API Key（可选, 局域网服务器可不填）与对话模型名（Ollama 模型）
    void aiUrl(char* buf, size_t len) { getString(buf, len, K_AI_URL, ""); }
    void setAiUrl(const char* v) { setString(K_AI_URL, v); }
    void aiKey(char* buf, size_t len) { getString(buf, len, K_AI_KEY, ""); }
    void setAiKey(const char* v) { setString(K_AI_KEY, v); }
    void aiModel(char* buf, size_t len) { getString(buf, len, K_AI_MODEL, ""); }
    void setAiModel(const char* v) { setString(K_AI_MODEL, v); }
    // 家行街（家庭银行街）服务端：局域网地址 + 本人开放 API Key。
    // 板子只存本人可吊销的 Key，家庭主令牌不落到这块板子上。
    // url 形如 http://192.168.3.122:18080（明文；服务端证书是 ECDSA，
    // 本板 mbedTLS 不支持 → https 握手必失败）。
    void streetUrl(char* buf, size_t len) { getString(buf, len, K_STREET_URL, ""); }
    void setStreetUrl(const char* v) { setString(K_STREET_URL, v); }
    void streetKey(char* buf, size_t len) { getString(buf, len, K_STREET_KEY, ""); }
    void setStreetKey(const char* v) { setString(K_STREET_KEY, v); }
    // 舰队遥测心跳(默认关, 见 services/Heartbeat.h 的隐私约束)
    bool telemetry() { return getBool(K_TELEMETRY, false); }
    void setTelemetry(bool on) { setBool(K_TELEMETRY, on); }
    void telemetryUrl(char* buf, size_t len) { getString(buf, len, K_TELE_URL, ""); }
    void setTelemetryUrl(const char* v) { setString(K_TELE_URL, v); }
    // 考试模式本地退出 PIN(模式3; 默认 "0000", 教师经 DeX EXAM PIN 修改)
    void examPin(char* buf, size_t len) { getString(buf, len, K_EXAM_PIN, "0000"); }
    void setExamPin(const char* v) { setString(K_EXAM_PIN, v); }

    // ---- 应用状态压缩存储(第7项优化) ----
    // 不常用应用的状态数据压缩为紧凑格式存储, 减少NVS占用
    // 格式: "AppName:compressed_data;..." 
    // 压缩策略: 仅存储关键状态位, 非关键数据丢弃
    void saveAppState(const char* appName, const char* compressedData) {
        char key[32];
        snprintf(key, sizeof(key), "app_%s", appName);
        setString(key, compressedData);
    }
    void loadAppState(char* buf, size_t len, const char* appName, const char* def) {
        char key[32];
        snprintf(key, sizeof(key), "app_%s", appName);
        getString(buf, len, key, def);
    }
    // 批量清除归档应用的状态数据(释放NVS空间)
    void purgeArchivedApps(const char* archNames) {
        // archNames格式: "App1,App2,App3"
        char names[256];
        strncpy(names, archNames, sizeof(names) - 1);
        names[sizeof(names) - 1] = 0;
        for (char* p = strtok(names, ","); p; p = strtok(nullptr, ",")) {
            char key[32];
            snprintf(key, sizeof(key), "app_%s", p);
            prefs_.remove(key);
        }
    }

private:
    static const char K_AUTO_BRT[];   // "auto_brightness"
    static const char K_BRIGHTNESS[]; // "brightness"
    static const char K_SLEEP[];      // "sleep_timeout"
    static const char K_SSID[];       // "wifi_ssid"
    static const char K_PASS[];       // "wifi_pass"
    static const char K_ONBOARDED[];  // "onboarded"
    static const char K_TZ[];         // "tz_hours"
    static const char K_NIGHT[];      // "night_theme"
    static const char K_DND[];        // "dnd"
    static const char K_TRANS[];      // "trans"
    static const char K_LANG[];       // "lang"
    static const char K_RAISE[];      // "raise_wake"
    static const char K_SAVER[];      // "saver"
    static const char K_THERMAL[];    // "thermal"
    static const char K_INSTALLED[];  // "inst_mask"
    static const char K_ARCHN[];      // "arch_names"
    static const char K_HINTS[];      // "hints"
    static const char K_AROT[];       // "auto_rotate"
    static const char K_FDAY[];       // "first_day"
    static const char K_HADJ[];       // "hold_adj"
    static const char K_XKEY[];       // "xkey"
    static const char K_ARCHD[];      // "arch_days"
    static const char K_DSLEEP[];     // "dsleep"
    static const char K_ECO[];        // "eco"
    static const char K_UP_SRV[];     // "upd_srv"
    static const char K_UP_AUTO[];    // "upd_auto_ms"
    static const char K_AI_URL[];     // "ai_url"
    static const char K_AI_KEY[];     // "ai_key"
    static const char K_AI_MODEL[];   // "ai_model"
    static const char K_TELEMETRY[];  // "telemetry"
    static const char K_TELE_URL[];   // "tele_url"
    static const char K_EXAM_PIN[];   // "exam_pin"
    static const char K_STREET_URL[];  // "street_url"
    static const char K_STREET_KEY[];  // "street_key"
    Preferences prefs_;
};

} // namespace pola