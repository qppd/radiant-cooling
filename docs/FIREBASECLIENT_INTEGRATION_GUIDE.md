# FIREBASECLIENT INTEGRATION GUIDE - RadiantCoolingMonitor

This tutorial explains how the RadiantCoolingMonitor firmware integrates the FirebaseClient library to provide four coordinated Firebase capabilities: Realtime Database SET, PUSH, SSE Streaming, and FCM notifications.

> **Firmware version:** RadiantCoolingMonitor (FirebaseClient v2.2.13)
> **Target board:** ESP32 (38-pin variant, 8 MB flash)
> **Build:** Arduino IDE or arduino-cli, ESP32 Core 3.x

---

## Chapter 1 - Introduction

### Why the deprecated Firebase library was replaced

The original RadiantCoolingMonitor firmware used the `Firebase_ESP_Client` library (Mobizt's classic global `Firebase` API, v4.x). This library is deprecated in favor of the newer `FirebaseClient` library (v2.x), which provides:

- **Async-first architecture** - all operations are truly non-blocking
- **Dedicated task model** - auth, database, and streaming each run on their own task
- **SSE streaming** - Server-Sent Events for real-time database change monitoring
- **FCM support** - built-in Firebase Cloud Messaging
- **Lightweight JSON** - no external JSON library needed (uses `object_t` and `JsonWriter`)
- **Smaller memory footprint** - no global `Firebase` singleton, no `FirebaseData` buffers

### What FirebaseClient is

FirebaseClient is a REST-API-based Firebase client library for Arduino. It supports:
- **Realtime Database** - `Database.set()`, `Database.push()`, `Database.update()`, `Database.get()`
- **SSE Streaming** - `Database.get()` in SSE mode for real-time change notifications
- **Cloud Messaging** - `messaging.send()` for FCM delivery
- **UserAuth** - email/password authentication via `UserAuth` class

### How the new architecture works

```
┌─────────────────────────────────────────────────────────┐
│                   RadiantCoolingMonitor                 │
│                                                         │
│  ┌──────────┐  ┌──────────┐  ┌──────────────────────┐  │
│  │  4x DS18B20  │  │ ESP-NOW  │  │     FirebaseManager      │  │
│  │  sensors  │  │  transport │  │  (FirebaseClient app) │  │
│  └─────┬─────┘  └─────┬────┘  └──────────┬───────────┘  │
│        │              │                   │              │
│        ▼              ▼                   ▼              │
│  ┌─────────────────────────────────────────────────┐     │
│  │              loop() - main control              │     │
│  │  (sensor acquisition, ESP-NOW, climate control) │     │
│  └──────────────────────┬──────────────────────────┘     │
│                         │                                │
│                         ▼                                │
│  ┌─────────────────────────────────────────────────┐     │
│  │              cloudTask (20 KB stack)            │     │
│  │  (Firebase auth, streams, weather, writes)      │     │
│  └─────────────────────────────────────────────────┘     │
└─────────────────────────────────────────────────────────┘
```

The **cloudTask** (dedicated FreeRTOS task with 20 KB stack) handles all Firebase + TLS work:
1. **Authentication** - `initializeApp()` + `app.loop()`
2. **SSE Streams** - config and control path subscriptions
3. **Database Writes** - SET/UPDATE/PUSH via queued operations
4. **Weather Fetch** - WeatherAPI.com HTTPS calls

The **loop()** function handles:
1. **Sensor acquisition** - 4x DS18B20 ceiling temps
2. **ESP-NOW comms** - message queue drain and processing
3. **Climate control** - dew-point-based pump decision
4. **Scheduling** - enqueues cloud writes, triggers weather fetches

---

## Chapter 2 - Firebase Project Setup

### Creating a Firebase project

1. Go to [console.firebase.google.com](https://console.firebase.google.com)
2. Click **Add project** → name it `radiant-cooling`
3. Skip Google Analytics (not needed for RTDB)

### Enabling Realtime Database

1. In the Firebase console, go to **Build → Realtime Database**
2. Click **Create Database**
3. Choose your region and security rules (locked down or test mode)
4. Note the database URL: `https://radiant-cooling-default-rtdb.firebaseio.com`

### Obtaining the Web API Key

1. Go to **Project settings → General**
2. Find the **Web API key** (starts with `AIza`)
3. This key is used by `UserAuth` to authenticate

### Configuring email/password authentication

1. Go to **Authentication → Sign-in method**
2. Enable **Email/Password**
3. Create a dedicated user for the gateway (e.g., `gateway@radiant-cooling.local`)
4. This user must be able to read/write the database paths

### Obtaining the Realtime Database URL

From **Realtime Database → Overview**, copy the database URL.

### Configuring database security rules

The `docs/firebase-security-rules.json` identifies the gateway by `auth.token.email`:

```json
{
  "radiant": {
    "telemetry": {
      "$device": {
        ".read": "auth != null",
        ".write": "auth != null && auth.token.email == 'gateway@radiant-cooling.local'"
      }
    },
    "control": {
      ".write": "auth != null"
    }
  }
}
```

The gateway authenticates with the gateway email, so writes to `telemetry`, `state`, and `heartbeat` are allowed. The app can write to `control` and `config`.

---

## Chapter 3 - Arduino/ESP32 Setup

### Installing FirebaseClient

1. In Arduino IDE: **Sketch → Include Library → Manage Libraries**
2. Search for `FirebaseClient` by Mobizt
3. Install the latest version (v2.2.13+)

Or with arduino-cli:
```bash
arduino-cli lib install "FirebaseClient@2.2.13"
```

### Removing the deprecated dependency

Uninstall `Firebase_ESP_Client` if it was previously installed. The new firmware does not use it.

### Required dependencies

| Library | Version | Notes |
|---------|---------|-------|
| `FirebaseClient` | 2.2.13+ | Mobizt - main Firebase client |
| `ArduinoJson` | 7.x | For `JsonDocument` (ESP-NOW protocol) |
| `OneWire` | latest | DS18B20 sensor |
| `DallasTemperature` | latest | DS18B20 wrapper |
| `WiFiManager` | latest | WiFi provisioning |

### Configuring the ESP32 board

- **Board:** ESP32 (38-pin variant)
- **Partition Scheme:** "Huge APP (3MB No OTA/1MB SPIFFS)"
- **CPU Frequency:** 240 MHz (default)
- **USB CDC On Boot:** Enabled (for serial)

### Configuring project credentials

Edit `firebase_credentials.h`:
```cpp
#define API_KEY "YOUR_WEB_API_KEY"
#define DATABASE_URL "https://radiant-cooling-default-rtdb.firebaseio.com/"
#define FIREBASE_PROJECT_ID "radiant-cooling"
#define USER_EMAIL "gateway@radiant-cooling.local"
#define USER_PASSWORD "YOUR_GATEWAY_PASSWORD"
```

> **Security note:** `firebase_credentials.h` is git-ignored. Never commit real credentials.

---

## Chapter 4 - Firebase Authentication

### UserAuth

The `UserAuth` class handles email/password authentication:

```cpp
UserAuth user_auth(API_KEY, USER_EMAIL, USER_PASSWORD, 3000);
//                                          token expiry (seconds, < 3600)
```

- The constructor stores the credentials
- `getAuth(user_auth)` returns the `user_auth_data` struct
- The token is automatically refreshed by `app.loop()`

### FirebaseApp

The `FirebaseApp` manages the authentication lifecycle:

```cpp
FirebaseApp app;
app.getApp(Database);  // bind RealtimeDatabase
Database.url(DATABASE_URL);
```

- `app.ready()` returns true when authenticated
- `app.loop()` must be called every iteration to process pending auth

### initializeApp()

```cpp
initializeApp(aClient, app, getAuth(user_auth), auth_debug_print, "authTask");
```

- `aClient` - the async client (handles TLS)
- `app` - the FirebaseApp instance
- `getAuth(user_auth)` - the auth data
- `auth_debug_print` - debug callback (prints auth progress)
- `"authTask"` - task name (for diagnostics)

### app.loop()

```cpp
app.loop();  // MUST be called every iteration of the cloud task
```

- Processes pending auth requests
- Refreshes expired tokens
- Handles SSE stream events
- Manages async client slots

### app.ready()

```cpp
if (app.ready()) {
  // Safe to perform database operations
  Database.set<int>(aClient, "/path", 123);
}
```

- Returns true when the app is authenticated and ready
- Database operations should wait for this

### Authentication lifecycle

1. **`begin()`** - Initialize the app with `initializeApp()`
2. **`loop()`** - Poll the app every iteration
3. **`app.ready()`** - Check if authenticated
4. **Token expiry** - The 3000-second expiry is handled automatically
5. **Reconnection** - If WiFi drops, the cloud task re-initializes

---

## Chapter 5 - Firebase SET

### How the firmware uses SET

SET operations write **current state** to the database:

```
/radiant/telemetry/monitor/latest   ← gateway telemetry
/radiant/telemetry/chiller/latest   ← chiller peer telemetry
/radiant/telemetry/dh/latest        ← dehumidifier peer telemetry
/radiant/state/chiller              ← chiller state
/radiant/state/dh                   ← dehumidifier state
/radiant/heartbeat/monitor         ← gateway heartbeat
```

### API usage

```cpp
// Synchronous (blocking - use on cloud task only)
Database.set<object_t>(aClient, "/radiant/telemetry/monitor/latest", json, "setTask");

// Asynchronous (non-blocking - callback on completion)
Database.set<object_t>(aClient, "/path", json, processData, "setTask");
```

### Database paths (from `FirebaseConfig.cpp`)

| Path | Purpose |
|------|---------|
| `getTelemetryBasePath()` + `/monitor/latest` | Gateway telemetry |
| `getStateBasePath()` + `/chiller` | Chiller state |
| `getStateBasePath()` + `/dh` | Dehumidifier state |
| `getHeartbeatPath()` | Gateway heartbeat |

### JSON structure (telemetry)

```json
{
  "temps_c": [24.5, 23.8, 24.1, 23.9],
  "supply_c": 24.5,
  "return_c": 23.8,
  "coldest_pipe_c": 23.8,
  "delta_t_c": -0.7,
  "outdoor_temp_c": 29.2,
  "outdoor_dewpoint_c": 22.1,
  "outdoor_humidity_pct": 68.5,
  "weather_valid": true,
  "control_source": "weather+sensors",
  "dew_point_c": 22.1,
  "water_floor_c": 24.1,
  "pumps": "on",
  "compressor": "on",
  "condenser_fan": "on",
  "outgoing_pump": "on",
  "dehumidifier": "off",
  "mode": "auto",
  "ts": 1703000000
}
```

### Source-code example

From `RadiantCoolingMonitor.ino` (cloud task):
```cpp
// Build telemetry JSON
JsonDocument tel;
tel["supply_c"] = inputs.supplyTempC;
tel["return_c"] = inputs.returnTempC;
tel["pumps"] = pumpsOn ? "on" : "off";
tel["ts"] = nowUnix();
char json[512];
serializeJson(tel, json, sizeof(json));

// Enqueue for the cloud task to write
enqueueCloudWrite(String(RadiantFirebaseConfig::getTelemetryBasePath()) + "/monitor/latest", json);
```

The cloud task drains the queue and calls `cloud.setJson()`:
```cpp
cloud.setJson(path, json);  // → Database.set<object_t>()
```

---

## Chapter 6 - Firebase PUSH

### How the firmware uses PUSH

PUSH operations append **historical records** to auto-generated keys:

```
/radiant/telemetry_history/RADIANT-001/-pushedKey1/   ← historical telemetry
/radiant/telemetry_history/RADIANT-001/-pushedKey2/
/radiant/events/RADIANT-001/-pushedKey1/              ← system events
/radiant/alerts/RADIANT-001/-pushedKey1/               ← critical alerts
```

### API usage

```cpp
// Synchronous (blocking - returns the generated key name)
String key = Database.push<object_t>(aClient, "/path", json, "pushTask");

// Asynchronous (non-blocking - callback on completion)
Database.push<object_t>(aClient, "/path", json, processData, "pushTask");
```

### Historical data structure

```json
{
  "supply_c": 24.5,
  "return_c": 23.8,
  "coldest_pipe_c": 23.8,
  "water_c": 18.2,
  "indoor_c": 25.1,
  "indoor_rh": 62.3,
  "outdoor_c": 29.2,
  "pumps": "on",
  "mode": "auto",
  "ts": 1703000000
}
```

### Event upload scheduling

Historical records are pushed every `TELEMETRY_S` (30 seconds) alongside the SET telemetry:

```cpp
// In loop() - every TELEMETRY_S
if (millis() - lastHistoryPushMs >= TELEMETRY_S * 1000UL) {
  lastHistoryPushMs = millis();
  String pushedKey;
  cloud.pushJson(RadiantFirebaseConfig::getTelemetryHistoryPath(), histJson, pushedKey);
}
```

### Important state transitions

Events are pushed when:
- Cooling activates/deactivates (pump state change)
- System starts/stops
- Mode changes (auto ↔ manual)
- Sensor faults detected
- Protection triggered

---

## Chapter 7 - Firebase STREAM

### SSE (Server-Sent Events)

SSE is a one-way streaming protocol where the server pushes events to the client as they occur. In FirebaseClient, SSE mode is enabled by calling `Database.get()` with `sse=true`:

```cpp
Database.get(streamClient, "/radiant/config", processData, true /* SSE */, "configStreamTask");
```

### Database.get() SSE mode

```cpp
Database.get(
    streamClient,              // dedicated AsyncClient for streaming
    "/radiant/config",         // path to subscribe to
    configStreamCallback,      // callback function
    true,                      // SSE mode
    "configStreamTask"         // task name
);
```

### AsyncClient for streaming

```cpp
SSL_CLIENT stream_ssl_client;
AsyncClientClass streamClient(stream_ssl_client);

// Set SSE event filters (allow all events)
streamClient.setSSEFilters("get,put,patch,keep-alive,cancel,auth_revoked");
```

### Stream callback

```cpp
void configStreamCallback(AsyncResult& aResult) {
    if (!aResult.isResult()) return;

    if (aResult.available()) {
        auto& stream = aResult.to<RealtimeDatabaseResult>();

        if (stream.event() == "keep-alive") return;

        StreamEventData sdata;
        sdata.dataPath = stream.dataPath();  // relative path
        sdata.value    = stream.data();       // changed value
        sdata.event    = stream.event();      // "put", "patch", etc.

        // Dispatch to user handler
        onConfigStream(sdata);
    }
}
```

### Event types

| Event | Meaning |
|-------|---------|
| `get` | Initial snapshot (first event after connecting) |
| `put` | Value was set or replaced |
| `patch` | Value was updated (merged) |
| `keep-alive` | Connection alive (no data change) |
| `cancel` | Stream was cancelled (reconnect needed) |
| `auth_revoked` | Auth token was revoked (re-authenticate) |

### Remote commands

The gateway subscribes to two SSE streams:

1. **Config stream** (`/radiant/config`):
   - `control/params/comfort_setpoint_c` → updates `params.comfortSetpointC`
   - `control/params/dewpoint_margin_c` → updates `params.dewPointMarginC`
   - `control/params/weather_cool_temp_c` → updates `params.weatherCoolTempC`
   - `weather_key` → updates `weather.setKey()`
   - `dh/humidity_setpoint_pct` → updates DH config
   - `dh/humidity_deadband_pct` → updates DH config

2. **Control stream** (`/radiant/devices/RADIANT-001/control`):
   - `mode` → switch between auto/manual
   - `pumps` → combined pump on/off
   - `compressor` → SSR1 (compressor + fan + chiller pump)
   - `outgoing_pump` → SSR2 (outgoing pump)
   - `dehumidifier` → DH SSR
   - `comfort_setpoint_c` → update setpoint
   - `dewpoint_margin_c` → update margin
   - `weather_cool_temp_c` → update weather threshold
   - `dh/humidity_setpoint_pct` → DH setpoint
   - `dh/humidity_deadband_pct` → DH deadband

### Reconnection handling

The library automatically handles reconnection:
- On `cancel` or `auth_revoked`, the stream task reconnects
- On WiFi drop, the cloud task re-initializes Firebase
- `checkStreamHealth()` monitors stream liveness and logs warnings

### Safe command processing

All stream callbacks run on the cloud task. Commands are:
1. **Validated** - check value ranges, mode consistency
2. **Enqueued** - passed to ESP-NOW transport for peer delivery
3. **Persisted** - saved to NVS for reboot recovery
4. **Never** directly manipulate GPIOs

```cpp
// In onControlStream()
if (stream.get("mode")) {
    String newMode = stream.value;
    newMode.trim();
    newMode.toLowerCase();
    if (newMode != "auto" && newMode != "manual") {
        Serial.printf("[control] Ignoring invalid mode '%s'\n", newMode.c_str());
        return;  // reject invalid command
    }
    // Apply the command
    setCtrlMode(newMode);
    sendChillerModeCmd();  // forward to peer
    persistControl();      // save to NVS
}
```

---

## Chapter 8 - Firebase Cloud Messaging

### Messaging class

The `Messaging` class (from `ENABLE_MESSAGING`) sends FCM messages:

```cpp
Messaging messaging;
app.getApp(messaging);

Messages::Message msg;
Messages::Notification notification;
notification.body("Body text").title("Title text");
msg.notification(notification);

messaging.send(aClient, Messages::Parent(FIREBASE_PROJECT_ID), msg, callback, "fcmTask");
```

### Messages::Message

```cpp
Messages::Message msg;
msg.topic("cooling_events");  // send to topic
// or
msg.token("APP_INSTANCE_TOKEN");  // send to specific device

Messages::Notification notification;
notification.body("Cooling activated").title("Radiant Cooling");
msg.notification(notification);

// Add custom data
object_t data;
JsonWriter writer;
writer.create(data, "device", string_t("RADIANT-001"));
writer.create(data, "event", string_t("cooling_activated"));
msg.data(data);
```

### Notifications

- **title** - short headline (max 30 chars recommended)
- **body** - longer message (max 150 chars recommended)
- **data** - custom JSON payload for app-specific handling

### ServiceAuth

Direct FCM requires `ServiceAuth` with a service-account private key:

```cpp
ServiceAuth sa_auth(CLIENT_EMAIL, PROJECT_ID, PRIVATE_KEY, 3000);
initializeApp(aClient, app, getAuth(sa_auth), callback, "authTask");
```

### Backend-based FCM delivery

**The RadiantCoolingMonitor does NOT embed a service-account private key.** Instead:

1. The gateway publishes FCM events to `/radiant/devices/RADIANT-001/fcm_queue`
2. A backend Cloud Function watches this node
3. The Cloud Function delivers FCM using the service-account credentials

This is the **recommended** production approach:
- No private key on the ESP32
- No `ENABLE_SERVICE_AUTH` needed
- The gateway only needs `ENABLE_USER_AUTH` + `ENABLE_DATABASE`

### Notification troubleshooting

| Symptom | Cause | Fix |
|---------|-------|-----|
| No notification received | Cloud Function not deployed | Deploy the backend watcher |
| `fcm_queue` empty | Gateway not publishing | Check `cloudOnlineFlag` |
| FCM error 403 | Wrong service account | Check credentials in Cloud Function |
| FCM error 404 | Invalid token | Regenerate app instance token |

---

## Chapter 9 - Unified Firebase Architecture

### How the four capabilities cooperate

```
┌─────────────────────────────────────────────────────────┐
│                    cloudTask (20 KB stack)              │
│                                                         │
│  1. FirebaseManager::begin()                            │
│     - initializeApp() → authenticate                    │
│     - app.getApp(Database) → bind RTDB                  │
│     - Database.get() SSE × 2 → config + control streams │
│                                                         │
│  2. FirebaseManager::loop()                             │
│     - app.loop() → process auth + SSE events            │
│     - SSE callbacks → onConfigStream / onControlStream   │
│                                                         │
│  3. FirebaseSync (SET/UPDATE/PUSH/REMOVE)               │
│     - Drains cloudQueue (latest write per path wins)    │
│     - SET → telemetry, state, heartbeat                 │
│     - UPDATE → device registry (merge)                 │
│     - PUSH → history, events, alerts                   │
│                                                         │
│  4. FirebaseMessaging (FCM via RTDB)                   │
│     - publish() → fcm_queue + events log               │
│     - Cooldown prevents repeated notifications          │
│                                                         │
│  5. Weather fetch (HTTPS)                               │
│     - weather.fetch() → WeatherAPI.com                  │
│     - publishWeather() → /radiant/telemetry/weather     │
└─────────────────────────────────────────────────────────┘
```

### Data flow

```
App/Dashboard
    │
    ▼ (SSE stream)
Firebase RTDB /radiant/config + /control
    │
    ▼ (stream callback)
onConfigStream / onControlStream
    │
    ├──► params (NVS) + ESP-NOW commands to peers
    ├──► notifier.publish() → fcm_queue + events
    └──► settings saved

Peers (ESP-NOW)
    │
    ▼ (telemetry messages)
handleIncoming()
    │
    ├──► enqueueCloudWrite() → cloudQueue
    └──► inputs (for control loop)

loop() - control loop
    │
    ├──► ClimateControl::decidePumps()
    ├──► ESP-NOW commands (auto/manual)
    └──► enqueueCloudWrite() → telemetry + heartbeat + history

cloudTask - drains queue
    │
    ├──► FirebaseSync.setJson() → RTDB
    ├──► FirebaseSync.pushJson() → history
    └──► notifier.publish() → FCM events
```

---

## Chapter 10 - Database Structure

See `FIREBASE_DATABASE_SCHEMA.md` for the complete path layout and data structures.

**All database paths are preserved from the original architecture.** The FirebaseClient migration does not change the schema - only the client library and API calls.

---

## Chapter 11 - Testing

See `FIREBASE_TESTING_CHECKLIST.md` for the complete test procedures.

**Quick test sequence:**
1. Flash firmware → verify `[cloud] Firebase ready`
2. Check `/radiant/telemetry/monitor/latest` updates in Firebase console
3. In the app, switch mode to "manual" → verify gateway applies it
4. Check `/radiant/events/RADIANT-001` for the mode change event
5. Disconnect WiFi → verify ESP-NOW control continues
6. Reconnect WiFi → verify Firebase re-initializes

---

## Chapter 12 - Troubleshooting

### Common errors

| Error | Cause | Solution |
|-------|-------|----------|
| `Firebase not ready - cloud task will retry with backoff` | Auth failed or network down | Check credentials, verify WiFi, check internet access |
| `setJson failed at /path: unauthorized` | Security rules block the write | Verify the gateway email matches the rules |
| `Stream error: cancel` | SSE stream was cancelled | Library auto-reconnects; check network stability |
| `Stream error: auth_revoked` | Auth token expired or revoked | `app.loop()` re-authenticates; check token expiry |
| `Queue full - write dropped` | Cloud task too slow or writes too frequent | Increase `kCloudBatchMax` or reduce write frequency |
| `Stack canary watchpoint triggered (loopTask)` | TLS handshake on the 8 KB loop task | All Firebase work MUST be on the cloud task (20 KB stack) |
| `CHANNEL MISMATCH` | ESP-NOW channel differs from router channel | Set router to `ESP_NOW_CHANNEL` (6) |
| `WeatherAPI fetch failed` | API key missing or network error | Check `/radiant/config/weather_key` |

### Memory usage

The gateway sketch links to ~1.41 MB (hug_app partition required):
- FirebaseClient: ~200 KB
- ArduinoJson: ~50 KB
- TLS stack: ~100 KB
- WiFi + ESP-NOW: ~150 KB
- Application code: ~300 KB

**Free heap after boot:** ~60-80 KB (ESP32 with 8 MB flash)

### Watchdog resets

If you see watchdog resets:
1. Verify the cloud task stack is 20 KB (`kCloudTaskStack`)
2. Never call Firebase/HTTPS from `loop()`
3. Check for blocking `delay()` calls in the cloud task
