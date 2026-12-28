// ============================================================
// 文件: firmware/src/services/DeXServer.h
// 用途: DeX 模式 —— ESP32 多应用服务器，电脑浏览器当桌面显示器。
//
// 架构:
//   电脑浏览器：多窗口桌面（拖拽/缩放/关闭），每个窗口 = 一个板端应用
//   掌控板：   运行应用 + 离屏渲染 → 推送位图 → 接收鼠标键盘事件
//   掌控板屏幕：粒子动画（数据上云特效），象征向浏览器传输画面
//
// 协议（WebSocket :81/ws）:
//   板端→浏览器: 1025B binary [slot_id:u8][1024B framebuffer]
//   浏览器→板端: text "OPEN <slot> <app>", "CLOSE <slot>", "K <slot> <key>"
//
// App 槽位（4个）:
//   Timer=0, Stopwatch=1, Calculator=2, Notes=3, Games=4, Weather=5
//   每个槽位独立的 PolaPage* + 1024B 帧缓冲，核1 主循环逐槽离屏渲染。
//
// 线程:
//   核0: DeX 网络任务（accept/recv/send WebSocket）
//   核1: 主渲染循环（slot 渲染 + OLED 粒子动画）
//   核间通过 volatile 标志 + 双缓冲帧数据通信
// ============================================================
#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "core/Events.h"
#include "hal/Display.h"
#include "config.h"

namespace pola {

class PolaPage;

struct DeXSlot {
    PolaPage* page = nullptr;
    uint8_t  buffer[1024] = {};   // 128x64 单色帧缓冲
    uint8_t  ready[1024] = {};    // 双缓冲：上次发给网络任务的稳定帧
    volatile bool  dirty   = false;
    volatile bool  active  = false;
    char     appId[12] = {};

    void open(const char* id, PolaPage* p) {
        page = p; active = true; dirty = true;
        snprintf(appId, sizeof(appId), "%s", id);
    }
    void close() { page = nullptr; active = false; dirty = false; }
};

class DeXServer {
public:
    static constexpr uint16_t PORT      = 81;
    static constexpr uint8_t  MAX_SLOTS = 4;

    static DeXServer& instance() { static DeXServer s; return s; }

    void start(EventQueue* events, Display* display);
    void stop();
    bool active() const { return running_; }
    uint16_t framesSent() const { return framesSent_; }
    uint8_t slotsActive() const {
        uint8_t n = 0;
        for (uint8_t i = 0; i < MAX_SLOTS; ++i) if (slots_[i].active) ++n;
        return n;
    }
    const char* url(char* buf, size_t cap) const;

    // 槽位管理（主循环调用）
    DeXSlot& slot(uint8_t i) { return slots_[i]; }
    uint8_t  slotCount() const { return MAX_SLOTS; }

    // 双缓冲: 主循环渲染完后换出就绪帧，网络任务取走发送
    void swapSlotFrame(uint8_t i);
    bool hasReadyFrames() const { return framesReady_; }
    void clearReadyFrames() { framesReady_ = false; }

    // ---- 屏幕镜像(系统功能): 推送真实 OLED 帧给浏览器 ----
    // 伪槽位 0xFE; 浏览器端自动弹出"板载屏幕"镜像窗口。
    // 核1 renderFrame 后调用(仅核1 写), 网络任务(核0)读走;
    // 上一帧未取走时丢弃新帧(镜像允许掉帧, 避免撕裂)。
    static constexpr uint8_t MIRROR_SLOT = 0xFE;
    void pushMirror(const uint8_t* fb) {
        if (mirrorReady_) return;
        memcpy(mirrorBuf_[mirrorIdx_ & 1], fb, 1024);
        mirrorReadyIdx_ = mirrorIdx_ & 1;
        mirrorIdx_ ^= 1;
        mirrorReady_ = true;
    }
    bool mirrorReady() const { return mirrorReady_; }
    const uint8_t* takeMirror() {
        mirrorReady_ = false;
        return mirrorBuf_[mirrorReadyIdx_];
    }

    // 输入注入（网络任务 → 事件队列）
    void injectInput(char cmd, uint8_t slot = 0);

    // ---- 配对审批(模式3 鉴权): WS 连接必须经设备端物理确认 ----
    // 网络任务置 pending; 核1 弹 DeXPairPage, 用户 T+H/P+Y 应答。
    bool pairPending() const { return pairPending_; }
    void pairRespond(bool allow) {
        if (allow) pairApproved_ = true; else pairDenied_ = true;
    }
    // ---- 考试指令缓冲(核0 handleMsg 写, 核1 PolaOS::pumpDeXCommands 消费) ----
    volatile bool examReqFlag_ = false;
    const char* examReq() const { return examReq_; }
    void consumeExamReq() { examReqFlag_ = false; }
    static constexpr uint32_t PAIR_TIMEOUT_MS = 60000;

private:
    DeXServer() = default;
    static void taskFunc(void* arg);
    void serve();
    bool httpUpgrade(WiFiClient& client, const char* req);
    void sendSlotFrame(WiFiClient& client, uint8_t slot);
    bool readClientMsg(WiFiClient& client, char* buf, size_t cap);
    void handleMsg(const char* msg);

    static const char* findHeader(const char* req, const char* name,
                                   char* val, size_t cap);
    static void wsAcceptKey(const char* key, char out[29]);
    static void sendWsFrame(WiFiClient& client, const uint8_t* data,
                            size_t len, uint8_t opcode);

    DeXSlot   slots_[MAX_SLOTS];
    EventQueue* events_ = nullptr;
    Display*  display_ = nullptr;
    volatile bool running_      = false;
    volatile uint16_t framesSent_ = 0;   // 诊断: 已推送帧数
    volatile bool framesReady_  = false;
    // 配对握手状态(核0 ↔ 核1)
    volatile bool pairPending_  = false;
    volatile bool pairApproved_ = false;
    volatile bool pairDenied_   = false;
    char examReq_[24] = {};              // "ON <app>" / "OFF" / "PIN <4>"
    // 屏幕镜像(核1 写 / 核0 读)
    uint8_t mirrorBuf_[2][1024] = {};
    volatile uint8_t mirrorIdx_ = 0, mirrorReadyIdx_ = 0;
    volatile bool mirrorReady_ = false;
    TaskHandle_t task_ = nullptr;
};

// ==================== 桌面 UI HTML（PROGMEM） ====================
const char DEX_HTML[] PROGMEM = R"==(
<!DOCTYPE html><html lang="zh"><head><meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>POLA DeX</title>
<style>
/* 朴素单色设计: 与板端 OLED 完全一致的黑白观感 */
*{margin:0;padding:0;box-sizing:border-box}
body{background:#e8e8e8;overflow:hidden;font-family:ui-monospace,Menlo,Consolas,monospace;user-select:none}
#desktop{position:fixed;inset:0;background:#fff;
  background-image:repeating-linear-gradient(0deg,transparent 0 7px,#f2f2f2 7px 8px)}
#taskbar{position:fixed;bottom:0;left:0;right:0;height:42px;background:#fff;
  border-top:2px solid #000;display:flex;align-items:center;padding:0 8px;gap:6px;z-index:100}
#launcher{display:flex;gap:6px;padding:0 8px;flex-wrap:nowrap;overflow-x:auto}
.lbtn{height:32px;padding:0 10px;background:#fff;border:1px solid #000;color:#000;
  font-size:12px;cursor:pointer;font-family:inherit}
.lbtn:hover{background:#000;color:#fff}
#tbtns{display:flex;gap:6px;flex:1;overflow-x:auto;padding:0 4px}
.tbtn{height:30px;padding:0 10px;background:#fff;border:1px solid #000;color:#000;
  font-size:12px;cursor:pointer;white-space:nowrap;font-family:inherit}
.tbtn.active{background:#000;color:#fff}
#clock{color:#000;font-size:12px;margin-left:auto;padding-right:4px}
.win{position:absolute;background:#fff;border:2px solid #000;
  min-width:200px;display:flex;flex-direction:column;overflow:hidden}
.win.focus{border-width:3px}
.wtitle{height:26px;background:#000;color:#fff;display:flex;align-items:center;
  padding:0 8px;cursor:move;font-size:12px;gap:8px}
.wtitle .wname{flex:1}
.wtitle .wclose{width:20px;height:20px;background:#fff;border:1px solid #000;color:#000;
  font-size:12px;cursor:pointer;line-height:1}
.wtitle .wclose:hover{background:#000;color:#fff}
.wbody{flex:1;display:flex;align-items:center;justify-content:center;background:#000}
.wbody canvas{image-rendering:pixelated;display:block}
.resizer{position:absolute;right:0;bottom:0;width:14px;height:14px;cursor:nwse-resize;
  background:linear-gradient(135deg,transparent 50%,#000 50%)}
</style></head><body>
<div id="desktop"></div>
<div id="taskbar">
  <div id="launcher">
    <button class="lbtn" onclick="openApp(0,'Timer')">计时器</button>
    <button class="lbtn" onclick="openApp(0,'Stopwatch')">秒表</button>
    <button class="lbtn" onclick="openApp(0,'Calc')">计算器</button>
    <button class="lbtn" onclick="openApp(0,'Notes')">便签</button>
    <button class="lbtn" onclick="openApp(0,'Games')">游戏</button>
    <button class="lbtn" onclick="openApp(0,'Weather')">天气</button>
  </div>
  <div id="tbtns"></div>
  <div id="wsstat" style="color:#000;font-size:11px;padding:0 6px">WS:连接中</div>
  <div id="clock"></div>
</div>
<script>
var ws,scale=3,wins={},winOrder=[],activeWin=null,slotApps={},freeSlots=[0,1,2,3],mirrorClosed=false;
var heldKeys={};
function keyMap(e){var m={ArrowLeft:'<',ArrowRight:'>',ArrowUp:'[',ArrowDown:']',
  Enter:'S',Escape:'B'};return m[e]||e}
function sendKey(c){
  if(activeWin===null)return;
  ws.send('K '+activeWin+' '+c);
}
function releaseKey(c){var t=heldKeys[c];if(t){clearTimeout(t);delete heldKeys[c]}}
var W=128*scale,H=64*scale;
function $(id){return document.getElementById(id)}
function connect(){
  ws=new WebSocket('ws://'+location.host+'/ws');ws.binaryType='arraybuffer';
  ws.onopen=function(){$('wsstat').textContent='WS:已连接 帧:0'}
  ws.onclose=function(){$('wsstat').textContent='WS:断开(重连中)';setTimeout(connect,2000)}
  ws.onerror=function(){$('wsstat').textContent='WS:错误';ws.close()}
  var frameCnt=0;
  ws.onmessage=function(e){
    if(typeof e.data==='string')return;
    var buf=new Uint8Array(e.data);
    if(buf.length!==1025){$('wsstat').textContent='WS:坏帧 len='+buf.length;return;}
    frameCnt++;
    $('wsstat').textContent='WS:已连接 帧:'+frameCnt;
    var sid=buf[0],fb=buf.slice(1);
    if(sid===254){ /* 板载屏幕镜像: 自动创建镜像窗口(手动关闭后不再重建) */
      if(!wins['s254']&&!mirrorClosed){makeWin(254,'板载屏幕',40,640)}
      if(wins['s254'])drawFb(254,fb);return;
    }
    var w=wins['s'+sid];if(!w||!w.ctx)return;
    drawFb(sid,fb);
  }
}
function drawFb(sid,fb){
  var w=wins['s'+sid];if(!w||!w.ctx)return;
  var d=w.img.data;
  /* U8g2 全缓冲布局: 列优先字节 — byte=(y>>3)*128+x, bit=y&7 (LSB=顶部) */
  for(var y=0;y<64;y++){
    var band=(y>>3)*128, bitpos=y&7;
    for(var x=0;x<128;x++){
      var on=(fb[band+x]>>bitpos)&1;
      var i=(y*128+x)*4, c=on?255:0;
      d[i]=c;d[i+1]=c;d[i+2]=c;d[i+3]=255;
    }
  }
  w.ctx.putImageData(w.img,0,0);
}
function makeWin(slot,name,x,y){
  var win=document.createElement('div');win.className='win focus';win.id='w_s'+slot;
  win.style.left=x+'px';win.style.top=y+'px';
  win.style.width=(W+6)+'px';win.style.height=(H+26+6)+'px';
  win.innerHTML='<div class="wtitle" id="wt_s'+slot+'"><span class="wname">'+name+
    '</span><button class="wclose" onclick="closeWin('+slot+')">✕</button></div>'+
    '<div class="wbody"><canvas width="128" height="64" id="cv_s'+slot+'"></canvas></div>'+
    '<div class="resizer" id="rz_s'+slot+'"></div>';
  $('desktop').appendChild(win);
  var cv=$('cv_s'+slot);
  cv.style.width=W+'px';cv.style.height=H+'px';
  wins['s'+slot]={el:win,ctx:cv.getContext('2d'),
    img:cv.getContext('2d').createImageData(128,64)};
  winOrder.push(slot);addTab(slot,name);
  setupDrag(win,$('wt_s'+slot),slot);
  setupResize(win,$('rz_s'+slot),slot);
  win.addEventListener('mousedown',function(){focusWin(slot)});
  focusWin(slot)
}
function openApp(slot,app){
  if(!slot&&freeSlots.length){slot=freeSlots.shift()}
  if(wins['s'+slot])return;
  if(!slotApps['s'+slot]){ws.send('OPEN '+slot+' '+app);var winfo=winInfo[app]||{name:app,x:40+slot*340,y:40+slot*60}}
  else{ws.send('OPEN '+slot+' '+slotApps['s'+slot]);var winfo=winInfo[slotApps['s'+slot]]}
  slotApps['s'+slot]=app;
  var wrap=$('desktop');
  var win=document.createElement('div');win.className='win focus';win.id='w_s'+slot;
  win.style.left=winfo.x+'px';win.style.top=winfo.y+'px';
  win.style.width=(W+6)+'px';win.style.height=(H+26+6)+'px';
  win.innerHTML='<div class="wtitle" id="wt_s'+slot+'"><span class="wname">'+winfo.name+'</span>'+
    '<button class="wclose" onclick="closeWin('+slot+')">✕</button></div>'+
    '<div class="wbody"><canvas width="128" height="64" id="cv_s'+slot+'"></canvas></div>'+
    '<div class="resizer" id="rz_s'+slot+'"></div>';
  wrap.appendChild(win);
  var cv=$('cv_s'+slot);
  /* 初始即放大到 3x, 否则画布只有 128x64 物理像素, 看起来"空" */
  cv.style.width=W+'px';cv.style.height=H+'px';
  wins['s'+slot]={el:win,ctx:cv.getContext('2d'),
    img:cv.getContext('2d').createImageData(128,64)};
  winOrder.push(slot);
  addTab(slot,winfo.name);
  setupDrag(win,$('wt_s'+slot),slot);
  setupResize(win,$('rz_s'+slot),slot);
  win.addEventListener('mousedown',function(){focusWin(slot)});
  focusWin(slot)
}
function closeWin(slot){
  if(slot===254)mirrorClosed=true;
  ws.send('CLOSE '+slot);var w=wins['s'+slot];
  if(w){w.el.remove();delete wins['s'+slot]}
  delete slotApps['s'+slot];
  freeSlots.push(slot);freeSlots.sort();
  var idx=winOrder.indexOf(slot);if(idx>=0)winOrder.splice(idx,1);
  removeTab(slot);if(activeWin===slot)activeWin=null
}
function focusWin(slot){
  activeWin=slot;
  Object.keys(wins).forEach(function(k){
    var s=parseInt(k.slice(1));wins[k].el.classList.toggle('focus',s===slot)
  });
  updateTabs()
}
function addTab(slot,name){
  var tb=$('tbtns');var b=document.createElement('button');
  b.className='tbtn active';b.id='tb_'+slot;b.textContent=name;
  b.onclick=function(){focusWin(slot)};tb.appendChild(b);updateTabs()
}
function removeTab(slot){var b=$('tb_'+slot);if(b)b.remove();updateTabs()}
function updateTabs(){
  Object.keys(wins).forEach(function(k){
    var s=parseInt(k.slice(1));var b=$('tb_'+s);
    if(b)b.classList.toggle('active',s===activeWin)
  })
}
function setupDrag(win,titleEl,slot){
  var ox,oy,sx,sy,down=false;
  titleEl.addEventListener('mousedown',function(e){down=true;ox=e.clientX;oy=e.clientY;
    sx=win.offsetLeft;sy=win.offsetTop;focusWin(slot);e.preventDefault()});
  document.addEventListener('mousemove',function(e){if(!down)return;
    win.style.left=(sx+e.clientX-ox)+'px';win.style.top=(sy+e.clientY-oy)+'px'});
  document.addEventListener('mouseup',function(){down=false})
}
function setupResize(win,rz,slot){
  var ox,oy,sw,sh,down=false;
  rz.addEventListener('mousedown',function(e){down=true;ox=e.clientX;oy=e.clientY;
    sw=win.offsetWidth;sh=win.offsetHeight;e.stopPropagation()});
  document.addEventListener('mousemove',function(e){if(!down)return;
    var nw=Math.max(200,sw+e.clientX-ox),nh=Math.max(100,sh+e.clientY-oy);
    win.style.width=nw+'px';win.style.height=nh+'px';
    var c=$('cv_s'+slot);if(c){c.style.width=(nw-6)+'px';c.style.height=(nh-32)+'px'}});
  document.addEventListener('mouseup',function(){down=false})
}
var winInfo={
  Timer:{name:'计时器',x:40,y:40},Stopwatch:{name:'秒表',x:460,y:40},
  Calc:{name:'计算器',x:40,y:320},Notes:{name:'便签',x:460,y:320},
  Games:{name:'游戏',x:40,y:600},Weather:{name:'天气',x:460,y:600}
};
document.addEventListener('keydown',function(e){
  if(activeWin===null)return;
  var c=keyMap(e.key);
  if(c.length===1){
    if(e.repeat)return;          // 自绘长按重复: 400ms 延迟后 120ms/次
    if(heldKeys[c])return;
    sendKey(c);
    var rep=function(){sendKey(c);heldKeys[c]=setTimeout(rep,120)};
    heldKeys[c]=setTimeout(rep,400);
  }
  e.preventDefault()
});
document.addEventListener('keyup',function(e){
  var c=keyMap(e.key);if(c.length===1)releaseKey(c)
});
window.addEventListener('blur',function(){
  Object.keys(heldKeys).forEach(function(c){clearTimeout(heldKeys[c])});
  heldKeys={}
});
function tick(){var d=new Date();$('clock').textContent=
  d.getHours().toString().padStart(2,'0')+':'+d.getMinutes().toString().padStart(2,'0')}
setInterval(tick,1000);tick();connect();
</script></body></html>
)==";

} // namespace pola