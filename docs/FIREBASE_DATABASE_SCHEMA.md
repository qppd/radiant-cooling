# FIREBASE DATABASE SCHEMA - RadiantCoolingMonitor

This document describes the Firebase Realtime Database structure used by the RadiantCoolingMonitor firmware (FirebaseClient migration).

## Database Structure Overview

```
/radiant
├── config/                          # Configuration stream (SSE - realtime)
│   ├── control/
│   │   └── params/                 # Control parameters (comfort setpoint, dewpoint margin, weather cool temp)
│   ├── dh/                         # Dehumidifier config (humidity setpoint, deadband)
│   └── weather_key                 # WeatherAPI.com API key
├── telemetry/                      # Current telemetry (SET - latest values)
│   ├── monitor/latest             # Gateway telemetry
│   ├── chiller/latest             # Chiller peer telemetry
│   ├── dh/latest                  # Dehumidifier peer telemetry
│   └── weather/latest             # Outdoor weather (from WeatherAPI)
├── state/                          # Current peer state (SET - latest values)
│   ├── chiller                    # Chiller state (compressor, outgoing_pump, mode)
│   └── dh                         # Dehumidifier state (dehumidifier, mode)
├── heartbeat/                      # Gateway heartbeat (SET)
│   └── monitor                    # Online status, firmware version, channel, timestamp
├── devices/                        # Device registry (UPDATE - merge)
│   └── RADIANT-001/               # This gateway's device entry
│       ├── online                 # boolean
│       ├── firmware               # string
│       ├── channel                # WiFi channel
│       ├── device_id              # "RADIANT-001"
│       ├── ts                     # unix timestamp
│       ├── fcm_queue              # FCM notification queue (SET)
│       └── control/               # App control commands (streamed by gateway)
│           ├── mode               # "auto" | "manual"
│           ├── pumps              # "on" | "off" (combined)
│           ├── compressor         # "on" | "off" (SSR1)
│           ├── outgoing_pump      # "on" | "off" (SSR2)
│           ├── dehumidifier       # "on" | "off" (DH SSR)
│           ├── comfort_setpoint_c # number
│           ├── dewpoint_margin_c  # number
│           └── weather_cool_temp_c # number
├── telemetry_history/             # Historical telemetry (PUSH - auto keys)
│   └── RADIANT-001/               # Push records with Firebase-generated keys
│       ├── -pushedKey1/
│       │   ├── supply_c
│       │   ├── return_c
│       │   ├── coldest_pipe_c
│       │   ├── water_c
│       │   ├── indoor_c
│       │   ├── indoor_rh
│       │   ├── outdoor_c
│       │   ├── pumps
│       │   ├── mode
│       │   └── ts
│       └── -pushedKey2/
│           ...
├── events/                        # System events log (PUSH - auto keys)
│   └── RADIANT-001/
│       ├── -pushedKey1/
│       │   ├── type               # "state_change" | "system_started" | etc.
│       │   ├── title
│       │   ├── body
│       │   ├── device
│       │   ├── ts
│       │   └── data (optional)
│       └── ...
├── alerts/                        # Critical alerts (PUSH - auto keys)
│   └── RADIANT-001/
└── diagnostics/                   # Diagnostic info (PUSH - auto keys)
    └── RADIANT-001/
```

## Path Constants (from FirebaseConfig.cpp)

| Constant | Path |
|----------|------|
| `getConfigPath()` | `/radiant/config` |
| `getConfigControlParamsPath()` | `/radiant/config/control/params` |
| `getConfigDhPath()` | `/radiant/config/dh` |
| `getConfigWeatherKeyPath()` | `/radiant/config/weather_key` |
| `getTelemetryBasePath()` | `/radiant/telemetry` |
| `getStateBasePath()` | `/radiant/state` |
| `getHeartbeatPath()` | `/radiant/heartbeat/monitor` |
| `getDevicesBasePath()` | `/radiant/devices` |
| `getControlPath()` | `/radiant/devices/RADIANT-001/control` |
| `getTelemetryHistoryPath()` | `/radiant/telemetry_history/RADIANT-001` |
| `getEventsPath()` | `/radiant/events/RADIANT-001` |
| `getAlertsPath()` | `/radiant/alerts/RADIANT-001` |
| `getDiagnosticsPath()` | `/radiant/diagnostics/RADIANT-001` |

## Operation Types by Path

| Path | Operation | Purpose |
|------|-----------|---------|
| `/radiant/config` | STREAM (SSE) | Real-time config updates from app |
| `/radiant/devices/RADIANT-001/control` | STREAM (SSE) | Real-time control commands from app |
| `/radiant/telemetry/*/latest` | SET | Current telemetry snapshots |
| `/radiant/state/*` | SET | Current peer state |
| `/radiant/heartbeat/monitor` | SET | Gateway heartbeat |
| `/radiant/devices/RADIANT-001` | UPDATE (merge) | Device registry (preserves app-written `control`) |
| `/radiant/telemetry_history/RADIANT-001` | PUSH | Historical telemetry records |
| `/radiant/events/RADIANT-001` | PUSH | System events log |
| `/radiant/alerts/RADIANT-001` | PUSH | Critical alerts |
| `/radiant/diagnostics/RADIANT-001` | PUSH | Diagnostic info |
| `/radiant/devices/RADIANT-001/fcm_queue` | SET | FCM notification queue for backend |

## Data Payload Examples

### Gateway Telemetry (`/radiant/telemetry/monitor/latest`)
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

### Chiller State (`/radiant/state/chiller`)
```json
{
  "compressor": "on",
  "outgoing_pump": "on",
  "condenser_fan": "on",
  "mode": "auto"
}
```

### Config Stream (`/radiant/config/control/params`)
```json
{
  "comfort_setpoint_c": 24.0,
  "dewpoint_margin_c": 2.0,
  "weather_cool_temp_c": 28.0
}
```

### Dehumidifier Config (`/radiant/config/dh`)
```json
{
  "humidity_setpoint_pct": 55.0,
  "humidity_deadband_pct": 5.0
}
```

### FCM Queue Entry (`/radiant/devices/RADIANT-001/fcm_queue`)
```json
{
  "type": "cooling_activated",
  "title": "Cooling Activated",
  "body": "The radiant cooling system has started cooling",
  "device": "RADIANT-001",
  "ts": 1703000000
}
```

### Event History (`/radiant/events/RADIANT-001/-pushedKey1`)
```json
{
  "type": "state_change",
  "title": "Cooling Activated",
  "body": "The radiant cooling system has started cooling",
  "device": "RADIANT-001",
  "ts": 1703000000
}
```

## Security Rules (from docs/firebase-security-rules.json)

The database rules identify the gateway by its authenticated email:
- Gateway must authenticate with email/password (UserAuth)
- Telemetry/state/heartbeat writes require `auth.token.email == 'gateway@radiant-cooling.local'`
- Config/control reads require authentication
- Control writes require authentication (app writes commands)

## Migration Notes

| Old Path (Firebase_ESP_Client) | New Path (FirebaseClient) | Change |
|--------------------------------|---------------------------|--------|
| Same paths | Same paths | **No schema changes** - full backward compatibility |

The FirebaseClient migration preserves the exact same database paths and structure. Only the client library and API calls changed.

## Key Design Principles

1. **SET** for current state (telemetry, state, heartbeat) - overwrite latest
2. **UPDATE (merge)** for device registry - preserve app-written `control` child
3. **PUSH** for historical records (telemetry_history, events, alerts) - append with auto-generated keys
4. **STREAM (SSE)** for config and control - real-time updates from app
5. **FCM via RTDB** - gateway publishes to queue, backend delivers FCM (no service-account key on ESP32)
