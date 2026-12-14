# Radiant Cooling — Companion App (Flutter, Android)

Android companion app for the Radiant Cooling System. It links to an
installation via the gateway's `SYSTEM_ID`, streams live telemetry from
Firebase Realtime Database, and pushes manual/auto control commands back to
the ESP32 gateway.

## Features

- **Onboarding** — first-launch pager explaining the system (skippable; flag
  kept in `shared_preferences`).
- **Auth** — email/password login & sign-up (Firebase Auth).
- **Device linking** — enter the gateway `SYSTEM_ID`, validated against the
  `radiant/devices` registry; live systems are auto-discovered.
- **Dashboard** — live monitor / chiller / dehumidifier telemetry, outdoor
  weather, a computed Magnus dew point + condensation floor, and independent
  PUMP / CHILLER / DEHUMIDIFIER manual toggles.
- **Trends** — `fl_chart` line charts (pipe / tank / room / outdoor) over a
  locally stored 7-day rolling log (1h / 6h / 24h / 7d windows).
- **Alerts** — a local alert history (gateway offline, sensor failure,
  condensation risk, weather stale) with a severity filter and an unread
  badge.
- **Settings** — edit control parameters and the dehumidifier target, manage
  the WeatherAPI key, link/change system, notification preferences, About,
  and sign out.

Local data (link id, WeatherAPI key, notification prefs, onboarding flag,
telemetry + alert logs) is kept on the device with `shared_preferences` and
`path_provider`; only the config/control/telemetry/heartbeat state is shared
through Firebase.

## Setup

```bash
flutter pub get
```

Before first run, configure Firebase:

1. Use the same Firebase project as the gateway. Add the Android app
   (package `com.radiantcooling.radiant_cooling`), download
   `google-services.json` into `android/app/`, and wire the
   `google-services` Gradle plugin — see
   [`../../references/flutter-android-firebase.md`](../../references/flutter-android-firebase.md).
   Enable **Email/Password** in *Auth → Sign-in method*.
2. Copy `lib/config/app_config.example.dart` → `lib/config/app_config.dart`
   and fill in the Firebase + **WeatherAPI.com** keys (git-ignored). The app
   delivers the WeatherAPI key to the gateway via `radiant/config/weather_key`;
   the gateway fetches the weather itself.
3. On first launch, **link** the app to your system by entering the
   `SYSTEM_ID` from the gateway's `Config.h`.

## Build

```bash
flutter analyze
flutter test
flutter build apk --release
```

The release APK is published to `../../installer/radiant-cooling.apk`.
