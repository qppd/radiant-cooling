# Flow Charts

> Control logic flows for the ESP32 firmware — matches the implemented code
> in `src/esp/` (the pump decision lives in `ClimateControl.cpp`).

## 1. Main Control Loops

The three boards are split into two roles: the **gateway** (`RadiantCoolingMonitor`, the only board with Wi-Fi + Firebase) and the **ESP-NOW peers** (`WaterChillerController`, `DehumidifierController`).

### 1a. Gateway loop (`RadiantCoolingMonitor`)

```mermaid
flowchart TD
    A["Boot: load NVS settings, init sensors + ESP-NOW (pinned channel)"] --> B["Start Wi-Fi in the background<br/>(never blocks with saved credentials)"]
    B --> C["Read local DS18B20 sensors"]
    C --> D["Drain ESP-NOW queue (peer telemetry/state)"]
    D --> E{"Wi-Fi up AND weather fresh?"}
    E -->|Yes| F["Use outdoor weather<br/>(poll every WEATHER_POLL_S)"]
    E -->|No| G["Sensor-only: drop outdoor inputs,<br/>re-pin radio to ESP_NOW_CHANNEL"]
    F --> H["Compute dew point floor + pump decision"]
    G --> H
    H --> M{"Manual mode?"}
    M -->|No (auto)| I{"Decision changed OR<br/>60 s resend due?"}
    M -->|Yes| N["Send set_mode + set_compressor +<br/>set_outgoing_pump + set_dehumidifier<br/>(on app command / 60 s resend)"]
    I -->|Yes| J["Send set_mode + set_pumps to chiller"]
    I -->|No| K{"Firebase ready?"}
    J --> K
    N --> K
    K -->|Yes| L["Write telemetry/heartbeat +<br/>process radiant/config stream"]
    K -->|No| P["Skip cloud writes - keep controlling locally"]
    L --> R["Offline: retry Wi-Fi every 60 s;<br/>Firebase backoff 60 s to 5 min"]
    P --> R
    R --> C
```

### 1b. Peer loop (`WaterChillerController`, `DehumidifierController`)

```mermaid
flowchart TD
    A["Start"] --> B["Init hardware + ESP-NOW (register gateway)"]
    B --> C["Read sensors"]
    C --> D{"Manual mode?"}
    D -->|No (auto)| E["Run local control logic"]
    D -->|Yes| F["Skip local auto/fail-safe loop<br/>(app owns the SSR)"]
    E --> G["Update outputs (SSR: pumps / dehumidifier)"]
    F --> G
    G --> H["Send telemetry/state to gateway over ESP-NOW"]
    H --> I{"ESP-NOW message received?"}
    I -->|set_mode / cmd / config| J["Apply command / update configuration"]
    I -->|No| C
    J --> C
```

## 2. Water Pump Control Logic (computed on the gateway)

The pump decision is **not** made on the chiller board — the gateway
(`RadiantCoolingMonitor`) computes it from the available weather and all ESP
sensor readings, then sends a `set_pumps` command to the chiller. Weather is
optional: with no Wi-Fi/internet the gateway runs the same algorithm in
**sensor-only** mode. The chiller board only executes commands (with a local
fail-safe: pumps off if its water sensor is lost).

```mermaid
flowchart TD
    A["Inputs: outdoor dew point + temp<br/>(only if weatherValid), DHT22 temp + humidity,<br/>supply/return + pipe temps, chiller tank temp"]
    A --> B["Indoor dew point = Magnus(DHT22 temp, humidity)"]
    B --> C{"Weather valid?"}
    C -->|Yes| D["Ref dew point = max(outdoor, indoor)"]
    C -->|No| E["Ref dew point = indoor only"]
    D --> F["Water floor = ref dew point + margin"]
    E --> F
    F --> G{"Sensor demand?<br/>(indoor temp &gt; comfort setpoint)"}
    G -->|No| OFF["Pumps OFF"]
    G -->|Yes| H{"Dew point known?"}
    H -->|No| OFF
    H -->|Yes| I{"Weather demand?<br/>(outdoor temp &gt; weather_cool_temp;<br/>true when offline)"}
    I -->|No| OFF
    I -->|Yes| J{"Coldest pipe/tank above floor<br/>(+ hysteresis when starting)?"}
    J -->|No| OFF
    J -->|Yes| ON["Pumps ON"]
    ON --> K["Auto: send set_pumps on change,<br/>then re-send every 60 s"]
    OFF --> K
```

> Thresholds (tunable via `config/control` in Firebase): comfort setpoint
> 24 °C, dew-point margin 2 °C, weather demand above 28 °C, hysteresis 1 °C.
> They are cached in NVS so an offline reboot keeps them. Hysteresis is
> applied by comparing against the floor ± margin depending on whether the
> pumps are already running. With no valid dew point (or no valid pipe/tank
> temperature) the decision is **OFF** (fail-safe).

**Manual mode:** the gateway does not run the decision above. It forwards
the app's independent `set_compressor` (SSR1: compressor + condenser fan +
chiller pump), `set_outgoing_pump` (SSR2) and `set_dehumidifier` (DH SSR)
commands, and re-sends them plus `set_mode` every 60 s. The mode and the three
manual states are persisted in NVS, so a reboot restores the same manual
session instead of falling back to auto. Peers suppress their local loops
while manual, so the app is the only writer of the SSRs.

## 4. Offline / Sensor-Only Control Path

When Wi-Fi is unavailable (no router, no internet, or Firebase/WeatherAPI
unreachable), the gateway automatically switches to **sensor-only** mode.
The ESP-NOW mesh remains operational because all peers pin their radios to
the fixed `ESP_NOW_CHANNEL` (default 6), independent of the router.

### Offline Decision Flow

```mermaid
flowchart TD
    A["Wi-Fi lost or weather stale (> WEATHER_STALE_S)"] --> B["Drop outdoor inputs immediately"]
    B --> C["Re-pin radio to ESP_NOW_CHANNEL"]
    C --> D["Control source = 'sensors_only'"]
    D --> E["Indoor dew point = Magnus(DHT22 temp, humidity)"]
    E --> F["Ref dew point = indoor only (no outdoor)"]
    F --> G["Water floor = indoor dew point + margin"]
    G --> H{"Sensor demand?<br/>(indoor temp > comfort setpoint)"}
    H -->|No| OFF["Pumps OFF"]
    H -->|Yes| I{"Dew point known?"}
    I -->|No| OFF
    I -->|Yes| J{"Coldest pipe/tank above floor<br/>(+ hysteresis)?"}
    J -->|No| OFF
    J -->|Yes| ON["Pumps ON"]
    ON --> K["Send set_pumps / resend every 60 s"]
    OFF --> K
```

### Offline Behavior Summary

| Condition | Control Source | Dew Point Reference | Weather Demand | Behavior |
|-----------|----------------|---------------------|----------------|----------|
| Wi-Fi up, weather fresh | `weather+sensors` | max(outdoor, indoor) | outdoor > 28 °C | Normal weather-aware control |
| Wi-Fi up, weather stale (>1h) | `sensors_only` | indoor only | **true** (assumed) | Indoor sensors drive |
| No Wi-Fi | `sensors_only` | indoor only | **true** (assumed) | Indoor sensors drive |
| No valid indoor dew point | `failsafe` | — | — | **Pumps held OFF** |

### Key Offline Guarantees

- **No reboot on network loss** — `WifiProvisioner` retries in background every 60 s
- **ESP-NOW always works** — radio pinned to fixed channel while AP missing
- **Config survives power cycle** — NVS caches comfort setpoint, dew-point margin, weather threshold, DH setpoints, **and the mode + manual output states**
- **Auto-recovery** — on Wi-Fi restore: weather fetched immediately, Firebase streams resume, control returns to weather+sensors
- **Fail-safe** — unknown dew point or pipe temp → pumps OFF (condensation protection)

## 5. Dehumidifier Control Logic

`DehumidifierController` — holds indoor relative humidity at the **55%**
setpoint (read from its own DHT22), with hysteresis. The humidity reading is
also sent to the gateway for the chiller dew-point computation.

```mermaid
flowchart TD
    A["Read DHT22 temperature + humidity"] --> M{"Manual mode?"}
    M -->|Yes| H["Drive SSR exactly as commanded<br/>(set_dehumidifier); loop + fail-safe suspended"]
    M -->|No| B{"Humidity &gt; 55% + deadband?"}
    B -->|Yes| C["Dehumidifier ON (SSR)"]
    B -->|No| D{"Humidity &lt; 55% - deadband?"}
    D -->|Yes| E["Dehumidifier OFF"]
    D -->|No| F["Keep current state (hysteresis)"]
    C --> G["Send telemetry to gateway (temp, humidity, state, mode)"]
    E --> G
    F --> G
    H --> G
```

> Setpoint 55 %RH, deadband 5 %RH by default (tunable via `config/dh`). The
> gateway's `set_mode` decides who owns the SSR: in **auto** the loop above
> runs (and `set_dehumidifier` is ignored); in **manual** the app drives it and
> the loop/fail-safe stay out of the way.

## Notes

- Hysteresis (deadbands) is applied to all switching logic to prevent SSR
  chatter and short-cycling of the pumps/dehumidifier.
- **Offline:** no WeatherAPI and no Firebase traffic. Pump control uses only
  the sensors; if the dew point is unavailable the pumps are held off. Peer
  telemetry still arrives over ESP-NOW, so the display/state stays live on
  the local gateway.
- **Fail-safe behaviour:** per-controller local guards sit below these flows
  (chiller: water-sensor loss → pumps off; dehumidifier: 3 failed DHT22
  reads → output off; gateway: unknown dew point/cold point → pumps off).
- **App UX:** the dashboard shows a **Control Source** badge reflecting the
  gateway's `control_source` telemetry field: `weather+sensors` (green),
  `sensors_only` (amber), or `failsafe` (red).
