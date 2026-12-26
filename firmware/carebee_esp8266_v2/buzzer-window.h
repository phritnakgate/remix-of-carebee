#pragma once

#include <stdint.h>

class BuzzerWindow {
public:
  static constexpr uint32_t durationMs = 5 * 60 * 1000UL;

  void start(uint32_t nowMs) {
    startFor(nowMs, durationMs);
  }

  void restore(uint32_t nowMs, uint32_t startedAtRtc, uint32_t nowRtc) {
    stop();
    if (startedAtRtc == 0 || nowRtc < startedAtRtc) return;
    const uint32_t elapsedSeconds = nowRtc - startedAtRtc;
    if (elapsedSeconds >= durationMs / 1000) return;
    // Round up the elapsed time because the RTC stores whole seconds.
    startFor(nowMs, durationMs - (elapsedSeconds + 1) * 1000);
  }

  void stop() {
    remainingMs = 0;
  }

  bool isRinging(uint32_t nowMs) {
    if (nowMs - startedAtMs >= remainingMs) stop();
    return remainingMs != 0;
  }

private:
  uint32_t startedAtMs = 0;
  uint32_t remainingMs = 0;

  void startFor(uint32_t nowMs, uint32_t duration) {
    startedAtMs = nowMs;
    remainingMs = duration;
  }
};
