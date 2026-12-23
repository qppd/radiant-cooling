#include "FirebaseSync.h"
#include <ArduinoJson.h>

// FirebaseSync wraps the RealtimeDatabase instance from FirebaseManager.
// All operations use the dedicated aClient for database writes.
// Sync (blocking) variants run on the cloud task; async variants use callbacks.

FirebaseSync::FirebaseSync() : _manager(*getFirebaseManager()) {}

// A blocking request opens a TLS connection next to the SSE stream. Each TLS
// session needs about 40 KB of heap; when headroom is too small FirebaseClient
// fails to allocate a request slot (std::bad_alloc) and aborts the board.
static const size_t kMinFreeHeapForRequest = 52000;
static bool hasHeapForRequest() {
    const size_t freeHeap = ESP.getFreeHeap();
    if (freeHeap < kMinFreeHeapForRequest) {
        Serial.printf("[fb] low heap (%u bytes) - request skipped\n",
                      (unsigned)freeHeap);
        return false;
    }
    return true;
}

// ── SET (replace node) ──────────────────────────────────────────────

bool FirebaseSync::setJson(const String& path, const String& json) {
    if (!_manager.isReady()) return false;
    if (!hasHeapForRequest()) return false;

    // object_t accepts a raw JSON string directly
    object_t payload(json.c_str());

    // Sync (blocking) call - use on the cloud task only
    bool ok = _manager.getDatabase().set<object_t>(
        _manager.getClient(), path, payload);
    if (!ok) {
        FirebaseError err = _manager.getClient().lastError();
        Serial.printf("[fb] set failed at %s: %s\n",
                      path.c_str(), err.message().c_str());
    }
    return ok;
}

void FirebaseSync::setJsonAsync(const String& path, const String& json, DbResultCallback cb) {
    if (!_manager.isReady()) return;

    object_t payload(json.c_str());

    _manager.getDatabase().set<object_t>(
        _manager.getClient(), path, payload, cb, "setTask");
}

// ── UPDATE (merge node) ─────────────────────────────────────────────

bool FirebaseSync::updateJson(const String& path, const String& json) {
    if (!_manager.isReady()) return false;
    if (!hasHeapForRequest()) return false;

    object_t payload(json.c_str());

    bool ok = _manager.getDatabase().update<object_t>(
        _manager.getClient(), path, payload);
    if (!ok) {
        FirebaseError err = _manager.getClient().lastError();
        Serial.printf("[fb] update failed at %s: %s\n",
                      path.c_str(), err.message().c_str());
    }
    return ok;
}

void FirebaseSync::updateJsonAsync(const String& path, const String& json, DbResultCallback cb) {
    if (!_manager.isReady()) return;

    object_t payload(json.c_str());

    _manager.getDatabase().update<object_t>(
        _manager.getClient(), path, payload, cb, "updateTask");
}

// ── PUSH (append to auto-generated keys) ────────────────────────────

bool FirebaseSync::pushJson(const String& path, const String& json, String& pushedKey) {
    if (!_manager.isReady()) return false;
    pushedKey = "";
    if (!hasHeapForRequest()) return false;

    object_t payload(json.c_str());

    // Sync call returns the generated key name (empty string on failure)
    pushedKey = _manager.getDatabase().push<object_t>(
        _manager.getClient(), path, payload);

    FirebaseError err = _manager.getClient().lastError();
    if (err.code() != 0) {
        Serial.printf("[fb] push failed at %s: %s\n",
                      path.c_str(), err.message().c_str());
        pushedKey = "";
        return false;
    }
    return true;
}

void FirebaseSync::pushJsonAsync(const String& path, const String& json, DbResultCallback cb) {
    if (!_manager.isReady()) return;

    object_t payload(json.c_str());

    _manager.getDatabase().push<object_t>(
        _manager.getClient(), path, payload, cb, "pushTask");
}

// ── REMOVE ───────────────────────────────────────────────────────────

bool FirebaseSync::removeNode(const String& path) {
    if (!_manager.isReady()) return false;
    if (!hasHeapForRequest()) return false;

    bool ok = _manager.getDatabase().remove(_manager.getClient(), path);
    if (!ok) {
        FirebaseError err = _manager.getClient().lastError();
        Serial.printf("[fb] remove failed at %s: %s\n",
                      path.c_str(), err.message().c_str());
    }
    return ok;
}

// ── One-shot read ────────────────────────────────────────────────────

bool FirebaseSync::readString(const String& path, String& out) {
    if (!_manager.isReady()) return false;
    if (!hasHeapForRequest()) return false;

    // Sync GET - returns the value as a string
    String value = _manager.getDatabase().get<String>(_manager.getClient(), path);

    FirebaseError err = _manager.getClient().lastError();
    if (err.code() != 0) {
        Serial.printf("[fb] read failed at %s: %s\n",
                      path.c_str(), err.message().c_str());
        return false;
    }

    out = value;
    out.trim();
    // Remove surrounding quotes if stored as a JSON string
    if (out.length() >= 2 && out.startsWith("\"") && out.endsWith("\"")) {
        out = out.substring(1, out.length() - 1);
    }
    return out.length() > 0;
}
