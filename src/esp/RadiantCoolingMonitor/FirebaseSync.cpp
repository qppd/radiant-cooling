#include "FirebaseSync.h"
#include "addons/TokenHelper.h"
#include "addons/RTDBHelper.h"

// Global instance pointer for callback access
FirebaseSync* globalFirebaseSync = nullptr;

// Minimum spacing between forced re-opens of a stream that stayed down.
static const unsigned long kStreamCheckMs = 10000;
// Consecutive failed checks before forcing a new beginMultiPathStream().
static const uint8_t kStreamFailThreshold = 2;

FirebaseSync::FirebaseSync() {
    configCallbackRegistered = false;
    controlCallbackRegistered = false;
    configHandler = nullptr;
    controlHandler = nullptr;
    lastStreamCheckMs = 0;
    configFailChecks = 0;
    controlFailChecks = 0;
    globalFirebaseSync = this;
}

void FirebaseSync::printNetworkDiagnostics() {
    Serial.println("\n=== Network Diagnostics ===");

    Serial.printf("WiFi Status: %s\n",
                  WiFi.status() == WL_CONNECTED ? "Connected" : "Disconnected");
    Serial.printf("IP Address: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("Gateway: %s\n", WiFi.gatewayIP().toString().c_str());
    Serial.printf("DNS Server: %s\n", WiFi.dnsIP().toString().c_str());
    Serial.printf("Signal Strength (RSSI): %d dBm\n", WiFi.RSSI());

    // NOTE: do not add a WiFi.hostByName() probe here. This runs on the 20 KB
    // cloud task, and extra lwIP/DNS calls from this context can trip
    // "assert failed: udp_new_ip_type (Required to lock TCPIP core
    // functionality!)". Firebase/WeatherAPI already resolve their own hosts.

    Serial.printf("Free Heap: %d bytes\n", ESP.getFreeHeap());
    Serial.println("=== End Diagnostics ===\n");
}

void FirebaseSync::begin() {
    // Only print the full (DNS-blocking) diagnostics once; begin() is retried
    // by the cloud task on every backoff step while the internet is down.
    static bool printedDiagnostics = false;
    if (!printedDiagnostics) {
        printedDiagnostics = true;
        printNetworkDiagnostics();
        Serial.printf("Firebase Client v%s\n\n", FIREBASE_CLIENT_VERSION);
    }

    // Assign Firebase credentials
    config.api_key = API_KEY;
    config.database_url = DATABASE_URL;

    // User authentication (email/password)
    auth.user.email = USER_EMAIL;
    auth.user.password = USER_PASSWORD;

    // Set network reconnection
    Firebase.reconnectNetwork(true);

    // Configure buffer sizes for ESP32
    fbdo.setBSSLBufferSize(2048, 1024);
    fbdo.setResponseSize(2048);

    // Set timeouts
    config.timeout.serverResponse = 10 * 1000;
    config.timeout.socketConnection = 10 * 1000;
    config.timeout.sslHandshake = 30 * 1000;
    config.timeout.rtdbKeepAlive = 45 * 1000;
    // Resume a dropped stream every 5 s, and report a persistent stream error
    // every 5 s. (1 s/3 s made the gateway re-open both TLS stream sockets
    // almost continuously whenever the link was marginal.)
    config.timeout.rtdbStreamReconnect = 5 * 1000;
    config.timeout.rtdbStreamError = 5 * 1000;

    // One attempt per call. The gateway's cloud task owns the retry/backoff
    // policy, so a long internal retry loop here would keep the TLS stack busy
    // continuously while the internet is down.
    Serial.println("Initializing Firebase...");
    Firebase.begin(&config, &auth);

    int initWait = 0;
    const int maxInitWait = 15;
    while (!Firebase.ready() && initWait < maxInitWait) {
        delay(1000);
        initWait++;
        Serial.print(".");
    }

    if (!Firebase.ready()) {
        Serial.println("\nFirebase not ready - cloud task will retry with backoff");
        return;
    }

    Serial.println("\nFirebase initialized successfully!");

    // Initialize streams for real-time monitoring
    initializeStreams();
}

void FirebaseSync::setConfigStreamHandler(StreamHandler handler) {
    configHandler = handler;
}

void FirebaseSync::setControlStreamHandler(StreamHandler handler) {
    controlHandler = handler;
}

void FirebaseSync::initializeStreams() {
    Serial.println("Initializing Firebase streams...");
    initializeConfigStream();
    initializeControlStream();
    // Take single ownership of the stream poll loop (see handleStreams()).
    Firebase.RTDB.runStream();
    Serial.println("Firebase streams initialization completed!");
}

void FirebaseSync::initializeConfigStream() {
    String path = RadiantFirebaseConfig::getConfigPath();

    if (!Firebase.RTDB.beginMultiPathStream(&configStream, path)) {
        Serial.printf("[fb] config stream open failed (HTTP %d, %s)\n",
                      configStream.httpCode(),
                      configStream.errorReason().length() > 0
                          ? configStream.errorReason().c_str() : "no reason reported");
    } else {
        Serial.println("[fb] config stream open on " + path);
    }

    // Register the callback exactly once for the whole run. Re-registering
    // spawns another stream task and leaks it (single global task handle).
    if (!configCallbackRegistered) {
        Firebase.RTDB.setMultiPathStreamCallback(&configStream,
            configStreamCallback, configStreamTimeoutCallback);
        configCallbackRegistered = true;
    }
}

void FirebaseSync::initializeControlStream() {
    String path = RadiantFirebaseConfig::getControlPath();

    if (!Firebase.RTDB.beginMultiPathStream(&controlStream, path)) {
        Serial.printf("[fb] control stream open failed (HTTP %d, %s)\n",
                      controlStream.httpCode(),
                      controlStream.errorReason().length() > 0
                          ? controlStream.errorReason().c_str() : "no reason reported");
    } else {
        Serial.println("[fb] control stream open on " + path);
    }

    if (!controlCallbackRegistered) {
        Firebase.RTDB.setMultiPathStreamCallback(&controlStream,
            controlStreamCallback, controlStreamTimeoutCallback);
        controlCallbackRegistered = true;
    }
}

void FirebaseSync::handleStreams() {
    // While offline/Firebase-not-ready, don't keep attempting subscriptions
    // every few seconds; cloudTask calls begin() again with backoff. This is
    // what kept the gateway spamming TLS attempts with no internet.
    if (!isReady()) return;

    // Streams are polled by exactly ONE task: this one.
    //
    // setMultiPathStreamCallback() starts a FreeRTOS stream task on ESP32, one
    // per call, and every one of them loops over ALL registered streams. The
    // sketch used to call readStream()/beginMultiPathStream() from this task at
    // the same time, so up to three tasks drove the same two TLS stream
    // sessions. beginMultiPathStream() calls closeSession(), so it could tear
    // the socket down under a reader: "Control stream init failed:" with an
    // empty reason, then an endless re-subscribe loop.
    //
    // runStream() stops the library's stream task(s) and services every
    // registered stream once, from the caller. It is the library's supported
    // manual mode and makes this task the only owner of the stream sessions.
    const unsigned long now = millis();
    if (now - lastStreamCheckMs >= kStreamCheckMs) {
        lastStreamCheckMs = now;

        // isStream() is the library's own "stream mode" flag, httpConnected()
        // is the live socket. A stream the library is already re-opening shows
        // up as down briefly, hence the two-strikes rule.
        if (configStream.isStream() && configStream.httpConnected()) {
            configFailChecks = 0;
        } else if (++configFailChecks >= kStreamFailThreshold) {
            configFailChecks = 0;
            Serial.printf("[fb] config stream down (HTTP %d, %s) - reopening\n",
                          configStream.httpCode(),
                          configStream.errorReason().length() > 0
                              ? configStream.errorReason().c_str() : "socket closed");
            initializeConfigStream();
        }

        if (controlStream.isStream() && controlStream.httpConnected()) {
            controlFailChecks = 0;
        } else if (++controlFailChecks >= kStreamFailThreshold) {
            controlFailChecks = 0;
            Serial.printf("[fb] control stream down (HTTP %d, %s) - reopening\n",
                          controlStream.httpCode(),
                          controlStream.errorReason().length() > 0
                              ? controlStream.errorReason().c_str() : "socket closed");
            initializeControlStream();
        }
    }

    Firebase.RTDB.runStream();
}

void FirebaseSync::loop() {
    handleStreams();
}

bool FirebaseSync::isReady() {
    return WiFi.status() == WL_CONNECTED && Firebase.ready();
}

bool FirebaseSync::setJson(const String& path, const String& json) {
    if (!isReady()) return false;

    FirebaseJson fbJson;
    fbJson.setJsonData(json);

    if (Firebase.RTDB.setJSON(&fbdo, path, &fbJson)) {
        return true;
    } else {
        Serial.printf("setJson failed at %s: %s\n", path.c_str(), fbdo.errorReason().c_str());
        return false;
    }
}

bool FirebaseSync::updateJson(const String& path, const String& json) {
    if (!isReady()) return false;

    FirebaseJson fbJson;
    fbJson.setJsonData(json);

    if (Firebase.RTDB.updateNode(&fbdo, path, &fbJson)) {
        return true;
    } else {
        Serial.printf("updateJson failed at %s: %s\n", path.c_str(), fbdo.errorReason().c_str());
        return false;
    }
}

bool FirebaseSync::removeNode(const String& path) {
    if (!isReady()) return false;

    if (Firebase.RTDB.deleteNode(&fbdo, path)) {
        return true;
    } else {
        Serial.printf("removeNode failed at %s: %s\n", path.c_str(), fbdo.errorReason().c_str());
        return false;
    }
}

bool FirebaseSync::readString(const String& path, String& out) {
    if (!isReady()) return false;

    if (!Firebase.RTDB.getString(&fbdo, path)) {
        Serial.printf("readString failed at %s: %s\n", path.c_str(), fbdo.errorReason().c_str());
        return false;
    }

    out = fbdo.stringData();
    out.trim();
    return out.length() > 0;
}

// ── Config Stream Callbacks ──

void FirebaseSync::configStreamCallback(MultiPathStream stream) {
    if (globalFirebaseSync == nullptr) return;

    Serial.println("[config] Stream Update Received!");
    Serial.println("Path: " + stream.dataPath);

    // Dispatch to user handler registered from .ino
    if (globalFirebaseSync->configHandler) {
        globalFirebaseSync->configHandler(stream);
    }
}

void FirebaseSync::configStreamTimeoutCallback(bool timeout) {
    if (timeout) {
        Serial.println("[fb] config stream timed out - library will resume it");
    }
}

// ── Control Stream Callbacks ──

void FirebaseSync::controlStreamCallback(MultiPathStream stream) {
    if (globalFirebaseSync == nullptr) return;

    Serial.println("[control] Stream Update Received!");
    Serial.println("Path: " + stream.dataPath);

    // Dispatch to user handler registered from .ino
    if (globalFirebaseSync->controlHandler) {
        globalFirebaseSync->controlHandler(stream);
    }
}

void FirebaseSync::controlStreamTimeoutCallback(bool timeout) {
    if (timeout) {
        Serial.println("[fb] control stream timed out - library will resume it");
    }
}
