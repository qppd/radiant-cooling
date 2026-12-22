#pragma once
#include <Arduino.h>
#include "FirebaseBuildOptions.h"
#include <FirebaseClient.h>
#include "StreamEventData.h"
#include "../FirebaseConfig.h"

// Global instance pointer for callback access
extern FirebaseManager* g_firebaseManager;

class FirebaseManager {
public:
    FirebaseManager();

    // Initialize Firebase app with authentication.
    // Runs on the cloud task - do NOT call from loop() (TLS handshakes
    // overflow the 8 KB loopTask stack).
    void begin();

    // Poll the app - MUST be called from the cloud task on every iteration
    void loop();

    // Check if app is authenticated and ready
    bool isReady();

    // Check if WiFi is connected
    bool isWiFiConnected();

    // Get database instance (already bound to app + URL)
    RealtimeDatabase& getDatabase();

    // Get dedicated async client for database operations
    AsyncClientClass& getClient();

    // Get dedicated async client for streaming (SSE)
    AsyncClientClass& getStreamClient();

    // Initialize SSE streams (config + control paths)
    void initializeStreams();

    // Register stream handlers (called before begin())
    void setConfigStreamHandler(StreamHandler handler);
    void setControlStreamHandler(StreamHandler handler);

    // Stream health watchdog
    void checkStreamHealth();

private:
    // SSL clients (WiFiClientSecure for ESP32)
    SSL_CLIENT ssl_client;
    SSL_CLIENT stream_ssl_client;

    // Dedicated async clients
    AsyncClientClass aClient(ssl_client);
    AsyncClientClass streamClient(stream_ssl_client);

    // Authentication
    UserAuth user_auth;

    // Firebase app
    FirebaseApp app;

    // Realtime Database
    RealtimeDatabase Database;

    // State
    bool _initialized = false;
    bool _streamsInitialized = false;

    // Stream health watchdog
    unsigned long _lastStreamCheckMs = 0;
    uint8_t _configFailChecks = 0;
    uint8_t _controlFailChecks = 0;

    // User stream handlers
    StreamHandler _configHandler;
    StreamHandler _controlHandler;

    // Internal methods
    void printNetworkDiagnostics();

    // Static callbacks for stream events
    static void configStreamCallback(AsyncResult& aResult);
    static void controlStreamCallback(AsyncResult& aResult);
};
