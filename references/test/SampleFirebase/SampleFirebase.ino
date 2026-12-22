/*
 * SampleFirebase - minimal FirebaseClient SET + RTDB SSE STREAM test
 *
 * Project:  radiant-cooling (references/test)
 * Board:    any ESP32 (Sunton 3248S035C dev board works fine)
 * Libs:     FirebaseClient (Mobizt v2.x), WiFiManager
 *
 * What it does
 *   1. Connects to WiFi (saved network, else opens "SampleFirebase-AP" portal)
 *   2. Authenticates to RTDB with the project's user credentials
 *   3. Opens an SSE stream on /radiant/devices/RADIANT-001/test and
 *      PRINTS every event
 *   4. Serial commands write values to the SAME node, so you immediately
 *      see the set() show up in the stream - proving both sides work
 *
 * NOTE: the RTDB security rules reject writes anywhere under /radiant/sample/
 * (401 Permission denied), so the test node lives in the device tree:
 *   /radiant/devices/RADIANT-001/test
 * (same tree the real app + gateway use, which is confirmed writable).
 *
 * Serial monitor @ 115200. Commands (case-insensitive):
 *   SET <value>   write {msg:<value>, seq:<n>, uptime_s} to the test node
 *   GET           one-shot read of the whole test node
 *   STREAM        (re)start / report stream status
 *   HELP          show this list
 *   <anything>    implicit SET - type a bare word/phrase to write it
 *
 * Expected flow:
 *   > SET hello          -> [set] OK - radiant/.../test = {"msg":"hello",...}
 *   >                    -> [RTDB] put    path=/  {"msg":"hello","seq":2,...}
 *   > world              -> [RTDB] put    path=/  {"msg":"world","seq":3,...}
 *   (edit the node in Firebase console) -> [RTDB] patch/put events appear
 *
 * Each SET carries an incrementing "seq" so you can see in the stream
 * output that multiple consecutive writes each produced a distinct event.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

// ── WiFiManager (saved network on this board, else captive portal) ─────
#include <WiFiManager.h>

// ── FirebaseClient (Mobizt v2.x) ────────────────────────────────────────
// Build options MUST be defined before the FirebaseClient include (enables
// UserAuth + RealtimeDatabase + SSE).
#include "FirebaseBuildOptions.h"
#include <FirebaseClient.h>
#include <ArduinoJson.h>  // JsonDocument + serializeJson for the SET payload

// ── Credentials: copy of the project's current credentials
//    (src/esp/RadiantCoolingMonitor/firebase_credentials.h) - edit both
//    together if the API key or user credentials rotate.
#include "firebase_credentials.h"

// Test node - under the device tree, which the RTDB security rules allow
// for user (email/password) auth. /radiant/sample/... is DENIED by rules.
#define TEST_PATH      "radiant/devices/RADIANT-001/test"

// ── Clients ──────────────────────────────────────────────────────────────
// One client for SET/GET operations, one dedicated client for the SSE
// stream - FirebaseClient only allows ONE SSE stream per client.
WiFiClientSecure sslClient;
WiFiClientSecure streamSslClient;

AsyncClientClass aClient(sslClient);
AsyncClientClass streamClient(streamSslClient);

FirebaseApp app;
RealtimeDatabase db;
UserAuth user_auth(API_KEY, USER_EMAIL, USER_PASSWORD, 3000);

WiFiManager wm;

uint32_t seq = 0;
bool streamOn = false;

// ── Operation callbacks ──────────────────────────────────────────────────
void setCb(AsyncResult& aResult) {
  if (aResult.isResult()) {
    RealtimeDatabaseResult& d = aResult.to<RealtimeDatabaseResult>();
    String data = d.data();
    // On failure RTDB returns an {"error": ...} body with HTTP 4xx - the
    // library still reports it as "result". Detect that explicitly.
    if (data.indexOf("\"error\"") >= 0) {
      Serial.printf("[set] REJECTED by RTDB: %s\n", data.c_str());
    } else {
      // Success: RTDB responds empty on a clean PUT.
      Serial.println("[set] OK - PUT accepted by RTDB");
    }
  } else if (aResult.isError()) {
    Serial.printf("[set] ERROR: %s (code %d)\n",
                  aResult.error().message().c_str(), aResult.error().code());
  }
}

void getCb(AsyncResult& aResult) {
  if (aResult.isResult()) {
    RealtimeDatabaseResult& d = aResult.to<RealtimeDatabaseResult>();
    Serial.printf("[get] %s = %s\n", TEST_PATH, d.data().c_str());
  } else if (aResult.isError()) {
    Serial.printf("[get] ERROR: %s\n", aResult.error().message().c_str());
  }
}

// ── SSE stream callback: print EVERY event the database sends ───────────
void streamCb(AsyncResult& aResult) {
  if (!aResult.isResult()) {
    if (aResult.isError()) {
      Serial.printf("[stream] ERROR: %s (code %d)\n",
                    aResult.error().message().c_str(), aResult.error().code());
    }
    return;
  }
  if (!aResult.available()) return;

  RealtimeDatabaseResult& d = aResult.to<RealtimeDatabaseResult>();
  String ev = d.event();

  if (ev == "keep-alive") {
    return;  // silent keep-alive - say nothing to keep the log readable
  }
  if (ev == "cancel" || ev == "auth_revoked") {
    Serial.printf("[stream] %s - library will reconnect\n", ev.c_str());
    return;
  }

  // "get" (initial snapshot), "put", "patch"
  Serial.printf("[RTDB] %-8s path=%s data=%s\n", ev.c_str(),
                d.dataPath().c_str(), d.data().c_str());
}

// ── Serial commands ──────────────────────────────────────────────────────
void handleSet(const String& value) {
  seq++;
  // Build a small JSON object and hand it to RTDB via object_t, which tells
  // the library "this string is a raw JSON object/array - send it verbatim".
  // (A plain String would be treated as a string primitive and quoted,
  //  which RTDB rejects with "Invalid data".)
  JsonDocument doc;
  doc["msg"]      = value;
  doc["seq"]      = seq;
  doc["uptime_s"] = (uint32_t)(millis() / 1000UL);
  String json;
  serializeJson(doc, json);
  object_t payload(json);
  db.set<object_t>(aClient, TEST_PATH, payload, setCb, "setTask");
  Serial.printf("[set] queued \"%s\" -> %s (seq %u)\n", value.c_str(),
                TEST_PATH, seq);
}

void doGet() {
  db.get(aClient, TEST_PATH, getCb, "getTask");
}

void doStream() {
  if (!streamOn) {
    db.get(streamClient, TEST_PATH, streamCb, true /*SSE*/, "streamTask");
    streamOn = true;
    Serial.printf("[stream] SSE opened on %s\n", TEST_PATH);
  } else {
    Serial.println("[stream] already running - waiting for events...");
  }
}

void printHelp() {
  Serial.println();
  Serial.println("  Commands:");
  Serial.println("    SET <value>   write {msg, seq, uptime_s} to " TEST_PATH);
  Serial.println("    GET           one-shot read of the test node");
  Serial.println("    STREAM        start / status of the SSE stream");
  Serial.println("    HELP          this list");
  Serial.println("    <anything>    implicit SET - type any word/phrase to");
  Serial.println("                   write it (e.g. just type: hello world)");
  Serial.println();
}

void readSerial() {
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length() == 0) { line = ""; return; }
      String raw = line;   // original, case-preserved
      raw.trim();
      String up = raw;     // uppercased copy for keyword matching
      up.toUpperCase();

      // Split into keyword + argument. Argument keeps the original case
      // because it is pulled from `raw` (space positions are identical
      // in `raw` and `up`).
      String kw = up;
      String arg;
      int sp = up.indexOf(' ');
      if (sp >= 0) {
        kw  = up.substring(0, sp);
        arg = raw.substring(sp + 1);
        arg.trim();
      }

      if (kw == "SET") {
        if (arg.length() == 0) Serial.println("[cmd] usage: SET <value>");
        else handleSet(arg);
      } else if (kw == "GET") {
        doGet();
      } else if (kw == "STREAM") {
        doStream();
      } else if (kw == "HELP") {
        printHelp();
      } else if (raw.length() > 0) {
        // Anything that isn't a keyword is an implicit SET of the whole line,
        // so you can just type a word (or phrase) and it gets written.
        handleSet(raw);
      }
      line = "";
    } else {
      line += c;
    }
  }
}

// ── Setup ────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== SampleFirebase: SET + RTDB STREAM test ===");
  printHelp();

  // 1. WiFi - uses the network saved on this board; falls back to a
  //    captive AP ("SampleFirebase-AP") on a fresh board.
  Serial.println("[wifi] connecting...");
  wm.autoConnect("SampleFirebase");   // AP name (no password)
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[wifi] not connected - will keep trying in loop");
  } else {
    Serial.printf("[wifi] IP: %s\n", WiFi.localIP().toString().c_str());
  }

  // 2. Firebase app + user auth (all async - nothing blocks here)
  sslClient.setInsecure();
  streamSslClient.setInsecure();
  initializeApp(aClient, app, getAuth(user_auth), nullptr, "authTask");
  app.getApp(db);
  db.url(DATABASE_URL);

  // SSE event filters for the stream client
  streamClient.setSSEFilters("get,put,patch,keep-alive,cancel,auth_revoked");

  Serial.println("[setup] done - loop() will open the stream and seed the node");
}

// ── Loop ─────────────────────────────────────────────────────────────────
void loop() {
  static unsigned long lastNetTry = 0;
  static unsigned long lastStreamRetry = 0;
  static bool seeded = false;

  // 1. If network or auth is missing, try to recover.
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastNetTry > 30000) {
      lastNetTry = millis();
      Serial.println("[wifi] reconnecting...");
      WiFi.reconnect();
    }
  } else if (!app.ready()) {
    // App not authenticated yet - re-trigger auth initialization and
    // rebind the database to a (re)connected app.
    if (millis() - lastNetTry > 10000) {
      lastNetTry = millis();
      Serial.println("[firebase] initializing / re-authenticating...");
      initializeApp(aClient, app, getAuth(user_auth), nullptr, "authTask");
      app.getApp(db);
      db.url(DATABASE_URL);
    }
  }

  // 2. Keep the app alive - this drives all SSE events + op callbacks.
  if (app.ready()) {
    app.loop();
  }

  // 3. Once authenticated: open the stream (one time) and seed the node.
  if (app.ready() && !streamOn && millis() - lastStreamRetry > 5000) {
    lastStreamRetry = millis();
    doStream();
    if (!seeded) {
      seeded = true;
      handleSet("boot");   // seed - you'll see it echo in the stream
      delay(500);
      doGet();
    }
  }

  // 4. Serial commands
  readSerial();
}
