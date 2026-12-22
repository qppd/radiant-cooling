# FIREBASE MIGRATION REPORT - RadiantCoolingMonitor

## Overview

This report documents the migration of the RadiantCoolingMonitor firmware from the deprecated `Firebase_ESP_Client` (classic global `Firebase` API) to the modern `FirebaseClient` library (Mobizt, v2.2.13).

## What Was Removed

| Item | Reason |
|------|--------|
| `Firebase_ESP_Client` library dependency | Replaced by `FirebaseClient` |
| `FirebaseSync.h` (old) | Replaced by new `firebase/FirebaseSync.h` |
| `FirebaseSync.cpp` (old) | Replaced by new `firebase/FirebaseSync.cpp` |
| `CustomFirebaseFS.h` | No longer needed (FirebaseClient has its own build options) |
| `firebase_credentials.h` | Updated to new structure (still used) |

## What Was Replaced

| Old API | New API | File |
|---------|---------|------|
| `Firebase.begin()` | `initializeApp()` + `app.loop()` | `FirebaseManager.cpp` |
| `Firebase.ready()` | `app.ready()` | `FirebaseManager.cpp` |
| `Firebase.RTDB.setJSON()` | `Database.set<object_t>()` | `FirebaseSync.cpp` |
| `Firebase.RTDB.updateNode()` | `Database.update<object_t>()` | `FirebaseSync.cpp` |
| `Firebase.RTDB.beginMultiPathStream()` | `Database.get()` SSE mode | `FirebaseManager.cpp` |
| `FirebaseJson` + `FirebaseData` | `object_t` + `AsyncResult` | All new files |
| `FirebaseAuth` + `FirebaseConfig` | `UserAuth` + `FirebaseApp` | `FirebaseManager.cpp` |
| `MultiPathStream` callback | `StreamEventData` callback | `StreamEventData.h` |
| `Firebase.RTDB.getString()` | `Database.get<String>()` | `FirebaseSync.cpp` |
| `Firebase.RTDB.deleteNode()` | `Database.remove()` | `FirebaseSync.cpp` |

## What Was Preserved

| Component | Status |
|-----------|--------|
| 4x DS18B20 ceiling sensors | **Preserved** - no changes |
| ESP-NOW transport (peer comms) | **Preserved** - no changes |
| JSON protocol | **Preserved** - no changes |
| ClimateControl logic | **Preserved** - no changes |
| SettingsStore (NVS) | **Preserved** - no changes |
| WeatherApi | **Preserved** - no changes |
| WifiProvisioner | **Preserved** - no changes |
| All GPIO assignments | **Preserved** - no changes |
| Peer MAC addresses | **Preserved** - no changes |
| Control mode logic (auto/manual) | **Preserved** - no changes |
| Pump command re-send schedule | **Preserved** - no changes |
| Cloud task (20 KB stack) | **Preserved** - same architecture |
| All database paths | **Preserved** - same paths |

## What Was Added

| Item | Purpose |
|------|---------|
| `firebase/FirebaseManager.h/cpp` | App lifecycle, auth, SSE stream management |
| `firebase/FirebaseSync.h/cpp` | SET, UPDATE, PUSH, REMOVE operations |
| `firebase/FirebaseMessaging.h/cpp` | FCM notification publishing to RTDB |
| `firebase/StreamEventData.h` | Struct replacing old `MultiPathStream` |
| `firebase/FirebaseBuildOptions.h` | Library build configuration |
| `FirebaseConfig.h` (updated) | Added new path helpers for history/events |
| `FirebaseConfig.cpp` (updated) | Added new path implementations |
| PUSH support | Historical telemetry, events, alerts |
| FCM notification queue | Publishes events to RTDB for backend delivery |

## Modified Source Files

| File | Change |
|------|--------|
| `RadiantCoolingMonitor.ino` | Updated to use new Firebase modules; `pushEvent()` now uses `FirebaseMessaging` |
| `FirebaseConfig.h` | Added new path methods for history/events/alerts/diagnostics |
| `FirebaseConfig.cpp` | Implemented new path methods |
| `firebase_credentials.h` | No changes needed (same credentials) |

## New Files Created

| File | Purpose |
|------|---------|
| `firebase/FirebaseManager.h` | Firebase app lifecycle manager |
| `firebase/FirebaseManager.cpp` | Implementation |
| `firebase/FirebaseSync.h` | RTDB SET/UPDATE/PUSH/REMOVE wrapper |
| `firebase/FirebaseSync.cpp` | Implementation |
| `firebase/FirebaseMessaging.h` | FCM notification publisher |
| `firebase/FirebaseMessaging.cpp` | Implementation |
| `firebase/StreamEventData.h` | SSE stream event struct |
| `firebase/FirebaseBuildOptions.h` | Library build options |

## Unresolved Issues

| Issue | Status |
|-------|--------|
| FCM direct delivery from ESP32 | **Not implemented** - requires service-account private key; use backend Cloud Function instead |
| `firebase_credentials.h` still uses old format | **OK** - same credentials work with new `UserAuth` class |
| Build not yet verified | **Pending** - requires arduino-cli with FirebaseClient installed |

## Build Verification

The migration was designed against **FirebaseClient v2.2.13** (found in `.arduino/downloads/libraries/`).

To build:
```bash
./.arduino/bin/arduino-cli.exe compile --fqbn \
  esp32:esp32:esp32:PartitionScheme=huge_app --build-path .arduino/build/monitor \
  src/esp/RadiantCoolingMonitor
```

**Prerequisites:**
- FirebaseClient library installed in arduino-cli
- All existing dependencies (ArduinoJson v7, OneWire, DallasTemperature, WiFiManager)
- ESP32 Arduino Core 3.x

## Security Notes

1. **No service-account private keys** are embedded in the firmware
2. **FCM delivery** is delegated to a backend Cloud Function
3. **UserAuth** credentials are stored in `firebase_credentials.h` (git-ignored)
4. **Database security rules** identify the gateway by `auth.token.email`

## FirebaseClient Capabilities Integrated

| Capability | Implementation |
|-----------|----------------|
| **SET** | `Database.set<object_t>()` - current telemetry, state, heartbeat |
| **UPDATE (merge)** | `Database.update<object_t>()` - device registry (preserves app children) |
| **PUSH** | `Database.push<object_t>()` - historical records, events, alerts |
| **STREAM (SSE)** | `Database.get()` SSE mode - config + control streams |
| **FCM** | Via RTDB queue - backend delivers notifications |

## File Count Summary

| Metric | Count |
|--------|-------|
| Files scanned (old) | 17 |
| Files modified | 3 |
| Files created (new) | 8 |
| Files removed | 0 (old files can be deleted after build verification) |
| Deprecated Firebase references removed | All `Firebase_ESP_Client` API calls |
| FirebaseClient version | v2.2.13 |
