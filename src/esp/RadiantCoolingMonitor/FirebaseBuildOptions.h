#pragma once
#include <Arduino.h>

// Build options for the FirebaseClient library.
// These MUST be defined BEFORE including <FirebaseClient.h>.
//
// ENABLE_USER_AUTH  - Email/password authentication (UserAuth class)
// ENABLE_DATABASE   - Realtime Database (RealtimeDatabase class)
//
// The RadiantCoolingMonitor gateway uses UserAuth for RTDB access.
// FCM delivery is delegated to a backend Cloud Function so the firmware
// does NOT embed a service-account private key.
//
// To enable direct FCM from the ESP32 (NOT recommended for production):
//   #define ENABLE_MESSAGING
//   #define ENABLE_SERVICE_AUTH
// And provide a FirebaseSecrets.h with the service-account credentials.

#ifndef FIREBASE_BUILD_OPTIONS_H
#define FIREBASE_BUILD_OPTIONS_H

#define ENABLE_USER_AUTH
#define ENABLE_DATABASE

// Optional: enable FCM direct delivery (requires service-account credentials)
// #define ENABLE_MESSAGING
// #define ENABLE_SERVICE_AUTH

// SSL client type for ESP32
#ifdef ESP32
#include <WiFiClientSecure.h>
#define SSL_CLIENT WiFiClientSecure
#elif defined(ESP8266)
#include <ESP8266WiFi.h>
#define SSL_CLIENT WiFiClientSecure
#endif

#endif // FIREBASE_BUILD_OPTIONS_H
