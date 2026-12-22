#include "FirebaseMessaging.h"
#include <ArduinoJson.h>

// Define SSL_CLIENT for ESP32 (must be before FirebaseClient.h)
#ifdef ESP32
#include <WiFiClientSecure.h>
#define SSL_CLIENT WiFiClientSecure
#endif

const char* FirebaseMessaging::eventName(FcmEvent event) {
  switch (event) {
    case FcmEvent::SYSTEM_STARTED:        return "system_started";
    case FcmEvent::SYSTEM_STOPPED:        return "system_stopped";
    case FcmEvent::COOLING_ACTIVATED:     return "cooling_activated";
    case FcmEvent::COOLING_DEACTIVATED:   return "cooling_deactivated";
    case FcmEvent::WATER_TEMP_ABNORMAL:   return "water_temp_abnormal";
    case FcmEvent::SENSOR_MALFUNCTION:     return "sensor_malfunction";
    case FcmEvent::PUMP_MALFUNCTION:       return "pump_malfunction";
    case FcmEvent::COMM_FAILURE:          return "communication_failure";
    case FcmEvent::PROTECTION_TRIGGERED:   return "protection_triggered";
    case FcmEvent::CRITICAL_CONDITION:     return "critical_condition";
    default:                               return "unknown_event";
  }
}

void FirebaseMessaging::begin() {
  for (int i = 0; i < 10; i++) {
    _lastPublishMs[i] = 0;
    _lastEvent[i] = 0;
  }
  _initialized = true;
}

void FirebaseMessaging::publish(FcmEvent event, const String& title,
                                 const String& body, const JsonDocument& data) {
  if (!_initialized) return;

  // Check cooldown to prevent repeated notifications for persistent faults
  if (!shouldPublish(event)) return;

  String payload = buildPayload(event, title, body, data);

  // 1. Publish to the FCM queue node (SET - backend Cloud Function reads this)
  String fcmPath = String(RadiantFirebaseConfig::getDevicesBasePath()) +
                   "/RADIANT-001/fcm_queue";
  _sync.setJson(fcmPath, payload);

  // 2. Log to the events history (PUSH - Firebase generates the key)
  String pushedKey;
  _sync.pushJson(RadiantFirebaseConfig::getEventsPath(), payload, pushedKey);
  if (pushedKey.length()) {
    Serial.printf("[fcm] published %s to %s\n",
                  eventName(event), pushedKey.c_str());
  }
}

void FirebaseMessaging::publish(FcmEvent event, const String& message) {
  publish(event, String(eventName(event)), message);
}

bool FirebaseMessaging::shouldPublish(FcmEvent event, unsigned long cooldownMs) {
  uint8_t idx = static_cast<uint8_t>(event);
  if (idx >= 10) return true;

  unsigned long now = millis();
  if (_lastEvent[idx] == idx && (now - _lastPublishMs[idx]) < cooldownMs) {
    return false; // within cooldown
  }

  _lastEvent[idx] = idx;
  _lastPublishMs[idx] = now;
  return true;
}

String FirebaseMessaging::buildPayload(FcmEvent event, const String& title,
                                       const String& body,
                                       const JsonDocument& data) const {
  JsonDocument doc;
  doc["type"]   = eventName(event);
  doc["title"]  = title;
  doc["body"]   = body;
  doc["device"] = "RADIANT-001";
  doc["ts"]     = (uint32_t)(millis() / 1000UL);

  // Merge in any additional data fields
  if (data.size() > 0) {
    JsonObjectConst obj = data.as<JsonObjectConst>();
    for (auto kv : obj) {
      doc["data"][kv.key().c_str()] = kv.value();
    }
  }

  String out;
  serializeJson(doc, out);
  return out;
}
