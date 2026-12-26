#pragma once
#include "slide-test.h"

// Test telemetry only. Never call the network or allocate in the ticker,
// HX711 read loop or MQTT callback. Snapshot before SlideTest loses its reference.
struct PickupDebug {
  enum Event : uint8_t { Alarm, Sample, Resync, Saturated, Invalid, Manual, Stopped, Cancelled, Output };
  Event event;
  uint8_t channel;
  uint32_t ms;
  const char *state, *reason;
  float empty, before, current, expected, minimumDrop, tolerance, spread, limit, partial;
  bool automatic, ir, buzzer, moving, reviewing, nearEmpty;
  unsigned stableWindows;
  float drop() const { return before - current; }
  float error() const { return fabsf(drop() - expected); }
  static const char* label(SlideTest::Result result) {
    static const char* const names[] = {"WAIT", "ARMED", "MOTION", "REVIEW", "UNCHANGED", "MATCH"};
    return names[result];
  }
};

// One short FIFO shared by six channels, no persistence, retries or offline backlog.
struct PickupDebugQueue {
  static constexpr unsigned capacity = 12;
  PickupDebug events[capacity];
  unsigned head = 0, count = 0;
  uint32_t sentAt = 0;
  struct Last {
    const char *state = nullptr, *reason = nullptr;
    uint32_t ms = 0;
    bool ir = false, buzzer = false;
  } last[6];
  void push(const PickupDebug& e) {
    Last& p = last[e.channel - 1];
    if (e.event == PickupDebug::Output) {
      if (!p.state || (p.ir == e.ir && p.buzzer == e.buzzer)) return;
    } else {
      const bool same = p.state == e.state && p.reason == e.reason;
      if (same && e.event != PickupDebug::Alarm && e.event != PickupDebug::Stopped &&
          e.event != PickupDebug::Cancelled && e.ms - p.ms < 3000 &&
          p.ir == e.ir && p.buzzer == e.buzzer) return;
      p.ms = e.ms;
      p.state = e.state;
      p.reason = e.reason;
    }
    p.ir = e.ir;
    p.buzzer = e.buzzer;
    if (count == capacity) discard();
    events[(head + count++) % capacity] = e;
  }
  void discard() { head = (head + 1) % capacity; --count; }
  bool pop(uint32_t now, PickupDebug& out) {
    while (count && now - events[head].ms > 2500) discard();
    if (!count || now - sentAt < 125) return false;
    sentAt = now;
    out = events[head];
    discard();
    return true;
  }
};
