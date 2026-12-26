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
    auto read = [&](float net, float spread) {
      const float empty = -1.0f;
      return detector.observeRefill(empty + net, spread, empty + dose.loaded,
                                    empty, .1f, .1f, .1f / 3);
    };
    assert(read(dose.loaded, .01f) == SlideTest::Waiting);
    assert(read(dose.first, .01f) == SlideTest::Waiting);
    assert(read(dose.second, .04f) == SlideTest::Waiting && detector.samples == 0);
    assert(read(dose.first, .01f) == SlideTest::Waiting);
    assert(read(NAN, .01f) == SlideTest::Review && detector.samples == 0);
    assert(read(dose.first, .01f) == SlideTest::Waiting);
    assert(read(dose.loaded, .01f) == SlideTest::Waiting && detector.samples == 0);
    assert(read(dose.first, .01f) == SlideTest::Waiting);
    assert(read(dose.second, .01f) == SlideTest::Matched);
  }
  // Compare both detectors on a known partial tray. A small residual can
  // fit the legacy empty tolerance, which is why this path is test-only.
  SlideTest refill, motion;
  motion.prime(0, .21f, .21f, .1f, .1f);
  motion.observe(1000, 12, 20, .21f, 0, .1f, .1f, .033f);
  for (unsigned i = 1; i <= 60; ++i) {
    assert(motion.observe(1000 + i * 1000, .08f, .01f, .21f, 0, .1f, .1f, .033f)
           != SlideTest::Matched);
    assert((refill.observeRefill(.08f, .01f, .21f, 0, .1f, .1f, .033f)
            == SlideTest::Matched) == (i >= 2));
  }
  puts("PASS: five recorded pairs, reset on invalid/noisy/full, partial-tray comparison");
}
