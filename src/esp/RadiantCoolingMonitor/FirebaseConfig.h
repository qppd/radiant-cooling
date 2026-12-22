#pragma once
#include <Arduino.h>

// Database path helpers for Radiant Cooling - FirebaseClient architecture
// Preserves all existing paths for backward compatibility with the app
class RadiantFirebaseConfig {
public:
  // RTDB paths (streamed by the gateway)
  static const char* getConfigPath();
  static const char* getConfigControlParamsPath();
  static const char* getConfigDhPath();
  static const char* getConfigWeatherKeyPath();
  static const char* getTelemetryBasePath();
  static const char* getStateBasePath();
  static const char* getHeartbeatPath();
  static const char* getDevicesBasePath();
  static const char* getControlPath();

  // NEW: Historical/event paths for PUSH operations
  static const char* getTelemetryHistoryPath();
  static const char* getEventsPath();
  static const char* getAlertsPath();
  static const char* getDiagnosticsPath();

  // FirebaseClient credentials
  static const char* getApiKey();
  static const char* getDatabaseUrl();
  static const char* getProjectId();
  static const char* getAuthEmail();
  static const char* getAuthPassword();
};
