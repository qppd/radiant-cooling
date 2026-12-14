# Radiant Cooling System

<p align="center">
  <img src="references/images/radiant-cooling-logo.png" width="160" alt="Radiant Cooling logo" />
</p>

[![GitHub repo](https://img.shields.io/badge/repo-qppd%2Fradiant--cooling-181717?logo=github&style=flat)](https://github.com/qppd/radiant-cooling)
[![ESP32](https://img.shields.io/badge/ESP32-WROOM--32-8B9DC3?style=flat)](#hardware)
[![Arduino IDE](https://img.shields.io/badge/Arduino%20IDE-2.x-00979D?logo=arduino&style=flat)](#firmware)
[![Flutter](https://img.shields.io/badge/Flutter-Android-02569B?logo=flutter&style=flat)](#companion-app)
[![Firebase](https://img.shields.io/badge/Firebase-Realtime%20Database-FFCA28?logo=firebase&style=flat)](#firebase-setup)
[![ESP-NOW](https://img.shields.io/badge/ESP--NOW-mesh-00A9E0?style=flat)](#system-architecture)

> Intelligent radiant cooling for the home — three ESP32 boards that talk to
> each other over **ESP-NOW**, sync to **Firebase Realtime Database**, and are
> monitored from an **Android (Flutter)** app.

---

## Table of Contents

- [About](#about)
- [Features](#features)
- [System Architecture](#system-architecture)
- [Hardware](#hardware)
- [3D Models](#3d-models)
- [Repository Structure](#repository-structure)
- [Getting Started](#getting-started)
  - [Firmware](#firmware)
  - [Companion App](#companion-app)
- [Firebase Setup](#firebase-setup)
- [Documentation](#documentation)
- [Tech Stack](#tech-stack)
- [Roadmap](#roadmap)
- [License](#license)
- [Author](#author)

---

## About

A complete control and monitoring system for a **radiant cooling**
installation. Three ESP32 boards form a wireless mesh:

- **RadiantCoolingMonitor** (gateway) reads **4× DS18B20** ceiling
  pipe temperatures (one 1-Wire bus each), collects data from the other
  boards, fetches outdoor
  weather (API key managed by the app), and pushes everything to Firebase —
  while also computing the chiller pump control (weather-driven +
  condensation protection).
- **WaterChillerController** switches the **compressor + condenser fan +
  chiller pump on SSR1** and the **outgoing pump on SSR2**, on command from
  the gateway, and reports the tank water temperature (outgoing + ingoing
  DS18B20).
- **DehumidifierController** holds indoor humidity at **55% RH** with its
  DHT22, or drives its SSR directly when the app puts it in manual mode.

No MQTT broker, no cloud middleware — the boards use **ESP-NOW** directly,
and the gateway is the only device with Wi-Fi.

Cloud connectivity is optional. If the router, internet, Firebase or
WeatherAPI is unavailable, the gateway keeps controlling the plant **locally
from its sensors** and automatically returns to the weather+cloud path when
the link comes back.

### Offline Operation Details

| Scenario | Behavior |
|----------|----------|
| **No Wi-Fi / no router** | ESP-NOW mesh stays alive (radio pinned to fixed channel). Gateway runs sensor-only control using indoor DHT22 dew point + ceiling pipe temps. No Firebase or WeatherAPI traffic attempted. |
| **Wi-Fi connected, no internet** | Same as above — gateway detects no internet, drops weather feed, switches to indoor dew point for condensation floor. ESP-NOW and local control continue uninterrupted. |
| **Firebase offline** | Cloud writes suspended with exponential backoff (60 s → 5 min). Local NVS caches last config, mode and manual output states so an offline reboot keeps tuned values and the current manual session. ESP-NOW commands still reach chiller/dehumidifier. |
| **Reconnect** | Automatic: weather fetched immediately, Firebase streams resume, control returns to weather+sensors mode seamlessly. |

The system has **no dependency on cloud connectivity** for core cooling/dehumidification functions. The app, Firebase, and WeatherAPI are observation + configuration channels only.

## Features

- **ESP-NOW mesh** — peer-to-peer, no router or broker required between boards
|- **Two-way Firebase** — realtime *streaming* of config + control changes from the app,
  plus telemetry/state writes (Mobizt `Firebase_ESP_Client`, multi-path stream callbacks)
- **Weather-aware pump control** — combines WeatherAPI.com dew point,
  indoor humidity, water/pipe temperatures and indoor air (DHT22);
  anti-condensation protection on the coldest pipe
- **Offline-first control** — with no Wi-Fi, or Wi-Fi without internet, the
  gateway runs **sensor-only**: weather demand is replaced by indoor demand,
  the floor uses the indoor dew point, pump commands are held/retried, and
  Firebase + WeatherAPI work is suspended until the link returns
- **Manual output control** - the app can switch SSR1 (compressor +
  condenser fan + chiller pump), SSR2 (outgoing pump) and the dehumidifier
  SSR independently in manual mode; auto mode still switches both chiller
  outputs together. Manual is authoritative: the mode and output states are
  persisted, peers never revert to auto on their own, and a reboot keeps the
  app's session instead of silently restarting the automatic loops
- **Dehumidifier** — holds indoor RH at 55% with hysteresis
- **WiFiManager provisioning** — captive portal only when no credentials are
  saved (or the reset button is held 3 s); offline reconnects run in the
  background and never restart the board
- **Flutter Android app** — onboarding, login/signup, device linking, live
  dashboard, trends charts, alerts, and settings
- **Modular firmware** — every component and library encapsulated in its own
  class (sensor, SSR, ESP-NOW, JSON, Firebase, Weather, Climate)

## System Architecture

```
┌────────────────┐   ESP-NOW   ┌──────────────────────────┐
│WaterChiller    │◄───────────►│RadiantCoolingMonitor     │
│Controller      │             │(gateway: WiFiManager +   │
└────────────────┘             │ Firebase stream +        │
┌────────────────┐   ESP-NOW   │ WeatherAPI + ESP-NOW)    │
│Dehumidifier    │◄───────────►│                          │
│Controller      │             └────────────┬─────────────┘
└────────────────┘                          │ HTTPS
                                            ▼
                             ┌────────────────────────────┐
                             │ Firebase Realtime Database  │
                             └────────────┬───────────────┘
                                          │ Firebase SDK
                                          ▼
                             ┌────────────────────────────┐
                             │ RadiantCooling App          │
                             │ (Flutter, Android)          │
                             └────────────────────────────┘
```

Full diagrams: [`docs/diagrams/`](docs/diagrams/) · [`docs/schematic/pin-map.md`](docs/schematic/pin-map.md)

## Hardware

| Board                       | Sensors                           | Actuators (SSR)           | Role     |
| --------------------------- | --------------------------------- | ------------------------- | -------- |
| `RadiantCoolingMonitor`     | 4× DS18B20 ceiling (GPIO 23/21/18/5, one bus each) | —                         | Gateway  |
| `WaterChillerController`    | 2× DS18B20 tank (GPIO 5 out / 18 in) | 2× SSR → compressor + fan + chiller pump (23), outgoing pump (19) | Peer     |
| `DehumidifierController`    | 1× DHT22 (GPIO 25)                | 1× SSR → dehumidifier (23)| Peer     |

All pins are boot/Wi-Fi-safe for the 38-pin ESP32 variant — see the
[pin map](docs/schematic/pin-map.md).

Each board is powered by its **own** AC-DC supply (**220 V AC → 5 V DC,
3 A**, feeding the `5V`/`VIN` pin) — no shared rail between boards, see
[`references/power-supply.md`](references/power-supply.md).

## 3D Models

Enclosures and mounts designed for the system (STL/GCODE sources kept local;
renders below).

### RadiantCooling Monitor — Board Case & Cover

| | | |
| :-: | :-: | :-: |
| ![Case & Cover](models/RadiantCooling_Monitor_Board_Case_And_Cover.png) | ![Case & Cover 2](models/RadiantCooling_Monitor_Board_Case_And_Cover_2.png) | ![Case & Cover 3](models/RadiantCooling_Monitor_Board_Case_And_Cover_3.png) |
| ![Case & Cover 4](models/RadiantCooling_Monitor_Board_Case_And_Cover_4.png) | ![Case & Cover 5](models/RadiantCooling_Monitor_Board_Case_And_Cover_5.png) | |

### Dehumidifier Controller Case

| | |
| :-: | :-: |
| ![Dehumidifier controller](models/dehumidifier_controller.png) | ![Dehumidifier front](models/dehumidifier_controller_front.png) |
| ![Dehumidifier left slide](models/dehumidifier_controller_left_slide.png) | |

### Water Chiller

| |
| :-: |
| ![Water chiller](models/RadiantCooling_WaterChiller.png) |

## Repository Structure

```
radiant-cooling/
├── docs/
│   ├── api.md                 # ESP-NOW + Firebase protocol
│   ├── tech-stacks.md         # technology choices
│   ├── diagrams/              # architecture, block & flow diagrams
│   └── schematic/             # pin map & electrical references
├── references/                # reference material (datasheets, notes)
├── models/                    # 3D enclosures (STL/GCODE sources + PNG renders)
├── installer/                 # release Android APK (radiant-cooling.apk)
└── src/
    ├── app/
    │   └── RadiantCooling/    # Flutter companion app (Android)
    └── esp/
        ├── RadiantCoolingMonitor/     # gateway firmware
        ├── WaterChillerController/    # pump controller firmware
        ├── DehumidifierController/    # dehumidifier firmware
        └── README.md                  # firmware module documentation
```

## Getting Started

### Prerequisites

- [Arduino IDE 2.x](https://www.arduino.cc/en/software) with the
  **esp32 by Espressif** board package
- Arduino libraries: `DallasTemperature`, `OneWire`, `DHT sensor library`,
  `ArduinoJson`, `Firebase_ESP_Client` (Mobizt, classic global `Firebase` API),
  `WiFiManager` (tzapu)
- [Flutter SDK](https://flutter.dev) (for the app)
- A [Firebase](https://firebase.google.com) project with Realtime Database
- A free [WeatherAPI.com](https://www.weatherapi.com) API key (managed from
  the Flutter app and delivered to the gateway at runtime — never compiled
  into the firmware)

### Firmware

1. Open each sketch folder in `src/esp/` with Arduino IDE, select the correct
   ESP32 board + COM port, and upload.
2. Fill in the config headers: on the gateway copy
   `FirebaseConfig.cpp.example` → `FirebaseConfig.cpp` (git-ignored), and
   set the peer/gateway MAC addresses, the `SYSTEM_ID`, and the
   `WEATHER_LOCATION` in `Config.h` for each board. The WeatherAPI key is
   managed from the Flutter app.
3. On first boot the gateway opens a **WiFiManager portal** (AP
   `RadiantCooling-AP`) — connect to it from your phone and enter your
   network credentials.
4. Fix the router to a fixed Wi-Fi channel (1, 6, or 11) so ESP-NOW works.

Details: [`src/esp/README.md`](src/esp/README.md)

### Companion App

```bash
cd src/app/RadiantCooling
flutter pub get
flutter run
```

Setup before first run:

1. Use the same Firebase project as the gateway; add the Android app
   (package `com.radiantcooling.radiant_cooling`), download
   `google-services.json` into `android/app/`, and wire the
   `google-services` Gradle plugin — see
   [`references/flutter-android-firebase.md`](references/flutter-android-firebase.md).
   Enable **Email/Password** in *Auth → Sign-in method* (the app's login
   and signup screens use it).
2. Copy `lib/config/app_config.example.dart` → `lib/config/app_config.dart`
   and fill in the **WeatherAPI.com key** (git-ignored). The app delivers
   the key to the gateway via `radiant/config/weather_key`; the **gateway
   fetches the weather itself**.
3. On first launch, **link** the app to your system by entering the
   `SYSTEM_ID` from the gateway's `Config.h` (the gateway publishes it in
   `radiant/devices/<SYSTEM_ID>`).

The app provides:

- **Onboarding** — a first-launch pager (sensors, weather-aware cooling,
  linking); the completed flag is kept in `shared_preferences`
- **Login / Sign up** (email/password via Firebase Auth)
- **Device linking on first login** — new accounts (and any signed-in user
  with no linked system) are routed to a dedicated linking page where the
  `SYSTEM_ID` from the gateway is entered and validated against the device
  registry before the dashboard is shown
- **Dashboard** — live telemetry streamed from Firebase: gateway online
  status, outdoor weather (fetched by the ESP32), all pipe sensors
  (supply/return/ΔT/coldest pipe/tank + every DS18B20), pump + dehumidifier
  state, a live dew-point computation (Magnus formula from the streamed
  outdoor/indoor temp + humidity), and the gateway's condensation-safety
  values
- **Trends** — `fl_chart` line charts over a locally stored 7-day rolling
  log (pipe / tank / room / outdoor series, 1h/6h/24h/7d windows)
- **Alerts** — a local alert history (gateway offline, sensor failure,
  condensation risk, weather stale) with a severity filter and an unread badge
- **Settings** — edit control parameters (comfort setpoint, dew-point
  margin, weather-cool threshold) and the dehumidifier target, link/change
  the system, manage the WeatherAPI key, notification preferences, About,
  and sign out

## Firebase Setup

1. Create a Firebase project and enable **Realtime Database**.
2. Enable **Email/Password** authentication in *Auth → Sign-in method*.
   Create a dedicated **gateway** account (e.g.
   `gateway@radiant-cooling.local`) and register a personal account for
   the app (the app has login and signup screens).
3. Copy `FirebaseConfig.cpp.example` → `FirebaseConfig.cpp` in the gateway
   folder and paste the database URL, **Web API key**, and (if using
   email/password auth) credentials — the file is git-ignored so secrets
   stay local.
4. Apply the security rules in
   [`docs/firebase-security-rules.json`](docs/firebase-security-rules.json)
   (paste into *Realtime Database → Rules* or deploy with
   `firebase deploy --only database`). The gateway must use a dedicated
   **email/password** account (replace the placeholder email in the rules) —
   see [`docs/api.md`](docs/api.md#8-firebase-security-rules--auth).

## Documentation

| Document                                              | Contents                                   |
| ----------------------------------------------------- | ------------------------------------------ |
| [`docs/api.md`](docs/api.md)                          | ESP-NOW protocol + Firebase data schema    |
| [`docs/tech-stacks.md`](docs/tech-stacks.md)          | Technology decisions                       |
| [`docs/diagrams/system-architecture.md`](docs/diagrams/system-architecture.md) | System layers            |
| [`docs/diagrams/block-diagram.md`](docs/diagrams/block-diagram.md)             | Hardware blocks         |
| [`docs/diagrams/flow-chart.md`](docs/diagrams/flow-chart.md)                   | Control logic           |
| [`docs/schematic/pin-map.md`](docs/schematic/pin-map.md)                       | Safe pin assignments    |
| [`src/esp/README.md`](src/esp/README.md)              | Firmware module layout   |
| [`references/`](references/)                          | Per-topic references (ESP-NOW, Firebase, sensors, pins…) |

## Tech Stack

| Layer           | Technology                                        |
| --------------- | ------------------------------------------------- |
| Firmware        | ESP32 (WROOM-32), C/C++, Arduino IDE              |
| Mesh            | ESP-NOW (built into the ESP32 core)               |
| Cloud           | Firebase Realtime Database + Firebase_ESP_Client        |
| Weather         | WeatherAPI.com (key in the Flutter app)           |
| WiFi provisioning | WiFiManager (captive portal)                    |
| App             | Flutter (Android)                                 |

## Roadmap

- [x] ESP-NOW handlers + telemetry (receive queue, cmd/config processing, heartbeat) on all three boards
- [x] Wire the `onConfigStream` handler (control params + peer forwarding)
- [x] Flutter app: onboarding, login/signup, device linking, dashboard, manual controls
- [x] Trends screen (local 7-day log + `fl_chart`), Alerts screen (local alert history), notification prefs
- [x] Firebase security rules file in `docs/` (`firebase-security-rules.json`)
- [x] `LICENSE` file

## License

This project is provided under the **MIT License** — see the [`LICENSE`](LICENSE) file for details.

## Author

<p align="left">
  <img src="https://avatars.githubusercontent.com/u/140778693?v=4" width="90" height="90" alt="avatar" align="left" style="border-radius:50%" />
  <b>Sajed Lopez Mendoza</b><br/>
  <i>Building intelligent solutions</i><br/>
  136 Sitio Crossing, Ilaya Panaon, Unisan, Quezon 4305<br/>
  <a href="https://github.com/qppd">GitHub: @qppd</a> ·
  <a href="https://www.linkedin.com/in/sajed-mendoza">LinkedIn</a>
</p>

<br/>

Project by [**qppd**](https://github.com/qppd) · Built with ESP32, Flutter & Firebase
