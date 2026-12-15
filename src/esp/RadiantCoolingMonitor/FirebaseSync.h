#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include "firebase_credentials.h"
#include "FirebaseConfig.h"

// Forward declaration
class FirebaseSync;

// Global instance pointer for callback access
extern FirebaseSync* globalFirebaseSync;

// User-provided stream handler signature
typedef void (*StreamHandler)(MultiPathStream stream);

class FirebaseSync {
public:
    FirebaseSync();

    void begin();
    void loop();
    bool isReady();

    // Data operations
    bool setJson(const String& path, const String& json);
    bool updateJson(const String& path, const String& json);
    bool removeNode(const String& path);

    // One-shot read of a scalar node (used to pull the WeatherAPI key without
    // depending on the config stream being up).
    bool readString(const String& path, String& out);

    // Register stream handlers (called from .ino)
    void setConfigStreamHandler(StreamHandler handler);
    void setControlStreamHandler(StreamHandler handler);

    // Public Firebase objects for callbacks
    FirebaseData fbdo;
    FirebaseData configStream;
    FirebaseData controlStream;

private:
    FirebaseAuth auth;
    FirebaseConfig config;

    // setMultiPathStreamCallback() may only be called ONCE per FirebaseData.
    // On ESP32 it starts a dedicated FreeRTOS task and its handle is stored in a
    // single global slot, so calling it again (which the old re-subscribe path
    // did every few seconds) leaks another 8 KB task until the heap is gone.
    bool configCallbackRegistered;
    bool controlCallbackRegistered;

    // Stream health watchdog. The library reconnects a dropped RTDB stream on
    // its own, so these only force a fresh beginMultiPathStream() once a stream
    // has stayed down across several checks.
    unsigned long lastStreamCheckMs;
    uint8_t configFailChecks;
    uint8_t controlFailChecks;

    // User-provided handlers
    StreamHandler configHandler;
    StreamHandler controlHandler;

    // Internal methods
    void initializeStreams();
    void initializeConfigStream();
    void initializeControlStream();
    void handleStreams();
    void printNetworkDiagnostics();

    // Static callbacks for Firebase library
    static void configStreamCallback(MultiPathStream stream);
    static void configStreamTimeoutCallback(bool timeout);
    static void controlStreamCallback(MultiPathStream stream);
    static void controlStreamTimeoutCallback(bool timeout);
};
