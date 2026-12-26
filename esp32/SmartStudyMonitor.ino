/*
 * ======================================================================================
 * Project: StudySense / Smart Study Monitor (Edge IoT Firmware v3.0)
 * Target:  ESP32 DevKit (Dual-Core Xtensa LX6 @ 240MHz)
 * Architecture: Non-blocking FreeRTOS loop, Multi-Sensor Fusion, Dual-Tier Alert Engine
 *
 * Hardware Pinout (Matches Physical Breadboard):
 *  - PIR Motion Sensor:    GPIO 27
 *  - HC-SR04 TRIG:         GPIO 13
 *  - HC-SR04 ECHO:         GPIO 14 (via 1kΩ/2kΩ voltage divider to 3.3V)
 *  - Push Button:          GPIO 22 (Active LOW, internal INPUT_PULLUP)
 *  - Active Buzzer:        GPIO 23 (via BC547 NPN transistor driver)
 *  - Green LED:            GPIO 26 (Study Active / Good Posture)
 *  - Blue LED:             GPIO 25 (Standby / Pause / Break Indicator)
 *  - Red LED:              GPIO 33 (Posture Warning & Absence Alarm)
 *
 * Behavioral Engine (Smart Journey Upgrades):
 *  1. Power-On: BLUE LED glows first (Standby). Starts in Manual Mode by default.
 *     Student must press the physical button to begin study.
 *  2. Button Tap (Normal): Toggle Study (Green ON) / Pause (Blue ON).
 *  3. Smart Fusion: PIR body movement + Ultrasonic distance eliminates false alarms
 *     from small static objects (cups, books, stationery).
 *  4. Posture Alert (Tier 1): If student leans < minPostureCm (<30cm), RED glows for
 *     exactly 3 seconds with a beep, then turns OFF waiting for clearance back to safe range.
 *  5. Absence Alarm (Tier 2): If student walks away during study:
 *     - RED glows 5 seconds (study timer paused, remaining time preserved).
 *     - 3 seconds grace period.
 *     - CONTINUOUS BUZZER + RED LED until student returns OR taps button!
 *  6. Single Button Tap during alarm immediately STOPS buzzer & resumes study session!
 * ======================================================================================
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <ArduinoJson.h>

// ======================= 1. HARDWARE PIN DEFINITIONS =======================
constexpr uint8_t PIN_PIR       = 27;
constexpr uint8_t PIN_TRIG      = 13;
constexpr uint8_t PIN_ECHO      = 14; // Via 1k/2k voltage divider
constexpr uint8_t PIN_BUTTON    = 22; // Active LOW (INPUT_PULLUP)
constexpr uint8_t PIN_BUZZER    = 23; // Active Buzzer (BC547 base)
constexpr uint8_t PIN_LED_GREEN = 26; // Green LED (Optimal Study)
constexpr uint8_t PIN_LED_BLUE  = 25; // Blue LED (Standby / Break)
constexpr uint8_t PIN_LED_RED   = 33; // Red LED (Posture / Absence Alert)
constexpr uint8_t PIN_ONBOARD_LED = 2; // Onboard ESP32 Blue LED (Heartbeat / Diagnostic)

// ======================= 2. WI-FI & BLE CONFIGURATION ======================
const char* AP_SSID = "StudyMonitor";
const char* AP_PASS = "study1234";

IPAddress local_IP(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

WebServer server(80);
Preferences prefs;

// BLE UUIDs
#define BLE_SERVICE_UUID        "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define BLE_CHAR_STATUS_UUID    "beb5483e-36e1-4688-b7f5-ea07361b26a8" // Read & Notify
#define BLE_CHAR_COMMAND_UUID   "82896244-0853-4e43-996c-850c5a6c7b21" // Write Commands & Profile JSON
#define BLE_CHAR_PROFILES_UUID  "f3b6a910-4c72-4d38-b5e1-98a42c1d0f3a" // Read & Notify Stored Profiles

BLEServer* pServer = nullptr;
BLECharacteristic* pStatusChar = nullptr;
BLECharacteristic* pCommandChar = nullptr;
BLECharacteristic* pProfilesChar = nullptr;
bool bleClientConnected = false;
bool appConnected = false;
unsigned long lastHttpActivityMs = 0;
constexpr unsigned long HTTP_SESSION_TIMEOUT_MS = 15000;

uint8_t blueFlickerEdges = 0;
unsigned long blueFlickerLastMs = 0;
bool blueFlickerState = true;

// ======================= 3. USER PROFILE STRUCTURE ========================
struct UserProfile {
  bool configured;          // True once a real student profile is saved
  String name;
  uint16_t studyMins;       // Study duration (minutes)
  uint16_t breakMins;       // Break duration (minutes)
  uint16_t minPostureCm;    // Minimum safe posture distance (cm)
  uint16_t maxPresenceCm;   // Maximum desk distance for human presence (cm)
  bool postureAlertEnabled; // Ultrasonic posture alert toggle
  bool buzzerEnabled;       // Buzzer alert toggle
  bool ledEnabled;          // Status LEDs toggle
  uint32_t studiedSecsToday;// Accumulated study seconds
};

UserProfile profiles[3] = {
  {false, "Student", 25, 5, 30, 65, true, true, true, 0},
  {false, "Profile 2", 25, 5, 30, 65, true, true, true, 0},
  {false, "Profile 3", 25, 5, 30, 65, true, true, true, 0}
};

uint8_t activeProfileIdx = 0; // 0, 1, or 2
bool isAutoMode = true;       // Auto Mode by default (sensors gate Green LED & presence alerts)
bool manualOverrideActive = false;
bool manualLedGreen = false;
bool manualLedBlue  = true;
bool manualLedRed   = false;
bool manualBuzzerOn = false;

// Session States
enum SessionState {
  STATE_IDLE = 0,   // Power-on / Standby (Blue LED)
  STATE_STUDY,      // Active studying (Green LED)
  STATE_PAUSED,     // Manually paused (Blue LED)
  STATE_BREAK       // Break time (Blue LED)
};

SessionState currentState = STATE_IDLE;
bool isBreakSession = false;
uint32_t remainingSeconds = 25 * 60;
uint32_t totalSessionSeconds = 25 * 60;
volatile bool bleNotifyPending = false;

// ======================= 4. SMART ALERT STATE MACHINES =====================
// Alert Tier 1: Posture Warning (Slouching / Too Close)
enum PostureState {
  POSTURE_NORMAL = 0,
  POSTURE_WARNING_ACTIVE,    // RED LED ON for 3 seconds + alert beep
  POSTURE_WAITING_CLEARANCE  // RED LED OFF, waiting for safe distance clearance
};
PostureState postureState = POSTURE_NORMAL;
unsigned long postureWarningStartMs = 0;
unsigned long badPostureDebounceMs  = 0;
unsigned long safeDistanceClearMs   = 0;

// Alert Tier 2: Absence Warning & Continuous Alarm (Left Desk)
enum AbsenceState {
  ABSENCE_NORMAL = 0,
  ABSENCE_STAGE_WARNING,     // RED LED ON for 5 seconds (study timer paused)
  ABSENCE_STAGE_GRACE,       // 3 seconds extra grace period
  ABSENCE_CONTINUOUS_ALARM   // Continuous buzzer & RED LED until returned or button pressed
};
AbsenceState absenceState = ABSENCE_NORMAL;
unsigned long absenceStageStartMs = 0;

// Live Sensor Readings
float liveDistanceCm = 400.0f;
bool livePirMotion = false;
bool studentPresent = false;
bool sessionSawPresence = false;
bool pirLastSample = false;
bool pirSawEdge = false;
unsigned long lastPirLowMs = 0;
uint8_t presenceConfirmCount = 0;
float lastStableIdleDistCm = 400.0f;
unsigned long idleDistWindowStartMs = 0;

// 5-second Study Session Auto-Calibration (locks distance permanently once Study Mode begins)
constexpr unsigned long STUDY_CALIB_DURATION_MS = 5000UL;
bool studyCalibrating = false;
bool sessionCalibrated = false;
unsigned long studyCalibStartMs = 0;
float studyCalibDistSum = 0.0f;
uint16_t studyCalibSampleCount = 0;
float calibratedBaselineCm = 45.0f;
float sessionMinPostureCm = 30.0f;
float sessionMaxPresenceCm = 65.0f;

// Ultrasonic 5-sample sliding median filter + dropout holdover (80ms spacing eliminates HC-SR04 echo crosstalk)
float distMedBuf[5] = {400.0f, 400.0f, 400.0f, 400.0f, 400.0f};
uint8_t distMedIdx = 0;
uint8_t distMedCount = 0;
uint8_t consecutiveEchoTimeouts = 0;

// Timing Trackers (Non-blocking millis)
unsigned long lastSensorReadMs   = 0;
unsigned long lastSecondTickMs   = 0;
unsigned long lastPresenceSeenMs = 0;
unsigned long lastPirMotionMs    = 0;
unsigned long lastBleNotifyMs    = 0;

constexpr unsigned long SENSOR_INTERVAL_MS = 80; // High speed 12.5Hz sampling

// Button Debounce & Timing (Non-blocking state integration)
constexpr unsigned long BTN_DEBOUNCE_MS   = 25;
constexpr unsigned long BTN_LONG_PRESS_MS = 600;

struct ButtonDebouncer {
  bool stableState           = HIGH;
  unsigned long candidateSinceMs = 0;
  bool candidateActive       = false;
  bool candidateLevel        = HIGH;
  unsigned long pressStartMs = 0;
  bool longPressHandled      = false;
};

ButtonDebouncer btnDebouncer;
bool userPausedInAuto = false;
bool buttonSessionActive = false;

// Non-Blocking Active Buzzer Engine
struct BuzzerJob {
  uint8_t beepsRemaining = 0;
  uint16_t onDurationMs = 100;
  uint16_t offDurationMs = 100;
  bool pinCurrentlyHigh = false;
  unsigned long lastToggleMs = 0;
} buzzer;

// Forward Declarations
void triggerBuzzer(uint8_t beeps, uint16_t onMs, uint16_t offMs);
void triggerConfirmBuzzerMs(uint16_t durationMs = 1050);
void triggerBlueFlicker3x();
void markDeviceConnected(const char* source);
void updateBuzzerEngine();
void handleShortButtonPress();
void handleLongButtonPress();
void setTimerForState(SessionState newState);
void resetStudySessionCalibration();
void beginStudySessionCalibration();
void updateLEDs(bool& outGreen, bool& outBlue, bool& outRed);
void saveProfileToPrefs(uint8_t idx);
void loadAllProfilesFromPrefs();
void saveSystemStateToPrefs();
void setupWebServer();
void sendCorsHeaders();
float readUltrasonicCm();
const char* getStateString(SessionState s);
uint8_t countConfiguredProfiles();
void publishBleStatus(bool notifyClient);
void publishBleProfiles(bool notifyClient);
int applyConfigJson(const JsonObject& doc, int explicitIdx, String& outErr);
bool deleteProfileSlot(uint8_t idx);
void clearSensorAlerts();
bool isLegacyDummyName(const String& n);
bool isDefaultSlotName(uint8_t idx, const String& n);
String truncateUtf8(const String& s, size_t maxBytes);
uint8_t stepButtonDebouncer(ButtonDebouncer& b, bool rawReading, unsigned long now);

// ======================= 5. BLE SERVER & COMMAND CALLBACKS =================
uint8_t countConfiguredProfiles() {
  uint8_t count = 0;
  for (uint8_t i = 0; i < 3; i++) {
    if (profiles[i].configured) count++;
  }
  return count;
}

void triggerBlueFlicker3x() {
  blueFlickerEdges = 7; // 3 full OFF->ON->OFF cycles before resuming steady state
  blueFlickerState = false;
  blueFlickerLastMs = millis();
  digitalWrite(PIN_LED_GREEN, LOW);
  digitalWrite(PIN_LED_RED, LOW);
  digitalWrite(PIN_LED_BLUE, LOW);
}

void markDeviceConnected(const char* source) {
  lastHttpActivityMs = millis();
  if (!appConnected) {
    appConnected = true;
    triggerBlueFlicker3x();
    bleNotifyPending = true;
    Serial.printf("[CONN] Established via %s -> 3x Blue LED flicker\n", source);
  }
}

void publishBleStatus(bool notifyClient) {
  if (!pStatusChar) return;
  bool ledG = false, ledB = false, ledR = false;
  updateLEDs(ledG, ledB, ledR);
  bool buzzNow = (!isAutoMode && manualOverrideActive)
                 ? manualBuzzerOn
                 : ((isAutoMode || buttonSessionActive) && !manualOverrideActive && currentState == STATE_STUDY && absenceState == ABSENCE_CONTINUOUS_ALARM && profiles[activeProfileIdx].buzzerEnabled);

  StaticJsonDocument<(sizeof(void*) > 4 ? 512 : 256)> doc;
  doc["p"] = activeProfileIdx;
  doc["s"] = getStateString(currentState);
  doc["t"] = remainingSeconds;
  doc["d"] = (int)roundf(liveDistanceCm);
  doc["pir"] = studentPresent ? 1 : 0;
  doc["al"] = ((isAutoMode || buttonSessionActive) && !manualOverrideActive && currentState == STATE_STUDY && (postureState == POSTURE_WARNING_ACTIVE || absenceState == ABSENCE_CONTINUOUS_ALARM)) ? 1 : 0;
  doc["m"] = (currentState == STATE_BREAK || isBreakSession) ? "break" : "study";
  doc["r"] = (currentState == STATE_STUDY || currentState == STATE_BREAK) ? 1 : 0;
  doc["am"] = isAutoMode ? 1 : 0;
  doc["c"] = appConnected ? 1 : 0;
  doc["pc"] = countConfiguredProfiles();
  doc["lg"] = ledG ? 1 : 0;
  doc["lb"] = ledB ? 1 : 0;
  doc["lr"] = ledR ? 1 : 0;
  doc["bz"] = buzzNow ? 1 : 0;
  doc["cw"] = studyCalibrating ? 1 : 0;
  doc["cl"] = sessionCalibrated ? 1 : 0;
  if (sessionCalibrated && calibratedBaselineCm > 0.0f) {
    doc["cb"] = (int)roundf(calibratedBaselineCm);
  }

  char buf[320];
  size_t len = serializeJson(doc, buf, sizeof(buf));
  pStatusChar->setValue((uint8_t*)buf, len);
  if (notifyClient && bleClientConnected) {
    pStatusChar->notify();
    lastBleNotifyMs = millis();
  }
}

void publishBleProfiles(bool notifyClient) {
  if (!pProfilesChar) return;
  StaticJsonDocument<768> doc;
  doc["active"] = activeProfileIdx;
  doc["count"] = countConfiguredProfiles();
  doc["c"] = appConnected ? 1 : 0;
  JsonArray arr = doc.createNestedArray("items");
  for (uint8_t i = 0; i < 3; i++) {
    if (!profiles[i].configured) continue;
    JsonObject obj = arr.createNestedObject();
    obj["i"] = i;
    obj["n"] = profiles[i].name;
    obj["s"] = profiles[i].studyMins;
    obj["b"] = profiles[i].breakMins;
    obj["cm"] = profiles[i].minPostureCm;
    obj["pa"] = profiles[i].postureAlertEnabled ? 1 : 0;
    obj["bz"] = profiles[i].buzzerEnabled ? 1 : 0;
    obj["ld"] = profiles[i].ledEnabled ? 1 : 0;
    obj["st"] = profiles[i].studiedSecsToday / 60;
  }
  char buf[512];
  size_t len = serializeJson(doc, buf, sizeof(buf));
  pProfilesChar->setValue((uint8_t*)buf, len);
  if (notifyClient && bleClientConnected) {
    pProfilesChar->notify();
  }
}

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    bleClientConnected = true;
    markDeviceConnected("BLE");
    publishBleProfiles(false);
    Serial.println("[BLE] Client Connected");
  }
  void onDisconnect(BLEServer* pServer) override {
    bleClientConnected = false;
    bool httpInactive = (lastHttpActivityMs == 0 || (millis() - lastHttpActivityMs > HTTP_SESSION_TIMEOUT_MS));
    if (!buttonSessionActive && WiFi.softAPgetStationNum() == 0 && httpInactive) {
      appConnected = false;
      clearSensorAlerts();
      setTimerForState(STATE_IDLE);
    }
    Serial.println("[BLE] Client Disconnected -> Restarting Advertising");
    BLEDevice::startAdvertising();
  }
};

class CommandCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pChar) override {
    String raw = pChar->getValue();
    raw.trim();
    if (raw.length() == 0) return;

    markDeviceConnected("BLE_WRITE");
    Serial.print("[BLE RX]: ");
    Serial.println(raw);

    // Handle JSON profile create/edit/save (preserve exact case of studentName)
    if (raw.startsWith("{") || raw.startsWith("CFG:{")) {
      String jsonPart = raw.startsWith("CFG:") ? raw.substring(4) : raw;
      StaticJsonDocument<512> doc;
      DeserializationError err = deserializeJson(doc, jsonPart);
      if (!err && doc.is<JsonObject>()) {
        int explicitIdx = -1;
        if (doc.containsKey("profileIdx") && doc["profileIdx"].is<int>()) {
          int v = doc["profileIdx"].as<int>();
          if (v >= 0 && v < 3) explicitIdx = v;
        }
        String errMsg;
        if (applyConfigJson(doc.as<JsonObject>(), explicitIdx, errMsg) >= 0) {
          publishBleProfiles(true);
          bleNotifyPending = true;
        }
      }
      return;
    }

    String rx = raw;
    rx.toUpperCase();

    if (rx == "REQ_SYNC") {
      publishBleProfiles(true);
      bleNotifyPending = true;
      return;
    } else if (rx.startsWith("DEL_PROF:")) {
      int colon = rx.indexOf(':');
      String idxStr = rx.substring(colon + 1);
      idxStr.trim();
      if (idxStr.length() == 1 && idxStr[0] >= '0' && idxStr[0] <= '2') {
        if (deleteProfileSlot((uint8_t)(idxStr[0] - '0'))) {
          publishBleProfiles(true);
        }
      }
    } else if (rx == "STUDY") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      userPausedInAuto = false;
      buttonSessionActive = true;
      clearSensorAlerts();
      setTimerForState(STATE_STUDY);
      if (!isAutoMode) {
        lastPresenceSeenMs = millis();
        studentPresent = true;
      }
      lastSecondTickMs = millis();
      triggerBuzzer(1, 80, 50);
    } else if (rx == "BREAK") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      userPausedInAuto = false;
      clearSensorAlerts();
      setTimerForState(STATE_BREAK);
      lastSecondTickMs = millis();
      triggerBuzzer(1, 80, 50);
    } else if (rx == "MODE") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      clearSensorAlerts();
      bool toBreak = (!isBreakSession && currentState != STATE_BREAK);
      prepareModeStandby(toBreak, true);
      triggerBuzzer(1, 80, 50);
    } else if (rx == "START" || rx == "RESUME") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      userPausedInAuto = false;
      if (currentState == STATE_PAUSED && !isBreakSession) {
        currentState = STATE_STUDY;
        beginStudySessionCalibration();
        if (!isAutoMode) {
          lastPresenceSeenMs = millis();
          studentPresent = true;
        }
        lastSecondTickMs = millis();
        triggerBuzzer(1, 80, 50);
      } else if (currentState == STATE_PAUSED && isBreakSession) {
        currentState = STATE_BREAK;
        lastSecondTickMs = millis();
        triggerBuzzer(1, 80, 50);
      } else if (currentState == STATE_IDLE && isBreakSession) {
        setTimerForState(STATE_BREAK);
        lastSecondTickMs = millis();
        triggerBuzzer(1, 80, 50);
      } else if (currentState == STATE_IDLE || currentState == STATE_PAUSED) {
        handleShortButtonPress();
      }
    } else if (rx == "PAUSE") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      if (currentState == STATE_STUDY || currentState == STATE_BREAK) {
        currentState = STATE_PAUSED;
        userPausedInAuto = isAutoMode;
        triggerBuzzer(1, 80, 50);
      }
    } else if (rx == "TOGGLE" || rx == "DISMISS") {
      handleShortButtonPress();
    } else if (rx == "RESET") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      userPausedInAuto = false;
      clearSensorAlerts();
      setTimerForState(STATE_IDLE);
      triggerBuzzer(1, 90, 50);
    } else if (rx == "MODE_STUDY") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      clearSensorAlerts();
      prepareModeStandby(false, true);
      triggerBuzzer(1, 80, 50);
    } else if (rx == "MODE_BREAK") {
      if (isAutoMode) {
        manualOverrideActive = false;
        manualBuzzerOn = false;
      }
      clearSensorAlerts();
      prepareModeStandby(true, true);
      triggerBuzzer(1, 80, 50);
    } else if (rx == "MODE_AUTO" || rx == "MODE:AUTO") {
      isAutoMode = true;
      manualOverrideActive = false;
      manualBuzzerOn = false;
      userPausedInAuto = false;
      saveSystemStateToPrefs();
      { bool g, b, r; updateLEDs(g, b, r); }
      triggerBuzzer(2, 100, 80);
      publishBleStatus(bleClientConnected);
    } else if (rx == "MODE_MANUAL" || rx == "MODE:MANUAL") {
      isAutoMode = false;
      userPausedInAuto = false;
      clearSensorAlerts();
      saveSystemStateToPrefs();
      { bool g, b, r; updateLEDs(g, b, r); }
      triggerBuzzer(1, 100, 80);
      publishBleStatus(bleClientConnected);
    } else if (rx.startsWith("MANUAL:")) {
      String target = rx.substring(7);
      target.trim();
      target.toLowerCase();
      if (target == "green" || target == "blue" || target == "red" || target == "buzzer") {
        isAutoMode = false;
        userPausedInAuto = false;
        clearSensorAlerts();
        if (!manualOverrideActive) {
          bool g, b, r;
          updateLEDs(g, b, r);
          manualLedGreen = g;
          manualLedBlue = b;
          manualLedRed = r;
          manualOverrideActive = true;
        }
        if (target == "green") manualLedGreen = !manualLedGreen;
        else if (target == "blue") manualLedBlue = !manualLedBlue;
        else if (target == "red") manualLedRed = !manualLedRed;
        else if (target == "buzzer") {
          manualBuzzerOn = !manualBuzzerOn;
          buzzer.beepsRemaining = 0;
          if (!manualBuzzerOn) digitalWrite(PIN_BUZZER, LOW);
        }
        saveSystemStateToPrefs();
      }
    } else if (rx.startsWith("SET_PROF:") || rx.startsWith("PROFILE:")) {
      int colon = rx.indexOf(':');
      String idxStr = rx.substring(colon + 1);
      idxStr.trim();
      if (idxStr.length() == 1 && idxStr[0] >= '0' && idxStr[0] <= '2') {
        activeProfileIdx = (uint8_t)(idxStr[0] - '0');
        if (isAutoMode) {
          manualOverrideActive = false;
          manualBuzzerOn = false;
        }
        userPausedInAuto = false;
        clearSensorAlerts();
        setTimerForState(STATE_IDLE);
        saveSystemStateToPrefs();
        publishBleProfiles(true);
        triggerConfirmBuzzerMs(1050);
      }
    }
    bleNotifyPending = true;
  }
};

// ======================= 6. BUZZER DRIVER =================================
void triggerConfirmBuzzerMs(uint16_t durationMs) {
  if (!isAutoMode && manualOverrideActive && manualBuzzerOn) return;
  buzzer.beepsRemaining = 1;
  buzzer.onDurationMs = durationMs;
  buzzer.offDurationMs = 50;
  buzzer.pinCurrentlyHigh = true;
  buzzer.lastToggleMs = millis();
  digitalWrite(PIN_BUZZER, HIGH);
}

void triggerBuzzer(uint8_t beeps, uint16_t onMs, uint16_t offMs) {
  if (!profiles[activeProfileIdx].buzzerEnabled) return;
  if (!isAutoMode && manualOverrideActive && manualBuzzerOn) return;
  buzzer.beepsRemaining = beeps;
  buzzer.onDurationMs = onMs;
  buzzer.offDurationMs = offMs;
  buzzer.pinCurrentlyHigh = true;
  buzzer.lastToggleMs = millis();
  digitalWrite(PIN_BUZZER, HIGH);
}

void updateBuzzerEngine() {
  // Manual buzzer override when explicitly toggled in Manual Mode
  if (!isAutoMode && manualOverrideActive && manualBuzzerOn) {
    digitalWrite(PIN_BUZZER, HIGH);
    return;
  }

  // If continuous absence alarm is firing during active monitoring, keep buzzer active
  if ((isAutoMode || buttonSessionActive) && !manualOverrideActive &&
      currentState == STATE_STUDY &&
      absenceState == ABSENCE_CONTINUOUS_ALARM &&
      profiles[activeProfileIdx].buzzerEnabled) {
    digitalWrite(PIN_BUZZER, HIGH);
    return;
  }

  if (buzzer.beepsRemaining == 0) {
    digitalWrite(PIN_BUZZER, LOW);
    return;
  }

  unsigned long now = millis();
  if (buzzer.pinCurrentlyHigh) {
    if (now - buzzer.lastToggleMs >= buzzer.onDurationMs) {
      digitalWrite(PIN_BUZZER, LOW);
      buzzer.pinCurrentlyHigh = false;
      buzzer.lastToggleMs = now;
      buzzer.beepsRemaining--;
    }
  } else {
    if (now - buzzer.lastToggleMs >= buzzer.offDurationMs) {
      digitalWrite(PIN_BUZZER, HIGH);
      buzzer.pinCurrentlyHigh = true;
      buzzer.lastToggleMs = now;
    }
  }
}

// ======================= 7. SENSOR SAMPLING & FUSION =======================
float readSingleUltrasonicCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  long duration = pulseIn(PIN_ECHO, HIGH, 12000); // 12ms timeout (~2m max) for snappy straight-cone gating
  if (duration == 0) return 400.0f; // Nothing in range / timeout
  float cm = (float)duration * 0.0343f / 2.0f;
  if (cm < 2.0f || cm > 105.0f) return 400.0f; // Ignore far room walls & distant background objects
  return cm;
}

float readUltrasonicCm() {
  // Take 1 ping per 80ms loop tick so leftover room echoes decay completely before next ping.
  float sample = readSingleUltrasonicCm();
  distMedBuf[distMedIdx] = sample;
  distMedIdx = (distMedIdx + 1) % 5;
  if (distMedCount < 5) distMedCount++;

  // Require >= 4 valid straight-cone echoes out of 5 pings so weak grazing sideways echoes drop cleanly
  float validSorted[5];
  uint8_t validCount = 0;
  for (uint8_t i = 0; i < distMedCount; i++) {
    if (distMedBuf[i] <= 105.0f) {
      validSorted[validCount++] = distMedBuf[i];
    }
  }
  if (distMedCount >= 5 && validCount < 4) {
    return 400.0f;
  }
  if (validCount == 0) {
    return 400.0f;
  }
  for (uint8_t i = 1; i < validCount; i++) {
    float key = validSorted[i];
    int8_t j = (int8_t)i - 1;
    while (j >= 0 && validSorted[j] > key) {
      validSorted[j + 1] = validSorted[j];
      j--;
    }
    validSorted[j + 1] = key;
  }
  return validSorted[validCount / 2];
}

// ======================= 8. BUTTON HANDLING JOURNEY =======================
void clearSensorAlerts() {
  postureState = POSTURE_NORMAL;
  badPostureDebounceMs = 0;
  safeDistanceClearMs = 0;
  if (absenceState != ABSENCE_NORMAL) {
    absenceState = ABSENCE_NORMAL;
    if (!(!isAutoMode && manualOverrideActive && manualBuzzerOn)) {
      digitalWrite(PIN_BUZZER, LOW);
    }
  }
}

// Returns 0 = none, 1 = short press (<600ms on release), 2 = long press (>=600ms on hold)
uint8_t stepButtonDebouncer(ButtonDebouncer& b, bool rawReading, unsigned long now) {
  if (rawReading == b.stableState) {
    b.candidateActive = false;
  } else {
    if (!b.candidateActive || b.candidateLevel != rawReading) {
      b.candidateActive = true;
      b.candidateLevel = rawReading;
      b.candidateSinceMs = now;
    } else if ((now - b.candidateSinceMs) >= BTN_DEBOUNCE_MS) {
      b.stableState = rawReading;
      b.candidateActive = false;
      if (b.stableState == LOW) {
        b.pressStartMs = now;
        b.longPressHandled = false;
        return 0;
      } else {
        if (!b.longPressHandled) {
          return 1;
        }
        return 0;
      }
    }
  }
  if (b.stableState == LOW && !b.longPressHandled &&
      (now - b.pressStartMs) >= BTN_LONG_PRESS_MS) {
    b.longPressHandled = true;
    return 2;
  }
  return 0;
}

void handleShortButtonPress() {
  if (isAutoMode) {
    manualOverrideActive = false;
    manualBuzzerOn = false;
  }

  // HIGHEST PRIORITY 1: Silence manual buzzer in Manual Mode
  if (!isAutoMode && manualBuzzerOn) {
    manualBuzzerOn = false;
    buzzer.beepsRemaining = 0;
    digitalWrite(PIN_BUZZER, LOW);
    bleNotifyPending = true;
    return;
  }

  // HIGHEST PRIORITY 2: Dismiss active absence alarm or continuous buzzer
  if (absenceState != ABSENCE_NORMAL) {
    absenceState = ABSENCE_NORMAL;
    buzzer.beepsRemaining = 0;
    digitalWrite(PIN_BUZZER, LOW);
    buttonSessionActive = true;
    lastPresenceSeenMs = millis();
    studentPresent = true;
    sessionSawPresence = true;
    lastStableIdleDistCm = 400.0f;
    userPausedInAuto = false;
    currentState = STATE_STUDY; // Resume study session with EXACT remaining seconds
    {
      bool g, b, r;
      updateLEDs(g, b, r);
    }
    triggerBuzzer(1, 80, 50);
    bleNotifyPending = true;
    publishBleStatus(bleClientConnected);
    return;
  }

  // PRIORITY 3: Dismiss active posture alert
  if (postureState != POSTURE_NORMAL) {
    postureState = POSTURE_NORMAL;
    badPostureDebounceMs = 0;
    safeDistanceClearMs = 0;
    {
      bool g, b, r;
      updateLEDs(g, b, r);
    }
    triggerBuzzer(1, 80, 50);
    bleNotifyPending = true;
    publishBleStatus(bleClientConnected);
    return;
  }

  // NORMAL MODE TOGGLE: Standby/Paused (Blue LED) <-> Active Sensor Monitoring (Green LED)
  // Works both when connected to app AND when started directly via physical button.
  manualOverrideActive = false;
  manualBuzzerOn = false;
  if (currentState == STATE_IDLE) {
    userPausedInAuto = false;
    if (isBreakSession) {
      setTimerForState(STATE_BREAK);
    } else {
      buttonSessionActive = true;
      setTimerForState(STATE_STUDY);
      lastPresenceSeenMs = millis();
      studentPresent = true;
      sessionSawPresence = true;
      lastStableIdleDistCm = 400.0f;
    }
    lastSecondTickMs = millis();
    triggerBuzzer(1, 80, 50);
    Serial.println("[BTN] Standby (Blue) -> Active Monitoring Mode (Green + Sensors)");
  } else if (currentState == STATE_STUDY) {
    // Active Monitoring (Green) -> Pause / Standby (Blue), save remaining time
    currentState = STATE_PAUSED;
    userPausedInAuto = isAutoMode;
    clearSensorAlerts();
    triggerBuzzer(1, 80, 50);
    Serial.println("[BTN] Active Monitoring -> Paused Standby (Blue)");
  } else if (currentState == STATE_PAUSED) {
    // Paused (Blue) -> Resume Active Monitoring (Green), preserve remaining time
    userPausedInAuto = false;
    currentState = isBreakSession ? STATE_BREAK : STATE_STUDY;
    if (currentState == STATE_STUDY) {
      buttonSessionActive = true;
      beginStudySessionCalibration();
    }
    lastSecondTickMs = millis();
    triggerBuzzer(1, 80, 50);
    Serial.println("[BTN] Paused -> Resumed Active Monitoring (Green)");
  } else if (currentState == STATE_BREAK) {
    // Break -> Return to Standby (Blue)
    buttonSessionActive = false;
    userPausedInAuto = false;
    setTimerForState(STATE_IDLE);
    triggerBuzzer(1, 80, 50);
  }
  {
    bool g, b, r;
    updateLEDs(g, b, r);
  }
  bleNotifyPending = true;
  publishBleStatus(bleClientConnected);
}

void handleLongButtonPress() {
  // Toggle Operating Mode (Auto <-> Manual) unconditionally on long press / toggleMode
  isAutoMode = !isAutoMode;
  userPausedInAuto = false;
  clearSensorAlerts();
  manualOverrideActive = false;
  manualBuzzerOn = false;
  if (isAutoMode && !appConnected && !buttonSessionActive) {
    setTimerForState(STATE_IDLE);
  }
  saveSystemStateToPrefs();
  {
    bool g, b, r;
    updateLEDs(g, b, r);
  }
  triggerBuzzer(2, 160, 100); // 2 confirmation beeps
  bleNotifyPending = true;
  publishBleStatus(bleClientConnected);
  Serial.print("[MODE TOGGLED]: ");
  Serial.println(isAutoMode ? "AUTOMATIC" : "MANUAL");
}

void resetStudySessionCalibration() {
  studyCalibrating = false;
  sessionCalibrated = false;
  studyCalibStartMs = 0;
  studyCalibDistSum = 0.0f;
  studyCalibSampleCount = 0;
  sessionMinPostureCm = (float)profiles[activeProfileIdx].minPostureCm;
  sessionMaxPresenceCm = (float)profiles[activeProfileIdx].maxPresenceCm;
}

void beginStudySessionCalibration() {
  resetStudySessionCalibration();
  studyCalibrating = true;
  studyCalibStartMs = millis();
  clearSensorAlerts();
  studentPresent = true;
  sessionSawPresence = true;
  lastPresenceSeenMs = studyCalibStartMs;
  lastStableIdleDistCm = 400.0f;
  Serial.println("[CALIB] Study Mode started -> Auto-detecting user distance for 5s (alerts muted)...");
}

void prepareModeStandby(bool breakMode, bool preventAutoResume) {
  currentState = STATE_IDLE;
  buttonSessionActive = false;
  isBreakSession = breakMode;
  UserProfile& p = profiles[activeProfileIdx];
  totalSessionSeconds = (breakMode ? p.breakMins : p.studyMins) * 60UL;
  remainingSeconds = totalSessionSeconds;
  sessionSawPresence = false;
  resetStudySessionCalibration();
  userPausedInAuto = preventAutoResume ? isAutoMode : false;
  bleNotifyPending = true;
}

void setTimerForState(SessionState newState) {
  currentState = newState;
  UserProfile& p = profiles[activeProfileIdx];

  if (newState == STATE_IDLE) {
    buttonSessionActive = false;
    isBreakSession = false;
    totalSessionSeconds = p.studyMins * 60UL;
    remainingSeconds = totalSessionSeconds;
    sessionSawPresence = false;
    resetStudySessionCalibration();
  } else if (newState == STATE_STUDY) {
    isBreakSession = false;
    totalSessionSeconds = p.studyMins * 60UL;
    remainingSeconds = totalSessionSeconds;
    beginStudySessionCalibration();
  } else if (newState == STATE_BREAK) {
    isBreakSession = true;
    totalSessionSeconds = p.breakMins * 60UL;
    remainingSeconds = totalSessionSeconds;
    sessionSawPresence = false;
    resetStudySessionCalibration();
  }
  userPausedInAuto = false;
  bleNotifyPending = true;
}

// ======================= 9. LED INDICATION ENGINE =========================
void updateLEDs(bool& outGreen, bool& outBlue, bool& outRed) {
  outGreen = false;
  outBlue  = false;
  outRed   = false;

  if (blueFlickerEdges > 0) {
    outBlue = blueFlickerState;
    digitalWrite(PIN_LED_GREEN, LOW);
    digitalWrite(PIN_LED_BLUE,  outBlue ? HIGH : LOW);
    digitalWrite(PIN_LED_RED,   LOW);
    return;
  }

  if (!profiles[activeProfileIdx].ledEnabled && !manualOverrideActive) {
    digitalWrite(PIN_LED_GREEN, LOW);
    digitalWrite(PIN_LED_BLUE,  LOW);
    digitalWrite(PIN_LED_RED,   LOW);
    return;
  }

  if (!isAutoMode && manualOverrideActive) {
    outGreen = manualLedGreen;
    outBlue  = manualLedBlue;
    outRed   = manualLedRed;
  } else if ((isAutoMode && !appConnected && !buttonSessionActive) || currentState == STATE_IDLE || currentState == STATE_PAUSED || currentState == STATE_BREAK) {
    // Standby / Paused / Break: BLUE LED ON
    outBlue  = true;
    outGreen = false;
    outRed   = false;
  } else if (currentState == STATE_STUDY) {
    if (absenceState == ABSENCE_STAGE_WARNING || absenceState == ABSENCE_CONTINUOUS_ALARM) {
      // Absence Warning (5s) or Continuous Alarm: RED LED ON
      outRed   = true;
      outGreen = false;
      outBlue  = false;
    } else if (absenceState == ABSENCE_STAGE_GRACE) {
      // 3s grace gap: Red OFF, Green OFF
      outRed   = false;
      outGreen = false;
      outBlue  = false;
    } else if (postureState == POSTURE_WARNING_ACTIVE) {
      // Posture Alert (3s): RED LED ON
      outRed   = true;
      outGreen = false;
      outBlue  = false;
    } else if (postureState == POSTURE_WAITING_CLEARANCE) {
      // Clearance wait: Red OFF, Green OFF
      outRed   = false;
      outGreen = false;
      outBlue  = false;
    } else if (isAutoMode && !studentPresent) {
      // Never light Green LED in Auto Mode while nobody is present
      outBlue  = true;
      outGreen = false;
      outRed   = false;
    } else {
      // Optimal studying with active connection & presence: GREEN LED ON!
      outGreen = true;
      outBlue  = false;
      outRed   = false;
    }
  }

  digitalWrite(PIN_LED_GREEN, outGreen ? HIGH : LOW);
  digitalWrite(PIN_LED_BLUE,  outBlue  ? HIGH : LOW);
  digitalWrite(PIN_LED_RED,   outRed   ? HIGH : LOW);
}

// ======================= 10. PREFERENCES & FLASH STORAGE ===================
UserProfile cachedSavedProfiles[3];
uint8_t cachedActiveIdx = 255;
bool cachedAutoMode = false;
bool prefsCacheInitialized = false;

bool isLegacyDummyName(const String& n) {
  return n.equalsIgnoreCase("Aarav") || n.equalsIgnoreCase("Priya") ||
         n.equalsIgnoreCase("Rohan") || n.equalsIgnoreCase("Meera");
}

bool isDefaultSlotName(uint8_t idx, const String& n) {
  String defName = (idx == 0) ? "Student" : ("Profile " + String(idx + 1));
  return n.equalsIgnoreCase(defName);
}

String truncateUtf8(const String& s, size_t maxBytes) {
  if (s.length() <= maxBytes) return s;
  size_t cut = maxBytes;
  size_t i = cut;
  while (i > 0 && (((uint8_t)s[i - 1]) & 0xC0) == 0x80) {
    i--;
  }
  if (i == 0) return "";
  uint8_t lead = (uint8_t)s[i - 1];
  size_t expectedLen = 1;
  if ((lead & 0x80) == 0x00)      expectedLen = 1;
  else if ((lead & 0xE0) == 0xC0) expectedLen = 2;
  else if ((lead & 0xF0) == 0xE0) expectedLen = 3;
  else if ((lead & 0xF8) == 0xF0) expectedLen = 4;
  else return s.substring(0, i - 1);

  if (cut - (i - 1) < expectedLen) {
    cut = i - 1;
  } else {
    cut = (i - 1) + expectedLen;
  }
  return s.substring(0, cut);
}

bool profilesEqual(const UserProfile& a, const UserProfile& b) {
  return a.configured == b.configured &&
         a.name == b.name &&
         a.studyMins == b.studyMins &&
         a.breakMins == b.breakMins &&
         a.minPostureCm == b.minPostureCm &&
         a.maxPresenceCm == b.maxPresenceCm &&
         a.postureAlertEnabled == b.postureAlertEnabled &&
         a.buzzerEnabled == b.buzzerEnabled &&
         a.ledEnabled == b.ledEnabled &&
         a.studiedSecsToday == b.studiedSecsToday;
}

void saveProfileToPrefs(uint8_t idx) {
  if (idx >= 3) return;
  if (prefsCacheInitialized && profilesEqual(profiles[idx], cachedSavedProfiles[idx])) {
    return; // Dirty-check: avoid redundant flash writes
  }
  if (!prefs.begin("studymon", false)) return;
  String prefix = "p" + String(idx) + "_";
  const UserProfile& cur = profiles[idx];
  const UserProfile& prev = cachedSavedProfiles[idx];

  if (!prefsCacheInitialized || cur.configured != prev.configured)                  prefs.putBool((prefix + "cfg").c_str(), cur.configured);
  if (!prefsCacheInitialized || cur.name != prev.name)                              prefs.putString((prefix + "name").c_str(), cur.name);
  if (!prefsCacheInitialized || cur.studyMins != prev.studyMins)                    prefs.putUShort((prefix + "studyM").c_str(), cur.studyMins);
  if (!prefsCacheInitialized || cur.breakMins != prev.breakMins)                    prefs.putUShort((prefix + "breakM").c_str(), cur.breakMins);
  if (!prefsCacheInitialized || cur.minPostureCm != prev.minPostureCm)              prefs.putUShort((prefix + "minCm").c_str(), cur.minPostureCm);
  if (!prefsCacheInitialized || cur.maxPresenceCm != prev.maxPresenceCm)            prefs.putUShort((prefix + "maxCm").c_str(), cur.maxPresenceCm);
  if (!prefsCacheInitialized || cur.postureAlertEnabled != prev.postureAlertEnabled) prefs.putBool((prefix + "posEn").c_str(), cur.postureAlertEnabled);
  if (!prefsCacheInitialized || cur.buzzerEnabled != prev.buzzerEnabled)            prefs.putBool((prefix + "buzzer").c_str(), cur.buzzerEnabled);
  if (!prefsCacheInitialized || cur.ledEnabled != prev.ledEnabled)                  prefs.putBool((prefix + "ledEn").c_str(), cur.ledEnabled);
  if (!prefsCacheInitialized || cur.studiedSecsToday != prev.studiedSecsToday)      prefs.putUInt((prefix + "secs").c_str(), cur.studiedSecsToday);
  prefs.end();
  cachedSavedProfiles[idx] = profiles[idx];
}

void loadAllProfilesFromPrefs() {
  if (!prefs.begin("studymon", false)) return;
  activeProfileIdx = prefs.getUChar("activeIdx", 0);
  if (activeProfileIdx >= 3) activeProfileIdx = 0;
  if (!prefs.getBool("autoModeV3", false)) {
    isAutoMode = true;
    prefs.putBool("autoMode", true);
    prefs.putBool("autoModeV3", true);
  } else {
    isAutoMode = prefs.getBool("autoMode", true);
  }
  bool applyStraightMigration = !prefs.getBool("straightV1", false);
  if (applyStraightMigration) {
    prefs.putBool("straightV1", true);
  }

  for (uint8_t i = 0; i < 3; i++) {
    String prefix = "p" + String(i) + "_";
    String defName = (i == 0) ? "Student" : ("Profile " + String(i + 1));
    String savedName = prefs.getString((prefix + "name").c_str(), defName);
    bool wasLegacyDummy = (savedName.length() == 0 || isLegacyDummyName(savedName));
    if (wasLegacyDummy) {
      savedName = defName;
      prefs.putString((prefix + "name").c_str(), defName);
      prefs.putBool((prefix + "cfg").c_str(), false);
    }
    bool hasCustomDefault = !wasLegacyDummy && !isDefaultSlotName(i, savedName);
    bool cfg = prefs.getBool((prefix + "cfg").c_str(), hasCustomDefault);
    if (wasLegacyDummy) cfg = false;

    profiles[i].configured = cfg;
    profiles[i].name = savedName;
    profiles[i].studyMins = constrain(prefs.getUShort((prefix + "studyM").c_str(), 25), 1, 180);
    profiles[i].breakMins = constrain(prefs.getUShort((prefix + "breakM").c_str(), 5), 1, 60);
    profiles[i].minPostureCm = constrain(prefs.getUShort((prefix + "minCm").c_str(), 30), 10, 80);
    uint16_t loadedMaxCm = constrain(prefs.getUShort((prefix + "maxCm").c_str(), 65), 25, 100);
    if (applyStraightMigration && loadedMaxCm > 65) {
      loadedMaxCm = 65;
      prefs.putUShort((prefix + "maxCm").c_str(), 65);
    }
    profiles[i].maxPresenceCm = loadedMaxCm;
    profiles[i].postureAlertEnabled = prefs.getBool((prefix + "posEn").c_str(), true);
    profiles[i].buzzerEnabled = prefs.getBool((prefix + "buzzer").c_str(), true);
    profiles[i].ledEnabled = prefs.getBool((prefix + "ledEn").c_str(), true);
    profiles[i].studiedSecsToday = prefs.getUInt((prefix + "secs").c_str(), 0);
    cachedSavedProfiles[i] = profiles[i];
  }
  prefs.end();
  cachedActiveIdx = activeProfileIdx;
  cachedAutoMode = isAutoMode;
  prefsCacheInitialized = true;
}

int applyConfigJson(const JsonObject& doc, int explicitIdx, String& outErr) {
  if (explicitIdx < 0) {
    if (doc.containsKey("profileIdx") && doc["profileIdx"].is<int>()) {
      int v = doc["profileIdx"].as<int>();
      if (v >= 0 && v < 3) explicitIdx = v;
    } else if (doc.containsKey("p") && doc["p"].is<int>()) {
      int v = doc["p"].as<int>();
      if (v >= 0 && v < 3) explicitIdx = v;
    }
  }
  uint8_t targetIdx = (explicitIdx >= 0 && explicitIdx < 3) ? (uint8_t)explicitIdx : activeProfileIdx;
  bool hasExplicitIdx = (explicitIdx >= 0 && explicitIdx < 3);

  String incomingName = "";
  const char* nameKey = doc.containsKey("studentName") ? "studentName" : (doc.containsKey("n") ? "n" : nullptr);
  if (nameKey) {
    if (!doc[nameKey].is<const char*>()) {
      outErr = "Invalid studentName";
      return -1;
    }
    incomingName = String(doc[nameKey].as<const char*>());
    incomingName.trim();
    incomingName = truncateUtf8(incomingName, 32);
    if (incomingName.length() > 0 && isLegacyDummyName(incomingName)) {
      outErr = "Legacy placeholder name rejected";
      return -1;
    }
  }

  if ((doc.containsKey("studyDurationMins") && !doc["studyDurationMins"].is<int>()) ||
      (doc.containsKey("s") && !doc["s"].is<int>()) ||
      (doc.containsKey("breakDurationMins") && !doc["breakDurationMins"].is<int>()) ||
      (doc.containsKey("b") && !doc["b"].is<int>()) ||
      (doc.containsKey("minPostureDistCm") && !doc["minPostureDistCm"].is<int>()) ||
      (doc.containsKey("cm") && !doc["cm"].is<int>())) {
    outErr = "Invalid numeric config value";
    return -1;
  }
  auto isValidBoolish = [&](const char* k) {
    return !doc.containsKey(k) || doc[k].is<bool>() || doc[k].is<int>();
  };
  if (!isValidBoolish("postureAlertEnabled") || !isValidBoolish("pa") ||
      !isValidBoolish("buzzerEnabled") || !isValidBoolish("bz") ||
      !isValidBoolish("ledEnabled") || !isValidBoolish("ld")) {
    outErr = "Invalid boolean config value";
    return -1;
  }

  if (incomingName.length() > 0) {
    if (!hasExplicitIdx) {
      int matchIdx = -1;
      for (uint8_t i = 0; i < 3; i++) {
        if (profiles[i].configured && profiles[i].name.equalsIgnoreCase(incomingName)) {
          matchIdx = i;
          break;
        }
      }
      if (matchIdx != -1) {
        targetIdx = (uint8_t)matchIdx;
      } else if (profiles[targetIdx].configured) {
        for (uint8_t i = 0; i < 3; i++) {
          if (!profiles[i].configured) {
            targetIdx = i;
            break;
          }
        }
      }
    }
    if (!profiles[targetIdx].configured || !profiles[targetIdx].name.equalsIgnoreCase(incomingName)) {
      if (!profiles[targetIdx].name.equalsIgnoreCase(incomingName)) {
        profiles[targetIdx].studiedSecsToday = 0;
      }
    }
    profiles[targetIdx].name = incomingName;
  }

  activeProfileIdx = targetIdx;
  UserProfile& target = profiles[activeProfileIdx];
  uint16_t prevStudyMins = target.studyMins;
  uint16_t prevBreakMins = target.breakMins;
  target.configured = true;
  if (doc.containsKey("studyDurationMins"))   target.studyMins = constrain(doc["studyDurationMins"].as<int>(), 1, 180);
  else if (doc.containsKey("s"))              target.studyMins = constrain(doc["s"].as<int>(), 1, 180);

  if (doc.containsKey("breakDurationMins"))   target.breakMins = constrain(doc["breakDurationMins"].as<int>(), 1, 60);
  else if (doc.containsKey("b"))              target.breakMins = constrain(doc["b"].as<int>(), 1, 60);

  if (doc.containsKey("minPostureDistCm"))    target.minPostureCm = constrain(doc["minPostureDistCm"].as<int>(), 10, 80);
  else if (doc.containsKey("cm"))             target.minPostureCm = constrain(doc["cm"].as<int>(), 10, 80);

  auto readBoolish = [&](const char* longKey, const char* shortKey, bool& dest) {
    if (doc.containsKey(longKey)) dest = doc[longKey].is<bool>() ? doc[longKey].as<bool>() : (doc[longKey].as<int>() != 0);
    else if (doc.containsKey(shortKey)) dest = doc[shortKey].is<bool>() ? doc[shortKey].as<bool>() : (doc[shortKey].as<int>() != 0);
  };
  readBoolish("postureAlertEnabled", "pa", target.postureAlertEnabled);
  readBoolish("buzzerEnabled", "bz", target.buzzerEnabled);
  readBoolish("ledEnabled", "ld", target.ledEnabled);

  saveProfileToPrefs(activeProfileIdx);
  saveSystemStateToPrefs();
  if (currentState == STATE_IDLE ||
      (currentState == STATE_PAUSED && (target.studyMins != prevStudyMins || target.breakMins != prevBreakMins))) {
    prepareModeStandby(isBreakSession, userPausedInAuto);
  }
  triggerConfirmBuzzerMs(1050);
  return activeProfileIdx;
}

bool deleteProfileSlot(uint8_t idx) {
  if (idx >= 3) return false;
  String defName = (idx == 0) ? "Student" : ("Profile " + String(idx + 1));
  profiles[idx] = {false, defName, 25, 5, 30, 65, true, true, true, 0};
  saveProfileToPrefs(idx);
  if (activeProfileIdx == idx) {
    activeProfileIdx = 0;
    for (uint8_t i = 0; i < 3; i++) {
      if (profiles[i].configured) {
        activeProfileIdx = i;
        break;
      }
    }
  }
  saveSystemStateToPrefs();
  clearSensorAlerts();
  setTimerForState(STATE_IDLE);
  triggerConfirmBuzzerMs(1050);
  return true;
}

void saveSystemStateToPrefs() {
  if (prefsCacheInitialized && cachedActiveIdx == activeProfileIdx && cachedAutoMode == isAutoMode) {
    return; // Dirty-check
  }
  if (!prefs.begin("studymon", false)) return;
  if (!prefsCacheInitialized || cachedActiveIdx != activeProfileIdx) prefs.putUChar("activeIdx", activeProfileIdx);
  if (!prefsCacheInitialized || cachedAutoMode != isAutoMode)        prefs.putBool("autoMode", isAutoMode);
  prefs.end();
  cachedActiveIdx = activeProfileIdx;
  cachedAutoMode = isAutoMode;
}

// ======================= 11. EMBEDDED WEB SERVER ===========================
const char* getStateString(SessionState s) {
  switch (s) {
    case STATE_IDLE:   return "STANDBY";
    case STATE_STUDY:  return "STUDYING";
    case STATE_PAUSED: return "PAUSED";
    case STATE_BREAK:  return "BREAK";
    default:           return "STANDBY";
  }
}

void sendCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type, Accept");
  server.sendHeader("Access-Control-Allow-Private-Network", "true");
}

String buildStatusJson() {
  bool ledG, ledB, ledR;
  updateLEDs(ledG, ledB, ledR);
  UserProfile& activeP = profiles[activeProfileIdx];
  const char* ledCol = ledR ? "red" : (ledB ? "blue" : (ledG ? "green" : "off"));
  bool buzzNow = (!isAutoMode && manualOverrideActive)
                 ? manualBuzzerOn
                 : ((isAutoMode || buttonSessionActive) && !manualOverrideActive && currentState == STATE_STUDY && absenceState == ABSENCE_CONTINUOUS_ALARM && activeP.buzzerEnabled);

  DynamicJsonDocument doc(sizeof(void*) > 4 ? 4096 : 2048);
  uint8_t profCount = countConfiguredProfiles();
  doc["appConnected"] = appConnected;
  doc["profileCount"] = profCount;
  doc["activeProfile"] = activeProfileIdx;
  doc["autoMode"] = isAutoMode;
  doc["manualOverride"] = manualOverrideActive;
  doc["state"] = (int)currentState;
  doc["stateStr"] = getStateString(currentState);
  doc["timerRunning"] = (currentState == STATE_STUDY || currentState == STATE_BREAK);
  doc["timerMode"] = (currentState == STATE_BREAK || isBreakSession) ? "break" : "study";
  doc["remainingSecs"] = remainingSeconds;
  doc["timeLeftSec"] = remainingSeconds;
  doc["totalSecs"] = totalSessionSeconds;
  doc["totalSessionSec"] = totalSessionSeconds;
  doc["distanceCm"] = roundf(liveDistanceCm * 10.0f) / 10.0f;
  doc["pirMotion"] = livePirMotion;
  doc["studentPresent"] = studentPresent;
  doc["pirPresent"] = studentPresent;
  doc["postureAlert"] = (postureState == POSTURE_WARNING_ACTIVE);
  doc["postureWaitingClearance"] = (postureState == POSTURE_WAITING_CLEARANCE);
  doc["absenceWarning"] = (absenceState == ABSENCE_STAGE_WARNING);
  doc["continuousAlarm"] = (absenceState == ABSENCE_CONTINUOUS_ALARM);
  doc["bleConnected"] = bleClientConnected;
  doc["ledColor"] = ledCol;
  doc["ledGreen"] = ledG;
  doc["ledBlue"] = ledB;
  doc["ledRed"] = ledR;
  doc["buzzerActive"] = buzzNow;
  doc["studentName"] = activeP.configured ? activeP.name : "";
  doc["studyDurationMins"] = activeP.studyMins;
  doc["breakDurationMins"] = activeP.breakMins;
  doc["minPostureDistCm"] = activeP.minPostureCm;
  doc["postureAlertEnabled"] = activeP.postureAlertEnabled;
  doc["buzzerEnabled"] = activeP.buzzerEnabled;
  doc["ledEnabled"] = activeP.ledEnabled;
  doc["studiedMinsToday"] = activeP.studiedSecsToday / 60;
  doc["calibCalibrating"] = studyCalibrating;
  doc["calibLocked"] = sessionCalibrated;
  doc["calibBaselineCm"] = (sessionCalibrated && calibratedBaselineCm > 0.0f) ? (roundf(calibratedBaselineCm * 10.0f) / 10.0f) : -1.0f;
  doc["sessionMinPostureCm"] = roundf(sessionMinPostureCm * 10.0f) / 10.0f;
  doc["sessionMaxPresenceCm"] = roundf(sessionMaxPresenceCm * 10.0f) / 10.0f;

  JsonArray arr = doc.createNestedArray("profiles");
  for (int i = 0; i < 3; i++) {
    JsonObject obj = arr.createNestedObject();
    obj["idx"] = i;
    obj["configured"] = profiles[i].configured;
    obj["name"] = profiles[i].configured ? profiles[i].name : "";
    obj["studyM"] = profiles[i].studyMins;
    obj["breakM"] = profiles[i].breakMins;
    obj["minCm"] = profiles[i].minPostureCm;
    obj["postureAlert"] = profiles[i].postureAlertEnabled;
    obj["buzzer"] = profiles[i].buzzerEnabled;
    obj["led"] = profiles[i].ledEnabled;
    obj["studiedM"] = profiles[i].studiedSecsToday / 60;
  }

  String json;
  json.reserve(1280);
  serializeJson(doc, json);
  return json;
}

const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1">
  <title>StudySense Dashboard</title>
  <style>
    :root {
      --bg:#080c14; --card:#0f172a; --border:#1e293b; --text:#f8fafc; --muted:#94a3b8;
      --cyan:#06b6d4; --green:#10b981; --blue:#3b82f6; --red:#f43f5e; --amber:#f59e0b;
    }
    *{box-sizing:border-box;margin:0;padding:0;}
    body{font-family:-apple-system,BlinkMacSystemFont,sans-serif;background:var(--bg);color:var(--text);padding:14px;max-width:480px;margin:auto;}
    .top-bar{display:flex;justify-content:space-between;align-items:center;margin-bottom:12px;padding-bottom:10px;border-bottom:1px solid var(--border);}
    .brand{font-size:1.15rem;font-weight:800;color:#fff;}
    .badge{font-size:0.75rem;padding:3px 8px;border-radius:20px;font-weight:600;background:rgba(6,182,212,0.15);color:var(--cyan);border:1px solid rgba(6,182,212,0.3);}
    .card{background:var(--card);border:1px solid var(--border);border-radius:12px;padding:14px;margin-bottom:12px;box-shadow:0 4px 14px rgba(0,0,0,0.3);}
    .timer-wrap{text-align:center;padding:18px;}
    .timer-digits{font-size:3rem;font-weight:800;font-variant-numeric:tabular-nums;letter-spacing:-1px;margin:6px 0;}
    .state-pill{display:inline-block;padding:3px 12px;border-radius:20px;font-size:0.75rem;font-weight:700;text-transform:uppercase;background:rgba(59,130,246,0.15);color:var(--blue);border:1px solid rgba(59,130,246,0.3);}
    .btn-row{display:flex;gap:8px;justify-content:center;margin-top:12px;}
    .btn{padding:9px 16px;border-radius:8px;font-weight:700;font-size:0.85rem;cursor:pointer;border:none;transition:all 0.15s;}
    .btn-primary{background:var(--cyan);color:#fff;}
    .btn-sec{background:var(--border);color:var(--text);}
    .btn-danger{background:var(--red);color:#fff;}
    .grid-2{display:grid;grid-template-columns:1fr 1fr;gap:8px;}
    .stat-box{background:rgba(15,23,42,0.7);padding:10px;border-radius:8px;border:1px solid rgba(255,255,255,0.05);}
    .stat-label{font-size:0.7rem;color:var(--muted);text-transform:uppercase;}
    .stat-val{font-size:1.05rem;font-weight:800;margin-top:2px;}
    .leds-row{display:flex;justify-content:space-around;padding:10px 0;}
    .led-item{display:flex;flex-direction:column;align-items:center;gap:4px;font-size:0.75rem;color:var(--muted);}
    .led-dot{width:16px;height:16px;border-radius:50%;background:#1e293b;border:2px solid #334155;}
    .led-green.active{background:var(--green);box-shadow:0 0 12px var(--green);border-color:#34d399;}
    .led-blue.active{background:var(--blue);box-shadow:0 0 12px var(--blue);border-color:#60a5fa;}
    .led-red.active{background:var(--red);box-shadow:0 0 12px var(--red);border-color:#fb7185;}
    .alarm-banner{background:rgba(244,63,94,0.15);border:1px solid var(--red);padding:10px;border-radius:8px;margin-bottom:12px;text-align:center;display:none;}
    .alarm-title{color:var(--red);font-weight:800;font-size:0.9rem;}
  </style>
</head>
<body>
  <div class="top-bar">
    <div class="brand">StudySense <span id="connPill" class="badge" style="margin-left:6px;background:rgba(16,185,129,0.15);color:var(--green);border-color:rgba(16,185,129,0.3)">CONNECTED</span></div>
    <div class="badge" id="modeBadge">MANUAL MODE</div>
  </div>

  <div class="card" id="profileBarCard">
    <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:8px;">
      <span class="stat-label">Hardware NVS Profiles</span>
      <button class="btn btn-sec" style="padding:5px 10px;font-size:0.75rem;" onclick="openProfForm()">+ Add Profile</button>
    </div>
    <div id="profList" style="display:flex;flex-wrap:wrap;gap:6px;"></div>
    <div id="profForm" style="display:none;margin-top:10px;padding-top:10px;border-top:1px solid var(--border);">
      <input id="pName" placeholder="Student Name" style="width:100%;padding:8px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:#fff;margin-bottom:6px;">
      <div class="grid-2" style="margin-bottom:8px;">
        <input id="pStudy" type="number" min="1" max="180" value="25" placeholder="Study (min)" style="width:100%;padding:8px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:#fff;">
        <input id="pBreak" type="number" min="1" max="60" value="5" placeholder="Break (min)" style="width:100%;padding:8px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:#fff;">
      </div>
      <div style="display:flex;gap:8px;">
        <button class="btn btn-primary" style="flex:1;" onclick="saveProf()">Save to ESP32</button>
        <button class="btn btn-sec" onclick="document.getElementById('profForm').style.display='none'">Cancel</button>
      </div>
    </div>
  </div>

  <div class="alarm-banner" id="alarmBox">
    <div class="alarm-title" id="alarmMsg">⚠️ ALARM ACTIVE</div>
    <button class="btn btn-danger" style="margin-top:6px;" onclick="sendCmd('dismiss')">DISMISS ALARM (RESUME STUDY)</button>
  </div>

  <div class="card timer-wrap">
    <div class="state-pill" id="stateLabel">STANDBY</div>
    <div class="timer-digits" id="timerDisplay">25:00</div>
    <div style="font-size:0.8rem;color:var(--muted)" id="studentLabel">Waiting for Profile...</div>
    <div class="btn-row">
      <button class="btn btn-primary" id="mainBtn" onclick="sendCmd('startPause')">Start / Pause</button>
      <button class="btn btn-sec" onclick="sendCmd('toggleMode')">Toggle Mode</button>
    </div>
  </div>

  <div class="card">
    <div class="grid-2">
      <div class="stat-box">
        <div class="stat-label">Distance (HC-SR04)</div>
        <div class="stat-val" id="distVal">-- cm</div>
      </div>
      <div class="stat-box">
        <div class="stat-label">PIR Presence</div>
        <div class="stat-val" id="pirVal">--</div>
      </div>
      <div class="stat-box">
        <div class="stat-label">Posture Status</div>
        <div class="stat-val" id="postureVal">--</div>
      </div>
      <div class="stat-box">
        <div class="stat-label">Studied Today</div>
        <div class="stat-val" id="studiedVal">-- mins</div>
      </div>
    </div>

    <div class="leds-row" style="margin-top:10px;">
      <div class="led-item" style="cursor:pointer" onclick="manualToggle('green')"><div class="led-dot led-green" id="dotG"></div><span>Green (26)</span></div>
      <div class="led-item" style="cursor:pointer" onclick="manualToggle('blue')"><div class="led-dot led-blue" id="dotB"></div><span>Blue (25)</span></div>
      <div class="led-item" style="cursor:pointer" onclick="manualToggle('red')"><div class="led-dot led-red" id="dotR"></div><span>Red (33)</span></div>
      <div class="led-item" style="cursor:pointer" onclick="manualToggle('buzzer')"><div class="led-dot" id="dotZ"></div><span>Buzzer (23)</span></div>
    </div>
  </div>

  <script>
    let autoPrompted = false;
    function fmt(s){const m=Math.floor(s/60),sc=s%60;return String(m).padStart(2,'0')+':'+String(sc).padStart(2,'0');}
    function openProfForm(){document.getElementById('profForm').style.display='block';}
    async function saveProf(){
      const name=document.getElementById('pName').value.trim();
      if(!name) return alert('Enter a profile name');
      const study=parseInt(document.getElementById('pStudy').value,10)||25;
      const brk=parseInt(document.getElementById('pBreak').value,10)||5;
      await fetch('/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({studentName:name,studyDurationMins:study,breakDurationMins:brk})});
      document.getElementById('profForm').style.display='none';
      document.getElementById('pName').value='';
      update();
    }
    async function switchProf(idx){await fetch('/config?profileIdx='+idx,{method:'POST'});update();}
    async function update(){
      try{
        const r=await fetch('/api/status');
        const d=await r.json();
        document.getElementById('timerDisplay').innerText=fmt(d.remainingSecs);
        document.getElementById('stateLabel').innerText=d.stateStr;
        document.getElementById('modeBadge').innerText=d.autoMode?'AUTO MODE':'MANUAL MODE';
        document.getElementById('studentLabel').innerText=d.studentName?('Active: '+d.studentName):'No Profile Selected';
        const list=document.getElementById('profList');
        const configured=(d.profiles||[]).filter(p=>p.configured);
        list.innerHTML=configured.length?configured.map(p=>`<button class="btn ${p.idx===d.activeProfile?'btn-primary':'btn-sec'}" style="padding:6px 10px;font-size:0.75rem;" onclick="switchProf(${p.idx})">${p.name}</button>`).join(''):'<span style="font-size:0.75rem;color:var(--amber)">No profile stored yet — create one below</span>';
        if(!configured.length && !autoPrompted){autoPrompted=true;openProfForm();}
        document.getElementById('distVal').innerText=d.distanceCm.toFixed(1)+' cm';
        document.getElementById('pirVal').innerText=d.studentPresent?(d.pirMotion?'Moving':'Present'):'Away';
        document.getElementById('pirVal').style.color=d.studentPresent?'var(--green)':'var(--amber)';
        document.getElementById('studiedVal').innerText=d.studiedMinsToday+' mins';

        const pEl=document.getElementById('postureVal');
        if(d.postureAlert){
          pEl.innerText='TOO CLOSE!'; pEl.style.color='var(--red)';
        } else if(d.postureWaitingClearance){
          pEl.innerText='Awaiting Safe Dist'; pEl.style.color='var(--amber)';
        } else {
          pEl.innerText=d.studentPresent?'Optimal Posture':'--'; pEl.style.color='var(--green)';
        }

        const box=document.getElementById('alarmBox');
        if(d.continuousAlarm){
          box.style.display='block';
          document.getElementById('alarmMsg').innerText='🚨 CONTINUOUS ABSENCE ALARM!';
        } else if(d.absenceWarning){
          box.style.display='block';
          document.getElementById('alarmMsg').innerText='⚠️ Student Absence Warning (Timer Paused)';
        } else if(d.postureAlert){
          box.style.display='block';
          document.getElementById('alarmMsg').innerText='⚠️ Posture Warning: Sit Back!';
        } else {
          box.style.display='none';
        }

        document.getElementById('dotG').className='led-dot led-green'+(d.ledGreen?' active':'');
        document.getElementById('dotB').className='led-dot led-blue'+(d.ledBlue?' active':'');
        document.getElementById('dotR').className='led-dot led-red'+(d.ledRed?' active':'');
        document.getElementById('dotZ').style.background=d.buzzerActive?'var(--amber)':'#1e293b';
      }catch(e){}
    }
    async function sendCmd(act){
      await fetch('/api/cmd?action='+act);
      update();
    }
    async function manualToggle(target){
      await fetch('/manual?autoMode=0&toggle='+target,{method:'POST'});
      update();
    }
    setInterval(update, 500);
    update();
  </script>
</body>
</html>
)rawliteral";

void setupWebServer() {
  auto handleOptions = []() {
    sendCorsHeaders();
    server.send(204);
  };

  server.on("/", HTTP_OPTIONS, handleOptions);
  server.on("/", HTTP_GET, []() {
    sendCorsHeaders();
    server.send_P(200, "text/html", INDEX_HTML);
  });

  server.on("/connect", HTTP_OPTIONS, handleOptions);
  server.on("/connect", HTTP_POST, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP_CONNECT");
    publishBleProfiles(bleClientConnected);
    server.send(200, "application/json", buildStatusJson());
  });
  server.on("/connect", HTTP_GET, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP_CONNECT");
    publishBleProfiles(bleClientConnected);
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/disconnect", HTTP_OPTIONS, handleOptions);
  server.on("/disconnect", HTTP_POST, []() {
    sendCorsHeaders();
    appConnected = false;
    bleClientConnected = false;
    lastHttpActivityMs = 0;
    clearSensorAlerts();
    setTimerForState(STATE_IDLE);
    bleNotifyPending = true;
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/api/status", HTTP_OPTIONS, handleOptions);
  server.on("/api/status", HTTP_GET, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/status", HTTP_OPTIONS, handleOptions);
  server.on("/status", HTTP_GET, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/api/cmd", HTTP_OPTIONS, handleOptions);
  server.on("/api/cmd", HTTP_GET, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    if (server.hasArg("action")) {
      String act = server.arg("action");
      if (act == "startPause" || act == "dismiss") {
        handleShortButtonPress();
      } else if (act == "toggleMode") {
        handleLongButtonPress();
      } else if (act == "reset") {
        if (isAutoMode) {
          manualOverrideActive = false;
          manualBuzzerOn = false;
        }
        userPausedInAuto = false;
        clearSensorAlerts();
        setTimerForState(STATE_IDLE);
      }
      bleNotifyPending = true;
    }
    server.send(200, "application/json", "{\"status\":\"ok\"}");
  });

  server.on("/timer", HTTP_OPTIONS, handleOptions);
  server.on("/timer", HTTP_POST, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    String action = "";
    String mode   = "";
    if (server.hasArg("action")) {
      action = server.arg("action");
      action.trim();
      action.toLowerCase();
      if (action.length() == 0) {
        server.send(400, "application/json", "{\"error\":\"Invalid timer action\"}");
        return;
      }
    }
    if (server.hasArg("mode")) {
      mode = server.arg("mode");
      mode.trim();
      mode.toLowerCase();
      if (mode != "study" && mode != "break") {
        server.send(400, "application/json", "{\"error\":\"Invalid timer mode\"}");
        return;
      }
    }

    String body   = server.arg("plain");
    if (body.length() > 0) {
      StaticJsonDocument<(sizeof(void*) > 4 ? 512 : 256)> doc;
      DeserializationError err = deserializeJson(doc, body);
      if (err || !doc.is<JsonObject>()) {
        server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
        return;
      }
      if (doc.containsKey("action")) {
        if (!doc["action"].is<const char*>()) {
          server.send(400, "application/json", "{\"error\":\"Invalid timer action\"}");
          return;
        }
        String jsonAction = String(doc["action"].as<const char*>());
        jsonAction.trim();
        jsonAction.toLowerCase();
        if (jsonAction.length() == 0) {
          server.send(400, "application/json", "{\"error\":\"Invalid timer action\"}");
          return;
        }
        bool validJsonAction = (jsonAction == "start" || jsonAction == "pause" || jsonAction == "study" ||
                                jsonAction == "break" || jsonAction == "mode"  || jsonAction == "reset" ||
                                jsonAction == "toggle" || jsonAction == "dismiss");
        if (!validJsonAction) {
          server.send(400, "application/json", "{\"error\":\"Unknown timer action\"}");
          return;
        }
        if (action.length() == 0) action = jsonAction;
      }
      if (doc.containsKey("mode")) {
        if (!doc["mode"].is<const char*>()) {
          server.send(400, "application/json", "{\"error\":\"Invalid timer mode\"}");
          return;
        }
        String jsonMode = String(doc["mode"].as<const char*>());
        jsonMode.trim();
        jsonMode.toLowerCase();
        if (jsonMode != "study" && jsonMode != "break") {
          server.send(400, "application/json", "{\"error\":\"Invalid timer mode\"}");
          return;
        }
        if (mode.length() == 0) mode = jsonMode;
      }
    }

    bool validAction = (action == "start" || action == "pause" || action == "study" ||
                        action == "break" || action == "mode"  || action == "reset" ||
                        action == "toggle" || action == "dismiss" || action.length() == 0);
    if (!validAction) {
      server.send(400, "application/json", "{\"error\":\"Unknown timer action\"}");
      return;
    }

    if (isAutoMode) {
      manualOverrideActive = false;
      manualBuzzerOn = false;
    }

    if (action == "start") {
      clearSensorAlerts();
      userPausedInAuto = false;
      if (mode == "break") {
        if (currentState == STATE_PAUSED && isBreakSession) {
          currentState = STATE_BREAK;
        } else if (currentState != STATE_BREAK) {
          setTimerForState(STATE_BREAK);
        }
        lastSecondTickMs = millis();
      } else if (mode == "study") {
        buttonSessionActive = true;
        if (currentState == STATE_PAUSED && !isBreakSession) {
          currentState = STATE_STUDY;
          beginStudySessionCalibration();
        } else if (currentState != STATE_STUDY) {
          setTimerForState(STATE_STUDY);
        }
        if (!isAutoMode) {
          lastPresenceSeenMs = millis();
          studentPresent = true;
        }
        lastSecondTickMs = millis();
      } else {
        if (currentState == STATE_PAUSED) {
          currentState = isBreakSession ? STATE_BREAK : STATE_STUDY;
          if (currentState == STATE_STUDY) {
            beginStudySessionCalibration();
            if (!isAutoMode) {
              lastPresenceSeenMs = millis();
              studentPresent = true;
            }
          }
          lastSecondTickMs = millis();
        } else if (currentState == STATE_IDLE) {
          bool startBreak = isBreakSession || (mode == "break");
          setTimerForState(startBreak ? STATE_BREAK : STATE_STUDY);
          if (currentState == STATE_STUDY && !isAutoMode) {
            lastPresenceSeenMs = millis();
            studentPresent = true;
          }
          lastSecondTickMs = millis();
        }
      }
      triggerBuzzer(1, 80, 50);
    } else if (action == "pause") {
      if (currentState == STATE_STUDY || currentState == STATE_BREAK) {
        currentState = STATE_PAUSED;
        userPausedInAuto = isAutoMode;
        triggerBuzzer(1, 80, 50);
      }
    } else if (action == "study") {
      clearSensorAlerts();
      userPausedInAuto = false;
      buttonSessionActive = true;
      setTimerForState(STATE_STUDY);
      if (!isAutoMode) {
        lastPresenceSeenMs = millis();
        studentPresent = true;
      }
      lastSecondTickMs = millis();
      triggerBuzzer(1, 80, 50);
    } else if (action == "break") {
      clearSensorAlerts();
      userPausedInAuto = false;
      setTimerForState(STATE_BREAK);
      lastSecondTickMs = millis();
      triggerBuzzer(1, 80, 50);
    } else if (action == "mode") {
      clearSensorAlerts();
      bool toBreak = (mode == "break") || (mode.length() == 0 && !isBreakSession && currentState != STATE_BREAK);
      prepareModeStandby(toBreak, true);
      triggerBuzzer(1, 80, 50);
    } else if (action == "reset") {
      clearSensorAlerts();
      bool resetToBreak = (mode == "break") || (mode.length() == 0 && isBreakSession);
      prepareModeStandby(resetToBreak, true);
      triggerBuzzer(1, 100, 50);
    } else if (action == "toggle" || action == "dismiss" || action.length() == 0) {
      handleShortButtonPress();
    } else {
      server.send(400, "application/json", "{\"error\":\"Unknown timer action\"}");
      return;
    }

    bleNotifyPending = true;
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/config", HTTP_OPTIONS, handleOptions);
  server.on("/config", HTTP_POST, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    int explicitIdx = -1;
    if (server.hasArg("profileIdx")) {
      String idxStr = server.arg("profileIdx");
      idxStr.trim();
      if (idxStr.length() == 1 && idxStr[0] >= '0' && idxStr[0] <= '2') {
        explicitIdx = (int)(idxStr[0] - '0');
      } else {
        server.send(400, "application/json", "{\"error\":\"Invalid profileIdx (0..2)\"}");
        return;
      }
    }

    String body = server.arg("plain");
    if (body.length() > 0) {
      StaticJsonDocument<512> doc;
      DeserializationError err = deserializeJson(doc, body);
      if (err || !doc.is<JsonObject>()) {
        server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
        return;
      }
      String errMsg;
      if (applyConfigJson(doc.as<JsonObject>(), explicitIdx, errMsg) < 0) {
        server.send(400, "application/json", "{\"error\":\"" + errMsg + "\"}");
        return;
      }
    } else if (explicitIdx >= 0) {
      activeProfileIdx = (uint8_t)explicitIdx;
      saveSystemStateToPrefs();
      if (currentState == STATE_IDLE) {
        if (isBreakSession) {
          totalSessionSeconds = profiles[activeProfileIdx].breakMins * 60UL;
          remainingSeconds = totalSessionSeconds;
        } else {
          setTimerForState(STATE_IDLE);
        }
      }
      triggerConfirmBuzzerMs(1050);
    }

    publishBleProfiles(true);
    bleNotifyPending = true;
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/profile/delete", HTTP_OPTIONS, handleOptions);
  server.on("/profile/delete", HTTP_POST, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    int idx = -1;
    if (server.hasArg("profileIdx")) {
      String idxStr = server.arg("profileIdx");
      idxStr.trim();
      if (idxStr.length() == 1 && idxStr[0] >= '0' && idxStr[0] <= '2') {
        idx = (int)(idxStr[0] - '0');
      }
    }
    String body = server.arg("plain");
    if (idx < 0 && body.length() > 0) {
      StaticJsonDocument<128> doc;
      if (!deserializeJson(doc, body) && doc.containsKey("profileIdx") && doc["profileIdx"].is<int>()) {
        idx = doc["profileIdx"].as<int>();
      }
    }
    if (idx < 0 || idx > 2 || !deleteProfileSlot((uint8_t)idx)) {
      server.send(400, "application/json", "{\"error\":\"Invalid profileIdx (0..2)\"}");
      return;
    }
    publishBleProfiles(true);
    bleNotifyPending = true;
    server.send(200, "application/json", buildStatusJson());
  });

  server.on("/manual", HTTP_OPTIONS, handleOptions);
  server.on("/manual", HTTP_POST, []() {
    sendCorsHeaders();
    markDeviceConnected("HTTP");
    String body = server.arg("plain");
    StaticJsonDocument<(sizeof(void*) > 4 ? 512 : 256)> doc;
    bool hasJson = false;
    if (body.length() > 0) {
      DeserializationError err = deserializeJson(doc, body);
      if (err || !doc.is<JsonObject>()) {
        server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
        return;
      }
      hasJson = true;
    }

    String toggleTarget = "";
    bool validToggle = false;
    if (server.hasArg("toggle")) {
      toggleTarget = server.arg("toggle");
      toggleTarget.trim();
      toggleTarget.toLowerCase();
      validToggle = (toggleTarget == "green" || toggleTarget == "blue" ||
                     toggleTarget == "red"   || toggleTarget == "buzzer");
      if (!validToggle) {
        server.send(400, "application/json", "{\"error\":\"Invalid toggle target\"}");
        return;
      }
    }

    if (hasJson && doc.containsKey("toggle")) {
      if (!doc["toggle"].is<const char*>()) {
        server.send(400, "application/json", "{\"error\":\"Invalid toggle target\"}");
        return;
      }
      String jsonToggle = String(doc["toggle"].as<const char*>());
      jsonToggle.trim();
      jsonToggle.toLowerCase();
      bool validJsonToggle = (jsonToggle == "green" || jsonToggle == "blue" ||
                              jsonToggle == "red"   || jsonToggle == "buzzer");
      if (!validJsonToggle) {
        server.send(400, "application/json", "{\"error\":\"Invalid toggle target\"}");
        return;
      }
      if (!validToggle) {
        toggleTarget = jsonToggle;
        validToggle = true;
      }
    }

    if (hasJson && doc.containsKey("autoMode") && !doc["autoMode"].is<bool>()) {
      server.send(400, "application/json", "{\"error\":\"Invalid autoMode\"}");
      return;
    }

    bool hasAutoArg = server.hasArg("autoMode") || (hasJson && doc.containsKey("autoMode"));
    if (server.hasArg("autoMode")) {
      String am = server.arg("autoMode");
      am.trim();
      am.toLowerCase();
      if (am != "1" && am != "true" && am != "0" && am != "false") {
        server.send(400, "application/json", "{\"error\":\"Invalid autoMode\"}");
        return;
      }
      isAutoMode = (am == "1" || am == "true");
    } else if (hasJson && doc.containsKey("autoMode")) {
      isAutoMode = doc["autoMode"].as<bool>();
    }

    // Auto-enter Manual mode if valid toggle provided without explicit autoMode
    if (!hasAutoArg && validToggle) {
      isAutoMode = false;
    }

    if (isAutoMode) {
      manualOverrideActive = false;
      manualBuzzerOn = false;
      userPausedInAuto = false;
    } else {
      userPausedInAuto = false;
      clearSensorAlerts();
      if (validToggle) {
        if (!manualOverrideActive) {
          bool g, b, r;
          updateLEDs(g, b, r);
          manualLedGreen = g;
          manualLedBlue  = b;
          manualLedRed   = r;
          manualOverrideActive = true;
        }
        if (toggleTarget == "green")       manualLedGreen = !manualLedGreen;
        else if (toggleTarget == "blue")   manualLedBlue  = !manualLedBlue;
        else if (toggleTarget == "red")    manualLedRed   = !manualLedRed;
        else if (toggleTarget == "buzzer") {
          manualBuzzerOn = !manualBuzzerOn;
          buzzer.beepsRemaining = 0;
          if (!manualBuzzerOn) {
            digitalWrite(PIN_BUZZER, LOW);
          }
        }
      }
    }

    saveSystemStateToPrefs();
    bool g, b, r;
    updateLEDs(g, b, r);
    updateBuzzerEngine();
    if ((hasAutoArg || validToggle) && toggleTarget != "buzzer" && !(!isAutoMode && manualOverrideActive && manualBuzzerOn)) {
      triggerBuzzer(1, 50, 40);
    }
    bleNotifyPending = true;
    server.send(200, "application/json", buildStatusJson());
  });

  server.onNotFound([]() {
    sendCorsHeaders();
    if (server.method() == HTTP_OPTIONS) {
      server.send(204);
    } else {
      server.send(404, "application/json", "{\"error\":\"Not Found\"}");
    }
  });

  server.begin();
}

// ======================= 12. MAIN SETUP ====================================
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== StudySense Smart Monitor Firmware v3.0 Initializing ===");

  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_BLUE, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_ONBOARD_LED, OUTPUT);

  digitalWrite(PIN_TRIG, LOW);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_ONBOARD_LED, HIGH);

  // STARTUP RULE: ONLY Blue LED ON (Standby waiting for device connection; rest OFF)
  digitalWrite(PIN_LED_GREEN, LOW);
  digitalWrite(PIN_LED_BLUE, HIGH);
  digitalWrite(PIN_LED_RED, LOW);
  digitalWrite(PIN_BUZZER, LOW);
  digitalWrite(PIN_ONBOARD_LED, LOW);

  // Load NVS profile data & persisted operating mode (preserve existing profiles, never auto-run)
  loadAllProfilesFromPrefs();

  // Always boot into Standby waiting for app connection
  appConnected = false;
  blueFlickerEdges = 0;
  currentState = STATE_IDLE;
  manualOverrideActive = false;
  manualBuzzerOn = false;
  userPausedInAuto = false;
  setTimerForState(STATE_IDLE);
  {
    bool g, b, r;
    updateLEDs(g, b, r);
  }

  // Wi-Fi SoftAP
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(local_IP, gateway, subnet);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("[Wi-Fi AP Online] SSID: ");
  Serial.print(AP_SSID);
  Serial.print(" | IP: http://");
  Serial.println(WiFi.softAPIP());

  // Embedded Web Server
  setupWebServer();

  // BLE Peripheral
  BLEDevice::init("StudyMonitor");
  BLEDevice::setMTU(512);
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());
  BLEService* pService = pServer->createService(BLE_SERVICE_UUID);
  pStatusChar = pService->createCharacteristic(
      BLE_CHAR_STATUS_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  pStatusChar->addDescriptor(new BLE2902());

  pCommandChar = pService->createCharacteristic(
      BLE_CHAR_COMMAND_UUID,
      BLECharacteristic::PROPERTY_WRITE
  );
  pCommandChar->setCallbacks(new CommandCallbacks());

  pProfilesChar = pService->createCharacteristic(
      BLE_CHAR_PROFILES_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  pProfilesChar->addDescriptor(new BLE2902());

  pService->start();
  publishBleStatus(false);
  publishBleProfiles(false);

  BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(BLE_SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  BLEDevice::startAdvertising();

  Serial.print("[SYSTEM READY] Mode: ");
  Serial.print(isAutoMode ? "AUTO" : "MANUAL");
  Serial.println(" | Standby mode active. Press push button (GPIO 22) to start study!");
}

// ======================= 13. MAIN LOOP =====================================
void loop() {
  server.handleClient();
  updateBuzzerEngine();
  unsigned long now = millis();

  // Non-blocking 3x Blue LED flicker on connection establishment (110ms per edge)
  if (blueFlickerEdges > 0 && (now - blueFlickerLastMs >= 110)) {
    blueFlickerLastMs = now;
    blueFlickerState = !blueFlickerState;
    blueFlickerEdges--;
    bool g, b, r;
    updateLEDs(g, b, r);
  }

  // Keep unconnected board in Standby unless user explicitly started a session with the button
  if (!appConnected && isAutoMode && !buttonSessionActive && currentState != STATE_IDLE) {
    clearSensorAlerts();
    setTimerForState(STATE_IDLE);
    bleNotifyPending = true;
  }

  // Return to waiting standby if neither BLE nor active HTTP polling clients remain
  if (appConnected && !bleClientConnected &&
      (lastHttpActivityMs == 0 || (now - lastHttpActivityMs >= HTTP_SESSION_TIMEOUT_MS))) {
    appConnected = false;
    clearSensorAlerts();
    if (currentState != STATE_IDLE) {
      setTimerForState(STATE_IDLE);
    }
    bleNotifyPending = true;
    Serial.println("[CONN] Client disconnected -> Standby waiting for connection");
  }

  // 0. Interactive USB Serial Command Listener
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    cmd.toUpperCase();
    if (cmd == "START" || cmd == "TAP") {
      Serial.println("[SERIAL CMD] Simulating Button Tap -> Starting / Pausing Session");
      handleShortButtonPress();
    } else if (cmd == "TEST") {
      Serial.println("[SERIAL CMD] Running Full Hardware Cycle Test (Green -> Blue -> Red -> Buzzer)...");
      digitalWrite(PIN_LED_GREEN, HIGH); delay(350); digitalWrite(PIN_LED_GREEN, LOW);
      digitalWrite(PIN_LED_BLUE, HIGH); delay(350); digitalWrite(PIN_LED_BLUE, LOW);
      digitalWrite(PIN_LED_RED, HIGH); delay(350); digitalWrite(PIN_LED_RED, LOW);
      triggerBuzzer(2, 120, 80);
    } else if (cmd == "BEEP") {
      Serial.println("[SERIAL CMD] Test Beep");
      triggerBuzzer(1, 100, 50);
    } else if (cmd == "AUTO") {
      isAutoMode = true;
      manualOverrideActive = false;
      manualBuzzerOn = false;
      userPausedInAuto = false;
      Serial.println("[SERIAL CMD] Switched to AUTOMATIC mode");
      saveSystemStateToPrefs();
      bleNotifyPending = true;
    } else if (cmd == "MANUAL") {
      isAutoMode = false;
      userPausedInAuto = false;
      clearSensorAlerts();
      Serial.println("[SERIAL CMD] Switched to MANUAL mode");
      saveSystemStateToPrefs();
      bleNotifyPending = true;
    }
  }

  // 1. Physical Push Button (GPIO 22, INPUT_PULLUP, Active LOW)
  uint8_t btnEvent = stepButtonDebouncer(btnDebouncer, digitalRead(PIN_BUTTON), now);
  if (btnEvent == 1) {
    Serial.println("[BTN] Short press (<1000ms) -> Executing action!");
    handleShortButtonPress();
  } else if (btnEvent == 2) {
    Serial.println("[BTN] Long press (>=1000ms) -> Executing mode/alarm action!");
    handleLongButtonPress();
  }

  // 2. High-Speed Sensor Sampling & Smart Fusion (Every 80ms)
  if (now - lastSensorReadMs >= SENSOR_INTERVAL_MS) {
    lastSensorReadMs = now;
    UserProfile& p = profiles[activeProfileIdx];
    bool prevPresent = studentPresent;
    PostureState prevPosture = postureState;
    AbsenceState prevAbsence = absenceState;
    SessionState prevState = currentState;

    livePirMotion = (digitalRead(PIN_PIR) == HIGH);
    if (!livePirMotion) {
      lastPirLowMs = now;
    }
    if (!pirLastSample && livePirMotion) {
      pirSawEdge = true;
    }
    pirLastSample = livePirMotion;
    if (livePirMotion) {
      lastPirMotionMs = now;
    }
    // Treat PIR as freshly active only if it has shown a real LOW state recently (not hardware stuck HIGH)
    bool pirFresh = livePirMotion && pirSawEdge && ((now - lastPirLowMs) < 15000UL);

    float rawCm = readUltrasonicCm();
    if (rawCm < 120.0f) {
      consecutiveEchoTimeouts = 0;
      if (liveDistanceCm >= 120.0f) {
        liveDistanceCm = rawCm;
      } else {
        liveDistanceCm = (0.55f * liveDistanceCm) + (0.45f * rawCm);
      }
    } else {
      if (consecutiveEchoTimeouts < 250) consecutiveEchoTimeouts++;
      // Drop out promptly after 3 rejected/missing ticks (~240ms) so leaving/sliding sideways does not linger at ~50cm.
      if (consecutiveEchoTimeouts >= 3) {
        liveDistanceCm = (0.40f * liveDistanceCm) + (0.60f * 400.0f);
        if (liveDistanceCm > 150.0f) liveDistanceCm = 400.0f;
      }
    }

    // MULTI-SENSOR HUMAN FUSION & 5-SECOND STUDY SESSION DISTANCE LOCK:
    if (currentState == STATE_STUDY && !manualOverrideActive) {
      if (studyCalibrating) {
        // 5-second auto-detection window when Study Mode starts/resumes:
        // sample straight-ahead desk distance (10..75cm) and suppress alarms while settling.
        if (rawCm >= 10.0f && rawCm <= 75.0f) {
          studyCalibDistSum += rawCm;
          studyCalibSampleCount++;
        }
        studentPresent = true;
        sessionSawPresence = true;
        lastPresenceSeenMs = now;
        presenceConfirmCount = 0;

        if (now - studyCalibStartMs >= STUDY_CALIB_DURATION_MS) {
          studyCalibrating = false;
          sessionCalibrated = true;
          if (studyCalibSampleCount >= 3) {
            calibratedBaselineCm = studyCalibDistSum / (float)studyCalibSampleCount;
            // Tight straight-ahead band (+10cm max) so sliding chair back/sideways is caught right away.
            sessionMaxPresenceCm = constrain(calibratedBaselineCm + 10.0f, 28.0f, 80.0f);
            sessionMinPostureCm = fminf((float)p.minPostureCm, fmaxf(10.0f, calibratedBaselineCm - 8.0f));
            liveDistanceCm = calibratedBaselineCm;
            studentPresent = true;
            sessionSawPresence = true;
            lastPresenceSeenMs = now;
            Serial.printf("[CALIB] Distance LOCKED permanently for session: baseline=%.1fcm (minPosture=%.1fcm, maxPresence=%.1fcm, samples=%u)\n",
                          calibratedBaselineCm, sessionMinPostureCm, sessionMaxPresenceCm, studyCalibSampleCount);
          } else {
            calibratedBaselineCm = -1.0f;
            sessionMinPostureCm = (float)p.minPostureCm;
            sessionMaxPresenceCm = (float)p.maxPresenceCm;
            studentPresent = false;
            presenceConfirmCount = 0;
            lastPresenceSeenMs = now;
            Serial.printf("[CALIB] No straight user detected during 5s window -> LOCKED defaults (minPosture=%.1fcm, maxPresence=%.1fcm, samples=%u)\n",
                          sessionMinPostureCm, sessionMaxPresenceCm, studyCalibSampleCount);
          }
          bleNotifyPending = true;
        }
      } else if (sessionCalibrated) {
        // Constant distance thresholds locked for this entire Study session.
        if (!studentPresent) {
          float returnMinCm = (calibratedBaselineCm >= 10.0f) ? fmaxf(10.0f, calibratedBaselineCm - 12.0f) : 10.0f;
          bool backAtLockedDist = (liveDistanceCm >= returnMinCm && liveDistanceCm <= sessionMaxPresenceCm);
          if (backAtLockedDist) {
            if (presenceConfirmCount < 6) presenceConfirmCount++;
            if (presenceConfirmCount >= 4) {
              studentPresent = true;
              sessionSawPresence = true;
              lastPresenceSeenMs = now;
              presenceConfirmCount = 0;
            }
          } else {
            presenceConfirmCount = 0;
          }
        } else {
          bool inSessionRange = (liveDistanceCm >= 10.0f && liveDistanceCm <= sessionMaxPresenceCm);
          if (inSessionRange) {
            lastPresenceSeenMs = now;
            sessionSawPresence = true;
            presenceConfirmCount = 0;
          } else if (now - lastPresenceSeenMs >= 1200UL) {
            studentPresent = false;
            presenceConfirmCount = 0;
          }
        }
      } else {
        beginStudySessionCalibration();
      }
    } else {
      bool inHumanRange = (liveDistanceCm >= 15.0f && liveDistanceCm <= p.maxPresenceCm);
      if (now < 1500UL) {
        lastStableIdleDistCm = liveDistanceCm;
        idleDistWindowStartMs = now;
        presenceConfirmCount = 0;
        studentPresent = false;
      } else if (!studentPresent) {
        if (!inHumanRange) {
          presenceConfirmCount = 0;
          if (now - idleDistWindowStartMs >= 1000UL) {
            lastStableIdleDistCm = liveDistanceCm;
            idleDistWindowStartMs = now;
          }
        } else {
          bool distMovedIntoRange = (fabsf(liveDistanceCm - lastStableIdleDistCm) >= 5.0f);
          // Only let PIR confirm when straight ultrasonic actually saw a real entry change (prevents sideways PIR on static desk objects)
          bool straightEntry = distMovedIntoRange || (pirFresh && lastStableIdleDistCm > p.maxPresenceCm);
          if (straightEntry) {
            if (presenceConfirmCount < 5) presenceConfirmCount++;
            if (presenceConfirmCount >= 3) {
              studentPresent = true;
              sessionSawPresence = true;
              lastPresenceSeenMs = now;
            }
          } else {
            presenceConfirmCount = 0;
            if (now - idleDistWindowStartMs >= 2000UL && fabsf(liveDistanceCm - lastStableIdleDistCm) < 3.0f) {
              lastStableIdleDistCm = liveDistanceCm;
              idleDistWindowStartMs = now;
            }
          }
        }
      } else {
        // Student already seated outside locked Study session: drop cleanly if out of straight range
        if (inHumanRange && (fabsf(liveDistanceCm - lastStableIdleDistCm) >= 3.0f || pirFresh)) {
          lastPresenceSeenMs = now;
          sessionSawPresence = true;
        } else if (!inHumanRange && (now - lastPresenceSeenMs >= 1200UL)) {
          studentPresent = false;
          presenceConfirmCount = 0;
          idleDistWindowStartMs = now;
        } else if (now - lastPresenceSeenMs >= 2500UL) {
          studentPresent = false;
          presenceConfirmCount = 0;
          idleDistWindowStartMs = now;
        }
      }
    }

    if (!studentPresent) {
      userPausedInAuto = false;
    }

    // -------------------------------------------------------------
    // ALERT SYSTEM A: POSTURE WARNING (Active Study Monitoring)
    // -------------------------------------------------------------
    if ((isAutoMode || buttonSessionActive) && !manualOverrideActive && currentState == STATE_STUDY && !studyCalibrating && studentPresent && absenceState == ABSENCE_NORMAL && p.postureAlertEnabled) {
      if (postureState == POSTURE_NORMAL) {
        if (liveDistanceCm < sessionMinPostureCm) {
          if (badPostureDebounceMs == 0) badPostureDebounceMs = now;
          if (now - badPostureDebounceMs >= 350) { // 350ms confirmation
            postureState = POSTURE_WARNING_ACTIVE;
            postureWarningStartMs = now;
            badPostureDebounceMs = 0;
            triggerBuzzer(1, 150, 50); // Warning alert beep
          }
        } else {
          badPostureDebounceMs = 0;
        }
      } else if (postureState == POSTURE_WARNING_ACTIVE) {
        // RED LED ON for exactly 3 seconds
        if (now - postureWarningStartMs >= 3000) {
          postureState = POSTURE_WAITING_CLEARANCE;
          safeDistanceClearMs = 0;
        }
      } else if (postureState == POSTURE_WAITING_CLEARANCE) {
        // RED OFF: Wait for safe distance clearance (> sessionMinPostureCm)
        if (liveDistanceCm >= sessionMinPostureCm) {
          if (safeDistanceClearMs == 0) safeDistanceClearMs = now;
          if (now - safeDistanceClearMs >= 500) { // 500ms stable safe posture
            postureState = POSTURE_NORMAL;
            safeDistanceClearMs = 0;
          }
        } else {
          safeDistanceClearMs = 0;
        }
      }
    } else {
      postureState = POSTURE_NORMAL;
      badPostureDebounceMs = 0;
      safeDistanceClearMs = 0;
    }

    // -------------------------------------------------------------
    // ALERT SYSTEM B: STUDENT ABSENCE & CONTINUOUS ALARM (Active Study Monitoring)
    // -------------------------------------------------------------
    if ((isAutoMode || buttonSessionActive) && !manualOverrideActive && currentState == STATE_STUDY && !studyCalibrating && sessionSawPresence) {
      if (!studentPresent) {
        if (absenceState == ABSENCE_NORMAL) {
          absenceState = ABSENCE_STAGE_WARNING;
          absenceStageStartMs = now;
          Serial.println("[ALARM] Absence detected -> Red LED ON for 5s before buzzer!");
        } else if (absenceState == ABSENCE_STAGE_WARNING) {
          // Stage 1: Red LED glows for 5 seconds; immediately fire buzzer after 5s with Red LED still ON.
          if (now - absenceStageStartMs >= 5000UL) {
            absenceState = ABSENCE_CONTINUOUS_ALARM;
            absenceStageStartMs = now;
            Serial.println("[ALARM] Continuous Absence Alarm Triggered -> Red LED + Buzzer ON!");
          }
        }
        // ABSENCE_CONTINUOUS_ALARM keeps Red LED and Buzzer active via updateLEDs() & updateBuzzerEngine()
      } else {
        // Student returned to locked constant distance!
        if (absenceState != ABSENCE_NORMAL) {
          absenceState = ABSENCE_NORMAL;
          buzzer.beepsRemaining = 0;
          if (!(!isAutoMode && manualOverrideActive && manualBuzzerOn)) {
            digitalWrite(PIN_BUZZER, LOW);
          }
          Serial.println("[ALARM] Student Returned -> Red & Buzzer Automatically Cleared");
        }
      }
    } else {
      absenceState = ABSENCE_NORMAL;
      if (!(!isAutoMode && manualOverrideActive && manualBuzzerOn) &&
          digitalRead(PIN_BUZZER) == HIGH && buzzer.beepsRemaining == 0) {
        digitalWrite(PIN_BUZZER, LOW);
      }
    }

    // AUTO Mode Transitions (Only when app/device connection is established)
    if (isAutoMode && appConnected) {
      if (studentPresent && !userPausedInAuto && (currentState == STATE_IDLE || currentState == STATE_PAUSED)) {
        if (currentState == STATE_IDLE) {
          setTimerForState(STATE_STUDY);
        } else {
          currentState = isBreakSession ? STATE_BREAK : STATE_STUDY;
          if (currentState == STATE_STUDY) {
            beginStudySessionCalibration();
          }
        }
        lastSecondTickMs = now;
        triggerBuzzer(1, 60, 50);
      }
    }

    if (studentPresent != prevPresent ||
        postureState != prevPosture ||
        absenceState != prevAbsence ||
        currentState != prevState) {
      bleNotifyPending = true;
    }

    // Update Physical LEDs (Green=26, Blue=25, Red=33)
    bool g, b, r;
    updateLEDs(g, b, r);
  }

  // 3. 1-Second Countdown Timer Engine
  if (now - lastSecondTickMs >= 1000) {
    lastSecondTickMs = now;

    // Study countdown pauses on absence during sensor-monitored Study sessions
    if (currentState == STATE_STUDY && ((!isAutoMode && !buttonSessionActive) || (studentPresent && absenceState == ABSENCE_NORMAL))) {
      if (remainingSeconds > 0) {
        remainingSeconds--;
        profiles[activeProfileIdx].studiedSecsToday++;
        if (profiles[activeProfileIdx].studiedSecsToday % 60 == 0) {
          saveProfileToPrefs(activeProfileIdx);
        }
      } else {
        // Study interval completed (00:00)
        triggerBuzzer(3, 220, 120);
        saveProfileToPrefs(activeProfileIdx);
        setTimerForState(STATE_BREAK);
      }
    } else if (currentState == STATE_BREAK) {
      if (remainingSeconds > 0) {
        remainingSeconds--;
      } else {
        triggerBuzzer(2, 200, 100);
        setTimerForState(STATE_IDLE);
      }
    }
  }

  // 4. BLE Telemetry Notifications (Immediate on state transition + 1000ms periodic)
  if (bleNotifyPending || (bleClientConnected && (now - lastBleNotifyMs >= 1000))) {
    bleNotifyPending = false;
    publishBleStatus(bleClientConnected);
  }

  // 5. Serial Heartbeat Diagnostics (Every 1000ms)
  static unsigned long lastHeartbeatLogMs = 0;
  static bool onboardLedState = false;
  if (now - lastHeartbeatLogMs >= 1000) {
    lastHeartbeatLogMs = now;
    onboardLedState = !onboardLedState;
    digitalWrite(PIN_ONBOARD_LED, onboardLedState ? HIGH : LOW);
    Serial.printf("[HEARTBEAT] State:%-8s | Dist:%5.1fcm | PIR:%d | Present:%d | Buzz:%d | Lock:%s | Btn:%d | LEDs(G:%d B:%d R:%d)\n",
                  getStateString(currentState),
                  liveDistanceCm,
                  livePirMotion ? 1 : 0,
                  studentPresent ? 1 : 0,
                  digitalRead(PIN_BUZZER),
                  studyCalibrating ? "5S" : (sessionCalibrated ? "ON" : "OFF"),
                  digitalRead(PIN_BUTTON),
                  digitalRead(PIN_LED_GREEN),
                  digitalRead(PIN_LED_BLUE),
                  digitalRead(PIN_LED_RED));
  }
}
