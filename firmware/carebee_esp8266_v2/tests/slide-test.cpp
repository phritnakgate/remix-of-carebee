// clang++ -std=c++11 tests/slide-test.cpp -o /tmp/slide-check && /tmp/slide-check
#include "../slide-test.h"
#include <cassert>
#include <cstdio>

using S = SlideTest;
struct Trial {
  S s;
  uint32_t t = 0;
  S::Result read(float weight, float spread = .012f) {
    t += 1300;
    return s.observe(t, weight, spread, 10.464f, 10.f, .1f, .1f, .033f);
  }
  void start() {
    assert(read(10.464f) == S::Waiting);
    read(10.465f);
    assert(read(10.464f) == S::Armed);
    assert(read(19.62f, 60.686f) == S::Motion);
    assert(s.moving);
  }
};

int main() {
  // Measured deltas, simulated windows at a regular interval.
  const struct { float drop; S::Result expected; } cases[] = {
    {.154f,S::Review}, {-.032f,S::Unchanged}, {.034f,S::Unchanged},
    {.014f,S::Unchanged}, {4.117f,S::Review}, {-2.65f,S::Review},
    {.22f,S::Review}, {0,S::Unchanged}, {.463f,S::Matched}, {.465f,S::Matched}
  };
  for (auto c : cases) {
    Trial x;
    x.start();
    for (int j=0;j<9;j++) assert(x.read(10.464f-c.drop)==S::Waiting);
    assert(x.read(10.464f-c.drop)==c.expected);
    assert(!x.s.moving || x.s.reviewing);
    assert(x.read(10.464f-c.drop)!=S::Matched);
  }
  Trial a;
  a.start();
  for (int i=0;i<6;i++) assert(a.read(10.f)==S::Waiting);
  assert(a.read(10.f,.5f)==S::Waiting);
  for (int i=0;i<6;i++) assert(a.read(10.f)==S::Waiting);
  a.t+=5000;
  assert(a.read(10.f)==S::Review);
  Trial b;
  for(int i=0;i<20;i++) assert(b.read(10.f)==S::Review);
  Trial c;
  c.start();
  assert(c.read(NAN)==S::Review);
  Trial d;
  d.start();
  for(int i=0;i<34;i++) assert(d.read(10.f,1.f)==S::Waiting);
  assert(d.read(10.f,1.f)==S::Review);
  puts("PASS: 10 delta cases, stability restart, gap, stale reference, NaN, timeout");
}
