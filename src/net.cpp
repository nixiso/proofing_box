#include "net.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESPAsyncTCP.h>
#include <ESPAsyncWebServer.h>

#include "secrets.h"

// Wi-Fi strategy:
//   1. Join the home network (STA). WiFi.begin() returns at once; we just poll status.
//   2. Not connected after CONNECT_TIMEOUT_MS (or lost for LOST_TIMEOUT_MS) -> start our own
//      access point "AP_SSID" at http://192.168.4.1 (with a captive portal so phones pop it up).
//   3. While in AP mode, retry the home network every RETRY_INTERVAL_MS, but only when nobody
//      is connected to the AP (a retry makes the radio hop channels and would drop them).
//      On success the AP is shut down.
// Also reachable as http://proofbox.local on the home network (mDNS).

namespace {

constexpr char HOSTNAME[] = "proofbox";
constexpr uint32_t CONNECT_TIMEOUT_MS = 30000;
constexpr uint32_t LOST_TIMEOUT_MS    = 30000;
constexpr uint32_t RETRY_INTERVAL_MS  = 5 * 60000;
constexpr uint32_t RETRY_WINDOW_MS    = 20000;

const IPAddress AP_IP(192, 168, 4, 1);

enum class Mode { Connecting, Connected, AccessPoint };
Mode mode;
uint32_t modeSince;     // when the current mode / retry / outage started
bool apUp = false;
bool retrying = false;  // AP mode: currently trying the home network again
bool lost = false;      // Connected mode: link is down, waiting to see if it comes back

AsyncWebServer server(80);
DNSServer dns;

// Written by web callbacks, consumed by netTakeLimits() in loop().
volatile bool limitsPending = false;
Limits pendingLimits;

bool haveHomeWifi() { return sizeof(WIFI_SSID) > 1; }

void startAp() {
  if (apUp) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  dns.start(53, "*", AP_IP);
  apUp = true;
  Serial.printf("WiFi: access point \"%s\" up, http://%s\n", AP_SSID, AP_IP.toString().c_str());
}

void stopAp() {
  if (!apUp) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apUp = false;
  Serial.println("WiFi: access point off");
}

void enterAccessPoint(uint32_t now) {
  WiFi.disconnect();   // stop background reconnect scans, they disturb the AP
  startAp();
  mode = Mode::AccessPoint;
  modeSince = now;
  retrying = false;
}

void enterConnected(uint32_t now) {
  stopAp();
  mode = Mode::Connected;
  modeSince = now;
  lost = false;
  Serial.printf("WiFi: connected to \"%s\", http://%s or http://%s.local\n", WIFI_SSID,
                WiFi.localIP().toString().c_str(), HOSTNAME);
}

// ---- Web UI ----

const char PAGE[] = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Proofing box</title>
<style>
body{font-family:system-ui,sans-serif;max-width:22rem;margin:1.5rem auto;padding:0 1rem;color:#222}
h1{font-size:1.3rem}.big{font-size:2.6rem;font-weight:600;margin:.2rem 0}
.row{display:flex;justify-content:space-between;margin:.3rem 0}
label{display:block;margin:.8rem 0 .2rem}input{width:100%;font-size:1.2rem;padding:.4rem;box-sizing:border-box}
button{margin-top:1rem;width:100%;font-size:1.1rem;padding:.6rem}
#msg{min-height:1.2rem;margin-top:.6rem}.err{color:#b00}.ok{color:#070}.dim{color:#777;font-size:.85rem}
</style></head><body>
<h1>Proofing box</h1>
<div class="big" id="temp">--</div>
<div class="row"><span>Humidity</span><b id="hum">--</b></div>
<div class="row"><span>Heater</span><b id="relay">--</b></div>
<div class="row"><span>Range</span><b id="range">--</b></div>
<form id="f">
<label for="on">Lower limit - heater ON at or below (&deg;C)</label>
<input id="on" name="on" type="number" step="0.1" min="5" max="45" required>
<label for="off">Upper limit - heater OFF at or above (&deg;C)</label>
<input id="off" name="off" type="number" step="0.1" min="5" max="45" required>
<button>Save</button><div id="msg"></div>
</form>
<p class="dim" id="net"></p>
<script>
const $=id=>document.getElementById(id);let filled=false;
async function poll(){try{const s=await(await fetch('/api/status')).json();
$('temp').textContent=s.fault?'Sensor fault':s.temp.toFixed(1)+' °C';
$('hum').textContent=s.hum==null?'--':s.hum.toFixed(0)+' %';
$('relay').textContent=s.fault?'OFF (fault)':(s.relay?'ON':'off');
$('range').textContent=s.on.toFixed(1)+' – '+s.off.toFixed(1)+' °C';
$('net').textContent=s.net;
if(!filled){$('on').value=s.on;$('off').value=s.off;filled=true}}catch(e){$('net').textContent='Offline?'}}
$('f').onsubmit=async e=>{e.preventDefault();const m=$('msg');
try{const r=await fetch('/api/limits',{method:'POST',body:new URLSearchParams(new FormData($('f')))});
const t=await r.text();m.className=r.ok?'ok':'err';m.textContent=r.ok?'Saved':t;if(r.ok)poll()}
catch(err){m.className='err';m.textContent='Could not reach the box'}};
poll();setInterval(poll,2000);
</script></body></html>)HTML";

void handleStatus(AsyncWebServerRequest* req) {
  char net[80];
  if (mode == Mode::Connected) {
    snprintf(net, sizeof net, "Home WiFi, %s (%d dBm)", WiFi.localIP().toString().c_str(),
             WiFi.RSSI());
  } else {
    snprintf(net, sizeof net, "Direct connection (access point)");
  }
  char hum[8] = "null";
  if (!isnan(status.humidity)) snprintf(hum, sizeof hum, "%.0f", status.humidity);
  char json[220];
  bool fault = status.sensorFault || isnan(status.temp);
  snprintf(json, sizeof json,
           "{\"temp\":%.2f,\"hum\":%s,\"fault\":%s,\"relay\":%s,\"on\":%.1f,\"off\":%.1f,"
           "\"net\":\"%s\"}",
           fault ? 0.0f : status.temp, hum, fault ? "true" : "false",
           status.relayOn ? "true" : "false", status.limits.on, status.limits.off, net);
  req->send(200, "application/json", json);
}

void handleLimits(AsyncWebServerRequest* req) {
  if (!req->hasParam("on", true) || !req->hasParam("off", true)) {
    req->send(400, "text/plain", "Missing on/off");
    return;
  }
  const String& on = req->getParam("on", true)->value();
  const String& off = req->getParam("off", true)->value();
  Limits l = {on.length() ? on.toFloat() : NAN, off.length() ? off.toFloat() : NAN};
  l.on = roundf(l.on * 10) / 10;   // 0.1 C resolution
  l.off = roundf(l.off * 10) / 10;
  if (const char* err = validateLimits(l)) {
    req->send(400, "text/plain", err);
    return;
  }
  pendingLimits = l;
  limitsPending = true;   // applied and saved by loop(), never from this callback
  req->send(200, "text/plain", "OK");
}

void handleNotFound(AsyncWebServerRequest* req) {
  // Captive portal: in AP mode send any foreign host (phone connectivity checks) to our page.
  if (apUp && req->host() != AP_IP.toString()) {
    req->redirect("http://192.168.4.1/");
  } else {
    req->send(404, "text/plain", "Not found");
  }
}

}  // namespace

void netBegin() {
  WiFi.persistent(false);       // don't rewrite credentials to flash on every boot
  WiFi.hostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);  // short drops are healed by the core without our help

  uint32_t now = millis();
  if (haveHomeWifi()) {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);   // returns immediately
    mode = Mode::Connecting;
    modeSince = now;
    Serial.printf("WiFi: joining \"%s\"...\n", WIFI_SSID);
  } else {
    enterAccessPoint(now);
  }

  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) { r->send(200, "text/html", PAGE); });
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/limits", HTTP_POST, handleLimits);
  server.onNotFound(handleNotFound);
  server.begin();
}

void netLoop(uint32_t now) {
  bool up = WiFi.status() == WL_CONNECTED;

  switch (mode) {
    case Mode::Connecting:
      if (up) {
        enterConnected(now);
      } else if (now - modeSince >= CONNECT_TIMEOUT_MS) {
        Serial.println("WiFi: could not join home network");
        enterAccessPoint(now);
      }
      break;

    case Mode::Connected:
      if (up) {
        lost = false;
      } else if (!lost) {
        lost = true;
        modeSince = now;
        Serial.println("WiFi: connection lost, waiting for it to return");
      } else if (now - modeSince >= LOST_TIMEOUT_MS) {
        enterAccessPoint(now);
      }
      break;

    case Mode::AccessPoint:
      if (retrying) {
        if (up) {
          enterConnected(now);
        } else if (now - modeSince >= RETRY_WINDOW_MS) {
          WiFi.disconnect();
          retrying = false;
          modeSince = now;
        }
      } else if (haveHomeWifi() && now - modeSince >= RETRY_INTERVAL_MS &&
                 WiFi.softAPgetStationNum() == 0) {
        Serial.println("WiFi: retrying home network");
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
        retrying = true;
        modeSince = now;
      }
      break;
  }

  if (apUp) dns.processNextRequest();   // non-blocking: handles one pending packet, if any
  MDNS.update();
}

bool netTakeLimits(Limits& out) {
  if (!limitsPending) return false;
  out = pendingLimits;
  limitsPending = false;
  return true;
}
