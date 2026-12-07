#include "SettingsStore.h"

static const char* kNamespace = "radiant";

void SettingsStore::begin() {
  _ready = _prefs.begin(kNamespace, false);
  if (!_ready) {
    Serial.println("[settings] NVS unavailable - using defaults");
  }
}

bool SettingsStore::load(ControlParams& params, DhConfig& dh,
                         ControlSnapshot& control) {
  if (!_ready) return false;

  bool any = false;
  if (_prefs.isKey("comfort")) {
    params.comfortSetpointC = _prefs.getFloat("comfort", params.comfortSetpointC);
    any = true;
  }
  if (_prefs.isKey("margin")) {
    params.dewPointMarginC = _prefs.getFloat("margin", params.dewPointMarginC);
    any = true;
  }
  if (_prefs.isKey("weather_cool")) {
    params.weatherCoolTempC = _prefs.getFloat("weather_cool", params.weatherCoolTempC);
    any = true;
  }
  if (_prefs.isKey("dh_set")) {
    dh.humiditySetpointPct = _prefs.getFloat("dh_set", dh.humiditySetpointPct);
    any = true;
  }
  if (_prefs.isKey("dh_db")) {
    dh.humidityDeadbandPct = _prefs.getFloat("dh_db", dh.humidityDeadbandPct);
    any = true;
  }

  // Persisted mode is the authority after a reboot. Only accept the two valid
  // values; anything else leaves the compiled default ("auto") untouched.
  if (_prefs.isKey("ctrl_mode")) {
    String mode = _prefs.getString("ctrl_mode", "auto");
    mode.trim();
    mode.toLowerCase();
    if (mode == "auto" || mode == "manual") {
      control.mode = mode;
      any = true;
    }
  }
  if (_prefs.isKey("man_comp")) {
    control.compressorOn = _prefs.getBool("man_comp", control.compressorOn);
    any = true;
  }
  if (_prefs.isKey("man_pump")) {
    control.outgoingPumpOn = _prefs.getBool("man_pump", control.outgoingPumpOn);
    any = true;
  }
  if (_prefs.isKey("man_dh")) {
    control.dehumidifierOn = _prefs.getBool("man_dh", control.dehumidifierOn);
    any = true;
  }
  if (_prefs.isKey("man_known")) {
    control.outputsKnown = _prefs.getBool("man_known", control.outputsKnown);
    any = true;
  }
  if (_prefs.isKey("dh_known")) {
    control.dhOutputsKnown = _prefs.getBool("dh_known", control.dhOutputsKnown);
    any = true;
  }

  _params = params;
  _dh = dh;
  _control = control;
  return any;
}

void SettingsStore::saveParams(const ControlParams& params) {
  if (!_ready) return;
  if (params.comfortSetpointC == _params.comfortSetpointC &&
      params.dewPointMarginC == _params.dewPointMarginC &&
      params.weatherCoolTempC == _params.weatherCoolTempC) {
    return;
  }

  _params = params;
  _prefs.putFloat("comfort", params.comfortSetpointC);
  _prefs.putFloat("margin", params.dewPointMarginC);
  _prefs.putFloat("weather_cool", params.weatherCoolTempC);
  Serial.printf("[settings] saved: setpoint=%.1f margin=%.1f weather_cool=%.1f\n",
                params.comfortSetpointC, params.dewPointMarginC,
                params.weatherCoolTempC);
}

void SettingsStore::saveDh(const DhConfig& dh) {
  if (!_ready) return;
  if (dh.humiditySetpointPct == _dh.humiditySetpointPct &&
      dh.humidityDeadbandPct == _dh.humidityDeadbandPct) {
    return;
  }

  _dh = dh;
  _prefs.putFloat("dh_set", dh.humiditySetpointPct);
  _prefs.putFloat("dh_db", dh.humidityDeadbandPct);
  Serial.printf("[settings] saved DH: setpoint=%.1f deadband=%.1f\n",
                dh.humiditySetpointPct, dh.humidityDeadbandPct);
}

void SettingsStore::saveControl(const ControlSnapshot& control) {
  if (!_ready) return;
  if (control.mode == _control.mode &&
      control.compressorOn == _control.compressorOn &&
      control.outgoingPumpOn == _control.outgoingPumpOn &&
      control.dehumidifierOn == _control.dehumidifierOn &&
      control.outputsKnown == _control.outputsKnown &&
      control.dhOutputsKnown == _control.dhOutputsKnown) {
    return;
  }

  _control = control;
  _prefs.putString("ctrl_mode", control.mode);
  _prefs.putBool("man_comp", control.compressorOn);
  _prefs.putBool("man_pump", control.outgoingPumpOn);
  _prefs.putBool("man_dh", control.dehumidifierOn);
  _prefs.putBool("man_known", control.outputsKnown);
  _prefs.putBool("dh_known", control.dhOutputsKnown);
  Serial.printf("[settings] saved control: mode=%s comp=%d pump=%d dh=%d\n",
                control.mode.c_str(), control.compressorOn,
                control.outgoingPumpOn, control.dehumidifierOn);
}
