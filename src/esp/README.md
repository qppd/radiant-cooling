# ESP32 Firmware

Three standalone Arduino sketches. **Every component type and every external
library is encapsulated in its own class module** — the `.ino` files are glue
only (wiring + control logic).

## Board folders

| Folder                     | Hardware                                                     | Role     |
| -------------------------- | ------------------------------------------------------------ | -------- |
| `RadiantCoolingMonitor/`   | 4x DS18B20 ceiling sensors (one 1-Wire bus each: 23/21/18/5) + WiFi reset button (25) | Gateway  |
| `WaterChillerController/`  | 2x DS18B20 tank sensors (out=5, in=18), SSR1 compressor + condenser fan + chiller pump (23), SSR2 outgoing pump (19) | Peer     |
| `DehumidifierController/`  | DHT22 (GPIO25), 1x SSR (GPIO23) -> dehumidifier          | Peer     |

## Module layout (same pattern in every sketch folder)

```
<BoardName>/
├── <BoardName>.ino     # glue: instantiate components, setup()/loop(), control logic
├── Config.h            # board config (MACs, SYSTEM_ID, constants); includes PINS_CONFIG.h + FirebaseConfig.h
├── PINS_CONFIG.h       # pin assignments - all GPIO wiring for the board
├── FirebaseConfig.h    # Firebase class declaration (endpoints + path layout) [gateway only]
├── FirebaseConfig.cpp  # REAL Firebase credentials (GIT-IGNORED; copy from FirebaseConfig.cpp.example) [gateway only]
├── TemperatureSensor.{h,cpp}   # component: DS18B20   (wraps OneWire + DallasTemperature)
├── HumiditySensor.{h,cpp}      # component: DHT22     (wraps DHT)
├── SsrOutput.{h,cpp}           # component: SSR output (wraps Arduino digital I/O)
├── WifiProvisioner.{h,cpp}     # wifi:     WiFiManager branded captive portal + auto-reconnect (wraps WiFiManager) [gateway only]
├── EspNowTransport.{h,cpp}     # comms:    ESP-NOW    (wraps WiFi + esp_now)
├── JsonProtocol.{h,cpp}        # protocol: JSON envelope (wraps ArduinoJson)
├── FirebaseSync.{h,cpp}        # cloud:    Firebase RTDB set/update + realtime stream (wraps FirebaseClient) [gateway only]
├── WeatherApi.{h,cpp}          # cloud:    WeatherAPI.com current weather (key from the app) [gateway only]
├── SettingsStore.{h,cpp}       # storage:  NVS-backed last-known config (wraps Preferences) [gateway only]
└── ClimateControl.{h,cpp}      # control:  dew point + pump decision [gateway only]
```

Pin assignments are kept in `PINS_CONFIG.h` (hardware wiring) and everything
else in `Config.h` (device identity, credentials, constants) — the two stay
separate so rewiring a board never touches the rest of the configuration.

All pins are drawn from the boot/Wi-Fi-safe pool for the 38-pin ESP32
variant — see [`docs/schematic/pin-map.md`](../../docs/schematic/pin-map.md)
for the avoidance table and wiring notes.

Each board only includes the modules it needs:

| Module               | Monitor (gateway) | Chiller | Dehumidifier |
| -------------------- | :---------------: | :------: | :----------: |
| `TemperatureSensor`  | Yes (4x)          | Yes (2x) | —            |
| `HumiditySensor`     | —                 | —        | Yes          |
| `SsrOutput`          | —                 | Yes (×2) | Yes          |
| `WifiProvisioner`    | Yes               | —        | —            |
| `EspNowTransport`    | Yes               | Yes      | Yes          |
| `JsonProtocol`       | Yes               | Yes      | Yes          |
| `FirebaseSync`       | Yes               | —        | —            |
| `WeatherApi`         | Yes               | —        | —            |
| `SettingsStore`      | Yes               | —        | —            |
| `ClimateControl`     | Yes               | —        | —            |

## Why modules are duplicated across folders

Arduino IDE compiles each sketch folder standalone. Common modules
(`EspNowTransport`, `JsonProtocol`, `SsrOutput`, `TemperatureSensor`) are
therefore **copied into each sketch that needs them**. Keep them in sync, or
extract them into a shared custom library later (e.g. `libraries/RadiantCore/`)
if the duplication becomes a burden.

## Required libraries (Arduino IDE: Tools > Manage Libraries)

| Library             | Used by         | Notes                                              |
| ------------------- | --------------- | -------------------------------------------------- |
| `DallasTemperature` | monitor, chiller| depends on OneWire                                |
| `OneWire`           | monitor, chiller|                                                    |
| `DHT sensor library`| dehumidifier    | DHT22                                             |
| `ArduinoJson`       | all             | v7 (`JsonDocument`)                               |
| `FirebaseClient`    | monitor         | Mobizt; **v2.2.x+** (modern API: SSL client + SSE stream; the old `Firebase-ESP-Client` is deprecated) |
| `WiFiManager`       | monitor         | tzapu - captive-portal WiFi provisioning            |

**ESP32 core 3.x** (by Espressif) is required — `EspNowTransport` and
`FirebaseSync` use the core-3.x / FirebaseClient-2.2.x APIs.

ESP-NOW (`esp_now.h`), WiFi, and `HTTPClient` (used by `WeatherApi`) are
built into the Arduino ESP32 core. The gateway fetches outdoor weather
from WeatherAPI.com itself; the API key is **managed by the Flutter app**
and delivered at runtime via `radiant/config/weather_key` — it is never
compiled into the firmware (see `docs/api.md §4`). Failed or stale fetches
(`WEATHER_STALE_S`, default 1 h) switch control to the indoor dew point. When
Wi-Fi is down the weather feed is dropped immediately and no fetch is
attempted; the next successful reconnect refreshes it straight away.

WiFi credentials are **not** stored in code — they are entered once through
the WiFiManager captive portal (AP `RadiantCooling-AP`). Hold the gateway's
reset button (GPIO 25, see `PINS_CONFIG.h`) for ~3 s to erase them and
re-provision; pumps are commanded off before the board restarts.

With saved credentials `WifiProvisioner::begin()` returns immediately: the
association runs in the background and a failure **never** reboots the
gateway. While offline it retries the saved network once a minute (pinned to
`ESP_NOW_CHANNEL` for the first three attempts, then a normal scan) and keeps
the ESP-NOW radio on the peers' channel.

Firebase is **two-way** on the gateway (Mobizt `FirebaseClient`, async):
`setJson()`/`updateJson()` write telemetry/state to `radiant/telemetry/*`,
and `stream()` listens to `radiant/config` in real time. Enable
**Email/Password** auth in the Firebase console (create a dedicated gateway
account, e.g. `gateway@radiant-cooling.local`) and put the Web API key +
credentials in `FirebaseConfig.cpp` (`getApiKey()`, `getAuthEmail()`,
`getAuthPassword()`; copy from `FirebaseConfig.cpp.example` — it is
git-ignored). Note: `docs/firebase-security-rules.json` identifies the
gateway by `auth.token.email`, so the gateway must sign in with
email/password (not anonymous) when those rules are used.

## Implemented behavior

- **ESP-NOW receive** on every board is decoupled through a FreeRTOS queue:
  the callback only enqueues raw bytes; `loop()` drains, decodes
  (`JsonProtocol`), and applies/handles the message.
- **ESP-NOW channel and power save:** every board calls `WiFi.setSleep(false)`
  - a sleeping receiver misses the MAC-layer ACK window, so the data still
  arrives while every send logs `tx FAIL`. Peers never join an AP, so they pin
  their radio with `ESP_NOW_CHANNEL` in `Config.h`. The gateway follows the
  router while associated and re-pins itself to `ESP_NOW_CHANNEL` whenever the
  link is lost, so the mesh keeps working offline. All boards must share one
  channel: the gateway prints `CHANNEL MISMATCH` on connect when they do not,
  and both ends print their channel (`wifi` on the gateway, `status` on the
  peers). If the router is not on that channel, sensor telemetry cannot reach
  the gateway, so control fails safe with the pumps off.
- **Gateway tasking**: Firebase and the WeatherAPI HTTPS fetch run on a
  dedicated 20 KB `cloudTask`, never on `loop()`. The Arduino `loopTask`
  stack is only 8 KB and a TLS handshake overflowed it (`Stack canary
  watchpoint triggered (loopTask)`), so `loop()` now only enqueues
  `path + json` pairs on a FreeRTOS queue: the cloud task drains them
  (latest write per path wins, so a burst of ESP-NOW telemetry costs one
  connection open per path). Keep new `Firebase.*` / `HTTPClient` calls on the
  cloud task - in `loop()` they will panic again.
- **Offline-first:** losing Wi-Fi, the internet or Firebase never stops the
  control loop and never restarts the board. With no usable weather feed the
  decision switches to **sensor-only**: indoor DHT22 temperature above the
  comfort setpoint drives demand, the condensation floor uses the indoor dew
  point, and the pumps are held **off** if no dew point (or no pipe/tank
  temperature) is available. Cloud writes and WeatherAPI calls are suspended
  while offline; on reconnect Firebase is re-initialised, weather is fetched
  immediately, and the normal weather+sensors path resumes automatically.
  Comfort setpoint, dew-point margin, weather threshold and DH setpoints are
  cached in NVS (`SettingsStore`) so an offline power cycle keeps the tuned
  values. The **mode and the three manual output states are cached too**, so a
  MANUAL session survives a reboot instead of silently reverting to auto; the
  gateway re-asserts them on boot and peers suppress their own loops while
  manual is active.
- **Weather**: while Wi-Fi is up the gateway picks the WeatherAPI key up from
  Firebase (config stream, plus a REST re-read while it has none, hourly
  afterwards, and straight after a failed fetch), fetches `current.json`
  every `WEATHER_POLL_S`, and publishes the reading to
  `radiant/telemetry/weather/latest` as well as into its own telemetry.
  Sensor-only control starts immediately on Wi-Fi loss.
- **Gateway** reads the 4 ceiling pipe temperatures (4x DS18B20, one 1-Wire
  bus each: sensors 1-2 feed the supply/return telemetry), caches
  the latest peer readings for the chiller computation, forwards peer
  `telemetry`/`state` to Firebase, publishes its own telemetry + a retained
  heartbeat (`radiant/heartbeat/monitor`, includes the Wi-Fi channel). In
  **auto** it sends `set_pumps` on decision changes (both outputs together);
  in **manual** it forwards the app's independent `set_compressor`,
  `set_outgoing_pump` and `set_dehumidifier` commands. Either way it
  **re-sends the current mode and command every** `PUMP_CMD_RESEND_S` (60 s)
  to survive a lost frame or peer reboot, and applies or forwards
  `radiant/config` stream changes. The gateway is the single mode authority:
  it persists mode + manual outputs in NVS and tells both peers with
  `set_mode`, so after a reboot (even offline) it restores the same manual
  session rather than driving the SSRs itself. It adopts the chiller's
  reported output state and re-sends the cached DH config, so the two ends
  resynchronise without the cloud. Cooling demand
  comes from the dehumidifier's DHT22 indoor temperature; the
  anti-condensation floor protects the coldest pipe/tank.
- **Chiller** follows `set_mode`, then executes `set_pumps` (both outputs) in
  auto, or the manual-only `set_compressor` (SSR1: compressor + condenser fan +
  chiller pump) and `set_outgoing_pump` (SSR2). It ignores `set_pumps` while in
  manual mode, so a stale auto frame cannot move an SSR. It reports a `state`
  message on output/mode changes, including `condenser_fan`, `outgoing_pump`
  and `mode`, and streams `water_temp_c` telemetry every `TELEMETRY_S`. In auto
  mode, if either tank DS18B20 is disconnected/out of range (`<= -100 C`) it
  latches a sensor fail-safe: both outputs are held OFF and remote "on"
  commands are refused until a valid reading returns. In manual mode that
  fail-safe is suspended (the app owns the outputs). The gateway mirrors the
  reported fault and drops its auto demand, so the two boards cannot
  short-cycle the SSRs against each other.
- **Dehumidifier** follows `set_mode`; in auto it applies `config`
  (setpoint/deadband) and `cmd` (`set_humidity_target`, `enable`/`disable`,
  `reset`) and runs the 55 %%RH hysteresis loop. In manual mode it drives the
  SSR exactly as the app commands via `set_dehumidifier` (ignoring that
  command in auto), and suspends the humidity loop and the sensor fail-safe so
  it cannot override the app. It reports `dehumidifier` + `mode` in its state
  and streams `temp_c`/`humidity_pct` telemetry. In auto mode, after 3
  consecutive sensor read failures it fails safe (dehumidifier off).

## Serial test console (manual component testing)

`RadiantCoolingMonitor.ino`, `WaterChillerController.ino` and
`DehumidifierController.ino` have a small
test console built on `Serial.readStringUntil('\n')` + an `if / else if`
command chain, polled at the top of `loop()`. Open the Serial Monitor at
**115200 baud** with the **Newline** line ending, then type `help`:

| Command | Board | What it exercises |
| ------- | ----- | ----------------- |
| `temps`, `temp <0-3>` | monitor | the 4 ceiling DS18B20 sensors, one bus each (GPIO 23 / 21 / 18 / 5; DISCONNECTED / 85 °C / out-of-range diagnostics) |
| `button`, `button test` | monitor | WiFi reset button (GPIO 25): one-shot read, or a 10 s press/release edge watch |
| `wifi` | monitor | WiFi link (SSID / IP / RSSI / MAC) plus Firebase/weather state and both radio channels |
| `wx` | monitor | WeatherAPI fetch on demand (updates the cached outdoor inputs) |
| `mode manual\|auto` | monitor | switch mode, re-assert it to both peers, and persist it (suspends the auto loops while manual) |
| `pumps on\|off` | monitor | ESP-NOW TX to the chiller (`set_pumps`, both outputs; auto only) |
| `compressor on\|off` | monitor | ESP-NOW TX `set_compressor` (SSR1) |
| `outgoing on\|off` | monitor | ESP-NOW TX `set_outgoing_pump` (SSR2) |
| `dehumidifier on\|off` | monitor | ESP-NOW TX `set_dehumidifier` (DH SSR) |
| `espnow chiller\|dh` | monitor | ESP-NOW ping (`cmd: ping`) - peers log `unknown cmd: ping` on arrival; TX result prints as `[espnow] tx OK -> ..` |
| `status`, `reboot` | monitor | dump current inputs/control state, restart |
| `temps`, `temp outgoing\|ingoing` | chiller | both tank DS18B20 sensors (out=GPIO 5, in=GPIO 18) with DISCONNECTED / 85 °C / out-of-range diagnostics |
| `ssr` | chiller | SSR1 compressor/fan + SSR2 outgoing pump states (GPIO 23 / 19) |
| `compressor on\|off\|toggle` | chiller | SSR1: compressor + condenser fan (+ chiller pump) by hand |
| `outgoing on\|off\|toggle` | chiller | SSR2: outgoing pump by hand |
| `pump1 on\|off\|toggle` | chiller | alias for the outgoing pump (GPIO 19) |
| `outputs on\|off` | chiller | both SSRs together via `setPumps()` - also sends a `state` frame to the gateway |
| `espnow` | chiller | status frame to the gateway (link test) |
| `status`, `reboot` | chiller | fresh sensor read + output states, restart |
| `dht`, `dht test` | dehumidifier | DHT22 single read, or 5 samples 2 s apart (stability) |
| `ssr`, `ssr on\|off\|toggle` | dehumidifier | SSR output (GPIO 23) state and manual drive |
| `setpoint <0-100>`, `deadband <0-30>` | dehumidifier | humidity hysteresis thresholds by hand |
| `enable`, `disable` | dehumidifier | `disable` forces the SSR off so `ssr on/off` tests are not overridden by the control loop |
| `espnow` | dehumidifier | status frame to the gateway (link test) |
| `status`, `reboot` | dehumidifier | dump current state, restart |

There is no button on the chiller or dehumidifier boards (`PINS_CONFIG.h`
only defines the sensor/output pins) - the monitor's WiFi reset button is
the only one. Type an unknown command to get a reminder of the
list; the console never mutates Firebase. It changes local state (the
monitor's `mode`/manual commands are persisted to NVS) and sends the
peer-facing commands listed above.

## Unit tests

Host-machine tests for the pure-math modules live in
[`src/esp/tests/`](tests/README.md) (stub `Arduino.h`, no Arduino toolchain
needed). Currently covered: `ClimateControl` — Magnus dew point + the pump
decision logic (weather/sensor demands, condensation protection,
hysteresis, reference dew point selection, and the offline sensor-only /
fail-safe branches).

```bash
cd src/esp/tests
./run_tests.sh     # requires g++ (Git Bash / WSL on Windows works)
```

## Building (headless, arduino-cli)

A local toolchain is set up under `.arduino/` (git-ignored) — its
`arduino-cli.yaml` keeps the core, libraries and downloads inside the repo, so
no global install is needed:

```bash
./.arduino/bin/arduino-cli.exe compile --fqbn \
  esp32:esp32:esp32:PartitionScheme=huge_app --build-path .arduino/build/monitor \
  src/esp/RadiantCoolingMonitor
```

The **`PartitionScheme=huge_app`** option is required: the gateway sketch
(Firebase + TLS + WiFiManager + ArduinoJson) links to ~1.41 MB, which is over
the 1.31 MB app partition of the default scheme. Select the same option in the
Arduino IDE (Tools → Partition Scheme → "Huge APP (3MB No OTA/1MB SPIFFS)").

## Working with the sketches

1. Add the ESP32 board manager URL and install "esp32 by Espressif".
2. Install the libraries above.
3. Open each board folder as a sketch in Arduino IDE, set the right board
   and COM port, and upload.
4. Fill in the config headers before flashing: `Config.h` (peer/gateway
   MACs, `SYSTEM_ID`), `FirebaseConfig.cpp` (Firebase URL + Web API key -
   copy from `FirebaseConfig.cpp.example`; it is git-ignored), and check
   `PINS_CONFIG.h` (pins). WiFi credentials are entered via the captive
   portal on first boot - nothing to fill in. The WeatherAPI key is
   entered in the Flutter app (delivered to the gateway at runtime); the
   weather location `WEATHER_LOCATION` is set in `Config.h`.

## References

- Architecture: [`docs/diagrams/system-architecture.md`](../../docs/diagrams/system-architecture.md)
- Hardware: [`docs/diagrams/block-diagram.md`](../../docs/diagrams/block-diagram.md)
- Control logic: [`docs/diagrams/flow-chart.md`](../../docs/diagrams/flow-chart.md)
- ESP-NOW + Firebase protocol: [`docs/api.md`](../../docs/api.md)
- Pin map (38-pin board, boot/Wi-Fi-safe): [`docs/schematic/pin-map.md`](../../docs/schematic/pin-map.md)
- References (ESP-NOW, Firebase, sensors, WiFiManager…): [`references/`](../../references/)
