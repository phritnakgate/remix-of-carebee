#pragma once
#include "pickup-debug.h"

// Called only from the sketch's main context. The buzzer flag represents the
// shared sound request (including other channels), not the 350 ms pulse phase.
static PickupDebugQueue debugQueue;
static String debugTopic;

static void tracePickup(int i, PickupDebug::Event event, const char* state,
                        const char* reason, float reference, bool finalEvent = false) {
  const auto& s = scaleState[i];
  if (!s.testOnly || (!active[i] && !finalEvent)) return;
  const auto& slide = s.slideTest;
  const uint32_t now = millis();
  const bool invalid = event == PickupDebug::Resync || event == PickupDebug::Saturated ||
                       event == PickupDebug::Invalid;
  const bool ir = buzzerMuted;
  const float threshold = s.calibration.pickupGrams;
  debugQueue.push({event, uint8_t(i + 1), now, state, reason,
    s.emptyGrams, reference - s.emptyGrams, invalid ? NAN : s.grams - s.emptyGrams,
    s.baseline - s.emptyGrams, threshold, s.emptyTolerance, invalid ? NAN : s.lastSpread,
    fminf(threshold, s.emptyTolerance) / 3.0f, slide.partial - s.emptyGrams,
    s.automaticPickup, ir, BUZZER_PIN >= 0 && !ir && anyBuzzerRinging(now),
    slide.moving, slide.reviewing, slide.nearEmpty, slide.samples});
}

static void servicePickupDebug() {
  for (int i = 0; i < 6; ++i) {
    const auto& s = scaleState[i];
    if (active[i] && s.testOnly && !s.testCompleted && s.refillReady)
      tracePickup(i, PickupDebug::Output, "OUTPUT", "OK", s.slideTest.before);
  }
  if (!client.connected()) {
    debugQueue.count = 0;
    return;
  }
  PickupDebug e;
  if (!debugQueue.pop(millis(), e)) return;
  JsonDocument doc;
  doc["type"] = "pickup_debug";
  doc["compartment"] = e.channel;
  doc["uptimeMs"] = e.ms;
  doc["state"] = e.state;
  doc["reason"] = e.reason;
  // All weights in grams. Only emptyGrams is absolute, the rest are net
  // weights or differences. Missing references are null, never a fake zero.
  auto number = [&](const char* key, float value) {
    if (isfinite(value)) doc[key] = value;
    else doc[key] = nullptr;
  };
  number("emptyGrams", e.empty);
  number("before", e.before);
  number("current", e.current);
  number("expected", e.expected);
  number("drop", e.drop());
  number("error", e.error());
  doc["algorithm"] = "slide";
  doc["stableWindows"] = e.stableWindows;
  number("maxError", isfinite(e.before) && isfinite(e.expected)
      ? SlideTest::allowedError(e.expected, e.before, e.expected, e.tolerance) : NAN);
  number("spread", e.spread);
  number("limit", e.limit);
  number("minimumDrop", e.minimumDrop);
  number("tolerance", e.tolerance);
  number("partialNet", e.partial);
  doc["automatic"] = e.automatic;
  doc["ir"] = e.ir;
  doc["buzzer"] = e.buzzer;
  doc["paused"] = false; // Legacy motion-pause flag. IR has its own field.
  doc["moving"] = e.moving;
  doc["reviewing"] = e.reviewing;
  doc["nearEmpty"] = e.nearEmpty;
  char payload[768];
  if (doc.overflowed()) return;
  size_t n = serializeJson(doc, payload, sizeof(payload));
  if (n && n < sizeof(payload))
    client.publish(debugTopic.c_str(), reinterpret_cast<const uint8_t*>(payload), n, false);
}
