#include "../slide-test.h"
#include <cassert>
#include <cstdio>

struct Tray {
  SlideTest s;
  uint32_t now = 0;
  float full;
  Tray(float loaded,float before): full(loaded) {
    s.prime(0,before,loaded,.1f,.1f);
    touch();
  }
  SlideTest::Result read(float net,float spread=.012f) {
    now+=1000;
    return s.observe(now,net,spread,full,0,.1f,.1f,.033f);
  }
  void touch() { assert(read(9,5)==SlideTest::Motion); }
  void hold(float net,int seconds) {
    while(seconds--) assert(read(net)!=SlideTest::Matched);
  }
  void finish(float net) {
    touch();
    hold(net,11);
    assert(read(net)==SlideTest::Matched);
    hold(net,20);
  }
};
int main() {
  Tray small(.146671f,.135459f);
  small.hold(.033216f,20);
  small.hold(.027805f,20);
  assert(small.s.reason==SlideTest::DropError);
  Tray three(.292603f,.292603f);
  three.hold(.108449f,60);
  three.hold(.099923f,310);
  assert(!three.s.moving && isfinite(three.s.partial));
  three.finish(-.011551f);
  Tray five(.658934f,.658934f);
  five.hold(.161931f,90);
  five.touch();
  five.hold(.160f,60); // lid only
  five.finish(-.003421f);
  Tray fast(.658934f,.658934f);
  fast.hold(.16f,15);
  fast.finish(.01f);
  Tray borderline(.590959f,.573020f);
  borderline.hold(.111473f,60);
  assert(borderline.read(9,5)==SlideTest::Review);
  borderline.hold(.01f,11);
  assert(borderline.read(.01f)==SlideTest::Matched);
  Tray multi(.6f,.6f);
  multi.hold(.52f,60);
  multi.touch();
  multi.hold(.25f,60);
  multi.finish(0);
  Tray pressure(.6f,.6f);
  pressure.hold(.25f,60);
  pressure.touch();
  pressure.hold(.9f,60);
  pressure.hold(.25f,60);
  Tray drift(.658934f,.658934f);
  drift.hold(.16f,60);
  for(int i=159;i>=0;--i) drift.hold(i*.001f,1);
  drift.hold(0,30);
  puts("PASS: synthetic C2 drop error, C3/C5 repeated pickups, lid, drift");
}
