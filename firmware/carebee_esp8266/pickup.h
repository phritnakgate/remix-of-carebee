#pragma once

#include <math.h>

// Every medicine for this dose must leave the tray before confirmation.
inline bool completeTrayPickup(float loaded, float current, float empty,
                               float minimumDrop, float tolerance) {
  return isfinite(loaded) && isfinite(current) && isfinite(empty) &&
         isfinite(minimumDrop) && isfinite(tolerance) &&
         minimumDrop > 0 && tolerance > 0 &&
         loaded - empty > tolerance &&
         loaded - empty >= minimumDrop &&
         loaded - current >= minimumDrop &&
         fabsf(current - empty) <= tolerance;
}
