#include "../reminder-time.h"
#include <cassert>
#include <cstdio>

int main() {
  int old=25, now=26, next=27;
  for(int test=0; test<2; ++test) {
    assert(!resumeAlarm(now,old,true,false,old,true,test,false));
    assert(resumeAlarm(now,now,true,false,now,true,test,false));
    assert(!resumeAlarm(now,now,true,false,now,false,test,false));
    assert(!pickupEnabled(true,true,true,false,next,now,now));
    assert(pickupEnabled(true,true,true,false,next,next,next));
    assert(!captureAllowed(old,now,test));
    assert(captureAllowed(now,now,test));
    assert(captureAllowed(next,now,test)==!test);
  }
  assert(!resumeAlarm(now,now,true,true,now,true,false,false));
  assert(resumeAlarm(now,now,false,true,now,true,true,false));
  assert(!resumeAlarm(now,now,true,false,now,true,true,true));
  assert(matchesQueuedResult(true,2,old,123,true,2,old,123));
  assert(!matchesQueuedResult(true,2,now,124,true,2,old,123));
  assert(!matchesQueuedResult(true,2,old,124,true,2,old,123));
  assert(!matchesQueuedResult(false,2,now,0,false,2,old,0));
  assert(!matchesQueuedResult(false,2,old,0,true,2,old,123));
  for (int test = 0; test < 2; ++test) {
    assert(matchesRefillCancellation(1,now,test,1,now,test));
    assert(!matchesRefillCancellation(1,now,test,2,now,test));
    assert(!matchesRefillCancellation(1,now,test,1,next,test));
    assert(!matchesRefillCancellation(1,now,test,1,now,!test));
  }
  puts("PASS: reboot, midnight, capture dates, advance refill, repeated ACK");
}
