#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "ClimateControl.h"

// Dehumidifier setpoints cached by the gateway. The gateway forwards these to
// the DH peer, so it must remember them across an offline reboot.
struct DhConfig {
  float humiditySetpointPct = 55.0f;
  float humidityDeadbandPct = 5.0f;
};

// Last control mode / manual output commands received from the app. Persisting
// these is what keeps a MANUAL session authoritative: after a gateway reboot
// (or an offline power cycle) the gateway must not silently fall back to auto
// and start driving the SSRs itself. The app remains the only writer of mode.
struct ControlSnapshot {
  String mode = "auto";
  bool compressorOn = false;
  bool outgoingPumpOn = false;
  bool dehumidifierOn = false;
  bool outputsKnown = false;
  bool dhOutputsKnown = false;
};

// Small NVS-backed store for the last settings received from Firebase. Without
// this an offline power cycle silently reverted the user's tuning to the
// compiled defaults.
class SettingsStore {
public:
  void begin();
  bool load(ControlParams& params, DhConfig& dh, ControlSnapshot& control);
  void saveParams(const ControlParams& params);
  void saveDh(const DhConfig& dh);
  void saveControl(const ControlSnapshot& control);

private:
  Preferences _prefs;
  bool _ready = false;
  ControlParams _params;
  DhConfig _dh;
  ControlSnapshot _control;
};
