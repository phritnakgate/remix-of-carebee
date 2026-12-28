#include <initializer_list>
#include "../slide-test.h"
#include <cassert>
#include <cstdio>

int main() {
  // Pairs of published samples, not necessarily adjacent HX711 windows.
  const struct { float loaded, first, second; } cases[] = {
    {.166517f, .013708f, .021500f}, {.176207f, .057939f, .048336f},
    {.209425f, .040307f, .031079f}, {.163893f, .019616f, .020075f},
    {.189576f, .087915f, .087371f}
  };
  for (auto dose : cases) {
    SlideTest detector;
    // A pair near empty without a full reference must never confirm pickup.
    const float empty = -1.0f;
    uint32_t now = 0;
    for (float net : {dose.first, dose.second}) {
      now += 1000;
      assert(detector.observe(now, empty + net, .01f, empty + dose.loaded,
                              empty, .1f, .1f, .1f / 3) != SlideTest::Matched);
    }
  }

  // Session 4 channel 6: already low at alarm onset, then two stable readings.
  SlideTest ch6;
  ch6.prime(0, .038877f, .105764f, .05f, .05f);
  assert(!isfinite(ch6.before));
  auto read = [&](uint32_t ms, float grams, float spread) {
    return ch6.observe(ms, grams, spread, .105764f, 0, .05f, .05f, .05f / 3);
  };
  assert(read(1142, .037537f, .0092f) == SlideTest::Review);
  assert(read(3064, .041992f, .006702f) == SlideTest::Review);
  assert(ch6.reason == SlideTest::Reference);

  // Reacquire a full tray, detect movement and wait for the regular settling time.
  for (unsigned i = 4; i <= 6; ++i)
    assert(read(i * 1000, .105764f, .005f) == (i == 6 ? SlideTest::Armed : SlideTest::Waiting));
  assert(read(7000, 3, 5) == SlideTest::Motion);
  for (unsigned i = 8; i < 19; ++i)
    assert(read(i * 1000, .001f, .005f) != SlideTest::Matched);
  assert(read(19000, .001f, .005f) == SlideTest::Matched);

  // Residual fits the empty tolerance but exceeds the allowed drop error.
  SlideTest motion;
  motion.prime(0, .21f, .21f, .1f, .1f);
  motion.observe(1000, 12, 20, .21f, 0, .1f, .1f, .033f);
  for (unsigned i = 1; i <= 60; ++i) {
    assert(motion.observe(1000 + i * 1000, .08f, .01f, .21f, 0, .1f, .1f, .033f)
           != SlideTest::Matched);
  }
  puts("PASS: unarmed pairs, channel 6 low start, settled pickup, partial tray");
}
