#include "../carebee_esp8266/pickup-storage.h"
#include <assert.h>
#include <stdio.h>
#include <string>

int main() {
  const float values[] = {14297.625f, 625191.0625f, 0.10012345f,
                          0.10f, -0.2291234f, 1.4491234f};
  for (float value : values) {
    JsonDocument saved, restored;
    saved["valueBits"] = encodePickupFloat(value);
    std::string text;
    serializeJson(saved, text);
    assert(!deserializeJson(restored, text));
    assert(encodePickupFloat(decodePickupFloat(restored["valueBits"])) ==
           encodePickupFloat(value));
  }
  JsonDocument record;
  assert(isnan(decodePickupFloat(record["missingBits"])));
  record["oldFloat"] = 14297.625f;
  assert(isnan(decodePickupFloat(record["countsBits"])));
  record["countsBits"] = encodePickupFloat(14297.625f);
  assert(decodePickupFloat(record["countsBits"]) != 14297.75f);
  record["countsBits"] = "invalid";
  assert(isnan(decodePickupFloat(record["countsBits"])));
  puts("Pickup reference storage passed (exact JSON round trip, legacy/missing fields, changed calibration).");
}
