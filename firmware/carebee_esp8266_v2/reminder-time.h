#pragma once
#include <stdint.h>

// RTC minute of day. Only a just-completed refill can start a late alarm.
inline bool reminderDue(int minute, int scheduled, uint8_t dayMask, int weekday,
                        bool testing, bool alreadyFired, bool alreadyTaken,
                        bool finishingRefill = false) {
  if (scheduled < 0 || scheduled >= 1440 || alreadyFired) return false;
  if (!testing && (alreadyTaken || !(dayMask & (1u << weekday)))) return false;
  return finishingRefill ? minute >= scheduled : minute == scheduled;
}

template<class Date>
inline bool pickupEnabled(bool active, bool automatic, bool ready, bool finished,
                          const Date& refill, const Date& fired, const Date& today) {
  return active && automatic && ready && !finished && refill == today && fired == today;
}

template<class Date>
inline bool resumeAlarm(const Date& today, const Date& fired, bool scheduled, bool taken,
                        const Date& refill, bool ready, bool testOnly, bool completed) {
  if (fired != today) return false;
  if (refill == today) {
    if (!ready) return false;
    if (testOnly) return !completed;
  }
  return scheduled && !taken;
}

template<class Date>
inline bool captureAllowed(const Date& date, const Date& today, bool testOnly) {
  return date == today || (!testOnly && date > today);
}

template<class Value>
inline bool matchesQueuedResult(bool test, int channel, const Value& date, const Value& id,
                                bool testAck, int ackChannel, const Value& ackDate, const Value& ackId) {
  return test == testAck && channel == ackChannel && date == ackDate && (!test || id == ackId);
}

// Cancellation is scoped to the original dated setup, never to a channel alone.
template<class Value>
inline bool matchesRefillCancellation(const Value& id, const Value& date, bool test,
                                      const Value& currentId, const Value& currentDate, bool currentTest) {
  return id == currentId && date == currentDate && test == currentTest;
}
