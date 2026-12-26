// CareBee ESP8266 NodeMCU ESP-12E/12F + DS3231. Libraries: PubSubClient, ArduinoJson 7, RTClib.
// Select NodeMCU 1.0 (ESP-12E Module). Set WiFi, UUID and device key before upload.
// MQTT ใช้ EMQX TCP 1883 เว็บใช้ EMQX WSS 8084 /mqtt
// DS3231 เก็บเวลาปัจจุบัน ตารางทั้งหกช่องเก็บใน Flash (LittleFS)
#include <ESP8266WiFi.h>
#include <Wire.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <RTClib.h>
#include <Ticker.h>
#include <stdint.h>
#include <time.h>
#include <math.h>
#include "buzzer-window.h"
#include "pickup.h"
#include "slide-test.h"
#include "reminder-time.h"
#include "pickup-storage.h"

#if __has_include("config.local.h")
#include "config.local.h"
#else
const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* DEVICE_ID = "YOUR_DEVICE_ID";
const char* DEVICE_KEY = "YOUR_DEVICE_KEY";
#endif
const char* MQTT_HOST = "broker.hivemq.com";
const int MQTT_PORT = 1883;
// GPIO numbers (not D-label numbers).
// DT: D0, D1, D2, D5, D6, D7; all six SCK wires: D8.
// RTC SDA D3, SCL D4; buzzer TX; IR RX.
// 1: disconnect buzzer/IR from TX/RX, upload and calibrate via Serial.
// 0: normal operation or TX-only RTC logging, as selected below.
#define CALIBRATION_MODE 0
// 1: unplug buzzer from TX and open Serial Monitor at 115200. IR stays on RX.
// 0: disable RTC logging and free TX for the buzzer.
#define RTC_SERIAL_LOG 0
// Test alarms only. Set to 0 to compile out diagnostic MQTT traffic.
#ifndef MQTT_PICKUP_DEBUG
#define MQTT_PICKUP_DEBUG 1
#endif
const int HX_DT[6] = {16, 5, 4, 14, 12, 13};
const int HX_SCK = 15;
const float LOAD_CELL_CAPACITY_G = 200.0f;
const int SDA_PIN = 0, SCL_PIN = 2;
const int BUZZER_PIN = (CALIBRATION_MODE || RTC_SERIAL_LOG) ? -1 : 1;
const int BUZZER_ON = LOW; // Set LOW for an active-low module.
const int BUZZER_OFF = BUZZER_ON == HIGH ? LOW : HIGH;
const int IR_PIN = CALIBRATION_MODE ? -1 : 3;
const int IR_ACTIVE_LEVEL = LOW; // Change to HIGH if OUT goes high on detection.
const unsigned long IR_DEBOUNCE_MS = 120;
const unsigned long SCHEDULE_REQUEST_INTERVAL_MS = 60UL * 60 * 1000;
const unsigned long WEIGHT_REPORT_INTERVAL_MS = 60UL * 1000;
const unsigned long WEIGHT_REPORT_SPACING_MS = WEIGHT_REPORT_INTERVAL_MS / 6;

// ESP8266 replacement for the subset of ESP32 Preferences used here.
// Each key is a separate LittleFS file; rename commits a temporary file.
class FlashStore {
  String prefix;
  String path(const char* key) const { return prefix + key; }
public:
  bool begin(const char* ns, bool readOnly) {
    (void)readOnly;
    prefix = String("/") + ns + "_";
    return true; // LittleFS is mounted once in setup().
  }
  size_t putBytes(const char* key, const void* data, size_t n) {
    String dst = path(key), tmp = dst + ".tmp";
    File f = LittleFS.open(tmp, "w");
    if (!f) return 0;
    size_t written = f.write(static_cast<const uint8_t*>(data), n);
    f.close();
    if (written != n || !LittleFS.rename(tmp, dst)) {
      LittleFS.remove(tmp);
      return 0;
    }
    return n;
  }
  size_t getBytesLength(const char* key) {
    File f = LittleFS.open(path(key), "r");
    return f ? f.size() : 0;
  }
  size_t getBytes(const char* key, void* data, size_t n) {
    File f = LittleFS.open(path(key), "r");
    return f ? f.read(static_cast<uint8_t*>(data), n) : 0;
  }
  String getString(const char* key, const char* fallback = "") {
    File f = LittleFS.open(path(key), "r");
    return f ? f.readString() : String(fallback);
  }
  size_t putString(const char* key, const String& value) {
    return putBytes(key, value.c_str(), value.length());
  }
  bool clear() {
    // Known keys in the schedule namespace; calibration uses a separate namespace.
    const char* keys[] = {"box", "channels", "pending", "fired0", "fired1", "fired2",
      "fired3", "fired4", "fired5", "taken0", "taken1", "taken2", "taken3", "taken4", "taken5",
      "baseline0", "baseline1", "baseline2", "baseline3", "baseline4", "baseline5",
      "buzzer0", "buzzer1", "buzzer2", "buzzer3", "buzzer4", "buzzer5",
      "control0", "control1", "control2", "control3", "control4", "control5"};
    for (const char* key : keys) {
      String p = path(key);
      if (LittleFS.exists(p) && !LittleFS.remove(p)) return false;
    }
    return true;
  }
};
// Keep the existing calibration messages separate from RTC diagnostics.
struct DebugLog {
  template<typename T> void println(const T& value) {
    if (CALIBRATION_MODE || RTC_SERIAL_LOG) Serial.println(value);
  }
  template<typename... Args> void printf(const char* fmt, Args... args) {
    if (CALIBRATION_MODE || RTC_SERIAL_LOG) Serial.printf(fmt, args...);
  }
} logOutput;

WiFiClient network;
WiFiEventHandler wifiDisconnectedHandler;
PubSubClient client(network);
FlashStore prefs;
RTC_DS3231 rtc;
String inputTopic, outputTopic, pending;
int times[6] = {-1, -1, -1, -1, -1, -1};
uint8_t days[6] = {};
bool active[6] = {};
BuzzerWindow buzzerWindows[6];
Ticker buzzerTicker;
bool buzzerMuted = false;
String fired[6], taken[6];
bool rtcPresent = false, clockValid = false, networkTimeSet = false;
bool scheduleRequestPending = false;
unsigned long lastConnect = 0, lastWifi = 0, lastRetry = 0, lastRequest = 0;
unsigned long lastWeightReport = 0;

FlashStore scalePrefs;
bool scaleStorageReady = false;
struct ScaleCalibration {
  float zero;
  float countsPerGram;
  float pickupGrams;
  bool tared;
};
struct ScaleState {
  SlideTest slideTest;
  float previousCapture = NAN;
  ScaleCalibration calibration = {};
  float grams = NAN;
  float baseline = NAN;
  float refillLoadedGrams = NAN;
  float emptyGrams = NAN;
  float emptyTolerance = NAN;
  String refillId;
  String refillDate;
  bool refillReady = false;
  bool automaticPickup = false;
  bool testOnly = false;
  bool testCompleted = false;
  int testMinute = -1;
  float stableGrams = NAN;
  float latestRaw = NAN;
  float lastSpread = NAN;
  float minRaw = INFINITY;
  float maxRaw = -INFINITY;
  double sumRaw = 0;
  unsigned sampleCount = 0;
  unsigned long lastStable = 0;
  unsigned long lastPublish = 0;
  unsigned long lastPickupLog = 0;
};
ScaleState scaleState[6];

enum class ScaleCommand { None, Tare, Calibrate, Empty, WebEmpty, WebLoaded };
ScaleCommand scaleCommand = ScaleCommand::None;
int targetScale = -1;
float referenceGrams = 0;
unsigned long captureStarted = 0;
JsonDocument webCaptureCommand;
bool webCaptureSawUnstable = false;

bool pollIR() {
  if (IR_PIN < 0) return false;
  static bool lastReading = false;
  static bool present = false;
  static unsigned long changedAt = 0;
  const bool reading = digitalRead(IR_PIN) == IR_ACTIVE_LEVEL;
  const unsigned long now = millis();
  if (reading != lastReading) {
    lastReading = reading;
    changedAt = now;
  }
  if (reading != present && now - changedAt >= IR_DEBOUNCE_MS) present = reading;
  return present;
}

bool anyBuzzerRinging(uint32_t nowMs) {
  // Pickup motion never mutes an active alarm. IR is handled in updateBuzzer().
  for (int i = 0; i < 6; ++i) {
    if (buzzerWindows[i].isRinging(nowMs) && active[i]) return true;
  }
  return false;
}

// Keep the GPIO countdown running while MQTT is waiting for the network.
void updateBuzzer() {
  const uint32_t nowMs = millis();
  buzzerMuted = pollIR();
  const bool soundOn = anyBuzzerRinging(nowMs) && !buzzerMuted && (nowMs / 350 % 2);
  digitalWrite(BUZZER_PIN, soundOn ? BUZZER_ON : BUZZER_OFF);
}

#if MQTT_PICKUP_DEBUG
#include "pickup-debug-mqtt.h"
#else
#define tracePickup(...) ((void)0)
#endif

void startBuzzerWindow(int index, const DateTime& now) {
  auto& scale = scaleState[index];
  scale.slideTest = SlideTest();
  // At alarm onset use a fresh full-tray window, never a stale or partial reading.
  if (scale.testOnly) {
    scale.slideTest.before = scale.refillLoadedGrams;
  } else if (scale.refillDate == rtcDate(now) && scale.refillReady && scale.automaticPickup && scale.lastStable &&
      millis() - scale.lastStable <= 3000 && targetScale != index &&
      scale.lastSpread <= fminf(scale.calibration.pickupGrams, scale.emptyTolerance) / 3.0f) {
    scale.slideTest.prime(millis(), scale.stableGrams, scale.refillLoadedGrams,
                          scale.calibration.pickupGrams, scale.emptyTolerance);
  }
  buzzerWindows[index].start(millis());
  const uint32_t startedAtRtc = now.unixtime();
  const String key = "buzzer" + String(index);
  prefs.putBytes(key.c_str(), &startedAtRtc, sizeof(startedAtRtc));
}

void restoreBuzzerWindows() {
  if (!clockValid) return;
  const uint32_t nowRtc = rtc.now().unixtime();
  const uint32_t nowMs = millis();
  for (int i = 0; i < 6; ++i) {
    if (!active[i]) continue;
    uint32_t startedAtRtc = 0;
    const String key = "buzzer" + String(i);
    if (prefs.getBytes(key.c_str(), &startedAtRtc, sizeof(startedAtRtc)) == sizeof(startedAtRtc)) {
      buzzerWindows[i].restore(nowMs, startedAtRtc, nowRtc);
    }
  }
}

void resetSamples(int i) {
  auto& scale = scaleState[i];
  scale.sampleCount = 0;
  scale.sumRaw = 0;
  scale.minRaw = INFINITY;
  scale.maxRaw = -INFINITY;
}

bool saveCalibration(int i, const ScaleCalibration& next) {
  String key = "ch" + String(i + 1);
  if (!scaleStorageReady || scalePrefs.putBytes(key.c_str(), &next, sizeof(next)) != sizeof(next)) {
    logOutput.println("[HX711] Could not save settings");
    return false;
  }
  auto& scale = scaleState[i];
  if (next.zero != scale.calibration.zero ||
      next.countsPerGram != scale.calibration.countsPerGram) {
    scale.emptyGrams = NAN;
    scale.emptyTolerance = NAN;
  }
  scale.calibration = next;
  scale.grams = NAN;
  scale.baseline = NAN;
  scale.lastStable = 0;
  scale.slideTest = SlideTest();
  return true;
}

void setupScales() {
  scaleStorageReady = scalePrefs.begin("carebee-scale", false);
  digitalWrite(HX_SCK, LOW);
  pinMode(HX_SCK, OUTPUT);
  for (int i = 0; i < 6; ++i) {
    pinMode(HX_DT[i], INPUT);
    String key = "ch" + String(i + 1);
    if (scaleStorageReady && scalePrefs.getBytesLength(key.c_str()) == sizeof(ScaleCalibration)) {
      scalePrefs.getBytes(key.c_str(), &scaleState[i].calibration, sizeof(ScaleCalibration));
    }
    const String emptyKey = "empty" + String(i + 1);
    JsonDocument empty;
    const auto& calibration = scaleState[i].calibration;
    const String savedEmpty = scalePrefs.getString(emptyKey.c_str(), "");
    const DeserializationError emptyError = deserializeJson(empty, savedEmpty);
    if (!emptyError &&
        decodePickupFloat(empty["zeroBits"]) == calibration.zero &&
        decodePickupFloat(empty["countsBits"]) == calibration.countsPerGram) {
      const float grams = decodePickupFloat(empty["gramsBits"]);
      const float tolerance = decodePickupFloat(empty["toleranceBits"]);
      if (isfinite(grams) && fabsf(grams) < LOAD_CELL_CAPACITY_G &&
          isfinite(tolerance) && tolerance > 0 && tolerance < LOAD_CELL_CAPACITY_G) {
        scaleState[i].emptyGrams = grams;
        scaleState[i].emptyTolerance = tolerance;
      }
    }
    if (isfinite(scaleState[i].emptyGrams)) {
      logOutput.printf("[Empty] ch=%d restored empty=%.3f tolerance=%.3f\n",
                       i + 1, scaleState[i].emptyGrams, scaleState[i].emptyTolerance);
    } else {
      logOutput.printf("[Empty] ch=%d unavailable: %s; run empty N TOLERANCE_GRAMS\n",
                       i + 1, savedEmpty.length() == 0 ? "no saved reference" :
                       emptyError ? "invalid JSON" : "old format, changed calibration or invalid reference");
    }
  }
  // Synchronize the six converters after boot, select default A/128.
  digitalWrite(HX_SCK, HIGH);
  delayMicroseconds(80);
  digitalWrite(HX_SCK, LOW);
}

// Read all converters with the same 25 clock pulses. Never clock a partially
// ready group. A missing converter stalls only weighing, not MQTT/RTC/IR.
bool readScalesTogether(int32_t (&result)[6]) {
  static unsigned long lastFrame = millis();
  static bool discardFirst = true;
  bool ready = true;
  for (int i = 0; i < 6; ++i) if (digitalRead(HX_DT[i]) != LOW) ready = false;
  if (!ready) {
    if (millis() - lastFrame >= 1500) {
      logOutput.println("[HX711] Group not ready; resynchronizing. Check all six DT lines.");
      digitalWrite(HX_SCK, HIGH);
      delayMicroseconds(80);
      digitalWrite(HX_SCK, LOW);
      lastFrame = millis();
      discardFirst = true;
      for (int i = 0; i < 6; ++i) {
        tracePickup(i, PickupDebug::Resync, "RESET", "HX711_RESYNC", scaleState[i].slideTest.before);
        resetSamples(i);
        scaleState[i].slideTest = SlideTest();
        scaleState[i].previousCapture = NAN;
      }
    }
    return false;
  }
  uint32_t bits[6] = {};
  delayMicroseconds(1);
  // Keep high pulses short even while Wi-Fi interrupts are active.
  noInterrupts();
  for (int bit = 0; bit < 24; ++bit) {
    digitalWrite(HX_SCK, HIGH);
    delayMicroseconds(1);
    for (int i = 0; i < 6; ++i) bits[i] = (bits[i] << 1) | (digitalRead(HX_DT[i]) == HIGH);
    digitalWrite(HX_SCK, LOW);
    delayMicroseconds(1);
  }
  digitalWrite(HX_SCK, HIGH);
  delayMicroseconds(1);
  digitalWrite(HX_SCK, LOW);
  interrupts();
  lastFrame = millis();
  for (int i = 0; i < 6; ++i) {
    result[i] = (bits[i] & 0x800000UL) ? static_cast<int32_t>(bits[i]) - 16777216 : static_cast<int32_t>(bits[i]);
  }
  if (discardFirst) { discardFirst = false; return false; }
  return true;
}

String rtcDate(const DateTime& now) {
  char text[11];
  snprintf(text, sizeof(text), "%04u-%02u-%02u", now.year(), now.month(), now.day());
  return String(text);
}

String today() { return rtcDate(rtc.now()); }

int minuteOfDay(const String& text) {
  if (text.length() != 5 || text[2] != ':' ||
      !isDigit(text[0]) || !isDigit(text[1]) || !isDigit(text[3]) || !isDigit(text[4])) return -1;
  const int hour = text.substring(0, 2).toInt();
  const int minute = text.substring(3).toInt();
  return hour <= 23 && minute <= 59 ? hour * 60 + minute : -1;
}

void printRtcStatus() {
  if (!rtcPresent) {
    Serial.println("[RTC] DS3231 not detected (SDA D3, SCL D4)");
    return;
  }
  const DateTime now = rtc.now();
  Serial.printf("[RTC] %04u-%02u-%02u %02u:%02u:%02u clockValid=%d lostPower=%d\n",
                now.year(), now.month(), now.day(), now.hour(), now.minute(), now.second(),
                clockValid, rtc.lostPower());
}

void printScheduleStatus() {
  const DateTime now = rtcPresent ? rtc.now() : DateTime(2020, 1, 1);
  const String date = rtcPresent ? today() : "";
  for (int i = 0; i < 6; ++i) {
    Serial.printf("[Schedule] ch=%d minute=%d time=%02d:%02d dayMask=%u todayEnabled=%d firedToday=%d takenToday=%d active=%d\n",
                  i + 1, times[i], times[i] < 0 ? 0 : times[i] / 60,
                  times[i] < 0 ? 0 : times[i] % 60, days[i],
                  rtcPresent && (days[i] & (1 << now.dayOfTheWeek())) != 0,
                  rtcPresent && fired[i] == date, rtcPresent && taken[i] == date, active[i]);
    const auto& scale = scaleState[i];
    Serial.printf("[Pickup] ch=%d tared=%d countsPerGram=%.3f threshold=%.3f raw=%.1f grams=%.3f baseline=%.3f drop=%.3f spread=%.3f stableAgeMs=%lu stableWindows=%u\n",
                  i + 1, scale.calibration.tared, scale.calibration.countsPerGram,
                  scale.calibration.pickupGrams, scale.latestRaw, scale.grams,
                  scale.baseline, scale.baseline - scale.grams, scale.lastSpread,
                  scale.lastStable ? millis() - scale.lastStable : 0UL, scale.slideTest.samples);
    Serial.printf("[Complete] ch=%d empty=%.3f tolerance=%.3f remaining=%.3f expectedTotal=%.3f\n",
                  i + 1, scale.emptyGrams, scale.emptyTolerance,
                  scale.grams - scale.emptyGrams, scale.baseline - scale.emptyGrams);
  }
  if (IR_PIN >= 0) {
    Serial.printf("[IR] raw=%d activeLevel=%d (hold detection at least %lu ms)\n",
                  digitalRead(IR_PIN), IR_ACTIVE_LEVEL, IR_DEBOUNCE_MS);
  }
}

void saveChannels() {
  JsonDocument doc;
  JsonArray channels = doc.to<JsonArray>();
  for (int i = 0; i < 6; i++) {
    JsonObject item = channels.add<JsonObject>();
    item["minute"] = times[i];
    item["days"] = days[i];
  }
  String text;
  serializeJson(doc, text);
  if (prefs.getString("channels", "") != text) {
    const size_t written = prefs.putString("channels", text);
    logOutput.printf("[Flash] schedule write=%u expected=%u bytes\n",
                     static_cast<unsigned>(written), static_cast<unsigned>(text.length()));
  } else {
    logOutput.println("[Flash] Schedule unchanged; skipping write");
  }
}

void saveReminderBaseline(int index, const String& date) {
  JsonDocument record;
  record["date"] = date;
  record["zeroBits"] = encodePickupFloat(scaleState[index].calibration.zero);
  record["countsBits"] = encodePickupFloat(scaleState[index].calibration.countsPerGram);
  if (isfinite(scaleState[index].emptyGrams) && isfinite(scaleState[index].emptyTolerance)) {
    record["emptyBits"] = encodePickupFloat(scaleState[index].emptyGrams);
    record["toleranceBits"] = encodePickupFloat(scaleState[index].emptyTolerance);
  }
  if (isfinite(scaleState[index].baseline)) record["gramsBits"] = encodePickupFloat(scaleState[index].baseline);
  String text;
  serializeJson(record, text);
  const String key = "baseline" + String(index);
  const bool saved = prefs.putString(key.c_str(), text) == text.length() &&
                     prefs.getString(key.c_str(), "") == text;
  logOutput.printf("[Pickup] ch=%d baseline=%.3f saved=%d date=%s\n",
                   index + 1, scaleState[index].baseline, saved, date.c_str());
}

void restoreReminderBaselines() {
  for (int i = 0; i < 6; ++i) {
    if (!active[i]) continue;
    const auto& scale = scaleState[i];
    if (scale.refillReady && scale.refillDate == fired[i]) {
      // Recover the original refill reference even if an older firmware
      // persisted an unavailable live reading when the alarm fired.
      scaleState[i].baseline = scale.refillLoadedGrams;
      logOutput.printf("[Pickup] ch=%d restored refill baseline=%.3f\n",
                       i + 1, scaleState[i].baseline);
      continue;
    }
    const String key = "baseline" + String(i);
    JsonDocument record;
    if (!deserializeJson(record, prefs.getString(key.c_str(), "")) &&
        record["date"].as<String>() == fired[i] &&
        decodePickupFloat(record["zeroBits"]) == scaleState[i].calibration.zero &&
        decodePickupFloat(record["countsBits"]) == scaleState[i].calibration.countsPerGram &&
        decodePickupFloat(record["emptyBits"]) == scaleState[i].emptyGrams &&
        decodePickupFloat(record["toleranceBits"]) == scaleState[i].emptyTolerance) {
      const float grams = decodePickupFloat(record["gramsBits"]);
      if (isfinite(grams) && fabsf(grams) <= LOAD_CELL_CAPACITY_G) {
        scaleState[i].baseline = grams;
      }
    }
    logOutput.printf("[Pickup] ch=%d restored baseline=%.3f; nan means original weight unavailable\n",
                     i + 1, scaleState[i].baseline);
  }
}

void requestSchedule() {
  JsonDocument doc;
  doc["type"] = "schedule_request";
  doc["deviceId"] = DEVICE_ID;
  String text;
  serializeJson(doc, text);
  if (client.publish(inputTopic.c_str(), text.c_str(), false)) {
    logOutput.printf("[MQTT TX] schedule_request sent topic=%s\n", inputTopic.c_str());
    lastRequest = millis();
    scheduleRequestPending = false;
  } else {
    logOutput.println("[MQTT TX] schedule_request failed; reconnecting");
    // Reconnect and subscribe again before retrying a failed send.
    client.disconnect();
  }
}

// The existing calibrated HX711 routine can call this with isTake=false.
// For an explicit take decision, call with isTake=true.
// Use NAN when weight cannot be measured. A confirmation button always works.
bool reportReading(int compartment, float weight, bool isTake) {
  if (CALIBRATION_MODE || compartment < 1 || compartment > 6 || !clockValid) return false;
  int index = compartment - 1;
  String date = isTake ? fired[index] : today();
  JsonDocument doc;
  doc["deviceId"] = DEVICE_ID;
  doc["device_key"] = DEVICE_KEY;
  doc["compartment"] = compartment;
  if (isfinite(weight)) {
    const auto& scale = scaleState[index];
    doc["weight"] = scale.refillId.length() && isfinite(scale.emptyGrams) ?
                    weight - scale.emptyGrams : weight;
  }
  else doc["weight"] = nullptr;
  doc["isTake"] = isTake;
  doc["scheduledDate"] = date;
  if (isTake && scaleState[index].refillId.length()) doc["refillId"] = scaleState[index].refillId;
  String text;
  serializeJson(doc, text);
  if (!isTake) return client.connected() && client.publish(inputTopic.c_str(), text.c_str(), false);
  auto& scale = scaleState[index];
  if (date != today() || (scale.refillId.length() && scale.refillDate != date)) return false;
  if (!active[index] || (!scale.testOnly && taken[index] == date) ||
      (scale.testOnly && scale.testCompleted)) return false;
  if (scale.testOnly) {
    doc.remove("isTake");
    doc["type"] = "box_test_result";
  }
  JsonDocument queue;
  if (deserializeJson(queue, pending) || queue.size() >= 32) return false;
  doc.remove("device_key"); // Attach the current credential only at transmission.
  queue.as<JsonArray>().add(doc.as<JsonObject>());
  text = "";
  serializeJson(queue, text);
  if (!prefs.putString("pending", text)) return false;
  pending = text;
  logOutput.printf("[%s] ch=%d queued date=%s\n", scale.testOnly ? "TEST" : "TAKE", compartment, date.c_str());
  if (scale.testOnly) {
    JsonDocument record;
    const String key = "control" + String(index);
    deserializeJson(record, prefs.getString(key.c_str(), "{}"));
    record["refill"]["testCompleted"] = true;
    String saved;
    serializeJson(record, saved);
    if (prefs.putString(key.c_str(), saved) != saved.length()) return false;
    scale.testCompleted = true;
    logOutput.printf("[TEST] ch=%d pickup complete; no clinical intake sent\n", compartment);
  } else {
    taken[index] = date;
    prefs.putString(("taken" + String(index)).c_str(), taken[index]);
  }
  active[index] = false;
  lastRetry = 0;
  return true;
}

void publishControlReply(JsonObjectConst reply) {
  JsonDocument message;
  message.set(reply);
  message["device_key"] = DEVICE_KEY;
  String text;
  serializeJson(message, text);
  client.publish(inputTopic.c_str(), text.c_str(), false);
}

bool saveControlReply(int i, JsonDocument& record, JsonDocument& reply) {
  record["sequence"] = reply["sequence"];
  record["ack"] = reply.as<JsonObject>();
  String text;
  serializeJson(record, text);
  const String key = "control" + String(i);
  if (prefs.putString(key.c_str(), text) != text.length() ||
      prefs.getString(key.c_str(), "") != text) {
    reply["ok"] = false;
    reply["error"] = "FLASH_WRITE_FAILED";
    publishControlReply(reply.as<JsonObject>());
    return false;
  }
  publishControlReply(reply.as<JsonObject>());
  return true;
}

void makeControlReply(JsonDocument& reply, JsonObjectConst command) {
  reply["type"] = "box_command_ack";
  reply["deviceId"] = DEVICE_ID;
  reply["commandId"] = command["id"];
  reply["sequence"] = command["sequence"];
  reply["compartment"] = command["compartment"];
  reply["scheduledDate"] = command["scheduledDate"];
  reply["ok"] = true;
}

void finishWebCapture(int i, float mean, float rawSpread, const char* failure = nullptr) {
  auto& scale = scaleState[i];
  JsonDocument reply, record;
  makeControlReply(reply, webCaptureCommand.as<JsonObjectConst>());
  const String key = "control" + String(i);
  const float grams = (mean - scale.calibration.zero) / scale.calibration.countsPerGram;
  const float tolerance = webCaptureCommand["tolerance"].as<float>();
  const float spread = rawSpread / fabsf(scale.calibration.countsPerGram);
  const bool emptyCapture = scaleCommand == ScaleCommand::WebEmpty;
  const bool automatic = webCaptureCommand["automatic"] | false;
  const float minimumDrop = webCaptureCommand["minimumDrop"] | scale.calibration.pickupGrams;
  const float total = grams - scale.emptyGrams;
  if (!clockValid || !captureAllowed(webCaptureCommand["scheduledDate"].as<String>(),
                                     today(), webCaptureCommand["testOnly"] | false))
    failure = "ROUND_EXPIRED_OR_CLOCK_NOT_READY";
  if (!failure && (!isfinite(grams) || fabsf(grams) >= LOAD_CELL_CAPACITY_G ||
      !isfinite(spread) || spread > tolerance / 3.0f)) {
    scale.previousCapture = NAN;
    webCaptureSawUnstable = true;
    logOutput.printf("[Refill] ch=%d waiting for stable weight: grams=%.3f spread=%.3f limit=%.3f\n",
                     i + 1, grams, spread, tolerance / 3.0f);
    return;
  }
  deserializeJson(record, prefs.getString(key.c_str(), "{}"));
  // Require two agreeing 16-sample windows within the original web timeout.
  if (!failure) {
    float previous = scale.previousCapture;
    scale.previousCapture = grams;
    if (!isfinite(previous) || fabsf(grams - previous) > fminf(0.030f, tolerance / 3.0f)) {
      if (isfinite(previous)) webCaptureSawUnstable = true;
      logOutput.printf("[Pickup] slide capture ch=%d waiting prev=%.3f current=%.3f\n", i + 1, previous, grams);
      return;
    }
  }
  if (!failure && !emptyCapture && !isfinite(total)) failure = "LOAD_INVALID";
  if (!failure && !emptyCapture && automatic && total <= tolerance) failure = "LOAD_TOO_SMALL";
  if (!failure && !emptyCapture && automatic &&
      (minimumDrop <= 0 || total < minimumDrop))
    failure = "THRESHOLD_NOT_READY";
  if (failure) {
    reply["ok"] = false;
    reply["error"] = failure;
  } else {
    JsonObject refill = record["refill"].to<JsonObject>();
    refill["id"] = webCaptureCommand["refillId"];
    refill["date"] = webCaptureCommand["scheduledDate"];
    refill["ready"] = !emptyCapture;
    refill["automatic"] = automatic;
    refill["testOnly"] = webCaptureCommand["testOnly"] | false;
    refill["testCompleted"] = false;
    refill["testMinute"] = minuteOfDay(webCaptureCommand["testTime"].as<String>());
    refill["zeroBits"] = encodePickupFloat(scale.calibration.zero);
    refill["countsBits"] = encodePickupFloat(scale.calibration.countsPerGram);
    refill["emptyBits"] = encodePickupFloat(emptyCapture ? grams : scale.emptyGrams);
    refill["toleranceBits"] = encodePickupFloat(tolerance);
    refill["minimumDropBits"] = encodePickupFloat(minimumDrop);
    reply["emptyGrams"] = emptyCapture ? grams : scale.emptyGrams;
    if (!emptyCapture) {
      refill["loadedBits"] = encodePickupFloat(grams);
      reply["loadedGrams"] = grams;
      reply["totalGrams"] = total;
    }
  }
  // Capture is finished. A due alarm may use the committed reading immediately.
  targetScale = -1;
  if (saveControlReply(i, record, reply) && !failure) {
    scale.slideTest = SlideTest();
    // A previous firing must not suppress a newly prepared regular round.
    if (emptyCapture && !(webCaptureCommand["testOnly"] | false) &&
        scale.refillDate == webCaptureCommand["scheduledDate"].as<String>() &&
        fired[i] == scale.refillDate && taken[i] != scale.refillDate) {
      fired[i] = "await-refill";
      prefs.putString(("fired" + String(i)).c_str(), fired[i]);
    }
    scale.refillId = webCaptureCommand["refillId"].as<String>();
    scale.refillDate = webCaptureCommand["scheduledDate"].as<String>();
    scale.refillReady = !emptyCapture;
    scale.refillLoadedGrams = emptyCapture ? NAN : grams;
    scale.automaticPickup = automatic;
    scale.testOnly = webCaptureCommand["testOnly"] | false;
    scale.testCompleted = false;
    scale.testMinute = minuteOfDay(webCaptureCommand["testTime"].as<String>());
    scale.emptyTolerance = tolerance;
    scale.calibration.pickupGrams = minimumDrop;
    scale.grams = grams;
    scale.stableGrams = grams;
    scale.lastSpread = spread;
    scale.lastStable = millis();
    if (emptyCapture) {
      scale.emptyGrams = grams;
      active[i] = false;
      scale.baseline = NAN;
    } else {
      scale.baseline = grams;
      saveReminderBaseline(i, scale.refillDate);
      if (scale.testOnly) {
        fired[i] = "test-wait";
        prefs.putString(("fired" + String(i)).c_str(), fired[i]);
      }
      const int alarmMinute = scale.testOnly ? scale.testMinute : times[i];
      const DateTime now = rtc.now();
      if (clockValid && scale.refillDate == rtcDate(now) && (scale.testOnly || taken[i] != scale.refillDate) && alarmMinute >= 0) {
        if (reminderDue(now.hour() * 60 + now.minute(), alarmMinute, days[i],
                        now.dayOfTheWeek(), scale.testOnly, false, taken[i] == scale.refillDate, true)) {
          if (fired[i] != scale.refillDate) startBuzzerWindow(i, now);
          fired[i] = scale.refillDate;
          prefs.putString(("fired" + String(i)).c_str(), fired[i]);
          active[i] = true;
          tracePickup(i, PickupDebug::Alarm, "ALARM_STARTED", "OK", scale.slideTest.before);
        }
      }
    }
    logOutput.printf("[Refill] ch=%d ready=%d empty=%.3f loaded=%.3f automatic=%d\n",
                     i + 1, scale.refillReady, scale.emptyGrams, grams, automatic);
  }
  webCaptureCommand.clear();
}

void restoreWebRefills() {
  for (int i = 0; i < 6; ++i) {
    JsonDocument record;
    const String key = "control" + String(i);
    if (deserializeJson(record, prefs.getString(key.c_str(), "{}")) || record["refill"].isNull()) continue;
    auto& scale = scaleState[i];
    JsonObject refill = record["refill"];
    scale.refillId = refill["id"].as<String>();
    scale.refillDate = refill["date"].as<String>();
    scale.refillReady = false;
    scale.refillLoadedGrams = NAN;
    scale.automaticPickup = false;
    scale.testOnly = refill["testOnly"] | false;
    scale.testCompleted = refill["testCompleted"] | false;
    scale.testMinute = refill["testMinute"] | -1;
    if (decodePickupFloat(refill["zeroBits"]) == scale.calibration.zero &&
        decodePickupFloat(refill["countsBits"]) == scale.calibration.countsPerGram) {
      scale.emptyGrams = decodePickupFloat(refill["emptyBits"]);
      scale.emptyTolerance = decodePickupFloat(refill["toleranceBits"]);
      const float minimumDrop = decodePickupFloat(refill["minimumDropBits"]);
      if (isfinite(minimumDrop) && minimumDrop > 0) scale.calibration.pickupGrams = minimumDrop;
      scale.refillReady = refill["ready"] | false;
      scale.refillLoadedGrams = decodePickupFloat(refill["loadedBits"]);
      scale.automaticPickup = refill["automatic"] | false;
    }
    logOutput.printf("[Refill] ch=%d restored ready=%d date=%s automatic=%d\n",
                     i + 1, scale.refillReady, scale.refillDate.c_str(), scale.automaticPickup);
  }
}

void receiveBoxCommand(JsonObjectConst command) {
  const int i = command["compartment"].as<int>() - 1;
  if (i < 0 || i >= 6 || !command["id"].is<const char*>() ||
      !command["scheduledDate"].is<const char*>() ||
      !command["sequence"].is<uint32_t>() || command["sequence"].as<uint32_t>() == 0) return;
  const String id = command["id"].as<String>();
  const String date = command["scheduledDate"].as<String>();
  if (id.length() != 36 || date.length() != 10) return;
  JsonDocument record, reply;
  const String key = "control" + String(i);
  deserializeJson(record, prefs.getString(key.c_str(), "{}"));
  if (record["ack"]["commandId"].as<String>() == id) {
    publishControlReply(record["ack"].as<JsonObjectConst>());
    return;
  }
  makeControlReply(reply, command);
  if (record["sequence"].is<uint32_t>() &&
      command["sequence"].as<uint32_t>() <= record["sequence"].as<uint32_t>()) {
    reply["ok"] = false;
    reply["error"] = "STALE_COMMAND";
    publishControlReply(reply.as<JsonObject>());
    return;
  }
  const String type = command["type"].as<String>();
  auto& scale = scaleState[i];
  if (type == "cancel_refill") {
    const String idToCancel = command["refillId"].as<String>();
    JsonDocument queue;
    const char* failure = nullptr;
    if (idToCancel.length() != 36 || !command["testOnly"].is<bool>() ||
        !matchesRefillCancellation(idToCancel, date, command["testOnly"].as<bool>(),
                                   scale.refillId, scale.refillDate, scale.testOnly) ||
        record["refill"]["id"].as<String>() != idToCancel)
      failure = "REFILL_NOT_CURRENT";
    else if (targetScale == i) failure = "CAPTURE_BUSY";
    else if (deserializeJson(queue, pending) || !queue.is<JsonArray>())
      failure = "RESULT_PENDING";
    else {
      for (JsonObjectConst item : queue.as<JsonArrayConst>()) {
        if (item["compartment"].as<int>() == i + 1 &&
            item["refillId"].as<String>() == idToCancel) failure = "RESULT_PENDING";
      }
    }
    if (failure) {
      reply["ok"] = false;
      reply["error"] = failure;
      saveControlReply(i, record, reply);
      return;
    }
    // Keep a dated, non-ready record across reboot. Never confirm a dose here.
    JsonObject refill = record["refill"];
    refill["ready"] = false;
    refill["automatic"] = false;
    refill["cancelled"] = true;
    refill["testMinute"] = -1;
    refill.remove("loadedBits");
    if (!saveControlReply(i, record, reply)) return;
    const bool wasTesting = active[i] && scale.testOnly;
    scale.refillReady = scale.automaticPickup = false;
    scale.refillLoadedGrams = scale.baseline = scale.previousCapture = NAN;
    scale.testMinute = -1;
    scale.slideTest = SlideTest();
    if (fired[i] == date) {
      active[i] = false;
      buzzerWindows[i].stop();
      if (BUZZER_PIN >= 0) updateBuzzer();
    }
    if (wasTesting) tracePickup(i, PickupDebug::Cancelled, "CANCELLED", "WEB", NAN, true);
    resetSamples(i);
    return;
  }
  if (type == "confirm_taken") {
    if (command["testOnly"] == true) {
      if (!clockValid || date != today() || !scale.testOnly || command["refillId"].as<String>() != scale.refillId || date != scale.refillDate) {
        reply["ok"] = false;
        reply["error"] = "TEST_NOT_CURRENT";
      } else {
        record["refill"]["testCompleted"] = true;
        if (saveControlReply(i, record, reply)) {
          scale.testCompleted = true;
          active[i] = false;
          buzzerWindows[i].stop();
          if (BUZZER_PIN >= 0) updateBuzzer();
          tracePickup(i, PickupDebug::Stopped, "STOPPED", "WEB", scale.slideTest.before, true);
        }
        return;
      }
      saveControlReply(i, record, reply);
      return;
    }
    if (clockValid && date > today()) {
      reply["ok"] = false;
      reply["error"] = "CLOCK_NOT_READY";
    } else {
      const String takenKey = "taken" + String(i);
      const bool newerConfirmation = taken[i].length() == 10 && taken[i][4] == '-' &&
                                     taken[i][7] == '-' && taken[i] > date;
      if (!newerConfirmation &&
          (prefs.putString(takenKey.c_str(), date) != date.length() ||
           prefs.getString(takenKey.c_str(), "") != date)) {
        reply["ok"] = false;
        reply["error"] = "FLASH_WRITE_FAILED";
      } else {
        if (!newerConfirmation) taken[i] = date;
        if (fired[i] == date && !(scale.testOnly && scale.refillDate == date)) {
          active[i] = false;
          buzzerWindows[i].stop();
          if (BUZZER_PIN >= 0) updateBuzzer();
        }
        JsonDocument queue;
        if (!deserializeJson(queue, pending) && queue.is<JsonArray>()) {
          JsonArray messages = queue.as<JsonArray>();
          bool changed = false;
          for (int entry = static_cast<int>(messages.size()) - 1; entry >= 0; --entry) {
            if (messages[entry]["type"] != "box_test_result" && messages[entry]["compartment"].as<int>() == i + 1 &&
                messages[entry]["scheduledDate"].as<String>() == date) {
              messages.remove(entry);
              changed = true;
            }
          }
          if (changed) {
            String text;
            serializeJson(queue, text);
            if (prefs.putString("pending", text) == text.length()) pending = text;
            else { reply["ok"] = false; reply["error"] = "QUEUE_WRITE_FAILED"; }
          }
        }
        if (targetScale == i && webCaptureCommand["scheduledDate"].as<String>() == date &&
            !(webCaptureCommand["testOnly"] | false) &&
            (scaleCommand == ScaleCommand::WebEmpty || scaleCommand == ScaleCommand::WebLoaded)) {
          targetScale = -1;
          webCaptureCommand.clear();
        }
        logOutput.printf("[Manual] ch=%d confirmed date=%s active=%d\n", i + 1, date.c_str(), active[i]);
      }
    }
    saveControlReply(i, record, reply);
    return;
  }
  if (webCaptureCommand["id"].as<String>() == id && targetScale == i) return;
  const float tolerance = command["tolerance"].as<float>();
  const float minimumDrop = command["minimumDrop"] | scale.calibration.pickupGrams;
  if (command["testOnly"] == true && minuteOfDay(command["testTime"].as<String>()) < 0) {
    reply["ok"] = false; reply["error"] = "TEST_TIME_REQUIRED";
  } else if (targetScale >= 0) {
    reply["ok"] = false; reply["error"] = "CAPTURE_BUSY";
  } else if (!clockValid || !captureAllowed(date, today(), command["testOnly"] | false)) {
    reply["ok"] = false; reply["error"] = "ROUND_EXPIRED_OR_CLOCK_NOT_READY";
  } else if (!scale.calibration.tared || !isfinite(scale.calibration.countsPerGram) ||
      scale.calibration.countsPerGram == 0 || !isfinite(tolerance) || tolerance <= 0 || tolerance > 5 ||
      !isfinite(minimumDrop) || minimumDrop <= 0 || minimumDrop > 5) {
    reply["ok"] = false; reply["error"] = "CALIBRATION_REQUIRED";
  } else if (type == "capture_loaded" &&
      ((record["refill"]["cancelled"] | false) || command["refillId"].as<String>() != scale.refillId || date != scale.refillDate ||
       !isfinite(scale.emptyGrams))) {
    reply["ok"] = false; reply["error"] = "EMPTY_REFERENCE_REQUIRED";
  } else {
    scale.previousCapture = NAN;
    scaleState[i].slideTest = SlideTest();
    webCaptureCommand.set(command);
    webCaptureSawUnstable = false;
    scaleCommand = type == "capture_empty" ? ScaleCommand::WebEmpty : ScaleCommand::WebLoaded;
    targetScale = i;
    captureStarted = millis();
    resetSamples(i);
    return;
  }
  saveControlReply(i, record, reply);
}

void callback(char* topic, byte* payload, unsigned int length) {
  if (RTC_SERIAL_LOG) {
    Serial.printf("[MQTT RX] topic=%s bytes=%u payload=", topic, length);
    Serial.write(payload, length);
    Serial.println();
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload, length);
  if (error) {
    if (RTC_SERIAL_LOG) Serial.printf("[JSON] Rejected: %s\n", error.c_str());
    return;
  }
  if (doc["type"] == "capture_empty" || doc["type"] == "capture_loaded" ||
      doc["type"] == "cancel_refill" || doc["type"] == "confirm_taken") {
    receiveBoxCommand(doc.as<JsonObjectConst>());
    return;
  }
  if (doc["type"] == "intake_ack" || doc["type"] == "box_test_ack") {
    if (doc["outcome"] == "partial") return;
    JsonDocument queue;
    if (deserializeJson(queue, pending) || !queue.size()) return;
    if (!matchesQueuedResult(queue[0]["type"] == "box_test_result", queue[0]["compartment"].as<int>(),
          queue[0]["scheduledDate"].as<String>(), queue[0]["refillId"].as<String>(),
          doc["type"] == "box_test_ack", doc["compartment"].as<int>(),
          doc["scheduledDate"].as<String>(), doc["refillId"].as<String>())) return;
    queue.as<JsonArray>().remove(0);
    String text;
    serializeJson(queue, text);
    if (prefs.putString("pending", text)) { pending = text; logOutput.println("[RX] intake_ack"); }
    return;
  }
  if (!doc["compartment"].is<int>() || !doc.containsKey("time")) {
    logOutput.println("[Schedule] Rejected: integer compartment and time field required");
    return;
  }
  int index = doc["compartment"].as<int>() - 1;
  if (index < 0 || index >= 6) {
    logOutput.println("[Schedule] Rejected: compartment must be 1-6");
    return;
  }
  int newTime = -1;
  if (!doc["time"].isNull()) {
    String text = doc["time"].as<String>();
    if (text.length() != 5 || text[2] != ':' ||
        !isDigit(text[0]) || !isDigit(text[1]) || !isDigit(text[3]) || !isDigit(text[4])) {
      logOutput.println("[Schedule] Rejected: time must be HH:mm or null");
      return;
    }
    int hour = text.substring(0, 2).toInt(), minute = text.substring(3).toInt();
    if (hour > 23 || minute > 59) {
      logOutput.println("[Schedule] Rejected: time outside 00:00-23:59");
      return;
    }
    newTime = hour * 60 + minute;
  }
  uint8_t newDays = 127; // A two-field message means every day.
  if (doc.containsKey("days")) {
    if (!doc["days"].is<JsonArray>()) {
      logOutput.println("[Schedule] Rejected: days must be an array");
      return;
    }
    newDays = 0;
    for (JsonVariant value : doc["days"].as<JsonArray>()) {
      if (!value.is<int>()) {
        logOutput.println("[Schedule] Rejected: days must contain integers");
        return;
      }
      int day = value.as<int>();
      if (day < 0 || day > 6) {
        logOutput.println("[Schedule] Rejected: day must be 0-6");
        return;
      }
      newDays |= 1 << day;
    }
  }
  logOutput.printf("[RX] compartment=%d time=%s\n", index+1, newTime < 0 ? "off" : doc["time"].as<const char*>());
  if (RTC_SERIAL_LOG) {
    Serial.printf("[RX] channel=%d time=%s dayMask=%u\n", index + 1,
                  newTime < 0 ? "off" : doc["time"].as<const char*>(), newDays);
  }
  times[index] = newTime;
  days[index] = newDays;
  if ((newTime < 0 || !newDays) && !(scaleState[index].testOnly &&
      clockValid && scaleState[index].refillDate == today())) active[index] = false;
  saveChannels();
  // Acknowledge only after persistent storage contains the expected values.
  JsonDocument stored;
  const bool saved = !deserializeJson(stored, prefs.getString("channels", "")) &&
                     stored[index]["minute"].as<int>() == newTime &&
                     stored[index]["days"].as<int>() == newDays;
  if (RTC_SERIAL_LOG) {
    Serial.printf("[Flash] channel=%d readback=%s\n", index + 1, saved ? "OK" : "FAILED");
  }
  if (!saved) return;
  if (!clockValid) {
    logOutput.println("Schedule saved; waiting for valid RTC time before acknowledging");
    if (RTC_SERIAL_LOG) Serial.println("[RTC] Waiting for valid time before schedule_ack");
    return;
  }
  JsonDocument ack;
  ack["type"] = "schedule_ack";
  ack["deviceId"] = DEVICE_ID;
  ack["device_key"] = DEVICE_KEY;
  ack["compartment"] = index + 1;
  ack["time"] = doc["time"];
  JsonArray savedDays = ack["days"].to<JsonArray>();
  for (int day = 0; day < 7; day++) if (newDays & (1 << day)) savedDays.add(day);
  String text;
  serializeJson(ack, text);
  const bool ackSent = client.publish(inputTopic.c_str(), text.c_str(), false);
  logOutput.printf("[MQTT TX] schedule_ack ch=%d sent=%d\n", index + 1, ackSent);
  logOutput.printf("Saved channel %d, minute %d\n", index + 1, newTime);
}

void maintainNetwork() {
  static int previousWifi = -1;
  const int wifiStatus = WiFi.status();
  if (wifiStatus != previousWifi) {
    if (previousWifi == WL_CONNECTED && wifiStatus != WL_CONNECTED) {
      client.disconnect();
      scheduleRequestPending = true;
    }
    previousWifi = wifiStatus;
    logOutput.printf("[WiFi] status=%d (3=connected) IP=%s RSSI=%d\n",
                     wifiStatus, WiFi.localIP().toString().c_str(), WiFi.RSSI());
  }
  static bool previousMqtt = false;
  if (client.connected() != previousMqtt) {
    previousMqtt = client.connected();
    logOutput.printf("[MQTT] connected=%d state=%d\n", previousMqtt, client.state());
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastWifi > 10000) {
      logOutput.println("[WiFi] Waiting for automatic connection");
      lastWifi = millis();
    }
    return;
  }
  if (!networkTimeSet && rtcPresent) {
    struct tm now;
    time_t epoch = time(nullptr);
    if (epoch >= 1577836800 && localtime_r(&epoch, &now) && now.tm_year >= 120) {
      // This example uses Thailand time. Set GMT offset to match the CareBee account.
      rtc.adjust(DateTime(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec));
      networkTimeSet = true;
      if (!clockValid) scheduleRequestPending = true;
      clockValid = true;
      logOutput.println("[NTP] Time received; RTC adjusted to ICT");
    } else {
      static unsigned long lastNtpLog = 0;
      if (millis() - lastNtpLog >= 30000) {
        lastNtpLog = millis();
        logOutput.println("[NTP] Waiting for network time");
      }
    }
  }
  if (!client.connected() && millis() - lastConnect > 5000) {
    lastConnect = millis();
    String id = "carebee-" + WiFi.macAddress();
    logOutput.printf("[MQTT] Connecting broker=%s:%d client=%s\n", MQTT_HOST, MQTT_PORT, id.c_str());
    if (client.connect(id.c_str())) {
      if (!client.subscribe(outputTopic.c_str(), 1)) {
        logOutput.println("[MQTT] Subscribe send failed");
        client.disconnect();
        return;
      }
      logOutput.printf("[MQTT] subscribed to %s\n", outputTopic.c_str());
      if (RTC_SERIAL_LOG) {
        Serial.printf("[MQTT] broker=%s:%d subscribe sent topic=%s\n",
                      MQTT_HOST, MQTT_PORT, outputTopic.c_str());
      }
      scheduleRequestPending = true;
    } else {
      logOutput.printf("[MQTT] Connect failed state=%d\n", client.state());
    }
  }
  client.loop();
  if (client.connected() && pending != "[]" && millis() - lastRetry > 5000) {
    lastRetry = millis();
    JsonDocument queue;
    if (!deserializeJson(queue, pending) && queue.size()) {
      String text;
      queue[0]["device_key"] = DEVICE_KEY;
      serializeJson(queue[0], text);
      const bool sent = client.publish(inputTopic.c_str(), text.c_str(), false);
      logOutput.printf("[MQTT TX] Pending intake retry sent=%d\n", sent);
    }
  }
  if (client.connected() &&
      (scheduleRequestPending || millis() - lastRequest >= SCHEDULE_REQUEST_INTERVAL_MS)) {
    requestSchedule();
  }
}

// Rebuild only transient state on boot, first RTC sync, and date changes.
// Keep dated refills (including tomorrow), command replies and the outgoing queue.
void syncReminderDate(const String& date) {
  static String lastDate;
  if (date == lastDate) return;
  lastDate = date;
  for (int i = 0; i < 6; ++i) {
    auto& scale = scaleState[i];
    if (active[i] && fired[i] == date) continue;
    buzzerWindows[i].stop();
    scale.slideTest = SlideTest();
    scale.baseline = NAN;
    scale.lastStable = 0;
    if (targetScale != i) resetSamples(i);
    active[i] = resumeAlarm(date, fired[i], times[i] >= 0 && days[i], taken[i] == date,
                            scale.refillDate, scale.refillReady, scale.testOnly, scale.testCompleted);
  }
  restoreReminderBaselines();
  restoreBuzzerWindows();
}

void setup() {
  if (CALIBRATION_MODE) {
    Serial.begin(115200);
    Serial.setTimeout(20);
  } else {
    if (RTC_SERIAL_LOG) {
      Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
    } else {
      pinMode(BUZZER_PIN, OUTPUT);
      digitalWrite(BUZZER_PIN, BUZZER_OFF);
    }
    pinMode(IR_PIN, INPUT);
  }
  Wire.begin(SDA_PIN, SCL_PIN);
  logOutput.printf("[BOOT] reset=%s calibration=%d RTC_SERIAL_LOG=%d buzzerPin=%d IRPin=%d\n",
                   ESP.getResetReason().c_str(), CALIBRATION_MODE, RTC_SERIAL_LOG, BUZZER_PIN, IR_PIN);
  Wire.setClock(100000);
  bool busReady = true;
  // First mount can format an uninitialized filesystem; do not erase flash between uploads.
  if (!LittleFS.begin()) {
    logOutput.println("Cannot mount LittleFS; check flash filesystem size");
    if (RTC_SERIAL_LOG) Serial.println("[Flash] LittleFS mount failed");
    while (true) delay(1000);
  }
  if (!prefs.begin("carebee", false)) {
    logOutput.println("Cannot open schedule storage");
    while (true) delay(1000);
  }
  if (prefs.getString("box", "") != DEVICE_ID) {
    logOutput.println("[Flash] Device ID changed; initializing schedule namespace");
    if (!prefs.clear() || !prefs.putString("box", DEVICE_ID)) {
      logOutput.println("Cannot initialize storage for this box");
      if (RTC_SERIAL_LOG) Serial.println("[Flash] Could not initialize storage for this box");
      while (true) delay(1000);
    }
  }
  pending = prefs.getString("pending", "[]");
  JsonDocument saved;
  if (!deserializeJson(saved, prefs.getString("channels", "[]")) && saved.size() == 6) {
    for (int i = 0; i < 6; i++) {
      times[i] = saved[i]["minute"] | -1;
      days[i] = saved[i]["days"] | 0;
    }
  }
  rtcPresent = busReady && rtc.begin(&Wire);
  logOutput.println(rtcPresent ? "RTC detected" : "RTC disabled or missing: MQTT remains available");
  clockValid = rtcPresent && !rtc.lostPower();
  if (RTC_SERIAL_LOG) {
    printRtcStatus();
    Serial.printf("[Flash] channels at boot: %s\n", prefs.getString("channels", "(no saved schedule)").c_str());
  }
  for (int i = 0; i < 6; i++) {
    fired[i] = prefs.getString(("fired" + String(i)).c_str(), "");
    taken[i] = prefs.getString(("taken" + String(i)).c_str(), "");
  }
  if (BUZZER_PIN >= 0) { pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, BUZZER_OFF); }
  if (IR_PIN >= 0) pinMode(IR_PIN, INPUT);
#if MQTT_PICKUP_DEBUG
  debugTopic = "medicine/debug/" + String(DEVICE_ID);
#endif
  inputTopic = "medicine/sensor/" + String(DEVICE_ID);
  outputTopic = "medicine/schedule/" + String(DEVICE_ID);
  if (!CALIBRATION_MODE) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    wifiDisconnectedHandler = WiFi.onStationModeDisconnected(
      [](const WiFiEventStationModeDisconnected& event) {
        logOutput.printf("[WiFi] Disconnected reason=%u; automatic reconnect enabled\n",
                         static_cast<unsigned>(event.reason));
      });
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    configTime("ICT-7", "pool.ntp.org", "time.google.com");
  } else {
    WiFi.mode(WIFI_OFF);
  }
  client.setServer(MQTT_HOST, MQTT_PORT);
  client.setCallback(callback);
  client.setBufferSize(4608);
  setupScales();
  restoreWebRefills();
  if (!CALIBRATION_MODE && clockValid) syncReminderDate(today());
  if (BUZZER_PIN >= 0) buzzerTicker.attach_ms(20, updateBuzzer);
  if (RTC_SERIAL_LOG) printScheduleStatus();
  logOutput.println("Type help for HX711 calibration commands.");
}

void finishCapture(int i, float mean, float rawSpread) {
  if (scaleCommand == ScaleCommand::WebEmpty || scaleCommand == ScaleCommand::WebLoaded) {
    finishWebCapture(i, mean, rawSpread);
    return;
  }
  if (scaleCommand == ScaleCommand::Empty) {
    auto& scale = scaleState[i];
    const float grams = (mean - scale.calibration.zero) / scale.calibration.countsPerGram;
    const float spread = rawSpread / fabsf(scale.calibration.countsPerGram);
    if (!isfinite(grams) || fabsf(grams) >= LOAD_CELL_CAPACITY_G ||
        !isfinite(spread) || spread > referenceGrams / 3.0f) {
      logOutput.println("[Empty] Unstable reading; keep empty tray still and retry");
      targetScale = -1;
      return;
    }
    JsonDocument record;
    record["zeroBits"] = encodePickupFloat(scale.calibration.zero);
    record["countsBits"] = encodePickupFloat(scale.calibration.countsPerGram);
    record["gramsBits"] = encodePickupFloat(grams);
    record["toleranceBits"] = encodePickupFloat(referenceGrams);
    String text;
    serializeJson(record, text);
    const String key = "empty" + String(i + 1);
    if (scalePrefs.putString(key.c_str(), text) == text.length() &&
        scalePrefs.getString(key.c_str(), "") == text) {
      scale.emptyGrams = grams;
      scale.emptyTolerance = referenceGrams;
      scale.baseline = NAN;
      scale.slideTest = SlideTest();
      logOutput.printf("[Empty] ch=%d saved empty=%.3f tolerance=%.3f spread=%.3f g\n",
                       i + 1, grams, referenceGrams, spread);
    } else {
      logOutput.println("[Empty] Flash write failed; retry");
    }
    targetScale = -1;
    return;
  }
  auto next = scaleState[i].calibration;
  if (scaleCommand == ScaleCommand::Tare) {
    next.zero = mean;
    next.tared = true;
  } else {
    const float difference = mean - next.zero;
    if (fabsf(difference) <= fmaxf(10.0f, rawSpread * 5.0f)) {
      logOutput.println("[HX711] Reference change too small or unstable. Check wiring and retry cal.");
      targetScale = -1;
      return;
    }
    next.countsPerGram = difference / referenceGrams;
    next.pickupGrams = 0; // Revalidate the pickup threshold after recalibration.
  }
  if (saveCalibration(i, next)) {
    logOutput.printf("[HX711] ch=%d saved %s, zero=%.1f counts/g=%.3f raw spread=%.1f\n",
                  i + 1, scaleCommand == ScaleCommand::Tare ? "tare" : "calibration",
                  next.zero, next.countsPerGram, rawSpread);
  }
  targetScale = -1;
}

void handleSerial() {
  if (!Serial.available()) return;
  String command = Serial.readStringUntil('\n');
  command.trim();
  if (command == "reset-reminders") {
    if (targetScale >= 0) {
      logOutput.println("[RESET] Finish calibration capture first");
      return;
    }
    for (int i = 0; i < 6; ++i) {
      const String key = "fired" + String(i);
      const String resetValue = "reset";
      if (prefs.putString(key.c_str(), resetValue) != resetValue.length() ||
          prefs.getString(key.c_str(), "") != resetValue) {
        logOutput.printf("[RESET] ch=%d Flash write failed; retry reset-reminders\n", i + 1);
        return;
      }
      fired[i] = resetValue;
      active[i] = false;
      scaleState[i].baseline = NAN;
      scaleState[i].slideTest = SlideTest();
    }
    logOutput.println("[RESET] Test reminder state cleared. Schedule and calibration retained.");
    logOutput.println("[RESET] Existing intake confirmations retained. Set a future schedule before testing.");
    return;
  }
  int channel;
  float value;
  char extra;
  if (command == "help") {
    logOutput.println("raw N | weight N | tare N | cal N GRAMS | threshold N GRAMS (0=off) | empty N TOLERANCE_GRAMS | take N | reset-reminders | retest N");
    return;
  }
  int space = command.indexOf(' ');
  if (space < 0 || sscanf(command.c_str() + space, "%d", &channel) != 1 ||
      channel < 1 || channel > 6) {
    logOutput.println("Use help. Channel must be 1-6.");
    return;
  }
  int i = channel - 1;
  auto& scale = scaleState[i];
  if (sscanf(command.c_str(), "retest %d %c", &channel, &extra) == 1 && command.startsWith("retest ")) {
    if (targetScale >= 0) {
      logOutput.println("[RETEST] Finish calibration capture first");
      return;
    }
    const String resetValue = "retest";
    const String keys[] = {"fired" + String(i), "taken" + String(i)};
    for (const String& key : keys) {
      if (prefs.putString(key.c_str(), resetValue) != resetValue.length() ||
          prefs.getString(key.c_str(), "") != resetValue) {
        logOutput.println("[RETEST] Flash write failed; retry command");
        return;
      }
    }
    fired[i] = resetValue;
    taken[i] = resetValue;
    active[i] = false;
    scale.baseline = NAN;
    scale.slideTest = SlideTest();
    logOutput.printf("[RETEST] ch=%d local reminder and taken flags reset; set a future time\n", channel);
    logOutput.println("[RETEST] Server history is retained. A repeat confirmation for today may already be recorded.");
  } else if (sscanf(command.c_str(), "take %d %c", &channel, &extra) == 1 && command.startsWith("take ")) {
    logOutput.println(reportReading(channel, NAN, true) ? "[TAKE] Queued" : "[TAKE] No active reminder or queue unavailable");
  } else if (command == "raw " + String(channel) || command == "weight " + String(channel)) {
    logOutput.printf("[HX711] ch=%d raw=%.1f weight=%.3f g spread=%.3f g threshold=%.3f g (nan=unavailable)\n",
                  channel, scale.latestRaw, scale.grams, scale.lastSpread, scale.calibration.pickupGrams);
    logOutput.printf("[Complete] empty=%.3f tolerance=%.3f remaining=%.3f g\n",
                     scale.emptyGrams, scale.emptyTolerance, scale.grams - scale.emptyGrams);
  } else if (command.startsWith("empty ") &&
             sscanf(command.c_str(), "empty %d %f %c", &channel, &value, &extra) == 2 &&
             isfinite(value) && value > 0 && value < LOAD_CELL_CAPACITY_G &&
             scale.calibration.tared && isfinite(scale.calibration.countsPerGram) &&
             scale.calibration.countsPerGram != 0 && targetScale < 0 && !active[i]) {
    referenceGrams = value;
    scaleCommand = ScaleCommand::Empty;
    resetSamples(i);
    targetScale = i;
    captureStarted = millis();
    logOutput.println("[Empty] Capturing empty tray. Remove every pill; keep the tray installed and still.");
  } else if (command == "tare " + String(channel) || command.startsWith("cal ")) {
    if (targetScale >= 0 || active[i]) {
      logOutput.println("[HX711] Channel disabled, reminder active or capture in progress");
      return;
    }
    if (command.startsWith("cal ")) {
      if (sscanf(command.c_str(), "cal %d %f %c", &channel, &value, &extra) != 2 ||
          !isfinite(value) || value <= 0 || value >= LOAD_CELL_CAPACITY_G || !scale.calibration.tared) {
        logOutput.println("Tare first. Use cal N GRAMS with a reference below 200 g, allowing for tray weight.");
        return;
      }
      scaleCommand = ScaleCommand::Calibrate;
      referenceGrams = value;
    } else {
      scaleCommand = ScaleCommand::Tare;
    }
    resetSamples(i);
    targetScale = i;
    captureStarted = millis();
    logOutput.println("[HX711] Capturing. Keep the tray still.");
  } else if (command.startsWith("threshold ") &&
             sscanf(command.c_str(), "threshold %d %f %c", &channel, &value, &extra) == 2 &&
             isfinite(value) && value >= 0 && value < LOAD_CELL_CAPACITY_G &&
             !active[i] && targetScale != i && (value == 0 || scale.calibration.countsPerGram != 0)) {
    auto next = scale.calibration;
    next.pickupGrams = value;
    if (saveCalibration(i, next)) logOutput.printf("[HX711] ch=%d threshold=%.3f g (0=off)\n", channel, value);
  } else {
    logOutput.println("Invalid command or channel is busy. Use help.");
  }
}

void pollHardware() {
  const unsigned long now = millis();
  if (targetScale >= 0 && now - captureStarted >= 10000) {
    if (scaleCommand == ScaleCommand::WebEmpty || scaleCommand == ScaleCommand::WebLoaded) {
      const int i = targetScale;
      resetSamples(i);
      finishWebCapture(i, NAN, NAN, webCaptureSawUnstable ? "READING_UNSTABLE" : "CAPTURE_TIMEOUT");
    } else {
    resetSamples(targetScale);
    targetScale = -1;
    logOutput.println("[HX711] Capture timed out. Check power, DT and SCK.");
    }
  }
  int32_t readings[6];
  if (!readScalesTogether(readings)) return;
  for (int i = 0; i < 6; ++i) {
    const float raw = readings[i];
    if (raw <= -8388608.0f || raw >= 8388607.0f) {
      tracePickup(i, PickupDebug::Saturated, "RESET", "HX711_SATURATED", scaleState[i].slideTest.before);
      resetSamples(i);
      scaleState[i].slideTest = SlideTest();
      scaleState[i].previousCapture = NAN;
      continue;
    }

    auto& scale = scaleState[i];
    scale.latestRaw = raw;
    scale.sumRaw += raw;
    scale.minRaw = fminf(scale.minRaw, raw);
    scale.maxRaw = fmaxf(scale.maxRaw, raw);
    const bool capturing = targetScale == i;
    if (++scale.sampleCount < (capturing ? 16 : 12)) continue;

    const float mean = scale.sumRaw / scale.sampleCount;
    const float rawSpread = scale.maxRaw - scale.minRaw;
    resetSamples(i);
    if (capturing) {
      finishCapture(i, mean, rawSpread);
      continue;
    }
    const auto& calibration = scale.calibration;
    if (!calibration.tared || calibration.countsPerGram == 0) continue;

    scale.grams = (mean - calibration.zero) / calibration.countsPerGram;
    scale.lastSpread = rawSpread / fabsf(calibration.countsPerGram);
    const float threshold = calibration.pickupGrams;
    const float allowedSpread = threshold > 0 && isfinite(scale.emptyTolerance) ?
                                fminf(threshold, scale.emptyTolerance) / 3.0f :
                                threshold > 0 ? threshold / 3.0f : 0.25f;
    if (RTC_SERIAL_LOG && active[i] && now - scale.lastPickupLog >= 5000) {
      scale.lastPickupLog = now;
      logOutput.printf("[Pickup] ch=%d ready=%d automatic=%d refill=%s alarm=%s current=%.3f empty=%.3f loaded=%.3f spread=%.3f limit=%.3f\n",
                       i + 1, scale.refillReady, scale.automaticPickup,
                       scale.refillDate.c_str(), fired[i].c_str(), scale.grams,
                       scale.emptyGrams, scale.baseline, scale.lastSpread, allowedSpread);
    }
    const bool eligible = clockValid && active[i] &&
        pickupEnabled(active[i], scale.automaticPickup, scale.refillReady,
                      scale.testOnly ? scale.testCompleted : taken[i] == fired[i],
                      scale.refillDate, fired[i], today());
    auto& slide = scale.slideTest;
    const bool valid = isfinite(scale.grams) && fabsf(scale.grams) <= LOAD_CELL_CAPACITY_G &&
                       isfinite(scale.lastSpread);
    if (!eligible || !valid) {
      if (active[i] && scale.testOnly) {
        if (!valid) tracePickup(i, PickupDebug::Invalid, "RESET", "INVALID", slide.before);
        else tracePickup(i, PickupDebug::Manual, "WAIT",
                         scale.automaticPickup ? "NOT_ELIGIBLE" : "AUTO_OFF", slide.before);
      }
      slide = SlideTest();
    } else {
      const float reference = scale.testOnly ? scale.baseline : slide.before;
      const auto result = scale.testOnly
          ? slide.observeRefill(scale.grams, scale.lastSpread, scale.baseline,
                                scale.emptyGrams, threshold, scale.emptyTolerance, allowedSpread)
          : slide.observe(now, scale.grams, scale.lastSpread, scale.baseline,
                          scale.emptyGrams, threshold, scale.emptyTolerance, allowedSpread);
      if (RTC_SERIAL_LOG) {
        static const char* labels[] = {"WAIT","ARMED","MOTION","REVIEW","UNCHANGED","MATCH"};
        const float expected = scale.baseline - scale.emptyGrams;
        logOutput.printf("[Pickup] slide ch=%d %s mode=%s before=%.5f current=%.5f drop=%.5f expected=%.5f spread=%.5f reason=%s remaining=%.5f retry=%d error=%.5f maxError=%.5f partialNet=%.5f\n",
            i + 1, labels[result], scale.testOnly ? "test" : "regular",
            result == SlideTest::Armed ? slide.before : reference,
            scale.grams, reference - scale.grams, scale.baseline - scale.emptyGrams,
            scale.lastSpread, slide.diagnostic(),
            scale.grams - scale.emptyGrams, slide.nearEmpty,
            fabsf(reference - scale.grams - expected),
            scale.testOnly ? NAN : SlideTest::allowedError(expected, reference, scale.baseline, scale.emptyTolerance),
            slide.partial - scale.emptyGrams);
      }
      // Both paths retain the full-tray guard. reportReading separates test and intake.
      if (result == SlideTest::Matched && reportReading(i + 1, scale.grams, true)) {
        buzzerWindows[i].stop();
        if (BUZZER_PIN >= 0) updateBuzzer();
        scale.lastPublish = now;
        tracePickup(i, PickupDebug::Sample, "MATCH", "RESULT_QUEUED", reference, true);
        continue;
      }
      tracePickup(i, PickupDebug::Sample, PickupDebug::label(result),
                  result == SlideTest::Matched ? "QUEUE_FAILED" : slide.diagnostic(),
                  result == SlideTest::Armed ? slide.before : reference);
    }
    if (!valid || scale.lastSpread > allowedSpread) continue;
    scale.lastStable = now;
    scale.stableGrams = scale.grams;
    if (targetScale < 0 && now - scale.lastPublish >= WEIGHT_REPORT_INTERVAL_MS &&
        now - lastWeightReport >= WEIGHT_REPORT_SPACING_MS &&
        reportReading(i + 1, scale.grams, false)) {
      scale.lastPublish = now;
      lastWeightReport = now;
    }
  }
}

void loop() {
  if (CALIBRATION_MODE) {
    handleSerial();
    pollHardware();
    delay(5);
    return;
  }
  maintainNetwork();
  if (RTC_SERIAL_LOG) {
    static unsigned long lastRtcLog = millis();
    if (millis() - lastRtcLog >= 10000) {
      lastRtcLog = millis();
      printRtcStatus();
      static unsigned long lastScheduleLog = 0;
      if (millis() - lastScheduleLog >= 30000) {
        lastScheduleLog = millis();
        printScheduleStatus();
      }
    }
  }
  if (!clockValid) pollHardware();
  if (!clockValid) { delay(5); return; }
  DateTime now = rtc.now();
  const String date = rtcDate(now);
  syncReminderDate(date);
  for (int i = 0; i < 6; i++) {
    auto& scale = scaleState[i];

    const bool testing = scale.testOnly && scale.refillDate == date && scale.refillReady && !scale.testCompleted;
    const int alarmMinute = testing ? scale.testMinute : times[i];
    if (reminderDue(now.hour() * 60 + now.minute(), alarmMinute, days[i],
                    now.dayOfTheWeek(), testing, fired[i] == date, taken[i] == date)) {
      if (scale.refillId.length() && scale.refillDate == date && !scale.refillReady) continue;
      scale.baseline = alarmPickupBaseline(
        scale.refillReady && scale.refillDate == date, scale.refillLoadedGrams,
        scale.lastStable && millis() - scale.lastStable <= 3000 && targetScale != i,
        scale.stableGrams);
      // Store the dated reference before marking the reminder as fired.
      if (scale.refillDate <= date) saveReminderBaseline(i, date);
      const bool waitingForPickup = testing || taken[i] != date;
      if (waitingForPickup) startBuzzerWindow(i, now);
      fired[i] = date;
      prefs.putString(("fired" + String(i)).c_str(), date);
      active[i] = waitingForPickup;
      if (testing) tracePickup(i, PickupDebug::Alarm, "ALARM_STARTED", "OK", scale.slideTest.before);
      if (!isfinite(scale.baseline)) {
        logOutput.printf("[Pickup] ch=%d unavailable: no stable weight before reminder\n", i + 1);
      }
      if (scale.calibration.pickupGrams <= 0) {
        logOutput.printf("[Pickup] ch=%d disabled: threshold=0\n", i + 1);
      }
      if (!isfinite(scale.emptyGrams) || !isfinite(scale.emptyTolerance)) {
        logOutput.printf("[Pickup] ch=%d unavailable: record empty tray using empty N TOLERANCE_GRAMS\n", i + 1);
      }
      if (targetScale != i) resetSamples(i);
      logOutput.printf("Reminder for channel %d\n", i + 1);
      if (RTC_SERIAL_LOG) {
        Serial.printf("[ALARM] channel=%d time=%02u:%02u active=%d takenToday=%d baseline=%.3f threshold=%.3f\n",
                      i + 1, now.hour(), now.minute(), active[i], taken[i] == date,
                      scale.baseline, scale.calibration.pickupGrams);
      }
    }

  }
  const bool ringing = anyBuzzerRinging(millis());
  if (BUZZER_PIN < 0) buzzerMuted = pollIR();
  static bool previousMuted = false;
  if (buzzerMuted != previousMuted) {
    previousMuted = buzzerMuted;
    logOutput.println(buzzerMuted ? "[IR] Presence detected" : "[IR] Area clear");
  }
  static int previousBuzzerState = -1;
  const int buzzerState = !ringing ? 0 : buzzerMuted ? 1 : BUZZER_PIN < 0 ? 2 : 3;
  if (buzzerState != previousBuzzerState) {
    previousBuzzerState = buzzerState;
    logOutput.printf("[Buzzer] state=%d (0=idle 1=IR-muted 2=TX-logging 3=ringing)\n", buzzerState);
  }
  pollHardware();
#if MQTT_PICKUP_DEBUG
  servicePickupDebug();
#endif
  delay(20);
}
