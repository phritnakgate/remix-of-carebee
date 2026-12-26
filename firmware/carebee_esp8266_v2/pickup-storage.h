#pragma once

#include <ArduinoJson.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

// ArduinoJson can round decimal floats. Persist their exact 32-bit representation.
inline uint32_t encodePickupFloat(float value) {
  static_assert(sizeof(float) == sizeof(uint32_t), "32-bit float required");
  uint32_t bits;
  memcpy(&bits, &value, sizeof(bits));
  return bits;
}

inline float decodePickupFloat(JsonVariantConst stored) {
  if (!stored.is<uint32_t>()) return NAN;
  const uint32_t bits = stored.as<uint32_t>();
  float value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}
