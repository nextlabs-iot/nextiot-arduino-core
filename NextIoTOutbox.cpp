#include "NextIoTOutbox.h"
#include "NextIoTJson.h"

#include <stdlib.h>

namespace {

const char kValueEnd = '\x1e';
const size_t kMostNames = 254;      // an index byte is the index plus one
const size_t kStringOverhead = 16;  // a String's heap block header and slack

}  // namespace


uint8_t NextIoTOutbox::intern(const String& name) {
  if (names_.empty()) names_.push_back(String());
  if (!name.length()) return 1;  // names_[0], "no unit"
  for (size_t i = 1; i < names_.size(); ++i) {
    if (names_[i] == name) return static_cast<uint8_t>(i + 1);
  }
  if (names_.size() >= kMostNames) return 0;
  names_.push_back(name);
  return static_cast<uint8_t>(names_.size());
}


bool NextIoTOutbox::push(time_t at, uint32_t takenMs, const std::vector<Reading>& values) {
  String record("C");
  record += String(static_cast<unsigned long>(at > 0 ? at : 0));
  record += ',';
  record += String(static_cast<unsigned long>(takenMs));
  for (const Reading& value : values) {
    const uint8_t key = intern(value.key);
    const uint8_t unit = intern(value.unit);
    if (!key || !unit) return false;  // over 253 different names and units at once
    record += static_cast<char>(key);
    record += static_cast<char>(unit);
    record += value.json;
    record += kValueEnd;
  }
  records_.push_back(record);
  return true;
}


void NextIoTOutbox::pushJson(const String& sample) {
  String record("J");
  record += sample;
  records_.push_back(record);
}


void NextIoTOutbox::dropFront(size_t count) {
  if (count > records_.size()) count = records_.size();
  records_.erase(records_.begin(), records_.begin() + count);
  // Names are kept only while a reading uses them.
  if (records_.empty()) clear();
}


void NextIoTOutbox::clear() {
  records_.clear();
  std::vector<String>().swap(records_);
  std::vector<String>().swap(names_);
}


String NextIoTOutbox::sampleJson(size_t index, time_t now, uint32_t nowMs, Stamper stamp, void* context) const {
  if (index >= records_.size()) return String();
  const String& record = records_[index];
  const char* p = record.c_str();
  if (p[0] == 'J') return record.substring(1);

  char* end = nullptr;
  time_t at = static_cast<time_t>(strtoul(p + 1, &end, 10));
  const uint32_t takenMs = static_cast<uint32_t>(strtoul(end + 1, &end, 10));
  if (at < 1600000000 && takenMs && now >= 1600000000) {
    at = now - static_cast<time_t>((nowMs - takenMs) / 1000UL);
  }
  const String measuredAt = at >= 1600000000 && stamp ? stamp(at, context) : String();

  String out;
  out.reserve(record.length() * 4 + 64);
  NextIoTJsonWriter json(out);
  json.beginObject();
  if (measuredAt.length()) json.field("measured_at", measuredAt);
  json.key("metrics").beginObject();
  bool anyUnit = false;
  for (const char* v = end; *v;) {
    const uint8_t key = static_cast<uint8_t>(v[0]), unit = static_cast<uint8_t>(v[1]);
    const char* text = v + 2;
    const char* stop = text;
    while (*stop && *stop != kValueEnd) ++stop;
    json.key(names_[key - 1]).raw(text, static_cast<size_t>(stop - text));
    if (unit > 1) anyUnit = true;
    v = *stop ? stop + 1 : stop;
  }
  json.endObject();
  if (anyUnit) {
    json.key("units").beginObject();
    for (const char* v = end; *v;) {
      const uint8_t key = static_cast<uint8_t>(v[0]), unit = static_cast<uint8_t>(v[1]);
      if (unit > 1) json.key(names_[key - 1]).value(names_[unit - 1]);
      const char* stop = v + 2;
      while (*stop && *stop != kValueEnd) ++stop;
      v = *stop ? stop + 1 : stop;
    }
    json.endObject();
  }
  json.endObject();
  return out;
}


size_t NextIoTOutbox::bytes() const {
  size_t total = (records_.capacity() + names_.capacity()) * sizeof(String);
  for (const String& record : records_) total += record.length() + kStringOverhead;
  for (const String& name : names_) total += name.length() + kStringOverhead;
  return total;
}
