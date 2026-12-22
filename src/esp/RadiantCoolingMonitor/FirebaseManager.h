#pragma once
#include <Arduino.h>

// Use concrete types for ESP32 - avoids macro expansion timing issues
#ifdef ESP32
#include <WiFi.h>
#include <WiFiClientSecure.h>
#elif defined(ESP8266)
#include <ESP8266WiFi.h>
#else
#error "Unsupported platform"
#endif

// Forward declaration to ensure the type is visible when class members are parsed
using SSLClientType = WiFiClientSecure;

#include "FirebaseBuildOptions.h"
#include <FirebaseClient.h>
#include "StreamEventData.h"
#include "FirebaseConfig.h"

class FirebaseManager;

FirebaseManager* getFirebaseManager();

#ifdef ESP32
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

    // Get dedicated async client for the control SSE stream.
    // The library allows only ONE SSE stream per async client, so the control
    // stream needs its own client (separate from the config stream).
    AsyncClientClass& getControlStreamClient();

    // Initialize SSE streams (config + control paths)
    void initializeStreams();

    // Register stream handlers (called before begin())
    void setConfigStreamHandler(StreamHandler handler);
    void setControlStreamHandler(StreamHandler handler);

    // Stream health watchdog
    void checkStreamHealth();

private:
    // SSL clients (WiFiClientSecure for ESP32)
    SSLClientType ssl_client;
    SSLClientType stream_ssl_client;
    SSLClientType control_stream_ssl_client;

    // Dedicated async clients (bound to SSL clients in constructor init list)
    AsyncClientClass aClient;
    AsyncClientClass streamClient;
    // Separate client for the control SSE stream - the library's SlotManager
    // allows only ONE SSE stream per client, so both streams on streamClient
    // would silently cancel the second (control) open.
    AsyncClientClass controlStreamClient;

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
#elif defined(ESP8266)
class FirebaseManager {
public:
    FirebaseManager();

    void begin();
    void loop();
    bool isReady();
    bool isWiFiConnected();
    RealtimeDatabase& getDatabase();
    AsyncClientClass& getClient();
    AsyncClientClass& getStreamClient();
    void initializeStreams();
    void setConfigStreamHandler(StreamHandler handler);
    void setControlStreamHandler(StreamHandler handler);
    void checkStreamHealth();

private:
    SSLClientType ssl_client;
    SSLClientType stream_ssl_client;
    AsyncClientClass aClient(ssl_client);
    AsyncClientClass streamClient(stream_ssl_client);
    UserAuth user_auth;
    FirebaseApp app;
    RealtimeDatabase Database;
    bool _initialized = false;
    bool _streamsInitialized = false;
    unsigned long _lastStreamCheckMs = 0;
    uint8_t _configFailChecks = 0;
    uint8_t _controlFailChecks = 0;
    StreamHandler _configHandler;
    StreamHandler _controlHandler;
    void printNetworkDiagnostics();
    static void configStreamCallback(AsyncResult& aResult);
    static void controlStreamCallback(AsyncResult& aResult);
};
#else
#error "Unsupported platform"
#endif
