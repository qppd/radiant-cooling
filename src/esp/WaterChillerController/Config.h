#pragma once
#include <Arduino.h>
#include "PINS_CONFIG.h"

static const char DEVICE_ID[] = "chiller";

// Gateway = RadiantCoolingMonitor (70:4B:CA:17:3E:A8, scanned on COM8)
// WaterChillerController = 68:09:47:9B:1A:AC (scanned on COM3)
// Scanned live via `esptool read_mac` + the gateway `wifi` console cmd.
//static const uint8_t GATEWAY_MAC[] = { 0x20, 0x50, 0x0D, 0x1B, 0x9E, 0xF4 };
static const uint8_t GATEWAY_MAC[] = { 0x70, 0x4B, 0xCA, 0x17, 0x3E, 0xA8 };
static const uint8_t TELEMETRY_S  = 30;

// ESP-NOW channel this peer pins its radio to. It never joins an AP, so
// without this it idles on channel 1 while the gateway follows the router -
// different channels mean no ACK and every send reports FAIL. Set it to the
// channel the gateway is connected to (the gateway prints it in `wifi`).
static const uint8_t ESP_NOW_CHANNEL = 6;
