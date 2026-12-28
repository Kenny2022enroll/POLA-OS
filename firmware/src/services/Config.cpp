// ============================================================
// 文件: firmware/src/services/Config.cpp
// 用途: ConfigService 的 NVS 键名常量（集中定义，避免头文件重复）。
// ============================================================
#include "services/Config.h"
#include "core/Lang.h"

namespace pola {
// 语言状态存储（见 core/Lang.h；由 PolaOS::setup 从 NVS 载入）
namespace lang { uint8_t current = 0; }
const char ConfigService::K_AUTO_BRT[]   = "auto_brt";
const char ConfigService::K_BRIGHTNESS[] = "brightness";
const char ConfigService::K_SLEEP[]      = "sleep_to";
const char ConfigService::K_SSID[]       = "wifi_ssid";
const char ConfigService::K_PASS[]       = "wifi_pass";
const char ConfigService::K_ONBOARDED[]  = "onboarded";
const char ConfigService::K_TZ[]         = "tz_hours";
const char ConfigService::K_NIGHT[]      = "night_theme";
const char ConfigService::K_DND[]        = "dnd";
const char ConfigService::K_TRANS[]      = "trans";
const char ConfigService::K_LANG[]       = "lang";
const char ConfigService::K_RAISE[]      = "raise_wake";
const char ConfigService::K_SAVER[]      = "saver";
const char ConfigService::K_THERMAL[]    = "thermal";
const char ConfigService::K_INSTALLED[]  = "inst_mask";
const char ConfigService::K_ARCHN[]      = "arch_names";
const char ConfigService::K_HINTS[]      = "hints";
const char ConfigService::K_AROT[]       = "auto_ro";
const char ConfigService::K_FDAY[]       = "first_day";
const char ConfigService::K_HADJ[]       = "hold_adj";
const char ConfigService::K_XKEY[]       = "xkey";
const char ConfigService::K_ARCHD[]      = "arch_days";
const char ConfigService::K_DSLEEP[]     = "dsleep";
const char ConfigService::K_ECO[]        = "eco";
const char ConfigService::K_UP_SRV[]     = "upd_srv";
const char ConfigService::K_UP_AUTO[]    = "upd_auto";
const char ConfigService::K_AI_URL[]     = "ai_url";
const char ConfigService::K_AI_KEY[]     = "ai_key";
const char ConfigService::K_AI_MODEL[]   = "ai_model";
const char ConfigService::K_TELEMETRY[]  = "telemetry";
const char ConfigService::K_TELE_URL[]   = "tele_url";
const char ConfigService::K_EXAM_PIN[]   = "exam_pin";
const char ConfigService::K_STREET_URL[]  = "street_url";
const char ConfigService::K_STREET_KEY[]  = "street_key";
} // namespace pola