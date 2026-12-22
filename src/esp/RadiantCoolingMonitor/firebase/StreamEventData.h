#pragma once
#include <Arduino.h>

// StreamEventData - replaces the old MultiPathStream from Firebase_ESP_Client.
//
// In the new FirebaseClient SSE stream, each event carries:
//   - event type: "put", "patch", "keep-alive", "cancel", "auth_revoked"
//   - dataPath:   relative path from the stream root (no leading slash)
//   - data:       the changed value (string or JSON object)
//
// The old code used `stream.get("/control/params/comfort_setpoint_c")`
// to check if the dataPath matched. This struct provides the same interface.
//
// Usage in the .ino:
//   void onConfigStream(const StreamEventData& stream) {
//     if (stream.get("control/params/comfort_setpoint_c")) {
//       params.comfortSetpointC = stream.value.toFloat();
//     }
//   }
struct StreamEventData {
  String dataPath;  // relative path from stream root (no leading slash)
  String value;     // the data (string primitive or JSON object string)
  String event;     // "put", "patch", "keep-alive", "cancel", "auth_revoked"

  // Check if the dataPath matches the given path.
  // The path may or may not have a leading slash - both forms are accepted.
  // Returns true only on exact match.
  bool get(const char* path) const {
    String norm = path;
    if (norm.startsWith("/")) norm = norm.substring(1);
    return dataPath == norm;
  }

  // Check if the event is a "cancel" or "auth_revoked" (stream needs reconnection)
  bool isStreamEnd() const {
    return event == "cancel" || event == "auth_revoked";
  }
};

// User-provided stream handler signature (replaces old StreamHandler typedef)
typedef void (*StreamHandler)(const StreamEventData& stream);

// A single (path, value) pair flattened out of one SSE event.
// The control handler emits one ControlLeaf per changed key so node-level
// updates (dataPath "/", data = {k1:v1,k2:v2}) and leaf-level writes both
// work. Declared here (not in the .ino) because the Arduino preprocessor
// auto-generates prototypes at the top of the generated .cpp and they must
// be able to name this type.
struct ControlLeaf {
  String path;
  String value;
};
