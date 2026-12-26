// clang++ -std=c++11 tests/six-channel.cpp -o /tmp/six-check && /tmp/six-check
#include "../reminder-time.h"
#include "../slide-test.h"
#include <cassert>
#include <cstdio>

int main() {
  const int today=20261225, tomorrow=20261226;
  assert(!pickupEnabled(true,true,true,false,tomorrow,today,today));
  assert(!pickupEnabled(true,true,true,false,today,today,tomorrow));
  assert(!pickupEnabled(true,false,true,false,today,today,today));
  assert(!pickupEnabled(true,true,false,false,today,today,today));
  assert(!pickupEnabled(true,true,true,true,today,today,today));
  assert(!reminderDue(480,480,1<<5,6,false,false,false));
  assert(!reminderDue(480,480,127,6,false,false,true));
  assert(!reminderDue(480,-1,127,6,false,false,false));
  for (int test=0;test<2;test++) {
    for(int ch=0;ch<6;ch++) {
      const int due = 480 + ch;
      const int mask = test ? 0 : 1<<6;
      // Before due, including a cold start with a restored future refill.
      assert(!reminderDue(due-1,due,mask,6,test,false,test,true));
      assert(!reminderDue(due-1,due,mask,6,test,false,test));
      assert(reminderDue(due,due,mask,6,test,false,test));
      assert(!reminderDue(due,due,mask,6,test,true,test));
      assert(reminderDue(due+1,due,mask,6,test,false,test,true));
      assert(!pickupEnabled(false,true,true,false,tomorrow,tomorrow,tomorrow));
      assert(pickupEnabled(true,true,true,false,tomorrow,tomorrow,tomorrow));
      SlideTest detectors[6];
      for(int i=0;i<6;i++) {
        const float loaded=11.12479f+i;
        const float base=alarmPickupBaseline(true,loaded,true,loaded-.0238f);
        assert(base==loaded);
        detectors[i].prime(0,loaded-.0238f,base,.1f,.1f);
      }
      for(int j=1;j<=11;j++) {
        for(int i=0;i<6;i++) {
          float empty=10.63642f+i, loaded=11.12479f+i;
          const bool touched=(i==ch && j==1);
          float grams=i==ch ? (touched ? 19.62f : empty+.000316f) : loaded-.0238f;
          auto result=detectors[i].observe(1300*j,grams,touched ? 60.686f : .012f,
                                           loaded,empty,.1f,.1f,.033f);
          assert((result==SlideTest::Matched)==(i==ch && j==11));
          assert(detectors[i].moving==(i==ch && j<11));
        }
      }
    }
  }
  puts("PASS: schedule and day guards, restored baseline, 6 channels x 2 modes, isolated motion and match");
}
