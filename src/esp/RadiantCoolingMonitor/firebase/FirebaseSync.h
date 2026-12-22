#pragma once
#include <Arduino.h>
#include "FirebaseManager.h"

// Callback for async database operations
typedef void (*DbResultCallback)(AsyncResult& result);

class FirebaseSync {
public:
    // Default constructor - initializes with the global FirebaseManager
    FirebaseSync();

    // ── SET operations (replace node) ──
    // Use for current state, telemetry, heartbeat
    bool setJson(const String& path, const String& json);
    void setJsonAsync(const String& path, const String& json, DbResultCallback cb);

    // ── UPDATE operations (merge node) ──
    // Use for device registry entries that contain app-written children
    bool updateJson(const String& path, const String& json);
    void updateJsonAsync(const String& path, const String& json, DbResultCallback cb);

    // ── PUSH operations (append to auto-generated keys) ──
    // Use for historical records, event logs, alerts
    bool pushJson(const String& path, const String& json, String& pushedKey);
    void pushJsonAsync(const String& path, const String& json, DbResultCallback cb);

    // ── DELETE operations ──
    bool removeNode(const String& path);

    // ── One-shot scalar read ──
    bool readString(const String& path, String& out);

    // Access the FirebaseManager
    FirebaseManager& getManager() { return _manager; }

    // Check if Firebase is ready (WiFi connected + app authenticated)
    bool isReady() { return _manager.isReady(); }

private:
    FirebaseManager& _manager;
};
