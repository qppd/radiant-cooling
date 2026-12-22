#pragma once
#include <Arduino.h>
#include "FirebaseManager.h"
#include "FirebaseSync.h"
#include "FirebaseConfig.h"
#include <ArduinoJson.h>  // AFTER FirebaseClient headers so ArduinoJson's JsonDocument wins

// FCM notification event types
enum class FcmEvent : uint8_t {
  SYSTEM_STARTED,
  SYSTEM_STOPPED,
  COOLING_ACTIVATED,
  COOLING_DEACTIVATED,
  WATER_TEMP_ABNORMAL,
  SENSOR_MALFUNCTION,
  PUMP_MALFUNCTION,
  COMM_FAILURE,
  PROTECTION_TRIGGERED,
  CRITICAL_CONDITION,
};

// FCM notification publisher.
//
// This module does NOT send FCM directly from the ESP32. Instead it
// publishes notification events to the Realtime Database at
//   /radiant/devices/RADIANT-001/fcm_queue
// and to the event history at
//   /radiant/events/RADIANT-001/<pushed-key>
//
// A backend Cloud Function (or similar) watches the fcm_queue node and
// delivers FCM using the service-account credentials. This keeps the
// private key off the ESP32 and in source control.
//
// Uses the global FirebaseManager for RTDB access via a local FirebaseSync.
class FirebaseMessaging {
public:
  // Initialize the messaging module (must be called after FirebaseManager is constructed)
  void begin();

  // Publish a notification event.
  void publish(FcmEvent event, const String& title, const String& body,
               const JsonDocument& data = JsonDocument());

  // Convenience: publish with just event type and message
  void publish(FcmEvent event, const String& message);

  // Deduplication: return true if the event should be published (not in cooldown)
  bool shouldPublish(FcmEvent event, unsigned long cooldownMs = 300000UL);

private:
  unsigned long _lastPublishMs[10];
  uint8_t _lastEvent[10];
  FirebaseSync _sync;
  bool _initialized = false;

  String buildPayload(FcmEvent event, const String& title,
                      const String& body, const JsonDocument& data) const;

  static const char* eventName(FcmEvent event);
};
