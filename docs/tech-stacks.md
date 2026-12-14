# Technology Stacks

<p align="center">
  <img src="../references/images/radiant-cooling-logo.png" width="140" alt="Radiant Cooling logo" />
</p>

> Languages, frameworks, and tools used across the Radiant Cooling System.

## Firmware (ESP32 controllers)

| Layer      | Choice                                            | Notes                                              |
| ---------- | ------------------------------------------------- | -------------------------------------------------- |
| MCU        | ESP32                                             | Wi-Fi + BLE in one module, ample GPIO              |
| Language   | C / C++                                           | Standard for embedded controllers                  |
| Build      | Arduino IDE                                       | One sketch per controller; ESP32 core via Board Manager |
| Framework  | Arduino (`esp32` core)                            | Decided: Arduino IDE + Arduino framework           |
| Mesh       | **ESP-NOW** (built into the ESP32 core)           | Board-to-board comms, no router/broker required    |
| WiFi       | **WiFiManager** (tzapu) — gateway only            | Branded captive portal (static AP IP) only when unprovisioned; saved-network retries run in the background and never reboot the board |
| Cloud      | **Firebase_ESP_Client** (Mobizt, global `Firebase` API) — gateway only | Classic client v4; `Firebase.RTDB` + `beginMultiPathStream` multi-path streams; cloud is optional — control runs offline |
| Storage    | **Preferences** (NVS, ESP32 core) — gateway only  | Caches the last control/DH settings so an offline power cycle keeps them |
| Encoding   | ArduinoJson                                       | Compact JSON payloads (≤ 250 B) over ESP-NOW    |
| Sensors     | OneWire / DallasTemperature, DHT                  | Install via Arduino Library Manager              |
| Code layout | One class module per component + per library      | See [`src/esp/README.md`](../src/esp/README.md)  |

## Companion application (Flutter, Android)

| Layer      | Choice                       | Notes                                         |
| ---------- | ---------------------------- | --------------------------------------------- |
| UI         | Flutter                      | Targeting **Android** (decided); Material 3, cyan seed theme |
| Language   | Dart                         |                                               |
| State mgmt | Plain `setState` + `StreamBuilder` | No state-management package (kept simple; one cached broadcast stream per Firebase path so N widgets share a connection) |
| Firebase   | `firebase_core`, `firebase_auth`, `firebase_database` | Email/password login, Realtime Database streams |
| Local data | `shared_preferences` (link id, WeatherAPI key, notification prefs, onboarding flag) + `path_provider` (7-day telemetry & alert logs on disk) | Trends charts and alert history are app-local |
| Charts     | `fl_chart`                   | Trends screen (pipe / tank / room / outdoor, 1h–7d) |

### App flow & screens

| Screen | Purpose |
| ------ | ------- |
| Onboarding | First-launch pager (sensors, weather-aware cooling, linking); completed flag in `shared_preferences` |
| Login / Sign up | Firebase email/password auth (`login_screen.dart`, `register_screen.dart`) |
| Link device | Asks for the gateway `SYSTEM_ID`, validates against the `radiant/devices` registry, stores locally; auto-discovers live systems |
| Dashboard | Live telemetry (monitor / chiller / DH), outdoor weather, dew point + condensation floor, per-device PUMP / CHILLER / DEHUMIDIFIER manual toggles, gateway heartbeat |
| Trends | `fl_chart` line charts over a local 7-day rolling log (`TelemetryLogger`), 1h/6h/24h/7d windows |
| Alerts | Local alert log (`AlertService`) — gateway offline, sensor failure, condensation risk, weather stale; severity filter + unread badge |
| Settings | Edit control params + dehumidifier target, manage WeatherAPI key, link/change system, notifications, About, sign out |
| About | Linked-system status, hardware inventory, tech badges, version |

## Communication & Cloud

| Layer           | Choice                              | Notes                                 |
| --------------- | ----------------------------------- | ------------------------------------- |
| Board-to-board  | ESP-NOW                             | 250 B max payload; protocol in [`api.md`](api.md); works with no router |
| Board-to-cloud  | HTTPS REST to Firebase RTDB         | Gateway board only; suspended entirely while offline |
| Cloud database  | Firebase Realtime Database          | JSON tree; path scheme in `api.md`    |
| Weather data    | WeatherAPI.com (free tier)          | Gateway fetches it while online; the app delivers the API key via `config/weather_key`. Offline control uses sensors only |
| Provisioning    | WiFiManager captive portal (gateway)| Branded portal (AP `RadiantCooling-AP`, 192.168.4.1) only when no credentials are saved; enter SSID/password once; reset button (GPIO 25) to re-provision (pumps are stopped first) |

## Documentation

| Tool        | Purpose                        |
| ----------- | ------------------------------ |
| Markdown    | All documentation              |
| Mermaid     | Diagrams (architecture, flows) |

## Tooling & DevOps

| Tool         | Purpose                              |
| ------------ | ------------------------------------ |
| Git / GitHub | Version control & hosting            |
| Arduino IDE  | Firmware build, upload, serial monitor |
| arduino-cli  | Headless build under `.arduino/` (git-ignored local toolchain) |
| Flutter SDK  | Android app build & test             |
| Firebase CLI | Project config, emulator (optional)  |
| CI (future)  | Optional GitHub Actions for firmware + app builds |
| Installer    | `installer/radiant-cooling.apk`     | Release APK ready for Android installation |

## Alternatives considered

- **FreeRTOS directly on ESP32** instead of Arduino — more control,
  more effort; revisit only if scheduling needs grow.
- **PlatformIO** instead of Arduino IDE — nicer CLI/CI story, but Arduino IDE
  was chosen for simplicity of development and flashing.
- **MQTT broker (Mosquitto)** instead of ESP-NOW — great for larger fleets,
  but requires a router/broker on site; ESP-NOW fits 3 boards with no extra
  infrastructure.
- **Cloud Firestore** instead of Realtime Database — richer app queries, but
  much harder for ESP32 to authenticate against; RTDB is the ESP32-friendly
  choice.

## References

Per-topic reference material lives in [`references/`](../references/) —
ESP-NOW, Firebase_ESP_Client, WiFiManager, sensors, SSR, WeatherAPI, ESP32
pinout, dew point, and toolchain guides.
