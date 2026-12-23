#include "FirebaseManager.h"

// Global instance pointer for callback access
static FirebaseManager* _gFirebaseManager = nullptr;

FirebaseManager* getFirebaseManager() {
    return _gFirebaseManager;
}

// Minimum spacing between stream health checks.
static const unsigned long kStreamCheckMs = 10000;
// Warn when no stream event (including keep-alive) arrives for this long.
static const unsigned long kStreamStaleMs = 45000;

// Auth debug callback
static void auth_debug_print(AsyncResult& aResult) {
    if (aResult.isEvent()) {
        Serial.printf("[auth] Event: %s, code: %d\n",
                      aResult.eventLog().message().c_str(),
                      aResult.eventLog().code());
    }
    if (aResult.isDebug()) {
        Serial.printf("[auth] %s\n", aResult.debug().c_str());
    }
    if (aResult.isError()) {
        Serial.printf("[auth] Error: %s, code: %d\n",
                      aResult.error().message().c_str(),
                      aResult.error().code());
    }
}

// ── Config stream callback (SSE) ─────────────────────────────────────
void FirebaseManager::configStreamCallback(AsyncResult& aResult) {
    if (!_gFirebaseManager || !_gFirebaseManager->_configHandler) return;

    if (!aResult.isResult()) return;

    if (aResult.available()) {
        auto& stream = aResult.to<RealtimeDatabaseResult>();

        // Ignore keep-alive events
        if (stream.event() == "keep-alive") return;

        StreamEventData sdata;
        sdata.dataPath = stream.dataPath();
        sdata.value    = stream.data();
        sdata.event    = stream.event();

        Serial.printf("[config] stream: %s -> %s\n",
                      sdata.dataPath.c_str(), sdata.value.c_str());

        // Handle stream end events (cancel, auth_revoked)
        if (sdata.isStreamEnd()) {
            Serial.printf("[config] stream ended: %s - library will reconnect\n",
                         sdata.event.c_str());
            return;
        }

        _gFirebaseManager->_configHandler(sdata);
    }

    if (aResult.isError()) {
        Serial.printf("[config] stream error: %s\n",
                      aResult.error().message().c_str());
    }
}

// ── Control stream callback (SSE) ───────────────────────────────────
void FirebaseManager::controlStreamCallback(AsyncResult& aResult) {
    if (!_gFirebaseManager || !_gFirebaseManager->_controlHandler) return;

    if (!aResult.isResult()) return;

    _gFirebaseManager->_controlLastEventMs = millis();

    if (aResult.available()) {
        auto& stream = aResult.to<RealtimeDatabaseResult>();

        if (stream.event() == "keep-alive") return;

        StreamEventData sdata;
        sdata.dataPath = stream.dataPath();
        sdata.value    = stream.data();
        sdata.event    = stream.event();

        Serial.printf("[control] stream: %s -> %s\n",
                      sdata.dataPath.c_str(), sdata.value.c_str());

        if (sdata.isStreamEnd()) {
            Serial.printf("[control] stream ended: %s - library will reconnect\n",
                         sdata.event.c_str());
            return;
        }

        _gFirebaseManager->_controlHandler(sdata);
    }

    if (aResult.isError()) {
        Serial.printf("[control] stream error: %s\n",
                      aResult.error().message().c_str());
    }
}

// ── Constructor ──────────────────────────────────────────────────────
FirebaseManager::FirebaseManager()
    : aClient(ssl_client)
    , streamClient(stream_ssl_client)
    , controlStreamClient(control_stream_ssl_client)
    , user_auth(RadiantFirebaseConfig::getApiKey(),
                RadiantFirebaseConfig::getAuthEmail(),
                RadiantFirebaseConfig::getAuthPassword(),
                3000 /* token expiry in seconds (<3600) */)
    , _configHandler(nullptr)
    , _controlHandler(nullptr)
{
    _gFirebaseManager = this;
}

// ── begin() ─────────────────────────────────────────────────────────
void FirebaseManager::begin() {
    if (_initialized) return;

    static bool printedDiagnostics = false;
    if (!printedDiagnostics) {
        printedDiagnostics = true;
        printNetworkDiagnostics();
        Serial.printf("[firebase] FirebaseClient v%s\n", FIREBASE_CLIENT_VERSION);
    }

    // Configure SSL clients for insecure TLS (self-signed certs OK)
    ssl_client.setInsecure();
    stream_ssl_client.setInsecure();
    control_stream_ssl_client.setInsecure();

    // Initialize the app with user auth (async, non-blocking)
    Serial.println("[firebase] Initializing app...");
    initializeApp(aClient, app, getAuth(user_auth), auth_debug_print, "authTask");

    // Bind RealtimeDatabase to the app
    app.getApp(Database);
    Database.url(RadiantFirebaseConfig::getDatabaseUrl());

    // Set SSE event filters - allow all stream events
    streamClient.setSSEFilters("get,put,patch,keep-alive,cancel,auth_revoked");
    controlStreamClient.setSSEFilters("get,put,patch,keep-alive,cancel,auth_revoked");

    _initialized = true;
}

// ── loop() ─────────────────────────────────────────────────────────
void FirebaseManager::loop() {
    if (!_initialized) return;
    app.loop();
}

// ── isReady() ──────────────────────────────────────────────────────
bool FirebaseManager::isReady() {
    return WiFi.status() == WL_CONNECTED && app.ready();
}

bool FirebaseManager::isWiFiConnected() {
    return WiFi.status() == WL_CONNECTED;
}

// ── Accessors ─────────────────────────────────────────────────────────
RealtimeDatabase& FirebaseManager::getDatabase()     { return Database; }
AsyncClientClass& FirebaseManager::getClient()       { return aClient; }
AsyncClientClass& FirebaseManager::getStreamClient()  { return streamClient; }
AsyncClientClass& FirebaseManager::getControlStreamClient() { return controlStreamClient; }

// ── initializeStreams() ────────────────────────────────────────────
void FirebaseManager::initializeStreams() {
    if (_streamsInitialized) return;

    Serial.println("[firebase] Initializing SSE stream...");

    // Keep ONLY ONE SSE stream open (control). Each SSE stream holds a TLS
    // session (~40 KB heap), and every request opens another one. A second
    // stream plus a request exhausted the heap and aborted the board
    // (std::bad_alloc in SlotManager::addSlot). Config is polled over REST
    // by the cloud task instead (see serviceConfig in the .ino).
    Database.get(controlStreamClient,
                 RadiantFirebaseConfig::getControlPath(),
                 controlStreamCallback,
                 true /* SSE mode */,
                 "controlStreamTask");

    _controlLastEventMs = millis();
    _streamsInitialized = true;
    Serial.println("[firebase] SSE stream initialized (control)");
}

// ── Stream handler registration ────────────────────────────────────
void FirebaseManager::setConfigStreamHandler(StreamHandler handler) {
    _configHandler = handler;
}

void FirebaseManager::setControlStreamHandler(StreamHandler handler) {
    _controlHandler = handler;
}

// ── checkStreamHealth() ────────────────────────────────────────────
void FirebaseManager::checkStreamHealth() {
    if (!_streamsInitialized || !isReady()) return;

    const unsigned long now = millis();
    if (now - _lastStreamCheckMs < kStreamCheckMs) return;
    _lastStreamCheckMs = now;

    // The library handles reconnection internally. Warn only when no event
    // (not even keep-alive) arrived for a while.
    if (_controlLastEventMs != 0 && now - _controlLastEventMs > kStreamStaleMs) {
        _controlLastEventMs = now;  // do not repeat every check
        Serial.println("[firebase] control stream inactive - library will reconnect");
    }
}

// ── Diagnostics ────────────────────────────────────────────────────
void FirebaseManager::printNetworkDiagnostics() {
    Serial.println("\n=== Network Diagnostics ===");
    Serial.printf("WiFi Status: %s\n",
                  WiFi.status() == WL_CONNECTED ? "Connected" : "Disconnected");
    Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("RSSI: %d dBm\n", WiFi.RSSI());
    Serial.printf("Free Heap: %d bytes\n", ESP.getFreeHeap());
    Serial.println("=== End Diagnostics ===\n");
}
