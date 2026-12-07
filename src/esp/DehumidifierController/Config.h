#pragma once
#include <Arduino.h>
#include "PINS_CONFIG.h"

static const char DEVICE_ID[] = "dh";

// Gateway = RadiantCoolingMonitor (70:4B:CA:17:3E:A8, scanned on COM8)
// Scanned live via `esptool read_mac` on COM8 + the gateway `wifi` console cmd.
static const uint8_t GATEWAY_MAC[] = { 0x70, 0x4B, 0xCA, 0x17, 0x3E, 0xA8 };
static const uint8_t TELEMETRY_S = 5;

// ESP-NOW channel this peer pins its radio to. It never joins an AP, so
// without this it idles on channel 1 while the gateway follows the router -
// different channels mean no ACK and every send reports FAIL. Set it to the
// channel the gateway is connected to (the gateway prints it in `wifi`).
static const uint8_t ESP_NOW_CHANNEL = 6;
