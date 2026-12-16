#pragma once

// Internal: the outbox, readings waiting to be sent, kept compact in RAM.
//
// A reading as NextIoT's JSON repeats every metric name and unit:
//   {"measured_at":"2026-12-16T13:00:00+04:00","metrics":{"Temperature (indoor)":22.95,...},"units":{...}}
// is about 430 bytes for ten values. Here each name and unit is kept once,
// in a table, and a reading holds its time and, per value, two table indexes
// and the value's JSON text: about 140 bytes of RAM for the same reading, so
// an hour of readings every 10 s takes about 50 KB instead of 160 KB. The
// JSON is written only when a batch goes out.
//
// A reading taken while the clock was not set keeps its millis(), and gets
// its real time (now minus its age) once the clock is set: readings from a
// device that starts offline arrive with the time they were taken.

#include <Arduino.h>

#include <stdint.h>
#include <time.h>
#include <vector>


class NextIoTOutbox {
 public:
  struct Reading {
    String key;
    String json;  // the value as JSON: 22.95, true, "text"
    String unit;  // "" for none
  };

  // RFC 3339 text for `at` (seconds since 1970, UTC), or "" when unknown.
  using Stamper = String (*)(time_t at, void* context);

  // `at`: when it was measured (0 when the clock was not set). `takenMs`:
  // millis() then, to date it later; 0 for "never date it". False (and not
  // kept) when the outbox already holds 253 different names and units.
  bool push(time_t at, uint32_t takenMs, const std::vector<Reading>& values);
  // A sample already in NextIoT's JSON (from the flash outbox).
  void pushJson(const String& sample);

  size_t size() const { return records_.size(); }
  bool empty() const { return records_.empty(); }
  void dropFront(size_t count);
  void clear();

  // The reading at `index` as NextIoT's sample JSON. `now`/`nowMs` date a
  // reading taken before the clock was set; `now` below 1600000000 means
  // the clock is still not set and such a reading goes without a time.
  String sampleJson(size_t index, time_t now, uint32_t nowMs, Stamper stamp, void* context) const;

  // About how much RAM the outbox holds (records, names, bookkeeping).
  size_t bytes() const;

 private:
  // A record is one String: 'J' then a sample's JSON, or 'C' then
  // "<at>,<takenMs>" and per value: key index, unit index (each one byte,
  // the table index plus one, so never 0), the value's JSON, '\x1e'.
  uint8_t intern(const String& name);  // 0 when the table is full

  std::vector<String> records_;
  std::vector<String> names_;  // names_[0] is "" (no unit)
};
