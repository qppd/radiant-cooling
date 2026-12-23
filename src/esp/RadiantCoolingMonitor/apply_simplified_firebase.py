#!/usr/bin/env python3
"""
Transforms the RadiantCoolingMonitor.ino from old wrapper classes
(FirebaseManager/FirebaseSync/FirebaseMessaging) to flat sample-style
FirebaseClient globals.

This is a one-shot script - after running it, the .ino file will use:
  * flat global clients + app + db (no manager/sync/messaging wrappers)
  * all RTDB ops are ASYNC (db.set/update/push/get + callbacks)
  * two SSE streams (config + control), one dedicated async client each
  * a single "firebase" task drives app.loop(), stream open/re-open, and
    the one blocking call left (the weather HTTP fetch)
  * Root config events parse the weather_key directly from the JSON object
"""
import re, sys

INO_PATH = "RadiantCoolingMonitor.ino"

with open(INO_PATH, 'r', encoding='utf-8') as f:
    content = f.read()

# ── 1. Replace header includes ──────────────────────────────────────────
old_includes = '''#include "FirebaseManager.h"
#include "FirebaseSync.h"
#include "FirebaseMessaging.h"
#include <ArduinoJson.h>  // for JsonDocument'''

new_includes = '''#include "FirebaseBuildOptions.h"
#include <FirebaseClient.h>
#include "StreamEventData.h"
#include <ArduinoJson.h>  // JsonDocument + object_t
#include <new>            // std::bad_alloc guard around the firebase task body'''

content = content.replace(old_includes, new_includes)

# ── 2. Replace wrapper instances with flat Firebase globals ──────────────
old_instances = '''// NEW: FirebaseManager owns the app lifecycle, auth, and stream handlers
FirebaseManager firebaseManager;
FirebaseSync cloud;  // uses g_firebaseManager

// FCM notifications: publish events to RTDB; backend delivers FCM
FirebaseMessaging notifier;'''

new_globals = '''// ── Firebase (sample-style flat globals, mirrors SampleFirebase.ino) ────
// One client for RTDB ops, two dedicated clients for the two SSE streams
// (the library allows only ONE SSE stream per async client).
WiFiClientSecure      fbSslClient;
WiFiClientSecure      fbConfigSslClient;
WiFiClientSecure      fbControlSslClient;

AsyncClientClass aClient(fbSslClient);
AsyncClientClass configStreamClient(fbConfigSslClient);
AsyncClientClass controlStreamClient(fbControlSslClient);

FirebaseApp    app;
RealtimeDatabase db;
UserAuth user_auth(RadiantFirebaseConfig::getApiKey(),
                   RadiantFirebaseConfig::getAuthEmail(),
                   RadiantFirebaseConfig::getAuthPassword(),
                   3000 /* token expiry seconds (< 3600) */);

// Stream open/reset state (touched by the firebase task + SSE callbacks)
bool        streamsOpen        = false;
bool        streamResetPending = false;
unsigned long lastCfgEvMs      = 0;
unsigned long lastCtrlEvMs     = 0;'''

content = content.replace(old_instances, new_globals)

# ── 3. Update CloudWrite struct + rename stack constant ───────────────────
content = content.replace(
    'static const uint32_t kCloudTaskStack = 20480;',
    'static const uint32_t kFirebaseTaskStack = 20480;'
)

# Add push field to CloudWrite
old_cloudwrite = '''typedef struct {
  char path[96];
  char json[512];
  bool merge;  // true = UPDATE (merge), false = SET (replace)
} CloudWrite;'''

new_cloudwrite = '''typedef struct {
  char path[96];
  char json[512];
  bool merge;  // true = UPDATE (merge), false = SET (or PUSH when push=true)
  bool push;   // true = PUSH (append a fresh record)
} CloudWrite;'''

content = content.replace(old_cloudwrite, new_cloudwrite)

# Update enqueueCloudWrite to support push
old_enqueue = '''void enqueueCloudWrite(const String& path, const String& json,
                       bool merge = false) {
  if (!cloudQueue) return;
  CloudWrite item;
  strlcpy(item.path, path.c_str(), sizeof(item.path));
  strlcpy(item.json, json.c_str(), sizeof(item.json));
  item.merge = merge;
  if (xQueueSend(cloudQueue, &item, 0) != pdTRUE) {
    Serial.println("[cloud] queue full - write dropped (newest already queued)");
  }
}'''

new_enqueue = '''void enqueueCloudWrite(const String& path, const String& json,
                       bool merge = false, bool push = false) {
  if (!cloudQueue) return;
  CloudWrite item;
  strlcpy(item.path, path.c_str(), sizeof(item.path));
  strlcpy(item.json, json.c_str(), sizeof(item.json));
  item.merge = merge;
  item.push = push;
  if (xQueueSend(cloudQueue, &item, 0) != pdTRUE) {
    Serial.println("[cloud] queue full - write dropped");
  }
}

// ── Async RTDB write helpers (declared here, defined below) ───────────
// Fire-and-forget; must run only from the firebase task.
void cloudSetJson(const char* path, const String& json);
void cloudUpdateJson(const char* path, const String& json);
void cloudPushJson(const char* path, const String& json);'''

content = content.replace(old_enqueue, new_enqueue)

# ── 4. Replace serviceWeatherKey ─────────────────────────────────────────
old_weather = '''// ── Weather key service ────────────────────────────────────────────────
void serviceWeatherKey(bool force) {
  if (!cloud.isReady()) return;

  const bool haveKey = weather.hasKey();
  const uint32_t intervalMs = (haveKey ? WEATHER_KEY_REFRESH_S : WEATHER_KEY_RETRY_S) * 1000UL;
  if (!force && millis() - lastKeyRefreshMs < intervalMs) return;
  lastKeyRefreshMs = millis();

  String key;
  if (!cloud.readString(RadiantFirebaseConfig::getConfigWeatherKeyPath(), key)) {
    if (!haveKey) {
      Serial.println("[weather] no WeatherAPI key yet - check radiant/config/weather_key");
    }
    return;
  }
  if (strcmp(key.c_str(), weather.key()) == 0) return;

  weather.setKey(key.c_str());
  Serial.printf("[weather] API key %s from Firebase (%u chars)\\n",
                haveKey ? "rotated" : "loaded", (unsigned)key.length());
}'''

new_weather = '''// ── Weather key service ────────────────────────────────────────────────
// Async GET of the weather_key node (no blocking RTDB read on this task).
// The config stream also parses the weather_key from the root config object,
// so this is a fallback for when the config stream delivers the key via a
// separate path event.
void serviceWeatherKey(bool force) {
  if (!app.ready()) return;

  const bool haveKey = weather.hasKey();
  const uint32_t intervalMs = (haveKey ? WEATHER_KEY_REFRESH_S : WEATHER_KEY_RETRY_S) * 1000UL;
  if (!force && millis() - lastKeyRefreshMs < intervalMs) return;
  lastKeyRefreshMs = millis();

  db.get(aClient, RadiantFirebaseConfig::getConfigWeatherKeyPath(),
         [](AsyncResult& r) {
           if (!r.isResult()) {
             if (r.isError())
               Serial.printf("[weather] key GET error: %s\\n",
                             r.error().message().c_str());
             return;
           }
           RealtimeDatabaseResult& d = r.to<RealtimeDatabaseResult>();
           String key = d.data();
           key.replace("\\"", "");
           key.trim();
           if (key.length() == 0) {
             Serial.println("[weather] no WeatherAPI key yet - check radiant/config/weather_key");
             return;
           }
           if (strcmp(key.c_str(), weather.key()) == 0) return;
           weather.setKey(key.c_str());
           Serial.printf("[weather] API key loaded from Firebase (%u chars)\\n",
                         (unsigned)key.length());
           wxRequestDue = true;   // fetch now that we have a key
         },
         "wxKeyTask");
}'''

content = content.replace(old_weather, new_weather)

# ── 5. Update publishWeather to use cloudSetJson ─────────────────────────
old_pubw = '''  cloud.setJson(
    String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/weather/latest",
    json);'''
new_pubw = '''  String path = String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/weather/latest";
  cloudSetJson(path.c_str(), json);'''
content = content.replace(old_pubw, new_pubw)

# ── 6. Replace cloudTask with firebaseTask ───────────────────────────────
old_cloudtask_start = '''// ── Cloud task (dedicated 20 KB stack) ─────────────────────────────────
void cloudTask(void*) {'''
new_cloudtask_start = '''// ── Firebase task (20 KB stack): app pumping + streams + queue drain ──
// Everything FirebaseClient (auth, app.loop, SSE slots, async ops) runs
// HERE. The loop task never touches the library directly.
// A std::bad_alloc thrown inside a library call is caught and logged -
// an uncaught C++ exception in a FreeRTOS task aborts the whole board.
void firebaseTask(void*) {
  Serial.println("[firebase] task started");'''
content = content.replace(old_cloudtask_start, new_cloudtask_start)

# Replace body of cloudTask
old_body = '''  CloudWrite* batch = (CloudWrite*)malloc(kCloudBatchMax * sizeof(CloudWrite));
  if (!batch) {
    Serial.println("[cloud] batch alloc failed - cloud task stopped");
    vTaskDelete(nullptr);
    return;
  }

  uint32_t retryDelayMs = CLOUD_RETRY_MS;
  uint32_t lastInitAttemptMs = 0;
  bool everAttempted = false;
  bool wifiWasUp = false;'''
new_body = '''  CloudWrite* batch = (CloudWrite*)malloc(kCloudBatchMax * sizeof(CloudWrite));
  if (!batch) {
    Serial.println("[firebase] batch alloc failed - task stopped");
    vTaskDelete(nullptr);
    return;
  }

  uint32_t retryDelayMs = CLOUD_RETRY_MS;
  uint32_t lastInitAttemptMs = 0;
  bool everAttempted = false;
  bool wifiWasUp = false;
  bool wasReady = false;
  uint32_t lastHealthCheckMs = 0;'''
content = content.replace(old_body, new_body)

# Replace the WiFi-up branch of cloudTask
old_wifi_up = '''    if (wifiUp) {
      if (!cloud.isReady() &&
          (!everAttempted || millis() - lastInitAttemptMs >= retryDelayMs)) {
        everAttempted = true;
        lastInitAttemptMs = millis();
        Serial.println("[cloud] initializing Firebase...");
        firebaseManager.begin();
        if (cloud.isReady()) {
          retryDelayMs = CLOUD_RETRY_MS;
          Serial.println("[cloud] Firebase ready");
          // Initialize SSE streams once ready
          firebaseManager.initializeStreams();
        } else {
          retryDelayMs = min(retryDelayMs * 2UL, CLOUD_RETRY_MAX_MS);
          Serial.printf("[cloud] not ready - next attempt in %lu s\\n",
                        (unsigned long)(retryDelayMs / 1000));
        }
      }

      // Poll the app (auth + async tasks)
      firebaseManager.loop();
      cloudOnlineFlag = cloud.isReady();

      // Stream health check
      firebaseManager.checkStreamHealth();

      if (wxRequestDue) {
        wxRequestDue = false;
        serviceWeatherKey(true);
        doWeatherFetch();
      } else {
        serviceWeatherKey(false);
      }
    } else {
      cloudOnlineFlag = false;
    }'''

new_wifi_up = '''    if (wifiUp) {
      // (Re)initialize the app when not ready (sample-style retry).
      if (!app.ready() &&
          (!everAttempted || millis() - lastInitAttemptMs >= retryDelayMs)) {
        everAttempted = true;
        lastInitAttemptMs = millis();
        Serial.println("[cloud] initializing Firebase...");
        try {
          fbSslClient.setInsecure();
          fbConfigSslClient.setInsecure();
          fbControlSslClient.setInsecure();
          initializeApp(aClient, app, getAuth(user_auth), nullptr, "authTask");
          app.getApp(db);
          db.url(RadiantFirebaseConfig::getDatabaseUrl());
          configStreamClient.setSSEFilters(
            "get,put,patch,keep-alive,cancel,auth_revoked");
          controlStreamClient.setSSEFilters(
            "get,put,patch,keep-alive,cancel,auth_revoked");
        } catch (const std::bad_alloc&) {
          Serial.println("[cloud] heap allocation failed - init deferred");
        }
        if (!app.ready()) {
          // Auth is async - it finishes on a LATER iteration.
          retryDelayMs = min(retryDelayMs * 2UL, CLOUD_RETRY_MAX_MS);
          Serial.printf("[cloud] not ready - next attempt in %lu s\\n",
                        (unsigned long)(retryDelayMs / 1000));
        }
      }

      // Pump the app (drives auth + async ops + SSE events).
      if (app.ready()) app.loop();
      cloudOnlineFlag = app.ready();

      // Open the SSE streams whenever ready + not open. Called EVERY pass
      // on purpose: initializeApp is async, so a one-shot "open right
      // after begin()" would skip the stream open forever.
      if (cloudOnlineFlag) {
        if (!wasReady) {
          wasReady = true;
          retryDelayMs = CLOUD_RETRY_MS;
          // wxRequestDue is set by the config stream callback when the
          // weather_key is actually received (see onConfigStream).
          Serial.println("[cloud] Firebase ready");
        }
        if (!streamsOpen) openStreams();
      } else {
        wasReady = false;
      }

      // Silence watchdog: RTDB keep-alives arrive every ~30 s. No event
      // for 120 s means the SSE task died without a terminal event.
      if (streamsOpen && millis() - lastHealthCheckMs >= 10000) {
        lastHealthCheckMs = millis();
        if (millis() - lastCfgEvMs >= 120000 ||
            millis() - lastCtrlEvMs >= 120000) {
          Serial.println("[firebase] stream silent >120 s - forcing re-open");
          resetStreams();
        }
      }

      // Weather (the one blocking call left - safe on a 20 KB task).
      try {
        if (wxRequestDue) {
          wxRequestDue = false;
          serviceWeatherKey(true);
          doWeatherFetch();
        } else {
          serviceWeatherKey(false);
        }
      } catch (const std::bad_alloc&) {
        Serial.println("[weather] heap allocation failed - fetch skipped");
      }
    } else {
      cloudOnlineFlag = false;
    }'''

content = content.replace(old_wifi_up, new_wifi_up)

# Replace the batch drain section
old_batch = '''    // Drain the cloud write queue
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
      try {
        for (int i = 0; i < n; i++) {
          bool superseded = false;
          for (int j = i + 1; j < n; j++) {
            if (!batch[j].push &&
                strcmp(batch[i].path, batch[j].path) == 0) {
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
      } catch (const std::bad_alloc&) {
        // A transient heap failure must log and drop the batch - an
        // uncaught C++ exception aborts the board and crash-loops it.
        Serial.println("[cloud] heap allocation failed - batch dropped");
      }
    }
    if (n > 0) vTaskDelay(pdMS_TO_TICKS(50));'''

new_batch = '''    // Drain the loop-task write queue (issue async, latest-wins per path).
    int n = 0;
    while (n < kCloudBatchMax &&
           xQueueReceive(cloudQueue, &batch[n], 0) == pdTRUE) n++;
    if (n == 0) {
      if (xQueueReceive(cloudQueue, &batch[n], 200) == pdTRUE) n++;
    }
    if (n > 0 && app.ready()) {
      try {
        for (int i = 0; i < n; i++) {
          if (batch[i].push) {
            cloudPushJson(batch[i].path, String(batch[i].json));
            continue;
          }
          bool superseded = false;
          for (int j = i + 1; j < n; j++) {
            if (!batch[j].push &&
                strcmp(batch[i].path, batch[j].path) == 0) {
              superseded = true;
              break;
            }
          }
          if (superseded) continue;
          if (batch[i].merge) cloudUpdateJson(batch[i].path, String(batch[i].json));
          else                cloudSetJson(batch[i].path, String(batch[i].json));
        }
      } catch (const std::bad_alloc&) {
        Serial.println("[cloud] heap allocation failed - batch dropped");
      }
      vTaskDelay(pdMS_TO_TICKS(50));
    }'''

content = content.replace(old_batch, new_batch)

# ── 7. Add async write helpers after enqueueCloudWrite ────────────────────
# Find where cloudSetJson etc. should be defined
marker = '// ── Weather key service ────────────────────────────────────────────────'
insertion = '''// ── Async RTDB write helpers (sample-style, fire-and-forget) ───────────
// object_t tells the library "this string is raw JSON - send verbatim".
// (A plain String would be quoted as a primitive and rejected by RTDB.)
// All three run ONLY from the firebase task. The library's async slot
// manager queues them (limit 10/20) and safely skips a new op when the
// queue is full, so a network stall just drops a beat - it never blocks
// or crash-loops the loop task (which the old sync push() did).
void cloudSetJson(const char* path, const String& json) {
  if (!app.ready()) return;
  object_t payload(json.c_str());
  db.set<object_t>(aClient, path, payload,
                   [](AsyncResult& r) { if (r.isError())
                       Serial.printf("[fb] set error @%s: %s\\n",
                                     r.error().message().c_str()); },
                   "setTask");
}

void cloudUpdateJson(const char* path, const String& json) {
  if (!app.ready()) return;
  object_t payload(json.c_str());
  db.update<object_t>(aClient, path, payload,
                      [](AsyncResult& r) { if (r.isError())
                          Serial.printf("[fb] update error: %s\\n",
                                        r.error().message().c_str()); },
                      "updateTask");
}

void cloudPushJson(const char* path, const String& json) {
  if (!app.ready()) return;
  object_t payload(json.c_str());
  db.push<object_t>(aClient, path, payload,
                    [](AsyncResult& r) { if (r.isError())
                        Serial.printf("[fb] push error: %s\\n",
                                      r.error().message().c_str()); },
                    "pushTask");
}

'''
content = content.replace(marker, insertion + marker)

# ── 8. Add SSE stream callbacks + openStreams + resetStreams ──────────────
sse_insertion = '''// ── SSE stream callbacks (mirror the sample's streamCb, two of them) ──
// Each stream prints every event and dispatches it to the app handler.
// Terminal events (cancel / auth_revoked / errors) mark the streams for
// re-open; the firebase task re-issues them on its next pass.
void onCfgStream(AsyncResult& aResult) {
  if (!aResult.isResult() || !aResult.available()) {
    if (aResult.isError()) {
      Serial.printf("[config] stream error: %s\\n",
                    aResult.error().message().c_str());
      resetStreams();
    }
    return;
  }
  RealtimeDatabaseResult& d = aResult.to<RealtimeDatabaseResult>();
  lastCfgEvMs = millis();
  const String ev = d.event();
  if (ev == "keep-alive") return;
  if (ev == "cancel" || ev == "auth_revoked") {
    Serial.printf("[config] stream %s - will re-open\\n", ev.c_str());
    resetStreams();
    return;
  }
  StreamEventData sdata;
  sdata.dataPath = d.dataPath();
  sdata.value    = d.data();
  sdata.event    = ev;
  onConfigStream(sdata);
}

void onCtrlStream(AsyncResult& aResult) {
  if (!aResult.isResult() || !aResult.available()) {
    if (aResult.isError()) {
      Serial.printf("[control] stream error: %s\\n",
                    aResult.error().message().c_str());
      resetStreams();
    }
    return;
  }
  RealtimeDatabaseResult& d = aResult.to<RealtimeDatabaseResult>();
  lastCtrlEvMs = millis();
  const String ev = d.event();
  if (ev == "keep-alive") return;
  if (ev == "cancel" || ev == "auth_revoked") {
    Serial.printf("[control] stream %s - will re-open\\n", ev.c_str());
    resetStreams();
    return;
  }
  StreamEventData sdata;
  sdata.dataPath = d.dataPath();
  sdata.value    = d.data();
  sdata.event    = ev;
  onControlStream(sdata);
}

// Open (or re-open) both SSE streams. Idempotent - a no-op while open.
void openStreams() {
  if (streamsOpen) return;
  Serial.println(streamResetPending ? "[firebase] Re-opening SSE streams..."
                                   : "[firebase] Initializing SSE streams...");
  db.get(configStreamClient,
         RadiantFirebaseConfig::getConfigPath(),
         onCfgStream, true /*SSE*/, "cfgStreamTask");
  db.get(controlStreamClient,
         RadiantFirebaseConfig::getControlPath(),
         onCtrlStream, true /*SSE*/, "ctrlStreamTask");
  lastCfgEvMs = millis();
  lastCtrlEvMs = millis();
  streamsOpen = true;
  streamResetPending = false;
  Serial.println("[firebase] SSE streams initialized (config + control)");
}

// Force re-open of dead streams (terminal event / error / 120 s silence).
void resetStreams() {
  if (!streamsOpen && !streamResetPending) return;
  streamsOpen = false;
  streamResetPending = true;
  configStreamClient.stopAsync(true);
  controlStreamClient.stopAsync(true);
  Serial.println("[firebase] streams reset - will re-open");
}

// Forward declarations for cross-referenced functions
void onConfigStream(const StreamEventData& stream);
void onControlStream(const StreamEventData& stream);
void openStreams();
void resetStreams();

'''
sse_marker = '// ── Firebase task (20 KB stack)'
# If firebaseTask already exists (from previous replace), insert before it
if sse_marker in content:
    content = content.replace(sse_marker, sse_insertion + sse_marker)
else:
    # Find where to insert - before firebaseTask
    content = content.replace('// ── Control mode tracking', sse_insertion + '// ── Control mode tracking')

# ── 9. Update onConfigStream to handle root events ───────────────────────
old_onconfig_start = '''void onConfigStream(const StreamEventData& stream) {
  Serial.printf("[config] %s -> %s\\n", stream.dataPath.c_str(), stream.value.c_str());

  if (stream.get("control/params/comfort_setpoint_c")) {'''

new_onconfig_start = '''void onConfigStream(const StreamEventData& stream) {
  Serial.printf("[config] %s -> %s\\n", stream.dataPath.c_str(), stream.value.c_str());

  // If root event (full config object), parse it for weather_key and other fields
  if (stream.dataPath.length() <= 1 && stream.value.startsWith("{")) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, stream.value);
    if (err == DeserializationError::Ok) {
      // weather_key
      if (doc.containsKey("weather_key")) {
        String key = doc["weather_key"].as<String>();
        key.replace("\\"", "");
        key.trim();
        Serial.printf("[config] weather_key parsed: '%s' (len=%d)\\n", key.c_str(), key.length());
        if (key.length() > 0) {
          weather.setKey(key.c_str());
          lastKeyRefreshMs = millis();
          wxRequestDue = true;
          Serial.println("[config] weather key updated from root object");
        }
      }
      // control params
      if (doc.containsKey("control")) {
        JsonObject ctrl = doc["control"];
        if (ctrl.containsKey("params")) {
          JsonObject p = ctrl["params"];
          if (p.containsKey("comfort_setpoint_c"))
            params.comfortSetpointC = p["comfort_setpoint_c"] | params.comfortSetpointC;
          if (p.containsKey("dewpoint_margin_c"))
            params.dewPointMarginC = p["dewpoint_margin_c"] | params.dewPointMarginC;
          if (p.containsKey("weather_cool_temp_c"))
            params.weatherCoolTempC = p["weather_cool_temp_c"] | params.weatherCoolTempC;
          settings.saveParams(params);
          Serial.println("[config] control params updated from root object");
        }
      }
      // dh config
      bool dhChanged = false;
      if (doc.containsKey("dh")) {
        JsonObject dh = doc["dh"];
        if (dh.containsKey("humidity_setpoint_pct")) {
          float v = dh["humidity_setpoint_pct"] | dhConfig.humiditySetpointPct;
          if (v > 0.0f && v <= 100.0f) {
            dhConfig.humiditySetpointPct = v;
            dhChanged = true;
          }
        }
        if (dh.containsKey("humidity_deadband_pct")) {
          float v = dh["humidity_deadband_pct"] | dhConfig.humidityDeadbandPct;
          if (v >= 0.0f && v <= 30.0f) {
            dhConfig.humidityDeadbandPct = v;
            dhChanged = true;
          }
        }
        if (dhChanged) {
          dhConfigDirty = true;
          settings.saveDh(dhConfig);
          sendDhConfig();
        }
      }
    }
  }

  // Individual path events (partial updates)
  if (stream.get("control/params/comfort_setpoint_c")) {'''

content = content.replace(old_onconfig_start, new_onconfig_start)

# ── 10. Update pushEvent to use enqueueCloudWrite instead of notifier ─────
old_push_event_tail = '''  notifier.publish(event, message);
}'''
new_push_event = '''  // 1. FCM queue node (SET - the backend reads this)
  enqueueCloudWrite(
    String(RadiantFirebaseConfig::getDevicesBasePath()) + "/" +
    SYSTEM_ID + "/fcm_queue",
    payload);
  // 2. Event history (PUSH - Firebase generates the key)
  enqueueCloudWrite(RadiantFirebaseConfig::getEventsPath(),
                   payload, /*merge=*/false, /*push=*/true);

  Serial.printf("[fcm] event published: %s / %s\\n", eventType, message);
}'''
content = content.replace(old_push_event_tail, new_push_event)

# ── 11. Update setup() - remove firebaseManager/notifier setup, create firebaseTask ─
old_setup_firebase = '''  // Register SSE stream handlers BEFORE begin()
  firebaseManager.setConfigStreamHandler(onConfigStream);
  firebaseManager.setControlStreamHandler(onControlStream);

  // Initialize FirebaseMessaging
  notifier.begin();

  // Firebase + weather run on the dedicated cloud task
  xTaskCreate(cloudTask, "cloud", kCloudTaskStack, nullptr, 1, nullptr);'''
new_setup_firebase = '''  // Firebase runs on its own 20 KB task (app pumping + SSE + async ops).
  xTaskCreate(firebaseTask, "firebase", kFirebaseTaskStack, nullptr, 1, nullptr);'''
content = content.replace(old_setup_firebase, new_setup_firebase)

# ── 12. Replace remaining cloud. / notifier. / firebaseManager. references ─
# Telemetry history push
content = content.replace(
    'cloud.pushJson(RadiantFirebaseConfig::getTelemetryHistoryPath(), histJson, pushedKey);',
    'enqueueCloudWrite(RadiantFirebaseConfig::getTelemetryHistoryPath(), histJson, /*merge=*/false, /*push=*/true);'
)
# Remove pushedKey variable if it was only used for cloud.pushJson
content = content.replace('String pushedKey;\n', '')

# Replace remaining cloud.setJson / cloud.updateJson calls
content = content.replace(
    'cloud.setJson(', 'cloudSetJson('
)
content = content.replace(
    'cloud.updateJson(', 'cloudUpdateJson('
)

# ── 13. Update remaining references in telemetry/enqueue sections ──────
# Replace direct cloud calls with enqueueCloudWrite in the telemetry section
content = content.replace(
    'cloud.setJson(String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/monitor/latest",\n                  latestJson);',
    'enqueueCloudWrite(String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/monitor/latest",\n                  latestJson);'
)

# Replace heartbeat
content = content.replace(
    'cloud.setJson(RadiantFirebaseConfig::getHeartbeatPath(), hbJson);',
    'enqueueCloudWrite(RadiantFirebaseConfig::getHeartbeatPath(), hbJson);'
)

# Replace device registry update
content = content.replace(
    'cloud.updateJson(String(RadiantFirebaseConfig::getDevicesBasePath()) + "/" +\n                      SYSTEM_ID, regJson);',
    'enqueueCloudWrite(String(RadiantFirebaseConfig::getDevicesBasePath()) + "/" +\n                      SYSTEM_ID, regJson, /*merge=*/true);'
)

# Replace peer relay writes
content = content.replace(
    'cloud.setJson(String(RadiantFirebaseConfig::getStateBasePath()) + "/chiller",\n                  chillerJson);',
    'enqueueCloudWrite(String(RadiantFirebaseConfig::getStateBasePath()) + "/chiller",\n                  chillerJson);'
)
content = content.replace(
    'cloud.setJson(String(RadiantFirebaseConfig::getStateBasePath()) + "/dh",\n                  dhJson);',
    'enqueueCloudWrite(String(RadiantFirebaseConfig::getStateBasePath()) + "/dh",\n                  dhJson);'
)

# ── Write the result ──────────────────────────────────────────────────────
with open(INO_PATH, 'w', encoding='utf-8') as f:
    f.write(content)

print("OK - simplified .ino written")
print(f"  Lines: {len(content.splitlines())}")
