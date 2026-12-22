#pragma once
// Build options for the FirebaseClient library - MUST be included
// BEFORE <FirebaseClient.h>. Mirrors the monitor sketch's copy.
//
//   ENABLE_USER_AUTH  - Email/password authentication (UserAuth class)
//   ENABLE_DATABASE   - Realtime Database (RealtimeDatabase class, SSE)

#ifndef FIREBASE_BUILD_OPTIONS_H
#define FIREBASE_BUILD_OPTIONS_H

#define ENABLE_USER_AUTH
#define ENABLE_DATABASE

// SSL client type
#ifdef ESP32
#include <WiFiClientSecure.h>
#define SSL_CLIENT WiFiClientSecure
#elif defined(ESP8266)
#include <ESP8266WiFi.h>
#define SSL_CLIENT WiFiClientSecure
#endif

#endif // FIREBASE_BUILD_OPTIONS_H
