// Host-side check with the same ArduinoJson 7 headers as the board.
#include <ArduinoJson.h>
#include <cassert>
#include <string>
#include <iostream>
#include "../../slide-test.h"
using String = std::string;
uint32_t tick = 1000;
uint32_t millis() { return tick; }
struct {
  bool online = true;
  bool connected() { return online; }
  std::string payload;
  unsigned sent = 0;
  void publish(const char* topic, const uint8_t* p, size_t n, bool retain) {
    assert(std::string(topic) == "medicine/debug/test" && !retain);
    payload.assign(reinterpret_cast<const char*>(p), n);
    ++sent;
  }
} client;
bool active[6] = {true};
struct Scale {
  bool testOnly = false, testCompleted = false, refillReady = true, automaticPickup = true;
  float grams = 10.03, emptyGrams = 10, baseline = 10.4, emptyTolerance = .1, lastSpread = .01;
  SlideTest slideTest;
  struct { float pickupGrams = .1; } calibration;
} scaleState[6];
const int BUZZER_PIN = 1;
bool buzzerMuted = false;
bool anyBuzzerRinging(uint32_t) { return active[0]; }
#include "../../pickup-debug-mqtt.h"
int main() {
  debugTopic = "medicine/debug/test";
  auto& s = scaleState[0];
  tracePickup(0, PickupDebug::Sample, "WAIT", "OK", NAN);
  servicePickupDebug();
  assert(!client.sent);
  s.testOnly = true;
  tracePickup(0, PickupDebug::Alarm, "ALARM_STARTED", "OK", NAN);
  servicePickupDebug();
  JsonDocument d;
  assert(!deserializeJson(d, client.payload));
  assert(d["before"].isNull() && d["maxError"].isNull() && d["buzzer"] == true);
  s.slideTest.prime(tick, s.baseline, s.baseline, .1f, .1f);
  assert(s.slideTest.observe(tick, s.grams, s.lastSpread, s.baseline, s.emptyGrams,
                             .1f, .1f, .033f) == SlideTest::Motion);
  tracePickup(0, PickupDebug::Sample, "MOTION", "OK", s.baseline);
  servicePickupDebug();
  assert(client.sent == 1);
  tick += 125;
  servicePickupDebug();
  assert(client.sent == 2 && !deserializeJson(d, client.payload));
  assert(d["paused"] == false && d["buzzer"] == true && d["moving"] == true);
  assert(fabs(d["current"].as<double>() - .03) < .00001);
  assert(fabs(d["drop"].as<double>() - .37) < .00001);
  assert(fabs(d["error"].as<double>() - .03) < .00001);
  assert(fabs(d["maxError"].as<double>() - .08) < .00001 && d["stableWindows"] == 0);
  assert(d["algorithm"] == "slide");
  assert(!d["device_key"] && !d["isTake"] && !d["refillId"]);
  std::cout << client.payload << '\n';
  tracePickup(0, PickupDebug::Sample, "MOTION", "OK", s.baseline);
  assert(!debugQueue.count);
  buzzerMuted = true;
  tick += 125;
  servicePickupDebug();
  assert(client.sent == 3 && !deserializeJson(d,client.payload) && d["ir"] == true && d["buzzer"] == false);
  tracePickup(0, PickupDebug::Resync, "RESET", "HX711_RESYNC", NAN);
  tick += 125;
  servicePickupDebug();
  assert(!deserializeJson(d,client.payload) && d["current"].isNull());
  active[0] = false;
  tracePickup(0, PickupDebug::Sample, "MATCH", "RESULT_QUEUED", 10.39f, true);
  tick += 125;
  servicePickupDebug();
  assert(!deserializeJson(d,client.payload) && d["state"] == "MATCH");
  for (int i=0; i<20; ++i) tracePickup(0, PickupDebug::Stopped, "STOPPED", "WEB", NAN, true);
  assert(debugQueue.count == PickupDebugQueue::capacity);
  client.online = false;
  servicePickupDebug();
  assert(!debugQueue.count);
}
