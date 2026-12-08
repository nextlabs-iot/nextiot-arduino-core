#pragma once

// NextIoT's own JSON: a writer that appends to a String, and a reader that
// looks into JSON text without copying it. Small on purpose: it knows the
// messages NextIoT exchanges, needs no other library and allocates only the
// strings it is asked for.
//
//   String body;
//   NextIoTJsonWriter json(body);
//   json.beginObject().key("level").value("info").key("count").value(3).endObject();
//
//   NextIoTJson answer = NextIoTJson::parse(response);   // checks the whole text
//   if (answer["status"].equals("accepted")) { ... }
//   uint32_t id = answer["release"]["id"].uint();
//
// A view (NextIoTJson) points into the text it was parsed from: keep that text
// unchanged while the view, or any view taken from it, is in use.

#include <Arduino.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <type_traits>


class NextIoTJson {
 public:
  enum Type : uint8_t { Missing = 0, Null, Bool, Number, Text, Array, Object };

  NextIoTJson() = default;

  // One whole JSON value (surrounding white space allowed). Anything else,
  // or nesting deeper than 24 levels, gives a Missing view.
  static NextIoTJson parse(const char* text, size_t length);
  static NextIoTJson parse(const String& text) { return parse(text.c_str(), text.length()); }

  Type type() const { return type_; }
  bool ok() const { return type_ != Missing; }
  bool isNull() const { return type_ == Null; }
  bool isBool() const { return type_ == Bool; }
  bool isNumber() const { return type_ == Number; }
  bool isString() const { return type_ == Text; }
  bool isArray() const { return type_ == Array; }
  bool isObject() const { return type_ == Object; }

  // A member of an object, or an item of an array; Missing when there is none.
  NextIoTJson operator[](const char* key) const;
  NextIoTJson at(size_t index) const;
  // Items of an array or members of an object.
  size_t size() const;

  // A string's text, else `fallback`.
  String str(const char* fallback = "") const;
  // A string's text; null and Missing give ""; anything else its JSON.
  String text() const;
  // The value as JSON ("" when Missing).
  String json() const;
  // True when this is a string equal to `value`.
  bool equals(const char* value) const;
  // Numbers. uint() and integer() take only whole numbers in range.
  double number(double fallback = 0) const;
  uint32_t uint(uint32_t fallback = 0) const;
  long integer(long fallback = 0) const;
  bool boolean(bool fallback = false) const;

  // Walking an array or an object:
  //   NextIoTJson::Cursor at; NextIoTJson item;
  //   while (list.nextItem(at, item)) { ... }
  struct Cursor { const char* at = nullptr; };
  bool nextItem(Cursor& cursor, NextIoTJson& item) const;
  bool nextMember(Cursor& cursor, NextIoTJson& key, NextIoTJson& value) const;

  const char* data() const { return begin_; }
  size_t length() const { return static_cast<size_t>(end_ - begin_); }

 private:
  NextIoTJson(Type type, const char* begin, const char* end) : type_(type), begin_(begin), end_(end) {}
  static NextIoTJson valueAt(const char* at, const char* end);

  Type type_ = Missing;
  const char* begin_ = nullptr;
  const char* end_ = nullptr;
};


class NextIoTJsonWriter {
 public:
  explicit NextIoTJsonWriter(String& out) : out_(out) {}

  NextIoTJsonWriter& beginObject();
  NextIoTJsonWriter& endObject();
  NextIoTJsonWriter& beginArray();
  NextIoTJsonWriter& endArray();
  NextIoTJsonWriter& key(const char* name);
  NextIoTJsonWriter& key(const String& name) { return key(name.c_str()); }

  NextIoTJsonWriter& value(const char* text);
  NextIoTJsonWriter& value(const String& text) { return string(text.c_str(), text.length()); }
  NextIoTJsonWriter& value(bool flag);
  NextIoTJsonWriter& value(float number);
  NextIoTJsonWriter& value(double number);
  template <typename T>
  typename std::enable_if<std::is_integral<T>::value && std::is_signed<T>::value, NextIoTJsonWriter&>::type
  value(T number) { return signedNumber(static_cast<long long>(number)); }
  template <typename T>
  typename std::enable_if<std::is_integral<T>::value && !std::is_signed<T>::value, NextIoTJsonWriter&>::type
  value(T number) { return unsignedNumber(static_cast<unsigned long long>(number)); }
  NextIoTJsonWriter& null();
  // JSON that is already written (it must be valid: it is not checked).
  NextIoTJsonWriter& raw(const char* json, size_t length);
  NextIoTJsonWriter& raw(const String& json) { return raw(json.c_str(), json.length()); }
  NextIoTJsonWriter& raw(const NextIoTJson& json) { return raw(json.data(), json.length()); }
  NextIoTJsonWriter& string(const char* text, size_t length);

  // key(name).value(v) in one call.
  template <typename T>
  NextIoTJsonWriter& field(const char* name, const T& v) { key(name); return value(v); }

 private:
  void separate();
  void writeString(const char* text, size_t length);
  void writeDigits(unsigned long long number);
  NextIoTJsonWriter& signedNumber(long long number);
  NextIoTJsonWriter& unsignedNumber(unsigned long long number);
  NextIoTJsonWriter& realNumber(double number, bool single);

  String& out_;
  uint32_t first_ = 0;  // bit n: nothing written yet at depth n
  uint8_t depth_ = 0;
  bool afterKey_ = false;
};


// Is this a value add() takes as a number, a flag or a text?
template <typename T>
inline bool nextiotFinite(const T&) { return true; }
inline bool nextiotFinite(float value) { return isfinite(value); }
inline bool nextiotFinite(double value) { return isfinite(value); }

// `value` as JSON text, for values kept until they are sent.
template <typename T>
inline String nextiotJsonValue(const T& value) {
  String out;
  NextIoTJsonWriter(out).value(value);
  return out;
}
