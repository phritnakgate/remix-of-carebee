#include "../carebee_esp8266/pickup.h"
#include <assert.h>
#include <stdio.h>

int main() {
  // Regression: a saved full-tray reading survives motion at alarm time.
  const float refillLoaded = 0.470f;
  const float alarmReference = alarmPickupBaseline(true, refillLoaded, false, NAN);
  assert(alarmReference == refillLoaded);
  assert(alarmPickupBaseline(true, refillLoaded, true, 0.10f) == refillLoaded);
  assert(isnan(alarmPickupBaseline(true, NAN, true, 0.10f)));
  assert(isnan(alarmPickupBaseline(false, refillLoaded, false, NAN)));
  assert(alarmPickupBaseline(false, refillLoaded, true, 0.42f) == 0.42f);
  assert(!completeTrayPickup(alarmReference, 0.10f, -0.070f, 0.1f, 0.05f));
  assert(completeTrayPickup(alarmReference, -0.069f, -0.070f, 0.1f, 0.05f));
  assert(completeTrayPickup(alarmReference, -0.076f, -0.070f, 0.1f, 0.05f));

  // An offset empty reading is expected after calibration and is recorded.
  const float empty = 0.35f;
  const float tolerance = 0.10f;
  const float threshold = 0.40f;
  const float loaded = empty + 0.80f + 1.10f;
  assert(!completeTrayPickup(loaded, loaded, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty + 1.10f, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty + 0.80f, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty + 0.15f, empty, threshold, tolerance));
  assert(completeTrayPickup(loaded, empty, empty, threshold, tolerance));
  assert(completeTrayPickup(loaded, empty + 0.04f, empty, threshold, tolerance));
  assert(completeTrayPickup(loaded, empty - 0.04f, empty, threshold, tolerance));
  // A missing tray creates a large negative reading, not an empty tray reading.
  assert(!completeTrayPickup(loaded, empty - 5.0f, empty, threshold, tolerance));
  assert(!completeTrayPickup(empty, empty, empty, threshold, tolerance));
  assert(!completeTrayPickup(empty + 0.35f, empty - 0.09f, empty, threshold, tolerance));
  assert(completeTrayPickup(empty + 0.80f, empty, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty, empty, 0, tolerance));
  assert(!completeTrayPickup(loaded, empty, empty, threshold, 0));
  assert(!completeTrayPickup(NAN, empty, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, NAN, empty, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty, NAN, threshold, tolerance));
  assert(!completeTrayPickup(loaded, empty, empty, INFINITY, tolerance));
  assert(!completeTrayPickup(loaded, empty, empty, threshold, NAN));

  // Three or more medicines follow the same rule, including sequential pickup.
  for (int count = 3; count <= 6; ++count) {
    const float total = empty + count * 0.65f;
    for (int picked = 0; picked < count; ++picked) {
      assert(!completeTrayPickup(total, total - picked * 0.65f,
                                 empty, threshold, tolerance));
    }
    assert(completeTrayPickup(total, empty, empty, threshold, tolerance));
  }
  puts("Complete pickup cases passed (2-6 medicines, partial pickup, offset, noise, invalid input).");
}
