# Firebase Realtime Database + Firebase_ESP_Client (Mobizt, classic)

> The cloud store shared by the gateway and the Flutter app, and the classic
> C++ client library used on the ESP32 gateway.

## Firebase Realtime Database

- NoSQL JSON tree, synced in real time over a single HTTPS connection.
- Every node is a URL path: `https://<project>.firebaseio.com/radiant/...`.
- **Streaming:** clients can listen to a path and receive events whenever any
  value under it changes (this replaces polling).
- **Security rules** decide who can read/write each path — see
  `docs/api.md §8`. Ready-to-use rules for the `radiant/` tree:
  `docs/firebase-security-rules.json` (gateway = email/password account,
  identified by `auth.token.email`; app = any authenticated user).

## Firebase_ESP_Client library (Mobizt, classic v4.x)

- The gateway uses the **classic** `Firebase_ESP_Client` library (Mobizt v4,
  global `Firebase` object + `Firebase.RTDB` API), *not* the newer
  `Firebase_Arduino_Client` v2 (`AsyncClient`/`RealtimeDatabase` API). It is
  installed in the local toolchain under `.arduino/user/libraries/`.
- **Synchronous, blocking** calls (the classic API has no async queue) —
  every `Firebase.RTDB.*` call and TLS handshake runs on the gateway's
  dedicated 20 KB `cloudTask`, never on the 8 KB `loopTask`.
- Auth in this project: **email/password** with a dedicated gateway account
  (so the security-rules writer role matches `auth.token.email`).

### Core pattern (as used by `FirebaseSync`)

```cpp
#include <Firebase_ESP_Client.h>      // classic global API

// config from firebase_credentials.h
config.api_key          = API_KEY;
config.database_url    = DATABASE_URL;
auth.user.email        = USER_EMAIL;
auth.user.password     = USER_PASSWORD;

Firebase.reconnectNetwork(true);
Firebase.begin(&config, &auth);
while (!Firebase.ready()) { /* retry with backoff on the cloud task */ }

// realtime multi-path streams (config + control, re-armed on reconnect)
Firebase.RTDB.beginMultiPathStream(&configStream, "/radiant/config");
Firebase.RTDB.setMultiPathStreamCallback(&configStream, onConfig, onTimeout);

// one-shot writes (latest-per-path batching happens on the caller)
Firebase.RTDB.setJSON(&fbdo, path, &json);     // PUT (replace)
Firebase.RTDB.updateNode(&fbdo, path, &json);  // PATCH (merge)
Firebase.RTDB.deleteNode(&fbdo, path);
Firebase.RTDB.getString(&fbdo, path);         // REST re-read (weather key)
```

Multi-path stream callback: inspect `stream.dataPath` and `stream.value`,
use `stream.get("/sub/path")` to read the changed leaf, and re-`begin` the
stream a few seconds after a timeout so a dropped stream re-arms instead of
staying dead.

## How it is used here

- `FirebaseSync` module (gateway only): `setJson()` / `updateJson()` write
  `radiant/telemetry/*` and `radiant/state/*`; `beginMultiPathStream()`
  listens to `radiant/config` (control params + DH setpoints + weather key)
  and `radiant/devices/<SYSTEM_ID>/control` (manual mode + output commands) in
  real time. Both streams auto-restart on reconnect.
- The gateway must sign in with **email/password** (not anonymous) for the
  `firebase-security-rules.json` writer role to match (`auth.token.email`).
- `docs/api.md` defines the full data schema.

## Links

- Firebase RTDB docs: <https://firebase.google.com/docs/database>
- Mobizt Firebase_ESP_Client (classic, used here):
  <https://github.com/mobizt/Arduino-Firebase-Client>
- Mobizt FirebaseClient v2 (modern `AsyncClient` API, *not* used here):
  <https://github.com/mobizt/FirebaseClient>
- RNT — ESP32 + Firebase RTDB: <https://randomnerdtutorials.com/esp32-firebase-realtime-database/>
