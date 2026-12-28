// ============================================================
// 文件: firmware/src/ui/pages/StreetPage.h
// 用途: 家行街（家庭银行街）掌控板客户端 —— 钱包 / 市场 / 待办 / 我的。
//
// 交互（对齐 App 端「市场·投资·钱包·管理」四栏的浓缩版）:
//   首页 2×2 四个入口卡片（钱包/市场/待办/我的）→ 进入二级列表页。
//   二级页 O/N 上下滚动，长按 T+H 刷新 / 打开审批框，长按 P+Y 回首页。
//   审批框内 O/N 切换「批准/拒绝」，长按 T+H 确认，长按 P+Y 取消。
//
// 数据: 全部走 /api/street/*（成员 API Key 认证，主令牌不在这块板子上）。
//   响应体由 StreetApi 流式解析，页面只留紧凑行结构（DRAM 只有 320KB）。
//
// 审批语义: 充值/提现由官方在 TUI 发起（记录现实交割），受影响成员在
//   自己的客户端批准后钱才动 —— 板子就是"家人手边的审批终端"。
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "services/StreetApi.h"
#include "ui/Glyphs.h"

namespace pola {

class StreetPage : public PolaPage {
public:
    const char* pageName() const override { return "Street"; }
    static StreetPage& instance() { static StreetPage p; return p; }
    bool isApp() const override { return true; }

    void onEnter() override;
    void onExit() override;
    bool update(uint32_t dt) override;
    void render(Display& d) override;
    PageResult onKeyPressed(char ev) override;

private:
    enum View : uint8_t { V_HOME, V_WALLET, V_MARKET, V_TODO, V_MINE, V_COUNT };
    enum Fetch : uint8_t { F_WALLET, F_TODO, F_MARKET, F_MINE, F_APPROVE, F_REJECT };

    struct Row {
        char title[24];      // 主标题（UTF-8，渲染时再按行宽截）
        char sub[8];         // 副标题
        double amount;
        double amount2;
        int id;
        uint8_t kind;        // 1=官方 2=待办 3=我的
    };
    static constexpr uint8_t MAX_ROWS = 8;

    // ---- 视图状态 ----
    View view_ = V_HOME;
    uint8_t sel_[V_COUNT] = {0};
    uint8_t scroll_[V_COUNT] = {0};
    uint8_t lastFetch_ = F_WALLET;
    bool loading_ = false;
    char msg_[48] = {0};
    uint32_t msgUntil_ = 0;

    // ---- 数据 ----
    double balance_ = 0, fx_ = 0, rate_ = 100;
    bool walletLoaded_ = false;
    Row wallet_[MAX_ROWS];  uint8_t walletN_ = 0;
    Row market_[MAX_ROWS];  uint8_t marketN_ = 0;
    double marketCount_ = 0;       // 接口返回的在售总数（列表只留前若干条）
    bool marketFetched_ = false;   // 未拉取过显示 '-'，别用 0 误导
    bool mineFetched_ = false;
    Row todo_[4];           uint8_t todoN_ = 0;
    Row mine_[MAX_ROWS];    uint8_t mineN_ = 0;
    int investCount_ = 0;
    double investPrincipal_ = 0, investValue_ = 0;

    // ---- 审批框 ----
    bool dlg_ = false;
    uint8_t dlgAction_ = 0;        // 0=批准 1=拒绝
    int dlgId_ = 0;
    char dlgKind_[8] = {0};
    double dlgStreet_ = 0, dlgRmb_ = 0;

    // ---- 请求队列 ----
    uint8_t queue_[4]; uint8_t qn_ = 0;
    street::Api::State prevState_ = street::Api::ST_IDLE;

    // ---- 内部方法 ----
    static street::Api& api() { return street::Api::instance(); }
    void loadConfig();
    void enqueue(uint8_t f) { if (qn_ < 4) queue_[qn_++] = f; }
    void startFetch(uint8_t f);
    void onDone();
    void onError();
    void openView(uint8_t idx);
    void refreshView();
    void setMsg(const char* zh, const char* en);
    void removeTodo(int id);
    uint8_t rowCount() const;
    const Row* rowAt(uint8_t i) const;
    const char* titleText() const;

    // ---- 流式回调（静态，供 StreetApi 调用）----
    static void onTxn(void* ctx, const char* item, size_t len);
    static void onMarketItem(void* ctx, const char* item, size_t len);
    static void onExchangeItem(void* ctx, const char* item, size_t len);
    static void onMyListing(void* ctx, const char* item, size_t len);
    static void onMyInvestment(void* ctx, const char* item, size_t len);

    // ---- 渲染 ----
    void renderHome(Display& d);
    void renderList(Display& d);
    void renderDialog(Display& d);
};

// ---------------- 实现 ----------------

inline void StreetPage::loadConfig() {
    auto& cfg = os().ctx().config;
    char url[64];
    cfg.streetUrl(url, sizeof(url));
    char key[56];
    cfg.streetKey(key, sizeof(key));
    api().setUrl(url, key);
}

inline void StreetPage::setMsg(const char* zh, const char* en) {
    strncpy(msg_, lang::current ? zh : en, sizeof(msg_) - 1);
    msg_[sizeof(msg_) - 1] = 0;
    street::utf8TrimTail(msg_, strlen(msg_));
    msgUntil_ = millis() + 4000;
}

inline void StreetPage::onEnter() {
    loadConfig();
    view_ = V_HOME;
    for (uint8_t i = 0; i < V_COUNT; ++i) { sel_[i] = 0; scroll_[i] = 0; }
    dlg_ = false;
    qn_ = 0;
    msg_[0] = 0;
    prevState_ = api().state();
    if (!api().configured()) {
        setMsg("未配置服务器", "Server not configured");
        return;
    }
    // 开机先要钱包摘要与待办数（两个小响应，串行）
    enqueue(F_WALLET);
    enqueue(F_TODO);
    markDirty();
}

inline void StreetPage::onExit() {
    api().abort();
    qn_ = 0;
    dlg_ = false;
}

inline bool StreetPage::update(uint32_t dt) {
    (void)dt;
    bool prog = false;
    street::Api& a = api();
    if (a.state() == street::Api::ST_IDLE && qn_ > 0) {
        uint8_t f = queue_[0];
        for (uint8_t i = 0; i + 1 < qn_; ++i) queue_[i] = queue_[i + 1];
        qn_--;
        startFetch(f);
        prog = true;
    }
    if (a.busy() && a.step()) prog = true;
    street::Api::State st = a.state();
    if (st != prevState_) {
        if (st == street::Api::ST_DONE) { onDone(); prog = true; }
        else if (st == street::Api::ST_ERROR) { onError(); prog = true; }
        prevState_ = st;
    }
    if (msg_[0] && (int32_t)(millis() - msgUntil_) >= 0) {
        msg_[0] = 0;
        prog = true;
    }
    return prog;
}

inline void StreetPage::startFetch(uint8_t f) {
    lastFetch_ = f;
    street::Api& a = api();
    a.clearWants();
    switch (f) {
        case F_WALLET:
            walletN_ = 0;               // 重进视图先清空，避免重复累加
            a.wantNum("balance", &balance_);
            a.wantNum("fx_price", &fx_);
            a.wantNum("rate", &rate_);
            a.wantArray("txns", &StreetPage::onTxn, this);
            a.beginGet("/api/street/wallet?limit=8");
            break;
        case F_TODO:
            todoN_ = 0;
            a.wantArray("items", &StreetPage::onExchangeItem, this);
            a.beginGet("/api/street/exchange");
            break;
        case F_MARKET:
            marketN_ = 0;
            a.wantNum("count", &marketCount_);
            a.wantArray("items", &StreetPage::onMarketItem, this);
            a.beginGet("/api/street/market");
            break;
        case F_MINE:
            mineN_ = 0;
            investCount_ = 0;
            investPrincipal_ = 0;
            investValue_ = 0;
            a.wantArray("my_listings", &StreetPage::onMyListing, this);
            a.wantArray("my_investments", &StreetPage::onMyInvestment, this);
            a.beginGet("/api/street/mine");
            break;
        case F_APPROVE: {
            char path[64];
            snprintf(path, sizeof(path), "/api/street/exchange/%d/approve", dlgId_);
            a.beginPost(path, "{\"note\":\"掌控板批准\"}");
            break;
        }
        case F_REJECT: {
            char path[64];
            snprintf(path, sizeof(path), "/api/street/exchange/%d/reject", dlgId_);
            a.beginPost(path, "{\"note\":\"掌控板拒绝\"}");
            break;
        }
        default:
            break;
    }
    loading_ = true;
}

inline void StreetPage::onDone() {
    loading_ = false;
    if (api().status() >= 400) {   // 服务端拒绝（如 409 余额不足）→ 报错，不动数据
        onError();
        return;
    }
    switch (lastFetch_) {
        case F_WALLET: walletLoaded_ = true; break;
        case F_MARKET: marketFetched_ = true; break;
        case F_MINE: mineFetched_ = true; break;
        case F_APPROVE:
            removeTodo(dlgId_);
            setMsg("已批准", "Approved");
            break;
        case F_REJECT:
            removeTodo(dlgId_);
            setMsg("已拒绝", "Rejected");
            break;
        default: break;
    }
    api().resetToIdle();
    markDirty();
}

inline void StreetPage::onError() {
    loading_ = false;
    const char* detail = api().errorDetail();
    if (detail && detail[0]) {
        setMsg(detail, detail);          // 服务端说明优先（家庭服务统一中文）
    } else {
        const char* e = api().error();
        if (!strcmp(e, "not configured")) setMsg("未配置服务器", "Not configured");
        else if (!strcmp(e, "connect failed")) setMsg("连不上服务器", "Cannot reach server");
        else if (!strcmp(e, "timeout")) setMsg("请求超时", "Timeout");
        else if (!strcmp(e, "busy")) setMsg("系统忙", "Busy");
        else if (!strcmp(e, "response too large")) setMsg("数据太大", "Too large");
        else setMsg("请求失败", "Request failed");
    }
    api().resetToIdle();
    markDirty();
}

inline void StreetPage::removeTodo(int id) {
    for (uint8_t i = 0; i < todoN_; ++i) {
        if (todo_[i].id != id) continue;
        for (uint8_t k = i; k + 1 < todoN_; ++k) todo_[k] = todo_[k + 1];
        todoN_--;
        break;
    }
    if (sel_[V_TODO] >= todoN_ && todoN_ > 0) sel_[V_TODO] = todoN_ - 1;
}

inline void StreetPage::openView(uint8_t cell) {
    // 首页四张卡片 [钱包/市场/待办/我的] → 视图枚举（V_HOME 之后才是各视图，
    // 序号与枚举值不对齐，必须显式映射，否则点「待办」会进「市场」）
    static const uint8_t kCellMap[4] = {V_WALLET, V_MARKET, V_TODO, V_MINE};
    view_ = (View)kCellMap[cell & 3];
    sel_[view_] = 0;
    scroll_[view_] = 0;
    refreshView();
    markDirty();
}

inline void StreetPage::refreshView() {
    switch (view_) {
        case V_WALLET: enqueue(F_WALLET); break;
        case V_MARKET: enqueue(F_MARKET); break;
        case V_TODO: enqueue(F_TODO); break;
        case V_MINE: enqueue(F_MINE); break;
        default: break;
    }
}

// ---------------- 流式回调 ----------------

inline void StreetPage::onTxn(void* ctx, const char* item, size_t len) {
    (void)len;
    auto* self = (StreetPage*)ctx;
    if (self->walletN_ >= MAX_ROWS) return;
    Row& r = self->wallet_[self->walletN_++];
    r.amount = 0; r.amount2 = 0; r.id = 0; r.kind = 0;
    street::jtext(item, "kind_label", r.title, sizeof(r.title));
    street::jtext(item, "note", r.sub, sizeof(r.sub));
    street::jnum(item, "amount", r.amount);
}

inline void StreetPage::onMarketItem(void* ctx, const char* item, size_t len) {
    (void)len;
    auto* self = (StreetPage*)ctx;
    if (self->marketN_ >= MAX_ROWS) return;
    Row& r = self->market_[self->marketN_++];
    r.amount = 0; r.amount2 = 0; r.id = 0; r.kind = 0;
    street::jtext(item, "title", r.title, sizeof(r.title));
    street::jtext(item, "kind_label", r.sub, sizeof(r.sub));
    if (!street::jnum(item, "amount", r.amount))
        street::jnum(item, "raised_total", r.amount);
    street::jnum(item, "investors", r.amount2);
    bool official = false;
    street::jbool(item, "official", official);
    r.kind = official ? 1 : 0;
}

inline void StreetPage::onExchangeItem(void* ctx, const char* item, size_t len) {
    (void)len;
    auto* self = (StreetPage*)ctx;
    char status[12] = {0};
    street::jtext(item, "status", status, sizeof(status));
    if (strcmp(status, "pending") != 0) return;      // 只留待办
    if (self->todoN_ >= 4) return;
    Row& r = self->todo_[self->todoN_++];
    r.amount = 0; r.amount2 = 0; r.kind = 2;
    street::jtext(item, "kind_label", r.title, sizeof(r.title));
    street::jtext(item, "note", r.sub, sizeof(r.sub));
    street::jnum(item, "street", r.amount);
    street::jnum(item, "rmb", r.amount2);
    street::jint(item, "id", r.id);
}

inline void StreetPage::onMyListing(void* ctx, const char* item, size_t len) {
    (void)len;
    auto* self = (StreetPage*)ctx;
    if (self->mineN_ >= MAX_ROWS) return;
    Row& r = self->mine_[self->mineN_++];
    r.amount = 0; r.amount2 = 0; r.id = 0; r.kind = 3;
    street::jtext(item, "title", r.title, sizeof(r.title));
    street::jtext(item, "kind_label", r.sub, sizeof(r.sub));
    street::jnum(item, "amount", r.amount);
    street::jnum(item, "left", r.amount2);
    street::jint(item, "id", r.id);
}

inline void StreetPage::onMyInvestment(void* ctx, const char* item, size_t len) {
    (void)len;
    auto* self = (StreetPage*)ctx;
    double p = 0, v = 0;
    street::jnum(item, "principal", p);
    street::jnum(item, "current_value", v);
    self->investCount_++;
    self->investPrincipal_ += p;
    self->investValue_ += v;
}

// ---------------- 行数据 ----------------

inline uint8_t StreetPage::rowCount() const {
    switch (view_) {
        case V_WALLET: return walletN_;
        case V_MARKET: return marketN_;
        case V_TODO:   return todoN_;
        case V_MINE:   return mineN_;
        default:       return 0;
    }
}

inline const StreetPage::Row* StreetPage::rowAt(uint8_t i) const {
    switch (view_) {
        case V_WALLET: return &wallet_[i];
        case V_MARKET: return &market_[i];
        case V_TODO:   return &todo_[i];
        case V_MINE:   return &mine_[i];
        default:       return nullptr;
    }
}

inline const char* StreetPage::titleText() const {
    switch (view_) {
        case V_WALLET: return tr("钱包", "Wallet");
        case V_MARKET: return tr("市场", "Market");
        case V_TODO:   return tr("待办", "Tasks");
        case V_MINE:   return tr("我的", "Mine");
        default:       return tr("家行街", "Street");
    }
}

// ---------------- 渲染 ----------------

inline void StreetPage::render(Display& d) {
    if (dlg_) { renderDialog(d); return; }
    if (view_ == V_HOME) { renderHome(d); return; }
    renderList(d);
}

inline void StreetPage::renderHome(Display& d) {
    static const char* LBL_ZH[4] = {"钱包", "市场", "待办", "我的"};
    static const char* LBL_EN[4] = {"Wallet", "Mkt", "Tasks", "Mine"};
    char v0[12], v1[12], v2[12], v3[12];

    if (walletLoaded_) snprintf(v0, sizeof(v0), "%.1f", balance_);
    else strcpy(v0, "-");
    if (marketFetched_) snprintf(v1, sizeof(v1), "%u", (unsigned)marketN_);
    else strcpy(v1, "-");
    snprintf(v2, sizeof(v2), "%u", (unsigned)todoN_);
    if (mineFetched_) snprintf(v3, sizeof(v3), "%u", (unsigned)mineN_);
    else strcpy(v3, "-");
    const char* vals[4] = {v0, v1, v2, v3};

    for (uint8_t i = 0; i < 4; ++i) {
        const int cx = (i & 1) ? 64 : 0;
        const int cy = (i & 2) ? 34 : 14;
        const bool sel = (i == sel_[V_HOME]);
        if (sel) {
            d.fillRect(cx + 1, cy, 62, 13, 1);
            d.setDrawColor(0);
        }
        d.text(lang::current ? LBL_ZH[i] : LBL_EN[i], cx + 3, cy + 1);
        const char* v = vals[i];
        d.text(v, cx + 61 - d.textWidth(v), cy + 1);
        d.setDrawColor(1);
    }

    // 底部：提示 / 加载 / 消息
    if (msg_[0]) {
        d.text(msg_, 2, 52);
    } else if (loading_) {
        glyph::spinner(d, 116, 52, (uint8_t)(millis() / 250));
        d.text(tr("加载中…", "Loading..."), 2, 52);
    } else {
        d.text(tr("长按T+H进入", "Hold T+H"), 2, 52);
    }
}

inline void StreetPage::renderList(Display& d) {
    // 标题行
    char head[40];
    const uint8_t n = rowCount();
    switch (view_) {
        case V_WALLET:
            snprintf(head, sizeof(head), "%s %.2f %s", titleText(), balance_,
                     tr("街币", "st"));
            break;
        case V_MARKET:
            snprintf(head, sizeof(head), "%s · %d %s", titleText(), (int)marketCount_,
                     tr("项", "items"));
            break;
        case V_TODO:
            snprintf(head, sizeof(head), "%s · %u", titleText(), (unsigned)n);
            break;
        case V_MINE:
            snprintf(head, sizeof(head), "%s · %u %s", titleText(), (unsigned)n,
                     tr("发布", "posts"));
            break;
        default:
            head[0] = 0;
            break;
    }
    // 标题行右侧：消息 > 加载中 > 操作提示（不再占用底部，避免压住第三行）
    if (msg_[0]) {
        d.text(msg_, 2, 12);
    } else {
        d.text(head, 2, 12);
        if (loading_) {
            glyph::spinner(d, 118, 14, (uint8_t)(millis() / 250));
        } else {
            const char* hint = (view_ == V_TODO) ? tr("T+H审批", "T+H ok")
                                                  : tr("T+H刷新", "T+H");
            d.text(hint, 126 - d.textWidth(hint), 12);
        }
    }

    if (n == 0) {
        d.text(tr("暂无数据", "No data"), 2, 30);
    } else {
        // 3 行滚动窗口：选中项始终可见
        uint8_t top = scroll_[view_];
        if (sel_[view_] < top) top = sel_[view_];
        if (sel_[view_] > top + 2) top = sel_[view_] - 2;
        if (n <= 3) top = 0;
        scroll_[view_] = top;
        for (uint8_t i = 0; i < 3 && top + i < n; ++i) {
            const uint8_t idx = top + i;
            const Row* r = rowAt(idx);
            if (!r) break;
            const int y = 24 + i * 12;
            const bool sel = (idx == sel_[view_]);
            glyph::rowBg(d, y, sel);
            char left[20];
            strncpy(left, r->title, sizeof(left) - 1);
            left[sizeof(left) - 1] = 0;
            street::utf8Cut(left, 21);   // 最多 7 个汉字（右侧还要留给数值）
            char right[24] = {0};
            switch (view_) {
                case V_WALLET:
                    snprintf(right, sizeof(right), "%+.1f", r->amount);
                    break;
                case V_MARKET:
                    snprintf(right, sizeof(right), "%.0f", r->amount);
                    break;
                case V_TODO:
                    snprintf(right, sizeof(right), "%.0f", r->amount);
                    break;
                case V_MINE:
                    snprintf(right, sizeof(right), "%.1f", r->amount);
                    break;
                default:
                    break;
            }
            glyph::rowText(d, y, sel, left, 3);
            glyph::rowValue(d, y, sel, right, 125);
        }
    }

}

inline void StreetPage::renderDialog(Display& d) {
    d.rect(0, 13, 127, 42);
    char l1[32];
    snprintf(l1, sizeof(l1), "%s %.0f %s %.2f", dlgKind_, dlgStreet_,
             tr("街币", "st"), dlgRmb_);
    d.text(l1, 4, 16);
    char l2[24];
    snprintf(l2, sizeof(l2), "%s: %s",
             tr("动作", "Action"),
             dlgAction_ == 0 ? tr("批准", "Approve") : tr("拒绝", "Reject"));
    d.text(l2, 4, 28);
    d.text(tr("T+H确认 P+Y取消", "T+H ok  P+Y no"), 4, 41);
}

// ---------------- 事件 ----------------

inline PageResult StreetPage::onKeyPressed(char ev) {
    if (dlg_) {
        if (ev == EV_SELECT) {
            dlg_ = false;
            enqueue(dlgAction_ == 0 ? F_APPROVE : F_REJECT);
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_BACK) {
            dlg_ = false;
            markDirty();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {
            dlgAction_ ^= 1;
            markDirty();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    if (ev == EV_BACK) {
        if (view_ != V_HOME) {
            view_ = V_HOME;
            markDirty();
            return RESULT_REDRAW;   // 二级页返回首页（不退出应用）
        }
        return RESULT_POP;          // 首页再按 → 退出应用
    }

    if (ev == EV_SELECT) {
        if (view_ == V_HOME) {
            openView(sel_[V_HOME]);
            return RESULT_REDRAW;
        }
        if (view_ == V_TODO && todoN_ > 0) {
            const Row* r = rowAt(sel_[V_TODO]);
            if (r) {
                dlgId_ = r->id;
                dlgStreet_ = r->amount;
                dlgRmb_ = r->amount2;
                strncpy(dlgKind_, r->title, sizeof(dlgKind_) - 1);
                dlgKind_[sizeof(dlgKind_) - 1] = 0;
                dlgAction_ = 0;
                dlg_ = true;
                markDirty();
                return RESULT_REDRAW;
            }
        }
        refreshView();
        return RESULT_REDRAW;
    }

    if (ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {
        const bool next = (ev == EV_NAV_NEXT);
        if (view_ == V_HOME) {
            sel_[V_HOME] = (uint8_t)((sel_[V_HOME] + (next ? 1 : 3)) % 4);
        } else {
            const uint8_t n = rowCount();
            if (n > 0) {
                if (next) {
                    if (sel_[view_] + 1 < n) sel_[view_]++;
                } else {
                    if (sel_[view_] > 0) sel_[view_]--;
                }
            }
        }
        markDirty();
        return RESULT_REDRAW;
    }

    return RESULT_IGNORED;
}

} // namespace pola
