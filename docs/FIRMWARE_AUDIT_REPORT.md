# FIRMWARE AUDIT REPORT - RadiantCoolingMonitor

## Project Overview

RadiantCoolingMonitor is the gateway ESP32 in a 3-node radiant cooling system:
- **Monitor** (this gateway): 4x DS18B20 ceiling sensors, ESP-NOW relay, WiFi + Firebase
- **Chiller** (peer): Water chiller control with 2x SSR (compressor + outgoing pump)
- **Dehumidifier** (peer): DHT22 + 1x SSR (dehumidifier)

## Hardware Configuration

### GPIO Assignments (PINS_CONFIG.h)
```
PIN_TEMP_CEILING_1 = 23
PIN_TEMP_CEILING_2 = 21
PIN_TEMP_CEILING_3 = 18
PIN_TEMP_CEILING_4 = 5
PIN_WIFI_RESET_BUTTON = 25
```

### Peer MAC Addresses (Config.h)
```
PEER_CHILLER = 68:09:47:9B:1A:AC
PEER_DEHUM   = 70:4B:CA:17:39:F8
ESP_NOW_CHANNEL = 6
```

## Sensor Architecture

**4x DS18B20 ceiling sensors** - one dedicated 1-Wire bus per sensor (GPIO 23/21/18/5)
- `TemperatureSensor` class wraps `OneWire` + `DallasTemperature`
- 750ms conversion time
- Read in `loop()`, fed into `ClimateControl::decidePumps()`

## Existing Firebase Implementation

### Library
- **Firebase_ESP_Client v4.x** (classic global `Firebase` API) - Mobizt
- **NOT** the newer `FirebaseClient` library

### Authentication
- **Email/Password** user auth via `FirebaseAuth`
- API Key + Database URL from `firebase_credentials.h`
- `FirebaseConfig` object stores credentials

### Database Paths
```
/radiant/config                 - Config stream (control params, weather_key, dh)
/radiant/config/control/params   - Control parameters (comfort_setpoint_c, dewpoint_margin_c, weather_cool_temp_c)
/radiant/config/dh               - Dehumidifier config (humidity_setpoint_pct, humidity_deadband_pct)
/radiant/config/weather_key      - WeatherAPI key
/radiant/telemetry/monitor/latest - Gateway telemetry
/radiant/telemetry/<peer>/latest  - Peer telemetry (chiller, dh)
/radiant/state/<peer>            - Peer state (compressor, outgoing_pump, dehumidifier)
/radiant/heartbeat/monitor       - Gateway heartbeat
/radiant/devices/RADIANT-001     - Device registry (heartbeat merge target)
/radiant/devices/RADIANT-001/control - App control node (streamed by gateway)
```

### Stream Handlers
- `onConfigStream(MultiPathStream)` - Handles config updates
- `onControlStream(MultiPathStream)` - Handles control commands
- Both registered via `Firebase.RTDB.setMultiPathStreamCallback()`

### Data Flow
1. **Telemetry uploads**: `enqueueCloudWrite()` -> FreeRTOS queue -> `cloudTask` -> `Firebase.RTDB.setJSON()`
2. **Config stream**: `Firebase.RTDB.beginMultiPathStream()` on `/radiant/config`
3. **Control stream**: `Firebase.RTDB.beginMultiPathStream()` on `/radiant/devices/RADIANT-001/control`

## Key Findings

### 1. DEPRECATED LIBRARY USAGE
The current `FirebaseSync.cpp` uses the **classic global `Firebase` API**:
- `Firebase.begin()` / `Firebase.ready()`
- `Firebase.RTDB.setJSON()` / `Firebase.RTDB.updateNode()`
- `Firebase.RTDB.beginMultiPathStream()`
- `FirebaseJson`, `FirebaseData`, `FirebaseAuth`, `FirebaseConfig`

These are **deprecated** in favor of the newer `FirebaseClient` library with:
- `FirebaseApp`, `RealtimeDatabase`, `Messaging`
- `SSL_CLIENT`, `AsyncClient`, `UserAuth`
- `object_t`, `JsonWriter`, `AsyncResult`

### 2. MISSING FCM SUPPORT
- `CustomFirebaseFS.h` explicitly disables FCM (`#define DISABLE_FCM`)
- No `Messaging` implementation
- No notification delivery for critical events

### 3. NO PUSH SUPPORT
- All current writes use SET (replace node) or UPDATE (merge)
- No historical logging via PUSH

### 4. BLOCKING BEGIN()
- `FirebaseSync::begin()` blocks up to 15 seconds waiting for `Firebase.ready()`
- This runs on the `cloudTask` (20KB stack) but is still a blocking operation

## Migration Strategy

### Phase 1: Replace Firebase_ESP_Client with FirebaseClient

**New file structure:**
```
RadiantCoolingMonitor/
├── firebase/
│   ├── FirebaseManager.h/cpp    - App lifecycle, auth, client management
│   ├── FirebaseSync.h/cpp       - SET + PUSH operations
│   ├── FirebaseStream.h/cpp     - SSE streaming
│   └── FirebaseMessaging.h/cpp  - FCM notifications
├── config/
│   └── RadiantFirebaseConfig.h  - Updated config paths
└── (preserve existing sensor/control files)
```

### Phase 2: Authentication
- Use `UserAuth` class with API key + email/password
- `initializeApp()` with `getAuth(user_auth)`
- Call `app.loop()` in main loop

### Phase 3: Database Operations
- Replace `Firebase.RTDB.setJSON()` with `Database.set<object_t>()`
- Replace `Firebase.RTDB.updateNode()` with `Database.update<object_t>()`
- Add PUSH for historical records: `Database.push<object_t>()`
- Use `AsyncResult` for async operations

### Phase 4: Streaming
- Replace `beginMultiPathStream()` with `Database.get()` in SSE mode
- Use `AsyncClientClass` for streaming
- Handle stream events via `processData(AsyncResult&)`

### Phase 5: FCM Notifications
- Enable `ENABLE_MESSAGING` in build config
- Use `ServiceAuth` (NOT `UserAuth`) for messaging
- Send notifications via `messaging.send()`
- **Security note**: ServiceAuth requires private key - use backend delivery instead

## Files to Modify

| File | Action |
|------|--------|
| `FirebaseSync.h` | REPLACE with `FirebaseSync.h` (new FirebaseClient-based) |
| `FirebaseSync.cpp` | REPLACE with `FirebaseSync.cpp` |
| `CustomFirebaseFS.h` | REMOVE (not needed for FirebaseClient) |
| `firebase_credentials.h` | UPDATE for new credential structure |
| `Config.h` | ADD FirebaseClient-specific constants |
| `RadiantCoolingMonitor.ino` | UPDATE to use new Firebase API |

## Files to Create

| File | Purpose |
|------|---------|
| `firebase/FirebaseManager.h` | App lifecycle, auth, client management |
| `firebase/FirebaseManager.cpp` | Implementation |
| `firebase/FirebaseSync.h` | SET + PUSH operations |
| `firebase/FirebaseSync.cpp` | Implementation |
| `firebase/FirebaseStream.h` | SSE streaming |
| `firebase/FirebaseStream.cpp` | Implementation |
| `firebase/FirebaseMessaging.h` | FCM notifications |
| `firebase/FirebaseMessaging.cpp` | Implementation |
| `docs/FIREBASECLIENT_INTEGRATION_GUIDE.md` | Tutorial |
| `docs/FIREBASE_DATABASE_SCHEMA.md` | Database structure |
| `docs/FIREBASE_MIGRATION_REPORT.md` | Migration details |
| `docs/FIREBASE_TESTING_CHECKLIST.md` | Test procedures |

## Hardware Safety Preservation

**CRITICAL**: All hardware control must continue working when:
- WiFi is offline
- Firebase is unavailable
- Cloud commands are invalid

The migration must:
- Keep ESP-NOW control path intact
- Keep local sensor acquisition intact
- Keep ClimateControl logic intact
- Validate all Firebase commands before execution
- Never block the main control loop

## Compilation Requirements

- **FirebaseClient** library (latest version)
- **ArduinoJson** v7
- **OneWire** + **DallasTemperature**
- **WiFiManager**
- ESP32 Arduino Core 3.x
