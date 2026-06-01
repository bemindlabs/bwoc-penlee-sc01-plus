// HTTP config/provisioning surface. See include/http_server.h.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WebServer.h>
#include <WiFi.h>

#include "ble.h"
#include "config.h"
#include "fleet.h"
#include "http_server.h"
#include "wifi_provision.h"
#include "ws_server.h"

namespace {

WebServer server(80);

const char* LEVEL_NAME[] = {"ok", "warn", "info"};

const char* INDEX_HTML = R"HTML(<!doctype html>
<html lang="en"><head>
<meta charset="utf-8"/><meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>BWOC Monitor</title>
<style>
:root{color-scheme:dark}*{box-sizing:border-box}
body{margin:0;font-family:-apple-system,system-ui,sans-serif;background:#0d1117;color:#d9e0e8;padding:16px;font-size:13px}
.hd{display:flex;align-items:center;gap:10px}h1{margin:0;font-size:20px}
.muted{color:#7d8794;font-size:12px}
.card{background:#161b22;border:1px solid #2a313a;border-radius:8px;padding:14px;margin-top:12px}
.kv{display:flex;gap:8px;margin-top:4px}.kv .lbl{color:#7d8794;width:84px;flex-shrink:0}
code{background:rgba(255,255,255,.05);padding:1px 6px;border-radius:4px;font-family:ui-monospace,Menlo,monospace}
.big{font-size:16px;font-weight:600}
.stats{display:grid;grid-template-columns:repeat(5,1fr);gap:6px}
.stat{background:#1c232c;border:1px solid #2a313a;border-radius:8px;padding:8px;text-align:center}
.stat .n{font-size:20px;font-weight:700}.stat .l{color:#7d8794;font-size:10px;text-transform:uppercase}
.row{display:flex;gap:6px;margin-top:8px;flex-wrap:wrap;align-items:center}
input,select,button{background:#21262d;color:#d9e0e8;border:1px solid #2a313a;border-radius:6px;padding:7px 10px;font:inherit;min-width:0}
input{flex:1;min-width:140px}select{flex:1;min-width:140px}button{cursor:pointer}
button:hover:not(:disabled){border-color:#58a6ff}button.primary{background:#238636;border-color:#2ea043}
button.ghost{background:transparent;color:#7d8794;font-size:12px;padding:4px 10px}
.toast{position:fixed;bottom:14px;left:50%;transform:translateX(-50%);background:#161b22;border:1px solid #2a313a;padding:8px 14px;border-radius:8px;color:#7d8794;font-size:12px;display:none}.toast.show{display:block}
.dot{display:inline-block;width:9px;height:9px;border-radius:50%;background:#7d8794;margin-right:5px}.on{background:#3fb950}
</style></head><body>
<div class="hd">
<svg width="34" height="34" viewBox="0 0 64 64" aria-hidden="true"><g stroke="#1c1c1c" stroke-width="2.4" stroke-linejoin="round">
<path d="M15 44 C6 48 4 56 10 60 C18 58 19 50 15 44Z" fill="#a7e0a0"/><path d="M49 44 C58 48 60 56 54 60 C46 58 45 50 49 44Z" fill="#a7e0a0"/>
<path d="M32 50 C10 45 6 30 16 18 C27 26 30 38 32 50Z" fill="#ffb9c8"/><path d="M32 50 C54 45 58 30 48 18 C37 26 34 38 32 50Z" fill="#ffb9c8"/>
<path d="M32 50 C20 41 16 22 24 10 C30 22 33 38 32 50Z" fill="#ffc6d3"/><path d="M32 50 C44 41 48 22 40 10 C34 22 31 38 32 50Z" fill="#ffc6d3"/>
<path d="M32 50 C30 36 30 16 32 6 C34 16 34 36 32 50Z" fill="#ffd6e1"/>
<path d="M32 52 C22 46 20 32 28 24 C32 32 33 44 32 52Z" fill="#ef6e7d"/><path d="M32 52 C42 46 44 32 36 24 C32 32 31 44 32 52Z" fill="#ef6e7d"/>
<path d="M32 52 C30 42 30 30 32 22 C34 30 34 42 32 52Z" fill="#f4889a"/></g></svg>
<div><h1>BWOC Monitor</h1><div class="muted" id="summary">—</div></div>
</div>

<div class="card">
<div class="muted">Push fleet data to</div>
<div class="kv"><span class="lbl">WebSocket</span><code class="big" id="wsurl">—</code></div>
<div class="kv"><span class="lbl">BLE name</span><code id="blename">—</code></div>
<div class="kv"><span class="lbl">Links</span><span><span class="dot" id="wsdot"></span>ws <span id="wsc">0</span> · <span class="dot" id="bledot"></span>ble</span></div>
</div>

<div class="card">
<div class="stats" id="stats"></div>
</div>

<div class="card">
<div class="muted">Connection</div>
<div class="kv"><span class="lbl">Wi-Fi</span><span id="wifi">—</span></div>
<div class="kv"><span class="lbl">SSID</span><code id="ssid">—</code></div>
<div class="kv"><span class="lbl">STA IP</span><code id="staip">—</code></div>
<div class="kv"><span class="lbl">AP IP</span><code id="apip">—</code></div>
</div>

<div class="card">
<div class="muted">Wi-Fi configuration</div>
<div class="row"><span class="muted" style="width:60px">Mode</span>
<select id="wifimode"><option value="0">Off</option><option value="1">Station</option><option value="2">Hotspot</option><option value="3">Both — STA + AP</option></select></div>
<div class="row"><select id="netlist"><option value="">— Scan —</option></select><button onclick="scanNets()">Scan</button></div>
<div class="row"><input id="netssid" placeholder="SSID" autocomplete="off"/><input id="netpass" type="password" placeholder="password" autocomplete="off"/><button class="primary" onclick="connectNet()">Connect</button></div>
<div class="row"><button class="ghost" onclick="apiPost('/api/wifi/disconnect')">Disconnect</button><button class="ghost" onclick="forgetNet()">Forget saved</button></div>
</div>

<div class="toast" id="toast"></div>
<script>
function toast(m){const t=document.getElementById('toast');t.textContent=m;t.classList.add('show');setTimeout(()=>t.classList.remove('show'),2500);}
async function apiPost(u){const r=await fetch(u,{method:'POST'});toast(r.ok?'OK':'failed');refresh();}
function el(i){return document.getElementById(i);}
async function refresh(){try{
 const j=await(await fetch('/api/info')).json();const w=j.wifi;
 el('wifi').textContent=w.status;el('ssid').textContent=w.ssid||'—';el('staip').textContent=w.sta_ip;el('apip').textContent=w.ap_ip;el('wifimode').value=String(w.mode);
 const ss=el('netssid');if(!ss.matches(':focus')&&!ss.value)ss.value=w.ssid||'';
 const ip=(w.sta_ip&&w.sta_ip!=='0.0.0.0')?w.sta_ip:w.ap_ip;
 el('wsurl').textContent='ws://'+ip+':'+j.ws_port;
 el('blename').textContent=j.ble_name;
 el('wsc').textContent=j.ws_clients;el('wsdot').className='dot'+(j.ws_clients>0?' on':'');el('bledot').className='dot'+(j.ble_connected?' on':'');
 const f=j.fleet;el('summary').textContent=f.valid?(f.summary+(f.stale?'  ⚠ stale':'')):'waiting for a push';
 const c=f.counts||{};const cards=[['agents',c.agents],['active',c.active],['running',c.running],['sessions',c.sessions],['inbox',c.inbox]];
 el('stats').innerHTML=cards.map(([l,n])=>`<div class="stat"><div class="n">${n??'—'}</div><div class="l">${l}</div></div>`).join('');
}catch(e){}}
async function scanNets(){toast('scanning…');await fetch('/api/wifi/scan',{method:'POST'});setTimeout(async()=>{const t=await(await fetch('/api/wifi/scan-result')).text();const sel=el('netlist');sel.innerHTML='<option value="">— pick —</option>';t.split('\n').map(l=>l.trim()).filter(Boolean).map(l=>{const p=l.split('\t');return{ssid:p[0],rssi:+p[1]||-100};}).sort((a,b)=>b.rssi-a.rssi).forEach(r=>{const o=document.createElement('option');o.value=r.ssid;o.textContent=`${r.ssid} (${r.rssi})`;sel.appendChild(o);});sel.onchange=()=>{if(sel.value)el('netssid').value=sel.value;};toast('done');},4500);}
async function connectNet(){const ssid=el('netssid').value.trim();if(!ssid){toast('SSID required');return;}const body=`ssid=${encodeURIComponent(ssid)}&pass=${encodeURIComponent(el('netpass').value)}`;const r=await fetch('/api/wifi/connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});toast(r.ok?'connecting…':'failed');el('netpass').value='';refresh();}
async function forgetNet(){if(confirm('Forget saved Wi-Fi?'))apiPost('/api/wifi/forget');}
el('wifimode').addEventListener('change',async e=>{await fetch('/api/wifi/mode?m='+e.target.value,{method:'POST'});toast('mode updated');refresh();});
refresh();setInterval(refresh,2500);
</script></body></html>)HTML";

void handle_root() { server.send(200, "text/html; charset=utf-8", INDEX_HTML); }

void handle_info() {
  const FleetData& d = fleet_data();
  JsonDocument doc;
  JsonObject w = doc["wifi"].to<JsonObject>();
  w["mode"] = wifi_get_mode();
  w["status"] = wifi_status_string();
  w["ssid"] = wifi_current_ssid();
  w["sta_ip"] = WiFi.localIP().toString();
  w["ap_ip"] = WiFi.softAPIP().toString();
  doc["ws_port"] = WS_PORT;
  doc["ws_clients"] = ws_client_count();
  doc["ble_connected"] = ble_is_connected();
  doc["ble_name"] = WiFi.softAPSSID();

  JsonObject f = doc["fleet"].to<JsonObject>();
  f["valid"] = d.valid;
  f["summary"] = d.summary;
  f["stale"] = d.valid && (millis() - d.updated_ms) > FLEET_STALE_MS;
  JsonObject c = f["counts"].to<JsonObject>();
  c["agents"] = d.total; c["active"] = d.active; c["running"] = d.running;
  c["sessions"] = d.sessions; c["inbox"] = d.inbox;

  String out; serializeJson(doc, out);
  server.send(200, "application/json", out);
}

void handle_wifi_connect() {
  if (!server.hasArg("ssid")) { server.send(400, "application/json", "{\"error\":\"missing ssid\"}"); return; }
  wifi_set_ssid(server.arg("ssid").c_str());
  wifi_set_pass(server.hasArg("pass") ? server.arg("pass").c_str() : "");
  wifi_apply(1);
  server.send(200, "application/json", "{\"ok\":true}");
}
void handle_wifi_disconnect() { wifi_apply(2); server.send(200, "application/json", "{\"ok\":true}"); }
void handle_wifi_forget()     { wifi_apply(3); server.send(200, "application/json", "{\"ok\":true}"); }
void handle_wifi_scan()       { wifi_apply(4); server.send(200, "application/json", "{\"ok\":true}"); }
void handle_wifi_scan_result(){ server.send(200, "text/plain; charset=utf-8", wifi_scan_result()); }
void handle_wifi_mode() {
  if (!server.hasArg("m")) { server.send(400, "application/json", "{\"error\":\"missing m\"}"); return; }
  uint8_t m = (uint8_t)server.arg("m").toInt();
  if (m > 3) { server.send(400, "application/json", "{\"error\":\"bad m\"}"); return; }
  wifi_set_mode(m);
  server.send(200, "application/json", "{\"ok\":true}");
}
void handle_not_found() { server.send(404, "text/plain", "BWOC Monitor: 404"); }

}  // namespace

void http_init() {
  server.on("/", HTTP_GET, handle_root);
  server.on("/api/info", HTTP_GET, handle_info);
  server.on("/api/wifi/connect", HTTP_POST, handle_wifi_connect);
  server.on("/api/wifi/disconnect", HTTP_POST, handle_wifi_disconnect);
  server.on("/api/wifi/forget", HTTP_POST, handle_wifi_forget);
  server.on("/api/wifi/scan", HTTP_POST, handle_wifi_scan);
  server.on("/api/wifi/scan-result", HTTP_GET, handle_wifi_scan_result);
  server.on("/api/wifi/mode", HTTP_POST, handle_wifi_mode);
  server.onNotFound(handle_not_found);
  server.begin();
  Serial.println("[http] config UI on :80");
}

void http_tick() { server.handleClient(); }
