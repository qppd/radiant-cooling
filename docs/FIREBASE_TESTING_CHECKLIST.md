# FIREBASE TESTING CHECKLIST - RadiantCoolingMonitor

## Prerequisites

- [ ] ESP32 board (38-pin variant) connected to computer
- [ ] arduino-cli installed with FirebaseClient v2.2.13
- [ ] All peer boards (chiller, dehumidifier) powered on
- [ ] WiFi network available
- [ ] Firebase project `radiant-cooling` with RTDB enabled
- [ ] Email/password authentication enabled for gateway user

## 1. Authentication Testing

### 1.1 UserAuth (Email/Password)

**Expected behavior:**
- Gateway authenticates via `UserAuth` with API key + email + password
- Auth token refreshed every 3000 seconds
- `app.ready()` returns true after successful authentication

**Test steps:**
1. Flash the firmware to the gateway ESP32
2. Open Serial Monitor at 115200 baud
3. Look for these messages:
   - `[firebase] FirebaseClient v2.2.13`
   - `[firebase] Initializing app...`
   - `[auth] Event: ... code: ...` (auth progress)
   - `[cloud] Firebase ready`
4. Verify `cloud` shows as `ready` in the `status` command

**Failure modes:**
- `[auth] Error: ... code: ...` - check credentials in `firebase_credentials.h`
- `[cloud] not ready - next attempt in Ns` - network or auth issue
- `Stack canary watchpoint triggered` - TLS stack overflow (should not happen with cloud task)

### 1.2 Stream Authentication

**Expected behavior:**
- SSE streams connect after app is authenticated
- `auth_revoked` events trigger stream reconnection

**Test steps:**
1. After Firebase is ready, look for:
   - `[firebase] Initializing SSE streams...`
   - `[firebase] SSE streams initialized`
2. In the Firebase console, revoke the gateway's auth token
3. Observe the gateway re-authenticate and reconnect streams
4. Verify `[config] stream: auth_revoked` or similar messages appear

## 2. SET Testing

### 2.1 Telemetry SET

**Expected behavior:**
- Every 30 seconds (TELEMETRY_S), gateway writes telemetry to `/radiant/telemetry/monitor/latest`

**Test steps:**
1. With the gateway online, wait 30 seconds
2. Open Firebase console → Realtime Database
3. Navigate to `/radiant/telemetry/monitor/latest`
4. Verify the node updates with current temperature data
5. Verify `ts` field changes with each update

**Fields to check:**
- `temps_c` - array of 4 ceiling temperatures
- `supply_c`, `return_c` - supply/return pipe temps
- `coldest_pipe_c` - minimum valid pipe temp
- `pumps` - "on" or "off"
- `mode` - "auto" or "manual"
- `ts` - unix timestamp

### 2.2 Heartbeat SET

**Expected behavior:**
- Gateway writes heartbeat to `/radiant/heartbeat/monitor`

**Test steps:**
1. Navigate to `/radiant/heartbeat/monitor` in Firebase console
2. Verify `online: true`
3. Verify `ts` updates every 30 seconds
4. Disconnect WiFi and verify `online` stops updating (node persists)

### 2.3 Device Registry UPDATE (merge)

**Expected behavior:**
- Gateway writes to `/radiant/devices/RADIANT-001` using UPDATE (not SET)
- App-written `control` child is NOT overwritten

**Test steps:**
1. In the app, set the control mode to "manual"
2. Wait for the next telemetry cycle
3. Verify `/radiant/devices/RADIANT-001/control` still has "manual"
4. Verify heartbeat fields (online, ts, etc.) are updated in the same node

## 3. PUSH Testing

### 3.1 Historical Telemetry PUSH

**Expected behavior:**
- Every 30 seconds, a new record is appended to `/radiant/telemetry_history/RADIANT-001`
- Each record has a Firebase-generated key (e.g., `-NT1abc123`)

**Test steps:**
1. Wait 60 seconds (2 telemetry cycles)
2. Navigate to `/radiant/telemetry_history/RADIANT-001` in Firebase console
3. Verify 2+ records exist with different keys
4. Each record should contain: supply_c, return_c, coldest_pipe_c, water_c, indoor_c, indoor_rh, outdoor_c, pumps, mode, ts

### 3.2 Event PUSH

**Expected behavior:**
- When cooling state changes, an event is pushed to `/radiant/events/RADIANT-001`

**Test steps:**
1. In the app, switch mode to "manual"
2. Turn pumps ON via the app
3. Navigate to `/radiant/events/RADIANT-001`
4. Verify a new event record was created with:
   - `type: "cooling_activated"`
   - `title` and `body` fields
   - `ts` timestamp

## 4. STREAM Testing

### 4.1 Config Stream

**Expected behavior:**
- Gateway subscribes to `/radiant/config` via SSE
- Changes to `control/params`, `dh`, or `weather_key` are picked up instantly

**Test steps:**
1. In the Firebase console, change `/radiant/config/control/params/comfort_setpoint_c` from 24.0 to 25.0
2. Watch the Serial Monitor for:
   - `[config] stream: control/params/comfort_setpoint_c -> 25.0`
   - `[config] comfort_setpoint_c = 25.0`
3. Verify the value persists in NVS (restart the gateway and check `status`)

### 4.2 Control Stream

**Expected behavior:**
- Gateway subscribes to `/radiant/devices/RADIANT-001/control` via SSE
- Changes to `mode`, `pumps`, `compressor`, `outgoing_pump`, `dehumidifier` are applied

**Test steps:**
1. In the Firebase console, set `/radiant/devices/RADIANT-001/control/mode` to "manual"
2. Watch the Serial Monitor for:
   - `[control] stream: mode -> manual`
   - `[control] Mode changed: 'auto' -> 'manual'`
3. Set `/radiant/devices/RADIANT-001/control/compressor` to "on"
4. Verify the chiller receives the ESP-NOW command
5. Verify SSR1 turns on (physical check or chiller status)

### 4.3 Stream Reconnection

**Expected behavior:**
- If a stream disconnects, the library automatically reconnects
- After a few seconds of disconnect, the stream resumes

**Test steps:**
1. Disconnect WiFi for 10 seconds, then reconnect
2. Observe the gateway re-initialize Firebase
3. Verify streams reconnect automatically
4. Look for `[firebase] SSE streams initialized` messages

## 5. Remote Control Testing

### 5.1 Mode Switch

**Test:**
1. App: set mode to "manual"
2. Gateway: verify `status` shows `mode=manual`
3. App: set compressor to "on"
4. Gateway: verify ESP-NOW command sent to chiller
5. Chiller: verify SSR1 is ON
6. App: set mode to "auto"
7. Gateway: verify auto control resumes
8. Gateway: verify `autoSyncPending` triggers one `set_pumps` command

### 5.2 Individual Output Control

**Test (in manual mode):**
1. Set compressor ON → SSR1 ON
2. Set outgoing_pump ON → SSR2 ON
3. Set dehumidifier ON → DH SSR ON
4. Set all OFF → all SSRs OFF
5. Verify each command appears in Serial Monitor

### 5.3 Safety Validation

**Test:**
1. In manual mode, set compressor to "on" while chiller reports water sensor fault
2. Verify the gateway does NOT override the chiller's fail-safe
3. Verify the chiller refuses the "on" command

## 6. FCM Notification Testing

### 6.1 Event Publishing

**Expected behavior:**
- When a state change occurs, an FCM event is published to `/radiant/devices/RADIANT-001/fcm_queue`
- The event is also logged to `/radiant/events/RADIANT-001`

**Test steps:**
1. In the app, trigger a cooling state change (e.g., switch to manual + pumps ON)
2. Navigate to `/radiant/devices/RADIANT-001/fcm_queue`
3. Verify the notification payload exists
4. Navigate to `/radiant/events/RADIANT-001`
5. Verify the event was pushed

### 6.2 FCM Delivery (Backend)

**Note:** FCM delivery requires a backend Cloud Function that watches the `fcm_queue` node.

**Test steps:**
1. Deploy the Cloud Function that watches `/radiant/devices/RADIANT-001/fcm_queue`
2. Trigger a notification from the gateway
3. Verify the Cloud Function picks up the event
4. Verify FCM is delivered to the app

### 6.3 Cooldown Testing

**Expected behavior:**
- Repeated notifications for the same event type within 5 minutes are suppressed

**Test steps:**
1. Trigger a "cooling_activated" event
2. Within 5 minutes, trigger the same event again
3. Verify only the first notification was published
4. Wait 5 minutes, trigger again
5. Verify the new notification was published

## 7. Wi-Fi Disconnection Testing

**Expected behavior:**
- When WiFi drops, the gateway continues local control (ESP-NOW)
- Cloud writes and weather fetches are suspended
- On WiFi reconnect, Firebase re-initializes and streams reconnect

**Test steps:**
1. Turn off the router (or disconnect WiFi)
2. Verify ESP-NOW control continues to work (peers still receive commands)
3. Verify `status` shows `wifi=down` and `cloud=offline`
4. Verify the control loop continues with sensor-only mode
5. Turn WiFi back on
6. Verify the gateway reconnects
7. Verify Firebase re-initializes
8. Verify weather is fetched immediately
9. Verify streams reconnect

## 8. Firebase Disconnection Testing

**Expected behavior:**
- When Firebase is unreachable, the gateway continues local control
- Cloud writes are suspended
- No crash or watchdog reset

**Test steps:**
1. Block Firebase RTDB in firewall/router
2. Verify ESP-NOW control continues
3. Verify telemetry writes silently fail (or are queued)
4. Verify no watchdog resets
5. Unblock Firebase
6. Verify the gateway reconnects and resumes cloud writes

## 9. Recovery Testing

### 9.1 Gateway Reboot

**Expected behavior:**
- On reboot, gateway restores persisted control state from NVS
- If mode was "manual", outputs are restored to their last state
- ESP-NOW mesh re-forms
- Firebase re-initializes when WiFi connects

**Test steps:**
1. In the app, set mode to "manual" and compressor ON
2. Type `reboot` in the Serial Monitor
3. Wait for the gateway to restart
4. Verify `status` shows `mode=manual` and `compressor=on`
5. Verify ESP-NOW peers received the restored state
6. Verify Firebase reconnects when WiFi is available

### 9.2 Peer Reboot

**Expected behavior:**
- When a peer reboots, the gateway resends its current mode and commands
- The peer adopts the gateway's state

**Test steps:**
1. Set mode to "manual", compressor ON
2. Power-cycle the chiller
3. Verify the chiller sends a `Status` message on boot
4. Verify the gateway responds with `set_mode` and `set_compressor`
5. Verify the chiller's SSR1 turns ON

## 10. Serial Console Testing

**Quick tests:**
```
help          - Show available commands
temps         - Read all 4 ceiling sensors
wifi          - Show WiFi + cloud status
status        - Dump full control state
wx            - Trigger weather fetch
mode manual   - Switch to manual mode
pumps on      - Turn pumps on (ESP-NOW to chiller)
reboot        - Restart the gateway
```

## Test Matrix Summary

| Test | Expected Result | Pass/Fail |
|------|----------------|-----------|
| Auth | `[cloud] Firebase ready` | __ |
| SET telemetry | `/radiant/telemetry/monitor/latest` updates | __ |
| UPDATE device registry | `control` child preserved | __ |
| PUSH history | New record in `/radiant/telemetry_history/` | __ |
| STREAM config | Changes picked up instantly | __ |
| STREAM control | Commands applied to peers | __ |
| FCM publish | Event in `fcm_queue` + `events` | __ |
| WiFi disconnect | Local control continues | __ |
| Firebase disconnect | No crash, cloud suspended | __ |
| Gateway reboot | State restored from NVS | __ |
| Peer reboot | Gateway resends state | __ |
