// MQTT endpoint weights with synthetic 1-second windows; not a raw HX711 trace.
#include <initializer_list>
#include "../slide-test.h"
#include <cassert>
#include <cstdio>
struct Run {
  SlideTest s;
  float full;
  uint32_t now = 0;
  Run(float loaded, float before):full(loaded) {
    s.prime(now,before,full,.1f,.1f);
    assert(read(before,.046f)==SlideTest::Waiting);
    assert(read(19.62f,60.f)==SlideTest::Motion);
  }
  SlideTest::Result read(float remaining,float spread=.012f) {
    now+=1000;
    return s.observe(now,remaining,spread,full,0,.1f,.1f,.033f);
  }
  void hold(float remaining,int seconds) {
    while(seconds--) assert(read(remaining)!=SlideTest::Matched);
  }
};
int main() {
  // Dec 26, 16:05. The measured drop briefly crossed below 0.10 g
  // after a near miss. Use synthetic one-second windows between readings.
  Run light(.127364f, .118159f);
  light.hold(.018959f, 11);
  light.hold(.014532f, 1);
  light.hold(.016877f, 1);
  light.hold(.020142f, 1);
  assert(light.s.reviewing && light.s.reason == SlideTest::MinimumDrop);
  light.hold(.015079f, 8);
  assert(light.read(.015364f) == SlideTest::Matched);
  light.hold(.015364f, 15);

  Run borderline(.127364f, .118159f);
  borderline.hold(.020142f, 44);
  assert(borderline.read(.020142f) == SlideTest::Review);
  assert(borderline.s.reason == SlideTest::Timeout);
  borderline.hold(.005f, 20);

  SlideTest median;
  median.prime(0, .130f, .130f, .1f, .1f);
  median.observe(1000, .129f, .01f, .130f, 0, .1f, .1f, .033f);
  median.observe(2000, .103f, .01f, .130f, 0, .1f, .1f, .033f);
  assert(median.before == .129f);

  // Noon MQTT results. Approximate the pre-motion reference with a nearby
  // full reading. The broker did not record every sensor window.
  const struct { float loaded, before, remaining; } noon[] = {
    {.156218f, .144443f, -.002222f}, {.282148f, .284186f, .005523f},
    {.158384f, .151718f, .017732f}, {.812359f, .790460f, -.003997f},
    {.528440f, .524480f, .012474f}, {.979962f, .991026f, .068917f},
    {.408895f, .413050f, .017560f}, {.112723f, .107704f, .003770f},
    {.801928f, .785232f, .091241f}, {.645247f, .633336f, -.079201f}
  };
  for (const auto& dose : noon) {
    Run pickup(dose.loaded, dose.before);
    pickup.hold(dose.remaining, 11);
    assert(pickup.read(dose.remaining) == SlideTest::Matched);
    Run lidOnly(dose.loaded, dose.before);
    lidOnly.hold(dose.before, 60);
    Run half(dose.loaded, dose.before);
    half.hold(dose.loaded * .5f, 60);
  }
  for(auto c : {1,3,4,5,6}) {
    const float full[]={0,.144977,0,.534137,.455698,.533365,.792622};
    const float before[]={0,.128459,0,.5312,.44929,.511346,.758809};
    const float remaining[]={0,-.017233,0,.021457,.025125,.013957,.061564};
    Run r(full[c],before[c]);
    if(c==6) {
      r.hold(.115f,19);
      assert(r.s.nearEmpty && r.s.reason==SlideTest::EmptyBand);
      r.hold(remaining[c],8);
    } else r.hold(remaining[c],11);
    assert(r.read(remaining[c])==SlideTest::Matched);
    r.hold(remaining[c],15);
  }
  Run second(.590959f,.573020f);
  second.hold(.111473f,60);
  assert(second.s.nearEmpty && second.s.reviewing);
  second.hold(.110334f,60);
  second.hold(.106671f,60);
  second.hold(.103126f,60);
  second.hold(.09924f,5);
  second.hold(.100217f,1); // reset the continuous in-band run
  second.hold(.09924f,8);
  assert(second.read(.09924f)==SlideTest::Matched);
  Run timeout(.590959f,.573020f);
  timeout.hold(.103126f,299);
  assert(timeout.read(.103126f)==SlideTest::Review && timeout.s.reason==SlideTest::Timeout);
  timeout.hold(.09924f,15);
  Run partial(.590959f,.573020f);
  partial.hold(.22f,46);
  assert(!partial.s.moving);
  Run interrupted(.590959f,.573020f);
  interrupted.hold(.111473f,60);
  assert(interrupted.read(.099f,1.0f)==SlideTest::Review);
  interrupted.hold(.099f,15);
  puts("PASS: six endpoints, C2 late recovery, C6 review, no duplicate, partial, interruption, timeout");
}
