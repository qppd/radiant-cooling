// RadiantCoolingMonitor - Gateway ESP32 firmware
// Migrated to FirebaseClient (Mobizt) - async RTDB + SSE streaming
// Preserves all existing sensor acquisition, ESP-NOW control, and local automation.
//
// Firebase capabilities integrated:
//   1. SET   - current telemetry, state, heartbeat  (FirebaseSync)
//   2. UPDATE- device registry merge (FirebaseSync)
//   3. PUSH  - historical records, events, alerts   (FirebaseSync)
//   4. STREAM- SSE for config + control commands     (FirebaseManager)
//   5. FCM   - notification publishing to RTDB,      (FirebaseMessaging)
//              delivered by backend Cloud Function

#include "Config.h"
#include "TemperatureSensor.h"
#include "WifiProvisioner.h"
#include "EspNowTransport.h"
#include "JsonProtocol.h"

// New FirebaseClient-based modules
// Define SSL_CLIENT before any Firebase includes
#ifdef ESP32
#include <WiFiClientSecure.h>
#define SSL_CLIENT WiFiClientSecure
#endif

#include "FirebaseManager.h"
#include "FirebaseSync.h"
#include "FirebaseMessaging.h"
#include <ArduinoJson.h>  // for JsonDocument

// Existing modules
#include "WeatherApi.h"
#include "ClimateControl.h"
#include "SettingsStore.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <time.h>

// ── 4x ceiling DS18B20 sensors ─────────────────────────────────────────
TemperatureSensor ceiling1(PIN_TEMP_CEILING_1, 1);
TemperatureSensor ceiling2(PIN_TEMP_CEILING_2, 1);
TemperatureSensor ceiling3(PIN_TEMP_CEILING_3, 1);
TemperatureSensor ceiling4(PIN_TEMP_CEILING_4, 1);

static const uint8_t kCeilingPins[TEMP_COUNT] = {
  PIN_TEMP_CEILING_1, PIN_TEMP_CEILING_2, PIN_TEMP_CEILING_3, PIN_TEMP_CEILING_4
};

TemperatureSensor* ceilingSensor(uint8_t index) {
  switch (index) {
    case 0: return &ceiling1;
    case 1: return &ceiling2;
    case 2: return &ceiling3;
    case 3: return &ceiling4;
    default: return nullptr;
  }
}

void beginCeilings() {
  ceiling1.begin();
  ceiling2.begin();
  ceiling3.begin();
  ceiling4.begin();
}

void requestCeilingTemps() {
  ceiling1.requestTemperatures();
  ceiling2.requestTemperatures();
  ceiling3.requestTemperatures();
  ceiling4.requestTemperatures();
}

void readCeilingTemps(float* out) {
  for (uint8_t i = 0; i < TEMP_COUNT; i++) {
    TemperatureSensor* s = ceilingSensor(i);
    out[i] = s ? s->readC(0) : DEVICE_DISCONNECTED_C;
  }
}

// ── Component instances ────────────────────────────────────────────────
WifiProvisioner wifi(WIFI_AP_NAME, PIN_WIFI_RESET_BUTTON);
EspNowTransport espNow;

// NEW: FirebaseManager owns the app lifecycle, auth, and stream handlers
FirebaseManager firebaseManager;
FirebaseSync cloud;  // uses g_firebaseManager

// FCM notifications: publish events to RTDB; backend delivers FCM
FirebaseMessaging notifier;

WeatherApi weather(WEATHER_LOCATION);
SettingsStore settings;

// ── Scheduling state ───────────────────────────────────────────────────
unsigned long lastPublishMs = 0;
unsigned long lastWeatherMs = 0;
unsigned long lastHistoryPushMs = 0;
unsigned long lastEventPushMs = 0;
uint32_t seq = 0;

// ── Control state (preserved from existing architecture) ──────────────
ControlInputs inputs;
ControlParams  params;
DhConfig      dhConfig;
bool pumpsOn = false;
unsigned long lastPumpCmdMs = 0;
bool pumpCmdPending = true;
bool dhConfigDirty = true;

bool chillerCompressorOn = false;
bool chillerOutgoingPumpOn = false;
bool chillerOutputsKnown = false;
bool manualCompressorOn = false;
bool manualOutgoingPumpOn = false;
bool manualOutputsKnown = false;
bool manualCmdPending = false;
bool autoSyncPending = false;
bool dhDehumidifierOn = false;
bool dhOutputsKnown = false;
bool manualDehumidifierOn = false;
bool manualDhKnown = false;
unsigned long lastDhCmdMs = 0;
unsigned long lastManualWriteMs = 0;
bool chillerWaterFault = false;

// ── Cloud + weather shared state ──────────────────────────────────────
volatile bool cloudOnlineFlag = false;
bool wifiWasConnected = false;

struct SharedWeather {
  bool  valid = false;
  float tempC = -100.0f;
  float dewPointC = -100.0f;
  float humidityPct = -100.0f;
  unsigned long updatedMs = 0;
};

SharedWeather wxState;
SemaphoreHandle_t wxMutex = nullptr;

struct SharedWeather weatherGet() {
  SharedWeather copy;
  if (!wxMutex) return wxState;
  xSemaphoreTake(wxMutex, portMAX_DELAY);
  copy = wxState;
  xSemaphoreGive(wxMutex);
  return copy;
}

void weatherSet(const WeatherConditions& wx) {
  if (!wxMutex) return;
  xSemaphoreTake(wxMutex, portMAX_DELAY);
  wxState.valid = true;
  wxState.tempC = wx.tempC;
  wxState.dewPointC = wx.dewPointC;
  wxState.humidityPct = wx.humidityPct;
  wxState.updatedMs = millis();
  xSemaphoreGive(wxMutex);
}

void weatherClear() {
  if (!wxMutex) return;
  xSemaphoreTake(wxMutex, portMAX_DELAY);
  wxState.valid = false;
  wxState.tempC = -100.0f;
  wxState.dewPointC = -100.0f;
  wxState.humidityPct = -100.0f;
  wxState.updatedMs = 0;
  xSemaphoreGive(wxMutex);
}

bool weatherIsFresh() {
  if (WiFi.status() != WL_CONNECTED) return false;
  SharedWeather wx = weatherGet();
  return wx.valid && (millis() - wx.updatedMs < WEATHER_STALE_S * 1000UL);
}

// ── Control stream state tracking ─────────────────────────────────────
String lastCtrlMode = "";
float  lastCtrlSetpoint = -999.0f;

// ── ESP-NOW RX queue ──────────────────────────────────────────────────
typedef struct {
  uint8_t mac[6];
  uint8_t data[250];
  size_t  len;
} EspNowRxPacket;
QueueHandle_t espNowQueue;

// ── Cloud task (dedicated 20 KB stack) ────────────────────────────────
typedef struct {
  char path[96];
  char json[512];
  bool merge;  // true = UPDATE (merge), false = SET (replace)
} CloudWrite;

QueueHandle_t cloudQueue = nullptr;
static const uint8_t kCloudBatchMax = 8;
static const uint32_t kCloudTaskStack = 20480;

void enqueueCloudWrite(const String& path, const String& json,
                       bool merge = false) {
  if (!cloudQueue) return;
  CloudWrite item;
  strlcpy(item.path, path.c_str(), sizeof(item.path));
  strlcpy(item.json, json.c_str(), sizeof(item.json));
  item.merge = merge;
  if (xQueueSend(cloudQueue, &item, 0) != pdTRUE) {
    Serial.println("[cloud] queue full - write dropped (newest already queued)");
  }
}

volatile bool wxRequestDue = false;
unsigned long lastKeyRefreshMs = 0;

// ── Config poll (REST) ─────────────────────────────────────────────────
// Only the control SSE stream is kept open: every TLS session needs ~40 KB
// of heap, and two streams plus a request aborted the board. The config node
// (control params, weather key, DH config) is polled over REST instead.
static unsigned long lastConfigPollMs = 0;

void serviceConfig(bool force) {
  if (!cloud.isReady()) return;

  const unsigned long now = millis();
  if (!force && lastConfigPollMs != 0 &&
      now - lastConfigPollMs < CONFIG_POLL_MS) return;
  lastConfigPollMs = now;

  String raw;
  if (!cloud.readString(RadiantFirebaseConfig::getConfigPath(), raw)) {
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) {
    Serial.println("[config] poll: invalid JSON");
    return;
  }

  // Control params
  bool paramsChanged = false;
  JsonObjectConst cp = doc["control"]["params"].as<JsonObjectConst>();
  if (!cp.isNull()) {
    if (cp.containsKey("comfort_setpoint_c")) {
      float v = cp["comfort_setpoint_c"] | params.comfortSetpointC;
      if (v > 0 && v != params.comfortSetpointC) {
        params.comfortSetpointC = v;
        paramsChanged = true;
      }
    }
    if (cp.containsKey("dewpoint_margin_c")) {
      float v = cp["dewpoint_margin_c"] | params.dewPointMarginC;
      if (v > 0 && v != params.dewPointMarginC) {
        params.dewPointMarginC = v;
        paramsChanged = true;
      }
    }
    if (cp.containsKey("weather_cool_temp_c")) {
      float v = cp["weather_cool_temp_c"] | params.weatherCoolTempC;
      if (v > 0 && v != params.weatherCoolTempC) {
        params.weatherCoolTempC = v;
        paramsChanged = true;
      }
    }
  }
  if (paramsChanged) {
    settings.saveParams(params);
    Serial.printf("[config] params: setpoint=%.1f margin=%.1f weather_cool=%.1f\n",
                  params.comfortSetpointC, params.dewPointMarginC,
                  params.weatherCoolTempC);
  }

  // WeatherAPI key
  const char* wk = doc["weather_key"] | "";
  if (wk && wk[0] != '\0' && strcmp(wk, weather.key()) != 0) {
    const bool hadKey = weather.hasKey();
    weather.setKey(wk);
    lastKeyRefreshMs = now;
    wxRequestDue = true;
    Serial.printf("[weather] API key %s from Firebase (%u chars)\n",
                  hadKey ? "rotated" : "loaded", (unsigned)strlen(wk));
  }

  // Dehumidifier config
  bool dhChanged = false;
  JsonObjectConst dh = doc["dh"].as<JsonObjectConst>();
  if (!dh.isNull()) {
    float sp = dh["humidity_setpoint_pct"] | dhConfig.humiditySetpointPct;
    if (sp > 0.0f && sp <= 100.0f && sp != dhConfig.humiditySetpointPct) {
      dhConfig.humiditySetpointPct = sp;
      dhChanged = true;
    }
    float db = dh["humidity_deadband_pct"] | dhConfig.humidityDeadbandPct;
    if (db >= 0.0f && db <= 30.0f && db != dhConfig.humidityDeadbandPct) {
      dhConfig.humidityDeadbandPct = db;
      dhChanged = true;
    }
  }
  if (dhChanged) {
    dhConfigDirty = true;
    settings.saveDh(dhConfig);
    sendDhConfig();
  }
}

// ── Weather publish ───────────────────────────────────────────────────
void publishWeather(const WeatherConditions& wx) {
  JsonDocument doc;
  doc["location"]     = WEATHER_LOCATION;
  doc["temp_c"]       = wx.tempC;
  doc["feels_like_c"] = wx.feelsLikeC;
  doc["humidity_pct"] = wx.humidityPct;
  doc["dew_point_c"]  = wx.dewPointC;
  doc["wind_kph"]     = wx.windKph;
  doc["condition"]    = wx.condition;
  doc["is_day"]       = wx.isDay;
  doc["obs_epoch"]    = wx.obsEpoch;
  doc["ts"]           = nowUnix();
  char json[448];
  serializeJson(doc, json, sizeof(json));
  cloud.setJson(
    String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/weather/latest",
    json);
}

void doWeatherFetch() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[weather] skipped - WiFi is offline (sensor-only control)");
    return;
  }

  WeatherConditions wx = weather.fetch();
  if (wx.ok) {
    weatherSet(wx);
    Serial.printf("[weather] ok: temp=%.1fC dewpoint=%.1fC\n", wx.tempC, wx.dewPointC);
    publishWeather(wx);
  } else {
    Serial.println("[weather] fetch failed (key missing or network error)");
    lastKeyRefreshMs = 0;
  }
}

// ── Cloud task ────────────────────────────────────────────────────────
void cloudTask(void*) {
  CloudWrite* batch = (CloudWrite*)malloc(kCloudBatchMax * sizeof(CloudWrite));
  if (!batch) {
    Serial.println("[cloud] batch alloc failed - cloud task stopped");
    vTaskDelete(nullptr);
    return;
  }

  uint32_t retryDelayMs = CLOUD_RETRY_MS;
  uint32_t lastInitAttemptMs = 0;
  bool everAttempted = false;
  bool wifiWasUp = false;
  bool streamsStarted = false;

  for (;;) {
    const bool wifiUp = WiFi.status() == WL_CONNECTED;

    if (wifiUp != wifiWasUp) {
      wifiWasUp = wifiUp;
      if (wifiUp) {
        everAttempted = false;
        retryDelayMs = CLOUD_RETRY_MS;
        Serial.println("[cloud] WiFi restored - reconnecting Firebase");
        // Streams are reopened by the library after reconnect; keep state.
      } else {
        Serial.println("[cloud] WiFi lost - local control continues");
      }
    }

    if (wifiUp) {
      if (!cloud.isReady() &&
          (!everAttempted || millis() - lastInitAttemptMs >= retryDelayMs)) {
        everAttempted = true;
        lastInitAttemptMs = millis();
        Serial.println("[cloud] initializing Firebase...");
        firebaseManager.begin();
      }

      // Poll the app (auth + async tasks)
      firebaseManager.loop();
      cloudOnlineFlag = cloud.isReady();

      // Auth is async, so it usually becomes ready after begin() returns.
      // Open the SSE streams as soon as the app is ready (like SampleFirebase).
      if (cloud.isReady() && !streamsStarted) {
        streamsStarted = true;
        retryDelayMs = CLOUD_RETRY_MS;
        Serial.println("[cloud] Firebase ready");
        firebaseManager.initializeStreams();
        wxRequestDue = true;
      } else if (!cloud.isReady() && everAttempted) {
        if (millis() - lastInitAttemptMs >= retryDelayMs) {
          retryDelayMs = min(retryDelayMs * 2UL, CLOUD_RETRY_MAX_MS);
          lastInitAttemptMs = millis();
          Serial.printf("[cloud] not ready - next attempt in %lu s\n",
                        (unsigned long)(retryDelayMs / 1000));
        }
      }

      // Stream health check
      firebaseManager.checkStreamHealth();

      // Poll config (params, weather key, DH config) over REST.
      serviceConfig(false);
      if (wxRequestDue) {
        wxRequestDue = false;
        doWeatherFetch();
      }
    } else {
      cloudOnlineFlag = false;
      if (wxRequestDue) {
        static unsigned long lastOfflineWxLogMs = 0;
        if (millis() - lastOfflineWxLogMs >= 60000UL) {
          lastOfflineWxLogMs = millis();
          Serial.println("[weather] request queued - waiting for WiFi");
        }
      }
    }

    // Drain the cloud write queue
    int n = 0;
    while (n < kCloudBatchMax &&
           xQueueReceive(cloudQueue, &batch[n], 0) == pdTRUE) {
      n++;
    }
    if (n == 0) {
      if (xQueueReceive(cloudQueue, &batch[n], 200) == pdTRUE) n++;
    }

    // Write the batch (latest write per path wins)
    if (cloud.isReady()) {
      for (int i = 0; i < n; i++) {
        bool superseded = false;
        for (int j = i + 1; j < n; j++) {
          if (strcmp(batch[i].path, batch[j].path) == 0) {
            superseded = true;
            break;
          }
        }
        if (!superseded) {
          if (batch[i].merge) {
            cloud.updateJson(batch[i].path, batch[i].json);
          } else {
            cloud.setJson(batch[i].path, batch[i].json);
          }
        }
      }
    }
    if (n > 0) vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// ── Control mode tracking (mutex-protected) ──────────────────────────
SemaphoreHandle_t modeMutex = nullptr;

String getCtrlMode() {
  if (!modeMutex) return lastCtrlMode;
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  String s = lastCtrlMode;
  xSemaphoreGive(modeMutex);
  return s;
}

void setCtrlMode(const String& m) {
  if (!modeMutex) { lastCtrlMode = m; return; }
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  lastCtrlMode = m;
  xSemaphoreGive(modeMutex);
}

uint32_t nowUnix() {
  time_t t = time(nullptr);
  return t > 1000000000UL ? (uint32_t)t : (uint32_t)(millis() / 1000UL);
}

// ── ESP-NOW send helpers ──────────────────────────────────────────────
void sendTo(const uint8_t* mac, MsgType type, const JsonDocument& payload) {
  char buf[250];
  size_t n = JsonProtocol::encode(type, DEVICE_ID, ++seq, payload, buf, sizeof(buf));
  if (n > 0 && n < sizeof(buf)) espNow.sendTo(mac, (const uint8_t*)buf, n);
}

void sendPumpCmd(bool on) {
  JsonDocument payload;
  payload["cmd"]   = "set_pumps";
  payload["value"] = on ? "on" : "off";
  sendTo(PEER_CHILLER, MsgType::Cmd, payload);
  lastPumpCmdMs = millis();
  Serial.printf("[gateway] cmd chiller: set_pumps %s\n", on ? "on" : "off");
}

void sendCompressorCmd(bool on) {
  JsonDocument payload;
  payload["cmd"]   = "set_compressor";
  payload["value"] = on ? "on" : "off";
  sendTo(PEER_CHILLER, MsgType::Cmd, payload);
  lastPumpCmdMs = millis();
  Serial.printf("[gateway] cmd chiller: set_compressor %s\n", on ? "on" : "off");
}

void sendOutgoingPumpCmd(bool on) {
  JsonDocument payload;
  payload["cmd"]   = "set_outgoing_pump";
  payload["value"] = on ? "on" : "off";
  sendTo(PEER_CHILLER, MsgType::Cmd, payload);
  lastPumpCmdMs = millis();
  Serial.printf("[gateway] cmd chiller: set_outgoing_pump %s\n", on ? "on" : "off");
}

void sendDehumidifierCmd(bool on) {
  JsonDocument payload;
  payload["cmd"]   = "set_dehumidifier";
  payload["value"] = on ? "on" : "off";
  sendTo(PEER_DEHUM, MsgType::Cmd, payload);
  lastDhCmdMs = millis();
  Serial.printf("[gateway] cmd dh: set_dehumidifier %s\n", on ? "on" : "off");
}

void sendChillerModeCmd() {
  JsonDocument payload;
  payload["cmd"]   = "set_mode";
  payload["value"] = getCtrlMode() == "manual" ? "manual" : "auto";
  sendTo(PEER_CHILLER, MsgType::Cmd, payload);
  Serial.printf("[gateway] cmd chiller: set_mode %s\n",
                payload["value"].as<const char*>());
}

void sendDhModeCmd() {
  JsonDocument payload;
  payload["cmd"]   = "set_mode";
  payload["value"] = getCtrlMode() == "manual" ? "manual" : "auto";
  sendTo(PEER_DEHUM, MsgType::Cmd, payload);
  Serial.printf("[gateway] cmd dh: set_mode %s\n",
                payload["value"].as<const char*>());
}

void persistControl() {
  ControlSnapshot snap;
  snap.mode             = getCtrlMode() == "manual" ? "manual" : "auto";
  snap.compressorOn     = manualCompressorOn;
  snap.outgoingPumpOn   = manualOutgoingPumpOn;
  snap.dehumidifierOn   = manualDehumidifierOn;
  snap.outputsKnown     = manualOutputsKnown;
  snap.dhOutputsKnown   = manualDhKnown;
  settings.saveControl(snap);
}

void sendDhConfig() {
  JsonDocument payload;
  payload["humidity_setpoint_pct"] = dhConfig.humiditySetpointPct;
  payload["humidity_deadband_pct"] = dhConfig.humidityDeadbandPct;
  sendTo(PEER_DEHUM, MsgType::Config, payload);
  Serial.printf("[config] DH sent: setpoint=%.1f%% deadband=%.1f%%\n",
                dhConfig.humiditySetpointPct, dhConfig.humidityDeadbandPct);
}

// ── State sync from peers ─────────────────────────────────────────────
void syncChillerPumps(const JsonDocument& data) {
  const char* compressor = data["compressor"] | "";
  const char* pump       = data["outgoing_pump"] | "";
  if (pump[0] == '\0') pump = data["pump1"] | "";
  if (compressor[0] == '\0' && pump[0] == '\0') return;

  if (compressor[0] != '\0') {
    chillerCompressorOn = strcmp(compressor, "on") == 0;
    chillerOutputsKnown = true;
  }
  if (pump[0] != '\0') {
    chillerOutgoingPumpOn = strcmp(pump, "on") == 0;
    chillerOutputsKnown = true;
  }

  if (millis() - lastPumpCmdMs <= 5000UL) return;
  if (compressor[0] != '\0' && chillerCompressorOn != pumpsOn) {
    pumpsOn = chillerCompressorOn;
    pumpCmdPending = false;
    Serial.printf("[sync] chiller reports compressor %s\n",
                  pumpsOn ? "on" : "off");
  }
}

void syncDhOutput(const JsonDocument& data) {
  const char* dehum = data["dehumidifier"] | "";
  if (dehum[0] == '\0') return;
  dhDehumidifierOn = strcmp(dehum, "on") == 0;
  dhOutputsKnown = true;
}

// ── ESP-NOW message handler ───────────────────────────────────────────
void handleMessage(const uint8_t* mac, const uint8_t* data, size_t len) {
  if (len == 0 || len > 250 || !espNowQueue) return;
  EspNowRxPacket pkt;
  memcpy(pkt.mac, mac, 6);
  memcpy(pkt.data, data, len);
  pkt.len = len;
  if (xQueueSend(espNowQueue, &pkt, 0) != pdTRUE) {
    Serial.println("[espnow] RX queue full - packet dropped");
  }
}

void handleIncoming(IncomingMessage& msg) {
  Serial.printf("[espnow] rx type=%d src=%s seq=%u\n",
                (int)msg.type, msg.src.c_str(), msg.seq);

  if (msg.type == MsgType::Telemetry) {
    if (msg.src == "dh") {
      inputs.indoorTempC        = msg.data["temp_c"] | -100.0f;
      inputs.indoorHumidityPct = msg.data["humidity_pct"] | 0.0f;
      syncDhOutput(msg.data);
      if (dhConfigDirty) {
        sendDhConfig();
        dhConfigDirty = false;
      }
    } else if (msg.src == "chiller") {
      const float waterC = msg.data["water_temp_c"] | -100.0f;
      inputs.waterTempC = waterC;
      const bool faultNow = !(waterC > kTempValidLoC && waterC < kTempValidHiC);
      if (faultNow != chillerWaterFault) {
        chillerWaterFault = faultNow;
        Serial.println(faultNow
            ? "[chiller] reports a tank-sensor fault - holding pumps OFF"
            : "[chiller] tank sensors healthy - cooling allowed");
      }
      syncChillerPumps(msg.data);
    }

    if (cloudOnlineFlag) {
      msg.data["ts"] = nowUnix();
      String path = String(RadiantFirebaseConfig::getTelemetryBasePath()) +
                    "/" + msg.src + "/latest";
      char json[512];
      serializeJson(msg.data, json, sizeof(json));
      enqueueCloudWrite(path, json);
    }
  } else if (msg.type == MsgType::State) {
    if (msg.src == "chiller") syncChillerPumps(msg.data);
    else if (msg.src == "dh") syncDhOutput(msg.data);

    if (cloudOnlineFlag) {
      String path = String(RadiantFirebaseConfig::getStateBasePath()) + "/" + msg.src;
      char json[256];
      serializeJson(msg.data, json, sizeof(json));
      enqueueCloudWrite(path, json);
    }
  } else if (msg.type == MsgType::Status) {
    if (msg.src == "chiller") {
      sendChillerModeCmd();
      if (getCtrlMode() == "manual" && manualOutputsKnown) {
        sendCompressorCmd(manualCompressorOn);
        sendOutgoingPumpCmd(manualOutgoingPumpOn);
      } else {
        sendPumpCmd(pumpsOn);
      }
    } else if (msg.src == "dh") {
      sendDhModeCmd();
      if (getCtrlMode() == "manual" && manualDhKnown) {
        sendDehumidifierCmd(manualDehumidifierOn);
      }
      sendDhConfig();
    }
  }
}

// ═══════════════════════════════════════════════════════════════════
//  NEW: SSE stream handlers (FirebaseClient-style StreamEventData)
// ═══════════════════════════════════════════════════════════════════

// Parse a switch value ("on"/"off", "true"/"false", "1"/"0")
static bool parseSwitchValue(const String& value, bool& ok) {
  String v = value;
  v.replace("\"", "");
  v.trim();
  if (v == "on" || v == "true" || v == "1") { ok = true;  return true; }
  if (v == "off" || v == "false" || v == "0") { ok = false; return true; }
  ok = false;
  return false;
}

// ── Config stream callback ────────────────────────────────────────────
// Handles: control params, weather key, dehumidifier config
void onConfigStream(const StreamEventData& stream) {
  Serial.printf("[config] %s -> %s\n", stream.dataPath.c_str(), stream.value.c_str());

  if (stream.get("control/params/comfort_setpoint_c")) {
    params.comfortSetpointC = stream.value.toFloat();
    Serial.printf("[config] comfort_setpoint_c = %.1f\n", params.comfortSetpointC);
  }
  if (stream.get("control/params/dewpoint_margin_c")) {
    params.dewPointMarginC = stream.value.toFloat();
    Serial.printf("[config] dewpoint_margin_c = %.1f\n", params.dewPointMarginC);
  }
  if (stream.get("control/params/weather_cool_temp_c")) {
    params.weatherCoolTempC = stream.value.toFloat();
    Serial.printf("[config] weather_cool_temp_c = %.1f\n", params.weatherCoolTempC);
  }
  settings.saveParams(params);

  if (stream.get("weather_key")) {
    String key = stream.value;
    key.replace("\"", "");
    key.trim();
    if (key.length() > 0) {
      weather.setKey(key.c_str());
      lastKeyRefreshMs = millis();
      wxRequestDue = true;
      Serial.println("[config] weather key updated");
    }
  }

  // Dehumidifier config
  bool dhChanged = false;
  if (stream.get("dh/humidity_setpoint_pct")) {
    float v = stream.value.toFloat();
    if (v > 0.0f && v <= 100.0f) {
      dhConfig.humiditySetpointPct = v;
      dhChanged = true;
    }
  }
  if (stream.get("dh/humidity_deadband_pct")) {
    float v = stream.value.toFloat();
    if (v >= 0.0f && v <= 30.0f) {
      dhConfig.humidityDeadbandPct = v;
      dhChanged = true;
    }
  }
  if (stream.get("dh")) {
    // Full dh object received as JSON string
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, stream.value);
    if (err == DeserializationError::Ok) {
      if (doc.containsKey("humidity_setpoint_pct"))
        dhConfig.humiditySetpointPct = doc["humidity_setpoint_pct"] | dhConfig.humiditySetpointPct;
      if (doc.containsKey("humidity_deadband_pct"))
        dhConfig.humidityDeadbandPct = doc["humidity_deadband_pct"] | dhConfig.humidityDeadbandPct;
      dhChanged = true;
    }
  }
  if (dhChanged) {
    dhConfigDirty = true;
    settings.saveDh(dhConfig);
    sendDhConfig();
  }
}

// ── Control stream callback ───────────────────────────────────────────
// Handles: pumps, compressor, outgoing_pump, dehumidifier, mode, setpoints
//
// IMPORTANT: app-side control writes use DatabaseReference.update() on the
// control node, which the RTDB SSE stream delivers as ONE event with
//   dataPath = "/" (or "/<child>" for leaf writes)
//   data     = {"compressor":"off","mode":"manual",...}   (JSON object)
// The old code matched stream.get("compressor") against the dataPath, which
// is never true for node-level writes, so app toggles were silently ignored.
// Each event is now flattened to per-leaf (path, value) pairs and each leaf
// is processed in turn, so node-level, multi-key and leaf-level writes all
// work identically.
// (struct ControlLeaf is declared in StreamEventData.h)

// Flatten one SSE event into per-leaf (path, value) pairs.
// - Scalar data: a single leaf at (dataPath, value)
// - JSON object: one leaf per top-level key at (dataPath + "/" + key, value)
//   (recurses one level to also handle nested objects like "params")
static void flattenControlEvent(const String& rawPath,
                                const String& rawValue,
                                ControlLeaf* out,
                                int maxLeaves,
                                int& count) {
  String p = rawPath;
  p.trim();
  p.replace("\"", "");
  if (p.startsWith("/")) p = p.substring(1);  // "control/params" / "" (root)

  String d = rawValue;
  d.trim();
  if (d.length() < 2 || !(d.startsWith("{") && d.endsWith("}"))) {
    if (count < maxLeaves) {
      out[count].path  = p;
      out[count].value = d;
      count++;
    }
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, d) != DeserializationError::Ok) return;
  if (!doc.is<JsonObject>()) return;

  JsonObject obj = doc.as<JsonObject>();
  for (JsonPair kv : obj) {
    if (count >= maxLeaves) return;
    String keyStr = String(kv.key().c_str());
    JsonVariant v = kv.value();
    String base = p.length() ? p + "/" : String();
    base += keyStr;
    if (v.is<JsonObject>()) {
      // Nested object (not used by the control node, but handle it).
      String s;
      serializeJson(v, s);
      flattenControlEvent(base, s, out, maxLeaves, count);
    } else {
      out[count].path = base;
      out[count].value = v.as<String>();
      count++;
    }
  }
}

static void processControlLeaf(const ControlLeaf& leaf) {
  // Combined pumps command
  if (leaf.path == "pumps") {
    bool ok = false;
    const bool on = parseSwitchValue(leaf.value, ok);
    if (ok) {
      manualCompressorOn = on;
      manualOutgoingPumpOn = on;
      manualOutputsKnown = true;
      manualCmdPending = true;
      pumpsOn = on;
      pumpCmdPending = false;
      lastManualWriteMs = millis();
      persistControl();
      if (getCtrlMode() == "manual") {
        sendCompressorCmd(on);
        sendOutgoingPumpCmd(on);
      }
    }
  }
  // Compressor (SSR1)
  else if (leaf.path == "compressor") {
    bool ok = false;
    const bool on = parseSwitchValue(leaf.value, ok);
    if (ok) {
      manualCompressorOn = on;
      manualOutputsKnown = true;
      manualCmdPending = true;
      chillerCompressorOn = on;
      lastManualWriteMs = millis();
      persistControl();
      if (getCtrlMode() == "manual") sendCompressorCmd(on);
    }
  }
  // Outgoing pump (SSR2)
  else if (leaf.path == "outgoing_pump") {
    bool ok = false;
    const bool on = parseSwitchValue(leaf.value, ok);
    if (ok) {
      manualOutgoingPumpOn = on;
      manualOutputsKnown = true;
      manualCmdPending = true;
      chillerOutgoingPumpOn = on;
      lastManualWriteMs = millis();
      persistControl();
      if (getCtrlMode() == "manual") sendOutgoingPumpCmd(on);
    }
  }
  // Dehumidifier (DH peer)
  else if (leaf.path == "dehumidifier") {
    bool ok = false;
    const bool on = parseSwitchValue(leaf.value, ok);
    if (ok) {
      manualDehumidifierOn = on;
      manualDhKnown = true;
      manualCmdPending = true;
      dhDehumidifierOn = on;
      lastManualWriteMs = millis();
      persistControl();
      if (getCtrlMode() == "manual") sendDehumidifierCmd(on);
    }
  }
  // Mode change
  else if (leaf.path == "mode") {
    String newMode = leaf.value;
    newMode.replace("\"", "");
    newMode.trim();
    newMode.toLowerCase();

    String currentMode = getCtrlMode();
    if (newMode != "auto" && newMode != "manual") {
      Serial.printf("[control] Ignoring invalid mode value '%s'\n",
                    newMode.c_str());
    } else if (newMode != currentMode) {
      Serial.printf("[control] Mode changed: '%s' -> '%s'\n",
                    currentMode.c_str(), newMode.c_str());
      setCtrlMode(newMode);

      if (newMode == "manual") {
        const bool freshManualCmd = lastManualWriteMs != 0 &&
                                    millis() - lastManualWriteMs < 2000UL;
        if (!freshManualCmd) {
          manualCompressorOn   = chillerCompressorOn;
          manualOutgoingPumpOn = chillerOutgoingPumpOn;
          manualOutputsKnown   = chillerOutputsKnown;
          manualDehumidifierOn = dhDehumidifierOn;
          manualDhKnown        = dhOutputsKnown;
        }
        manualCmdPending = manualOutputsKnown || manualDhKnown;
      } else {
        autoSyncPending = true;
      }

      sendChillerModeCmd();
      sendDhModeCmd();
      persistControl();
    }
  }
  // Comfort setpoint
  else if (leaf.path == "comfort_setpoint_c") {
    float val = leaf.value.toFloat();
    if (val > 0 && val != lastCtrlSetpoint) {
      lastCtrlSetpoint = val;
      params.comfortSetpointC = val;
    }
  }
  // Dewpoint margin
  else if (leaf.path == "dewpoint_margin_c") {
    float val = leaf.value.toFloat();
    if (val > 0) params.dewPointMarginC = val;
  }
  // Weather cool temp
  else if (leaf.path == "weather_cool_temp_c") {
    float val = leaf.value.toFloat();
    if (val > 0) params.weatherCoolTempC = val;
  }
}

void onControlStream(const StreamEventData& stream) {
  Serial.printf("[control] %s -> %s\n", stream.dataPath.c_str(),
                stream.value.c_str());

  // Flatten the event into per-leaf pairs and process each leaf.
  // A single event can carry several leaves (multi-key update), which is
  // why we must NOT call the original handler per-leaf - the original
  // handler was path-scoped to a single key.
  const int MAX_LEAVES = 8;
  ControlLeaf leaves[MAX_LEAVES];
  int n = 0;
  flattenControlEvent(stream.dataPath, stream.value, leaves, MAX_LEAVES, n);

  // Nothing recognizable in this event (e.g. initial "put" of a sub-object
  // we do not model, or an empty node). Still save params if any leaf touched
  // them - but only if a known leaf was seen.
  bool touchedParams = false;
  for (int i = 0; i < n; i++) {
    const String& p = leaves[i].path;
    if (p == "comfort_setpoint_c" || p == "dewpoint_margin_c" ||
        p == "weather_cool_temp_c") {
      touchedParams = true;
      break;
    }
  }

  for (int i = 0; i < n; i++) {
    processControlLeaf(leaves[i]);
  }

  if (touchedParams) settings.saveParams(params);

  // Dehumidifier setpoints (forwarded to DH) - also flattened
  bool dhChanged = false;
  for (int i = 0; i < n; i++) {
    if (leaves[i].path == "humidity_setpoint_pct") {
      float v = leaves[i].value.toFloat();
      if (v > 0.0f && v <= 100.0f) { dhConfig.humiditySetpointPct = v; dhChanged = true; }
    } else if (leaves[i].path == "humidity_deadband_pct") {
      float v = leaves[i].value.toFloat();
      if (v >= 0.0f && v <= 30.0f) { dhConfig.humidityDeadbandPct = v; dhChanged = true; }
    }
  }
  if (dhChanged) {
    dhConfigDirty = true;
    settings.saveDh(dhConfig);
    sendDhConfig();
  }
}

// ── FCM notification publisher (via FirebaseMessaging) ──────────────────
void pushEvent(const char* eventType, const char* message) {
  if (!cloudOnlineFlag) return;

  // Map string event type to FcmEvent enum
  FcmEvent event = FcmEvent::CRITICAL_CONDITION; // default
  if (strcmp(eventType, "state_change") == 0) {
    if (strcmp(message, "cooling_activated") == 0) event = FcmEvent::COOLING_ACTIVATED;
    else if (strcmp(message, "cooling_deactivated") == 0) event = FcmEvent::COOLING_DEACTIVATED;
  } else if (strcmp(eventType, "system_started") == 0) event = FcmEvent::SYSTEM_STARTED;
  else if (strcmp(eventType, "system_stopped") == 0) event = FcmEvent::SYSTEM_STOPPED;
  else if (strcmp(eventType, "water_temp_abnormal") == 0) event = FcmEvent::WATER_TEMP_ABNORMAL;
  else if (strcmp(eventType, "sensor_malfunction") == 0) event = FcmEvent::SENSOR_MALFUNCTION;
  else if (strcmp(eventType, "pump_malfunction") == 0) event = FcmEvent::PUMP_MALFUNCTION;
  else if (strcmp(eventType, "communication_failure") == 0) event = FcmEvent::COMM_FAILURE;
  else if (strcmp(eventType, "protection_triggered") == 0) event = FcmEvent::PROTECTION_TRIGGERED;

  notifier.publish(event, message);
}

// ── Serial test console ───────────────────────────────────────────────
void handleSendResult(const uint8_t* mac, bool success) {
  Serial.printf("[espnow] tx %s -> %02X:%02X:%02X:%02X:%02X:%02X\n",
                success ? "OK  " : "FAIL",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void printTestHelp() {
  Serial.println();
  Serial.println("=== RadiantCoolingMonitor test console ===");
  Serial.println("help                  - show this menu");
  Serial.println("temps                 - read all 4 ceiling DS18B20 sensors");
  Serial.println("temp <0-3>            - read one ceiling sensor by index");
  Serial.printf("button                - read WiFi reset button (GPIO %d) once\n", PIN_WIFI_RESET_BUTTON);
  Serial.println("button test           - watch button press/release edges for 10 s");
  Serial.println("wifi                  - WiFi status");
  Serial.println("wifi reset            - clear saved network, reboot into setup portal");
  Serial.println("wx                    - fetch outdoor weather now");
  Serial.println("mode manual|auto      - switch control mode");
  Serial.println("pumps on|off          - send combined set_pumps to chiller");
  Serial.println("compressor on|off     - send SSR1 compressor + condenser fan cmd");
  Serial.println("outgoing on|off       - send SSR2 outgoing pump cmd");
  Serial.println("dehumidifier on|off   - send DH SSR cmd");
  Serial.println("espnow chiller|dh     - send test ping over ESP-NOW");
  Serial.println("status                - dump current inputs / control state");
  Serial.println("reboot                - restart the ESP32");
  Serial.println();
}

void testReadTemps(uint8_t onlyIndex, bool single) {
  if (single) {
    TemperatureSensor* req = ceilingSensor(onlyIndex);
    if (!req) return;
    req->requestTemperatures();
    delay(750);
  } else {
    requestCeilingTemps();
    delay(750);
  }

  for (uint8_t i = 0; i < TEMP_COUNT; i++) {
    if (single && i != onlyIndex) continue;
    TemperatureSensor* s = ceilingSensor(i);
    if (!s) continue;
    float c = s->readC(0);
    if (c <= DEVICE_DISCONNECTED_C) {
      Serial.printf("[test] ceiling_%d (GPIO%d) = DISCONNECTED\n", i + 1, kCeilingPins[i]);
    } else if (c == 85.0f) {
      Serial.printf("[test] ceiling_%d (GPIO%d) = 85.0 C - power-on value\n", i + 1, kCeilingPins[i]);
    } else if (c <= kTempValidLoC || c >= kTempValidHiC) {
      Serial.printf("[test] ceiling_%d (GPIO%d) = %.2f C - OUT OF RANGE\n", i + 1, kCeilingPins[i], c);
    } else {
      Serial.printf("[test] ceiling_%d (GPIO%d) = %.2f C - OK\n", i + 1, kCeilingPins[i], c);
    }
  }
}

void handleSerialCommand() {
  if (!Serial.available()) return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) return;

  if (cmd == "help" || cmd == "?") {
    printTestHelp();
  } else if (cmd == "temps") {
    Serial.println("[test] reading all 4 ceiling DS18B20 sensors...");
    testReadTemps(0, false);
  } else if (cmd.startsWith("temp ")) {
    String arg = cmd.substring(5);
    arg.trim();
    if (arg.length() > 0 && arg.charAt(0) >= '0' && arg.charAt(0) <= '9') {
      int idx = arg.toInt();
      if (idx >= 0 && idx < TEMP_COUNT) testReadTemps((uint8_t)idx, true);
    }
  } else if (cmd == "button") {
    int v = digitalRead(PIN_WIFI_RESET_BUTTON);
    Serial.printf("[test] button GPIO%d = %s\n", PIN_WIFI_RESET_BUTTON,
                  v == LOW ? "PRESSED" : "released");
  } else if (cmd == "button test" || cmd == "button watch") {
    Serial.printf("[test] watching GPIO%d for 10 s\n", PIN_WIFI_RESET_BUTTON);
    unsigned long startMs = millis();
    int last = digitalRead(PIN_WIFI_RESET_BUTTON);
    unsigned long pressMs = 0;
    while (millis() - startMs < 10000UL) {
      int v = digitalRead(PIN_WIFI_RESET_BUTTON);
      if (v != last) {
        if (v == LOW) pressMs = millis();
        last = v;
      }
      delay(10);
    }
  } else if (cmd == "wifi") {
    Serial.printf("[test] wifi %s | cloud=%s | ssid=%s | ip=%s | rssi=%d dBm\n",
                  wifi.connected() ? "CONNECTED" : "DISCONNECTED",
                  cloudOnlineFlag ? "READY" : "offline",
                  WiFi.SSID().c_str(),
                  wifi.localIP().c_str(),
                  WiFi.RSSI());
  } else if (cmd == "wifi reset") {
    // Same routine as the reset button: outputs OFF, erase saved network,
    // reboot into the setup portal so you can re-provision.
    Serial.println("[test] wifi reset - outputs OFF, clearing saved network");
    pumpsOn = false;
    if (getCtrlMode() == "manual") {
      sendCompressorCmd(false);
      sendOutgoingPumpCmd(false);
      sendDehumidifierCmd(false);
    } else {
      sendPumpCmd(false);
    }
    delay(500);
    Serial.println("[test] rebooting into setup portal...");
    Serial.flush();
    wifi.restart();
  } else if (cmd == "wx") {
    if (!wifi.connected()) {
      Serial.println("[test] WiFi is offline - request queued");
    }
    Serial.println("[test] fetching outdoor weather...");
    wxRequestDue = true;
  } else if (cmd.startsWith("mode ")) {
    String m = cmd.substring(5);
    m.trim();
    if (m == "manual" || m == "auto") {
      setCtrlMode(m);
      if (m == "manual") {
        manualCompressorOn = chillerCompressorOn;
        manualOutgoingPumpOn = chillerOutgoingPumpOn;
        manualOutputsKnown = chillerOutputsKnown;
        manualDehumidifierOn = dhDehumidifierOn;
        manualDhKnown = dhOutputsKnown;
        manualCmdPending = manualOutputsKnown || manualDhKnown;
      } else {
        autoSyncPending = true;
      }
      sendChillerModeCmd();
      sendDhModeCmd();
      persistControl();
    }
  } else if (cmd.startsWith("pumps ")) {
    String v = cmd.substring(6);
    v.trim();
    if (v == "on" || v == "off") {
      bool on = (v == "on");
      pumpsOn = on;
      manualCompressorOn = on;
      manualOutgoingPumpOn = on;
      manualOutputsKnown = true;
      pumpCmdPending = false;
      persistControl();
      if (getCtrlMode() == "manual") {
        sendCompressorCmd(on);
        sendOutgoingPumpCmd(on);
      } else {
        sendPumpCmd(on);
      }
    }
  } else if (cmd.startsWith("compressor ")) {
    String v = cmd.substring(11);
    v.trim();
    if (v == "on" || v == "off") {
      bool on = (v == "on");
      manualCompressorOn = on;
      manualOutputsKnown = true;
      chillerCompressorOn = on;
      persistControl();
      sendCompressorCmd(on);
    }
  } else if (cmd.startsWith("outgoing ")) {
    String v = cmd.substring(9);
    v.trim();
    if (v == "on" || v == "off") {
      bool on = (v == "off" ? false : true);
      manualOutgoingPumpOn = on;
      manualOutputsKnown = true;
      chillerOutgoingPumpOn = on;
      persistControl();
      sendOutgoingPumpCmd(on);
    }
  } else if (cmd.startsWith("dehumidifier ")) {
    String v = cmd.substring(13);
    v.trim();
    if (v == "on" || v == "off") {
      bool on = (v == "on");
      manualDehumidifierOn = on;
      manualDhKnown = true;
      dhDehumidifierOn = on;
      persistControl();
      sendDehumidifierCmd(on);
    }
  } else if (cmd.startsWith("espnow ")) {
    String peer = cmd.substring(7);
    peer.trim();
    const uint8_t* mac = nullptr;
    if (peer == "chiller") mac = PEER_CHILLER;
    else if (peer == "dh") mac = PEER_DEHUM;
    if (mac) {
      JsonDocument payload;
      payload["cmd"] = "ping";
      sendTo(mac, MsgType::Cmd, payload);
    }
  } else if (cmd == "status") {
    String mode = getCtrlMode();
    const bool wxFresh = weatherIsFresh();
    Serial.println("=== RadiantCoolingMonitor status ===");
    Serial.printf("mode=%s  pumps=%s  wifi=%s  cloud=%s  weather=%s\n",
                  mode.length() > 0 ? mode.c_str() : "auto",
                  pumpsOn ? "on" : "off",
                  wifi.connected() ? "up" : "down",
                  cloudOnlineFlag ? "ready" : "offline",
                  wxFresh ? "valid" : "none");
    Serial.printf("supply=%.2f C  return=%.2f C  coldest_pipe=%.2f C  water=%.2f C\n",
                  inputs.supplyTempC, inputs.returnTempC, inputs.coldestPipeC, inputs.waterTempC);
    Serial.printf("indoor=%.2f C %.1f %%RH  outdoor=%.2f C dew=%.2f C\n",
                  inputs.indoorTempC, inputs.indoorHumidityPct,
                  inputs.outdoorTempC, inputs.outdoorDewPointC);
    Serial.printf("setpoint=%.1f C  dewpoint_margin=%.1f C  weather_cool=%.1f C\n",
                  params.comfortSetpointC, params.dewPointMarginC, params.weatherCoolTempC);
  } else if (cmd == "reboot" || cmd == "restart") {
    Serial.println("[test] rebooting...");
    Serial.flush();
    ESP.restart();
  } else {
    Serial.printf("[test] unknown command '%s'\n", cmd.c_str());
  }
}

// ═══════════════════════════════════════════════════════════════════
//  setup()
// ═══════════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);

  espNowQueue = xQueueCreate(8, sizeof(EspNowRxPacket));
  cloudQueue  = xQueueCreate(kCloudBatchMax * 2, sizeof(CloudWrite));
  modeMutex   = xSemaphoreCreateMutex();
  wxMutex     = xSemaphoreCreateMutex();

  // Load settings from NVS
  settings.begin();
  ControlSnapshot savedControl;
  settings.load(params, dhConfig, savedControl);
  if (savedControl.mode == "auto" || savedControl.mode == "manual") {
    setCtrlMode(savedControl.mode);
  }
  manualCompressorOn   = savedControl.compressorOn;
  manualOutgoingPumpOn = savedControl.outgoingPumpOn;
  manualDehumidifierOn = savedControl.dehumidifierOn;
  manualOutputsKnown   = savedControl.outputsKnown;
  manualDhKnown        = savedControl.dhOutputsKnown;
  pumpCmdPending       = getCtrlMode() != "manual";
  Serial.printf("[settings] setpoint=%.1f margin=%.1f weather_cool=%.1f | "
                "DH %.1f%%/%.1f%% | mode=%s\n",
                params.comfortSetpointC, params.dewPointMarginC,
                params.weatherCoolTempC,
                dhConfig.humiditySetpointPct, dhConfig.humidityDeadbandPct,
                getCtrlMode().c_str());

  beginCeilings();

  // Start ESP-NOW mesh
  if (!espNow.begin(ESP_NOW_CHANNEL)) {
    Serial.println("ESP-NOW init failed");
    return;
  }
  espNow.addPeer(PEER_CHILLER);
  espNow.addPeer(PEER_DEHUM);
  espNow.onReceive(handleMessage);
  espNow.onSend(handleSendResult);

  // Fail-safe: stop the plant before any blocking step
  sendChillerModeCmd();
  sendDhModeCmd();
  if (getCtrlMode() == "manual") {
    if (manualOutputsKnown) {
      sendCompressorCmd(manualCompressorOn);
      sendOutgoingPumpCmd(manualOutgoingPumpOn);
    }
    if (manualDhKnown) sendDehumidifierCmd(manualDehumidifierOn);
  } else {
    sendPumpCmd(false);
  }

  // WiFi (best effort - never reboots the board)
  if (!wifi.begin(ESP_NOW_CHANNEL)) {
    Serial.println("[wifi] not configured/reachable - local sensor control active");
  }
  // NOTE: configTime()/SNTP is intentionally NOT used on this board. With
  // CONFIG_LWIP_TCPIP_CORE_LOCKING enabled, the SNTP UDP socket is driven
  // through the lwIP DNS "backup server" path during Firebase's TLS/DNS
  // reconnect on the Wi-Fi down->up transition and asserts
  // udp_new_ip_type ("Required to lock TCPIP core functionality!"). The
  // nowUnix() fallback keeps telemetry timestamps valid without SNTP.

  // Register SSE stream handlers BEFORE begin()
  firebaseManager.setConfigStreamHandler(onConfigStream);
  firebaseManager.setControlStreamHandler(onControlStream);

  // Initialize FirebaseMessaging
  notifier.begin();

  // Firebase + weather run on the dedicated cloud task
  xTaskCreate(cloudTask, "cloud", kCloudTaskStack, nullptr, 1, nullptr);

  Serial.println("[mode] local control active (cloud/weather optional)");
  Serial.println("[test] type 'help' for the serial test console");
}

// ═══════════════════════════════════════════════════════════════════
//  loop()
// ═══════════════════════════════════════════════════════════════════
void loop() {
  handleSerialCommand();

  // WiFi reset button
  if (wifi.resetRequested(WIFI_RESET_HOLD_MS)) {
    Serial.println("[wifi] reset button held - outputs OFF, re-provisioning");
    pumpsOn = false;
    if (getCtrlMode() == "manual") {
      sendCompressorCmd(false);
      sendOutgoingPumpCmd(false);
      sendDehumidifierCmd(false);
    } else {
      sendPumpCmd(false);
    }
    delay(500);
    wifi.restart();
  }

  // Retry WiFi while offline
  wifi.reconnectIfLost(WIFI_RETRY_MS);

  const bool wifiUp = wifi.connected();
  if (!wifiUp) {
    if (weatherGet().valid) {
      weatherClear();
      Serial.println("[weather] WiFi lost - sensor-only control");
    }
    if (espNow.channel() != ESP_NOW_CHANNEL &&
        espNow.setChannel(ESP_NOW_CHANNEL)) {
      Serial.printf("[espnow] offline - radio pinned to channel %u\n",
                    (unsigned)ESP_NOW_CHANNEL);
    }
  } else if (!wifiWasConnected) {
    Serial.printf("[wifi] connected: \"%s\" | ip=%s | ap_ch=%u\n",
                  WiFi.SSID().c_str(), wifi.localIP().c_str(),
                  (unsigned)WiFi.channel());
    lastWeatherMs = 0;
    wxRequestDue  = true;
  }
  wifiWasConnected = wifiUp;

  // SNTP is deliberately NOT started on this board. This build enables
  // CONFIG_LWIP_TCPIP_CORE_LOCKING, and the SNTP client's UDP socket is
  // driven through the lwIP DNS "backup server" path the moment Firebase
  // does its TLS/DNS reconnect on the Wi-Fi down->up transition:
  //   dns_recv -> sntp_try_next_server -> sntp_request -> udp_remove
  // which runs udp_new_ip_type WITHOUT the TCPIP core lock and aborts the
  // board with:
  //   assert failed: udp_new_ip_type (Required to lock TCPIP core
  //   functionality!)
  // (Verified by symbolizing the crash backtrace against the build ELF.)
  // nowUnix() below already falls back to millis()/1000 when the clock has
  // never been set, so telemetry 'ts' remains a valid (boot-relative)
  // number and nothing here crashes.

  // Sensor acquisition
  requestCeilingTemps();
  delay(750);

  float pipeTemps[TEMP_COUNT];
  readCeilingTemps(pipeTemps);
  inputs.supplyTempC  = pipeTemps[IDX_SUPPLY];
  inputs.returnTempC  = pipeTemps[IDX_RETURN];
  inputs.coldestPipeC = ClimateControl::coldestValidC(pipeTemps, TEMP_COUNT);

  // ESP-NOW message processing
  EspNowRxPacket pkt;
  while (espNowQueue && xQueueReceive(espNowQueue, &pkt, 0) == pdTRUE) {
    IncomingMessage msg;
    if (JsonProtocol::decode((const char*)pkt.data, pkt.len, msg)) {
      handleIncoming(msg);
    }
  }

  // Weather freshness check
  SharedWeather wx = weatherGet();
  const bool wxFresh = wx.valid && wifiUp &&
                       (millis() - wx.updatedMs < WEATHER_STALE_S * 1000UL);
  if (wx.valid && !wxFresh) {
    weatherClear();
    wx = weatherGet();
  }

  inputs.weatherValid     = wxFresh;
  inputs.outdoorTempC     = wxFresh ? wx.tempC : -100.0f;
  inputs.outdoorDewPointC = wxFresh ? wx.dewPointC : -100.0f;

  // Weather polling (on cloud task)
  if (weather.hasKey() && wifiUp &&
      (lastWeatherMs == 0 || millis() - lastWeatherMs >= WEATHER_POLL_S * 1000UL)) {
    lastWeatherMs = millis();
    wxRequestDue = true;
  }

  // Control decision
  const String mode = getCtrlMode();
  ControlDecision d = ClimateControl::decidePumps(inputs, params, pumpsOn);

  if (mode != "manual") {
    if (chillerWaterFault) {
      if (pumpsOn || autoSyncPending) {
        pumpsOn = false;
        autoSyncPending = false;
        pumpCmdPending = false;
        sendPumpCmd(false);
      }
    } else if (autoSyncPending || d.pumpsOn != pumpsOn) {
      // PUSH event when state changes
      if (autoSyncPending || d.pumpsOn != pumpsOn) {
        pushEvent("state_change", d.pumpsOn ? "cooling_activated" : "cooling_deactivated");
      }
      pumpsOn = d.pumpsOn;
      autoSyncPending = false;
      pumpCmdPending = false;
      sendPumpCmd(pumpsOn);
    }

    // Re-send current state periodically
    if (pumpCmdPending) {
      pumpCmdPending = false;
      sendChillerModeCmd();
      sendDhModeCmd();
      sendPumpCmd(pumpsOn);
    } else if (millis() - lastPumpCmdMs >= PUMP_CMD_RESEND_S * 1000UL) {
      sendChillerModeCmd();
      sendDhModeCmd();
      sendPumpCmd(pumpsOn);
    }
  } else if (manualCmdPending) {
    manualCmdPending = false;
    if (manualOutputsKnown) {
      sendCompressorCmd(manualCompressorOn);
      sendOutgoingPumpCmd(manualOutgoingPumpOn);
    }
    if (manualDhKnown) sendDehumidifierCmd(manualDehumidifierOn);
  } else {
    const bool chillerDue = manualOutputsKnown &&
        millis() - lastPumpCmdMs >= PUMP_CMD_RESEND_S * 1000UL;
    const bool dhDue = manualDhKnown &&
        millis() - lastDhCmdMs >= PUMP_CMD_RESEND_S * 1000UL;
    if (chillerDue || dhDue) {
      sendChillerModeCmd();
      sendDhModeCmd();
      if (manualOutputsKnown) {
        sendCompressorCmd(manualCompressorOn);
        sendOutgoingPumpCmd(manualOutgoingPumpOn);
      }
      if (manualDhKnown) sendDehumidifierCmd(manualDehumidifierOn);
    }
  }

  // Control source diagnostics
  static int lastControlSource = -1;
  const int controlSource = !d.dewPointKnown ? 2 : (d.sensorOnly ? 0 : 1);
  if (controlSource != lastControlSource) {
    lastControlSource = controlSource;
    Serial.printf("[control] source=%s (wifi=%s cloud=%s)\n",
                  controlSource == 2 ? "failsafe"
                                     : (controlSource == 0 ? "sensors-only"
                                                           : "weather+sensors"),
                  wifiUp ? "up" : "down",
                  cloudOnlineFlag ? "ready" : "offline");
  }

  // Telemetry publish (SET operations - every TELEMETRY_S seconds)
  if (millis() - lastPublishMs >= TELEMETRY_S * 1000UL) {
    lastPublishMs = millis();

    if (cloudOnlineFlag) {
      // Build the telemetry JSON
      JsonDocument tel;
      JsonArray temps = tel["temps_c"].to<JsonArray>();
      for (uint8_t i = 0; i < TEMP_COUNT; i++) temps.add(pipeTemps[i]);
      tel["supply_c"]         = inputs.supplyTempC;
      tel["return_c"]         = inputs.returnTempC;
      tel["coldest_pipe_c"]   = inputs.coldestPipeC;
      tel["delta_t_c"] = (inputs.returnTempC > kTempValidLoC &&
                          inputs.returnTempC < kTempValidHiC &&
                          inputs.supplyTempC > kTempValidLoC &&
                          inputs.supplyTempC < kTempValidHiC)
                          ? inputs.returnTempC - inputs.supplyTempC : 0.0f;
      tel["outdoor_temp_c"]      = inputs.outdoorTempC;
      tel["outdoor_dewpoint_c"]  = inputs.outdoorDewPointC;
      tel["outdoor_humidity_pct"] = wxFresh ? wx.humidityPct : -100.0f;
      tel["weather_valid"]       = wxFresh;
      tel["control_source"] = !d.dewPointKnown ? "failsafe"
                            : (d.sensorOnly ? "sensors_only" : "weather+sensors");
      tel["dew_point_c"]    = d.refDewPointC;
      tel["water_floor_c"]  = d.waterFloorC;
      tel["pumps"]          = pumpsOn ? "on" : "off";
      tel["compressor"]     = chillerCompressorOn ? "on" : "off";
      tel["condenser_fan"]  = chillerCompressorOn ? "on" : "off";
      tel["outgoing_pump"]  = chillerOutgoingPumpOn ? "on" : "off";
      tel["dehumidifier"]   = (mode == "manual" ? manualDehumidifierOn
                                                : dhDehumidifierOn)
                                  ? "on" : "off";
      tel["mode"]           = mode.length() > 0 ? mode : "auto";
      tel["ts"]             = nowUnix();
      char json[512];
      serializeJson(tel, json, sizeof(json));

      // SET: telemetry latest
      enqueueCloudWrite(
        String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/monitor/latest",
        json);

      // SET: heartbeat
      JsonDocument hb;
      hb["online"]    = true;
      hb["firmware"]  = "1.0.0-firebaseclient";
      hb["channel"]   = WiFi.channel();
      hb["device_id"] = SYSTEM_ID;
      hb["ts"]        = nowUnix();
      char hbJson[256];
      serializeJson(hb, hbJson, sizeof(hbJson));
      enqueueCloudWrite(RadiantFirebaseConfig::getHeartbeatPath(), hbJson);

      // UPDATE (merge): device registry (must not overwrite app-written control)
      enqueueCloudWrite(
        String(RadiantFirebaseConfig::getDevicesBasePath()) + "/" + SYSTEM_ID,
        hbJson, /*merge=*/true);

      // PUSH: historical record (every TELEMETRY_S)
      if (millis() - lastHistoryPushMs >= TELEMETRY_S * 1000UL) {
        lastHistoryPushMs = millis();
        JsonDocument hist;
        hist["supply_c"]     = inputs.supplyTempC;
        hist["return_c"]     = inputs.returnTempC;
        hist["coldest_pipe_c"] = inputs.coldestPipeC;
        hist["water_c"]      = inputs.waterTempC;
        hist["indoor_c"]     = inputs.indoorTempC;
        hist["indoor_rh"]    = inputs.indoorHumidityPct;
        hist["outdoor_c"]    = inputs.outdoorTempC;
        hist["pumps"]        = pumpsOn ? "on" : "off";
        hist["mode"]         = mode.length() > 0 ? mode : "auto";
        hist["ts"]           = nowUnix();
        char histJson[256];
        serializeJson(hist, histJson, sizeof(histJson));
        // PUSH to telemetry_history (Firebase generates the key)
        String pushedKey;
        cloud.pushJson(RadiantFirebaseConfig::getTelemetryHistoryPath(), histJson, pushedKey);
      }
    }
  }

  delay(100);
}
