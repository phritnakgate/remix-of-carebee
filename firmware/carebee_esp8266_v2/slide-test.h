#pragma once
#include <math.h>
#include <stdint.h>
#include "pickup.h"

// One instance per compartment, shared logic for test and scheduled refills. Weight alone cannot establish lid position or ingestion.
struct SlideTest {
  enum Result { Waiting, Armed, Motion, Review, Unchanged, Matched };
  enum Reason { None, Invalid, Gap, Timeout, Reference, Spread, Settling,
                MinimumDrop, EmptyBand, DropError, StableRetry, RecheckMotion };
  Reason reason = None;
  const char* diagnostic() const {
    static const char* const names[] = {"OK","INVALID","GAP","TIMEOUT","REFERENCE",
      "SPREAD","SETTLING","MIN_DROP","EMPTY_BAND","DROP_ERROR","STABLE_RETRY","RECHECK_MOTION"};
    return names[reason];
  }
  float partial = NAN; // Last settled residual, only valid within this alarm.
  float before = NAN, low = NAN, high = NAN;
  float previousFull = NAN, olderFull = NAN;
  uint32_t started = 0, quietSince = 0, last = 0;
  unsigned samples = 0;
  bool moving = false;
  bool reviewing = false;
  bool nearEmpty = false;
  bool validRun = false;
  uint32_t validSince = 0;

  static float allowedError(float expected, float reference, float loaded, float tolerance) {
    return fminf(expected * 0.20f, tolerance + fabsf(reference - loaded));
  }
  void prime(uint32_t now, float grams, float loaded, float threshold, float tolerance) {
    if (isfinite(grams) && isfinite(loaded) && threshold > 0 && tolerance > 0 &&
        fabsf(grams - loaded) <= fminf(tolerance, threshold * 0.5f)) {
      before = low = high = grams;
      previousFull = grams;
      samples = 1;
      last = quietSince = now;
    }
  }
  Result finish(Result result, Reason why = None) {
    reason = why;
    reviewing = nearEmpty = validRun = false;
    moving = false;
    samples = 0;
    partial = before = NAN;
    return result;
  }

  // Dec 15 detector for test rounds. Count consecutive complete windows
  // against the saved refill even when the live pre-motion reading is absent.
  Result observeRefill(float grams, float spread, float loaded, float empty,
                       float threshold, float tolerance, float limit) {
    before = loaded;
    if (!isfinite(grams) || !isfinite(spread) || spread < 0 ||
        !isfinite(loaded) || !isfinite(empty) || !(limit > 0) ||
        !(threshold > 0 && tolerance > 0) || loaded - empty <= tolerance ||
        loaded - empty < threshold) {
      samples = 0;
      reason = Invalid;
      return Review;
    }
    if (spread > limit) reason = Spread;
    else if (loaded - grams < threshold) reason = MinimumDrop;
    else if (!completeTrayPickup(loaded, grams, empty, threshold, tolerance)) reason = EmptyBand;
    else {
      if (samples < 2) ++samples;
      reason = samples == 2 ? None : Settling;
      return samples == 2 ? Matched : Waiting;
    }
    samples = 0;
    return Waiting;
  }

  Result observe(uint32_t now, float grams, float spread, float loaded,
                 float empty, float threshold, float tolerance, float limit) {
    reason = None;
    const float expected = loaded - empty;
    if (!isfinite(grams) || !isfinite(spread) || spread < 0 ||
        !isfinite(expected) || !(threshold > 0 && tolerance > 0 && limit > 0) ||
        expected <= tolerance || expected < threshold)
      return finish(Review, Invalid);
    const bool gap = (moving || samples) && uint32_t(now - last) > 3500;
    last = now;
    if (gap) return finish(Review, Gap);
    const uint32_t elapsed = uint32_t(now - started);
    // A borderline empty reading can settle slowly.
    if (moving && elapsed >= (nearEmpty ? 300000u : 45000u))
      return finish(Review, Timeout);

    const float band = fminf(0.030f, limit);
    // A partial tray cannot arm from scratch. Require another distinct slide
    // from the settled residual, never infer a second pickup from slow drift.
    const bool resuming = isfinite(partial);
    if (!moving && resuming && spread < 0.10f) {
      if (spread <= limit) {
        if (fabsf(grams - partial) > band) return finish(Review, Reference);
        quietSince = now;
      } else if (uint32_t(now - quietSince) > 3500) {
        return finish(Review, Spread);
      }
      return Waiting;
    }
    // Capture a local pre-motion reference only near the saved full tray.
    if (!moving && isfinite(before) &&
        (spread >= 0.10f || fabsf(grams - before) >= threshold)) {
      moving = true;
      started = now;
      samples = 0;
      return Motion;
    }
    if (moving && nearEmpty && spread >= 0.10f) {
      nearEmpty = false;
      // A near miss may also be a small remaining item. After a new slide,
      // require a further drop beyond noise, with a fresh settling window.
      if (samples >= 3 && low - empty > band && uint32_t(now - quietSince) >= 8000) {
        partial = low;
        validRun = false;
        samples = 0;
        started = now;
        reason = RecheckMotion;
        return Review;
      }
      if (elapsed >= 45000) return finish(Review, Timeout);
    }
    if (spread > limit) {
      reason = Spread;
      validRun = false;
      samples = 0;
      // Preserve the armed reference across a short noisy lead-in to a slide.
      if (!moving && isfinite(before) && uint32_t(now - quietSince) > 3500)
        before = NAN;
      return Waiting;
    }
    if (!moving && fabsf(grams - loaded) > fminf(tolerance, threshold * 0.5f))
      return finish(Review, Reference);
    const float drop = before - grams;
    // The saved dose and the live pre-motion weight can differ. Allow only
    // measured baseline drift, capped at 20% of the dose, never widen Empty.
    const float error = allowedError(expected, before, loaded, tolerance);
    if (moving) {
      if (nearEmpty && (drop < threshold || fabsf(grams - empty) > tolerance + band ||
                        fabsf(drop - expected) > error + band)) {
        nearEmpty = false;
        if (elapsed >= 45000) return finish(Review, Timeout);
      }
      const bool complete = completeTrayPickup(loaded, grams, empty, threshold, tolerance);
      if (drop < threshold || loaded - grams < threshold ||
          (resuming && partial - grams <= band)) reason = MinimumDrop;
      else if (!complete) reason = EmptyBand;
      else if (fabsf(drop - expected) > error) reason = DropError;
      if (reason != None) validRun = false;
      else if (!validRun) {
        validSince = now;
        validRun = true;
      }
    }
    if (!samples || fmaxf(high, grams) - fminf(low, grams) > band) {
      low = high = grams;
      quietSince = now;
      samples = 1;
      if (!moving) {
        before = NAN;
        previousFull = grams;
      }
      return Waiting;
    }
    low = fminf(low, grams);
    high = fmaxf(high, grams);
    if (samples < 3) ++samples;
    if (!moving) {
      // Use the median of three consecutive full windows. A single low
      // reading just before the slide can otherwise hide a small pickup.
      const float oldest = olderFull;
      olderFull = previousFull;
      previousFull = grams;
      if (samples < 3) return Waiting;
      const bool first = !isfinite(before);
      const float lower = fminf(oldest, olderFull);
      const float upper = fmaxf(oldest, olderFull);
      before = fmaxf(lower, fminf(grams, upper));
      quietSince = now;
      return first ? Armed : Waiting;
    }
    if (samples < 3) return Waiting;
    if (uint32_t(now - quietSince) < 8000 || elapsed < 12000) {
      if (reason == None) reason = Settling;
      return Waiting;
    }
    if (validRun) {
      if (uint32_t(now - validSince) >= 8000) return finish(Matched);
      reason = StableRetry;
      return Waiting;
    }
    // Keep the full reference across multiple movements
    // and restart the settling timer only on a fresh physical disturbance.
    if (drop > fminf(tolerance, threshold * 0.5f) && grams - empty > error + band) {
      quietSince = now;
      partial = grams;
      moving = reviewing = nearEmpty = false;
      samples = 1; // keep the gap check active
      return Review;
    }
    if (fabsf(drop) < threshold) {
      // A light tray can cross the minimum while settling. Keep the original
      // reference only for a near miss within the normal 45 s motion window.
      // Every sample in the final 8 s still has to pass all original gates.
      if (!resuming && drop > 0 && threshold - drop <= band &&
          fabsf(grams - empty) <= band && fabsf(drop - expected) <= error + band) {
        reviewing = true;
        return Review;
      }
      return finish(Unchanged, MinimumDrop);
    }
    // REVIEW keeps the original reference. Only near misses may retry past
    // 45 s. A large residual, partial dose or lid removal cannot extend it.
    reviewing = true;
    nearEmpty = drop >= threshold && fabsf(grams - empty) <= tolerance + band &&
                fabsf(drop - expected) <= error + band;
    return Review;
  }
};
