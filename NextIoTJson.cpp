#include "NextIoTJson.h"

#include <stdlib.h>
#include <string.h>


namespace {

const int kMaxDepth = 24;

bool isDigitChar(char c) { return c >= '0' && c <= '9'; }

bool isHexChar(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

unsigned hexValue(char c) {
  if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
  if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
  return static_cast<unsigned>(c - 'A' + 10);
}

const char* skipSpace(const char* p, const char* end) {
  while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
  return p;
}

// p at the opening quote; returns just past the closing one.
const char* skipString(const char* p, const char* end) {
  ++p;
  while (p < end) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"') return p + 1;
    if (c < 0x20) return nullptr;
    if (c == '\\') {
      ++p;
      if (p >= end) return nullptr;
      switch (*p) {
        case '"': case '\\': case '/': case 'b': case 'f': case 'n': case 'r': case 't':
          ++p;
          break;
        case 'u':
          if (end - p < 5) return nullptr;
          for (int i = 1; i <= 4; ++i) {
            if (!isHexChar(p[i])) return nullptr;
          }
          p += 5;
          break;
        default:
          return nullptr;
      }
      continue;
    }
    ++p;
  }
  return nullptr;
}

const char* skipNumber(const char* p, const char* end) {
  if (p < end && *p == '-') ++p;
  if (p >= end) return nullptr;
  if (*p == '0') {
    ++p;
  } else if (*p >= '1' && *p <= '9') {
    while (p < end && isDigitChar(*p)) ++p;
  } else {
    return nullptr;
  }
  if (p < end && *p == '.') {
    ++p;
    if (p >= end || !isDigitChar(*p)) return nullptr;
    while (p < end && isDigitChar(*p)) ++p;
  }
  if (p < end && (*p == 'e' || *p == 'E')) {
    ++p;
    if (p < end && (*p == '+' || *p == '-')) ++p;
    if (p >= end || !isDigitChar(*p)) return nullptr;
    while (p < end && isDigitChar(*p)) ++p;
  }
  return p;
}

const char* skipWord(const char* p, const char* end, const char* word) {
  const size_t length = strlen(word);
  if (static_cast<size_t>(end - p) < length || strncmp(p, word, length) != 0) return nullptr;
  return p + length;
}

const char* skipValue(const char* p, const char* end, int depth) {
  if (p >= end) return nullptr;
  switch (*p) {
    case '"':
      return skipString(p, end);
    case '{': {
      if (depth <= 0) return nullptr;
      p = skipSpace(p + 1, end);
      if (p < end && *p == '}') return p + 1;
      for (;;) {
        if (p >= end || *p != '"') return nullptr;
        p = skipString(p, end);
        if (!p) return nullptr;
        p = skipSpace(p, end);
        if (p >= end || *p != ':') return nullptr;
        p = skipValue(skipSpace(p + 1, end), end, depth - 1);
        if (!p) return nullptr;
        p = skipSpace(p, end);
        if (p >= end) return nullptr;
        if (*p == '}') return p + 1;
        if (*p != ',') return nullptr;
        p = skipSpace(p + 1, end);
      }
    }
    case '[': {
      if (depth <= 0) return nullptr;
      p = skipSpace(p + 1, end);
      if (p < end && *p == ']') return p + 1;
      for (;;) {
        p = skipValue(p, end, depth - 1);
        if (!p) return nullptr;
        p = skipSpace(p, end);
        if (p >= end) return nullptr;
        if (*p == ']') return p + 1;
        if (*p != ',') return nullptr;
        p = skipSpace(p + 1, end);
      }
    }
    case 't':
      return skipWord(p, end, "true");
    case 'f':
      return skipWord(p, end, "false");
    case 'n':
      return skipWord(p, end, "null");
    default:
      return skipNumber(p, end);
  }
}

NextIoTJson::Type typeOf(char c) {
  switch (c) {
    case '"': return NextIoTJson::Text;
    case '{': return NextIoTJson::Object;
    case '[': return NextIoTJson::Array;
    case 't': case 'f': return NextIoTJson::Bool;
    case 'n': return NextIoTJson::Null;
    default: return NextIoTJson::Number;
  }
}

void appendUtf8(String& out, uint32_t code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | (code >> 6));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | (code >> 12));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code >> 18));
    out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
}

uint32_t readHex4(const char* p) {
  return (hexValue(p[0]) << 12) | (hexValue(p[1]) << 8) | (hexValue(p[2]) << 4) | hexValue(p[3]);
}

// The text of a checked string, from just past its opening quote to its
// closing quote.
void appendUnescaped(String& out, const char* p, const char* end) {
  const char* plain = p;
  while (p < end) {
    if (*p != '\\') { ++p; continue; }
    if (p > plain) out.concat(plain, static_cast<unsigned int>(p - plain));
    ++p;
    switch (*p) {
      case 'b': out += '\b'; ++p; break;
      case 'f': out += '\f'; ++p; break;
      case 'n': out += '\n'; ++p; break;
      case 'r': out += '\r'; ++p; break;
      case 't': out += '\t'; ++p; break;
      case 'u': {
        uint32_t code = readHex4(p + 1);
        p += 5;
        if (code >= 0xD800 && code <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
          const uint32_t low = readHex4(p + 2);
          if (low >= 0xDC00 && low <= 0xDFFF) {
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            p += 6;
          }
        }
        if (code >= 0xD800 && code <= 0xDFFF) code = 0xFFFD;  // a lone surrogate
        appendUtf8(out, code);
        break;
      }
      default: out += *p; ++p; break;  // " \ /
    }
    plain = p;
  }
  if (p > plain) out.concat(plain, static_cast<unsigned int>(p - plain));
}

// A JSON string (with its quotes) equal to `value`?
bool stringEquals(const char* begin, const char* end, const char* value) {
  const char* body = begin + 1;
  const char* stop = end - 1;
  if (!memchr(body, '\\', static_cast<size_t>(stop - body))) {
    const size_t length = static_cast<size_t>(stop - body);
    return strlen(value) == length && memcmp(body, value, length) == 0;
  }
  String text;
  appendUnescaped(text, body, stop);
  return strcmp(text.c_str(), value) == 0;
}

bool readNumber(const char* begin, const char* end, double& out) {
  char buffer[48];
  const size_t length = static_cast<size_t>(end - begin);
  if (length == 0 || length >= sizeof(buffer)) return false;
  memcpy(buffer, begin, length);
  buffer[length] = '\0';
  char* stop = nullptr;
  out = strtod(buffer, &stop);
  return stop == buffer + length;
}

}  // namespace


// ---------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------

NextIoTJson NextIoTJson::parse(const char* text, size_t length) {
  if (!text) return NextIoTJson();
  const char* end = text + length;
  const char* start = skipSpace(text, end);
  const char* stop = skipValue(start, end, kMaxDepth);
  if (!stop || skipSpace(stop, end) != end) return NextIoTJson();
  return NextIoTJson(typeOf(*start), start, stop);
}


NextIoTJson NextIoTJson::valueAt(const char* at, const char* end) {
  const char* stop = skipValue(at, end, kMaxDepth);
  if (!stop) return NextIoTJson();
  return NextIoTJson(typeOf(*at), at, stop);
}


bool NextIoTJson::nextItem(Cursor& cursor, NextIoTJson& item) const {
  if (type_ != Array) return false;
  if (!cursor.at) cursor.at = skipSpace(begin_ + 1, end_);
  if (cursor.at >= end_ || *cursor.at == ']') return false;
  item = valueAt(cursor.at, end_);
  if (!item.ok()) { cursor.at = end_; return false; }
  const char* next = skipSpace(item.end_, end_);
  if (next < end_ && *next == ',') next = skipSpace(next + 1, end_);
  cursor.at = next;
  return true;
}


bool NextIoTJson::nextMember(Cursor& cursor, NextIoTJson& key, NextIoTJson& value) const {
  if (type_ != Object) return false;
  if (!cursor.at) cursor.at = skipSpace(begin_ + 1, end_);
  if (cursor.at >= end_ || *cursor.at != '"') return false;
  const char* keyEnd = skipString(cursor.at, end_);
  if (!keyEnd) { cursor.at = end_; return false; }
  key = NextIoTJson(Text, cursor.at, keyEnd);
  const char* colon = skipSpace(keyEnd, end_);
  if (colon >= end_ || *colon != ':') { cursor.at = end_; return false; }
  value = valueAt(skipSpace(colon + 1, end_), end_);
  if (!value.ok()) { cursor.at = end_; return false; }
  const char* next = skipSpace(value.end_, end_);
  if (next < end_ && *next == ',') next = skipSpace(next + 1, end_);
  cursor.at = next;
  return true;
}


NextIoTJson NextIoTJson::operator[](const char* name) const {
  if (type_ != Object || !name) return NextIoTJson();
  Cursor cursor;
  NextIoTJson key, value;
  while (nextMember(cursor, key, value)) {
    if (stringEquals(key.begin_, key.end_, name)) return value;
  }
  return NextIoTJson();
}


NextIoTJson NextIoTJson::at(size_t index) const {
  Cursor cursor;
  NextIoTJson item;
  for (size_t i = 0; nextItem(cursor, item); ++i) {
    if (i == index) return item;
  }
  return NextIoTJson();
}


size_t NextIoTJson::size() const {
  size_t count = 0;
  Cursor cursor;
  NextIoTJson key, value;
  if (type_ == Array) {
    while (nextItem(cursor, value)) ++count;
  } else if (type_ == Object) {
    while (nextMember(cursor, key, value)) ++count;
  }
  return count;
}


String NextIoTJson::str(const char* fallback) const {
  if (type_ != Text) return String(fallback ? fallback : "");
  String out;
  out.reserve(static_cast<unsigned int>(length()));
  appendUnescaped(out, begin_ + 1, end_ - 1);
  return out;
}


String NextIoTJson::text() const {
  if (type_ == Text) return str();
  if (type_ == Missing || type_ == Null) return String();
  return json();
}


String NextIoTJson::json() const {
  String out;
  if (type_ != Missing) out.concat(begin_, static_cast<unsigned int>(length()));
  return out;
}


bool NextIoTJson::equals(const char* value) const {
  return type_ == Text && value && stringEquals(begin_, end_, value);
}


double NextIoTJson::number(double fallback) const {
  double value;
  if (type_ != Number || !readNumber(begin_, end_, value)) return fallback;
  return value;
}


uint32_t NextIoTJson::uint(uint32_t fallback) const {
  const double value = number(-1);
  if (type_ != Number || value < 0 || value > 4294967295.0 || value != floor(value)) return fallback;
  return static_cast<uint32_t>(value);
}


long NextIoTJson::integer(long fallback) const {
  const double value = number(0.5);
  if (type_ != Number || value != floor(value) || value < -2147483648.0 || value > 2147483647.0) return fallback;
  return static_cast<long>(value);
}


bool NextIoTJson::boolean(bool fallback) const {
  if (type_ != Bool) return fallback;
  return *begin_ == 't';
}


// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

void NextIoTJsonWriter::separate() {
  if (afterKey_) {
    afterKey_ = false;
    return;
  }
  if (depth_ == 0) return;
  const uint32_t bit = 1UL << (depth_ & 31);
  if (first_ & bit) {
    first_ &= ~bit;
  } else {
    out_ += ',';
  }
}


NextIoTJsonWriter& NextIoTJsonWriter::beginObject() {
  separate();
  out_ += '{';
  ++depth_;
  first_ |= 1UL << (depth_ & 31);
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::endObject() {
  if (depth_) --depth_;
  out_ += '}';
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::beginArray() {
  separate();
  out_ += '[';
  ++depth_;
  first_ |= 1UL << (depth_ & 31);
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::endArray() {
  if (depth_) --depth_;
  out_ += ']';
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::key(const char* name) {
  separate();
  const char* text = name ? name : "";
  writeString(text, strlen(text));
  out_ += ':';
  afterKey_ = true;
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::value(const char* text) {
  if (!text) return null();
  return string(text, strlen(text));
}


NextIoTJsonWriter& NextIoTJsonWriter::string(const char* text, size_t length) {
  separate();
  writeString(text, length);
  return *this;
}


void NextIoTJsonWriter::writeString(const char* text, size_t length) {
  static const char* const kHex = "0123456789abcdef";
  out_ += '"';
  const char* plain = text;
  const char* end = text + length;
  for (const char* p = text; p < end; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c >= 0x20 && c != '"' && c != '\\') continue;
    if (p > plain) out_.concat(plain, static_cast<unsigned int>(p - plain));
    plain = p + 1;
    switch (c) {
      case '"': out_ += "\\\""; break;
      case '\\': out_ += "\\\\"; break;
      case '\n': out_ += "\\n"; break;
      case '\r': out_ += "\\r"; break;
      case '\t': out_ += "\\t"; break;
      case '\b': out_ += "\\b"; break;
      case '\f': out_ += "\\f"; break;
      default:
        out_ += "\\u00";
        out_ += kHex[c >> 4];
        out_ += kHex[c & 0x0F];
    }
  }
  if (end > plain) out_.concat(plain, static_cast<unsigned int>(end - plain));
  out_ += '"';
}


NextIoTJsonWriter& NextIoTJsonWriter::value(bool flag) {
  separate();
  out_ += flag ? "true" : "false";
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::null() {
  separate();
  out_ += "null";
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::raw(const char* json, size_t length) {
  separate();
  out_.concat(json, static_cast<unsigned int>(length));
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::value(float number) { return realNumber(number, true); }
NextIoTJsonWriter& NextIoTJsonWriter::value(double number) { return realNumber(number, false); }


NextIoTJsonWriter& NextIoTJsonWriter::signedNumber(long long number) {
  separate();
  if (number < 0) {
    out_ += '-';
    // -(number + 1) + 1 cannot overflow, even for the smallest long long.
    writeDigits(static_cast<unsigned long long>(-(number + 1)) + 1ULL);
  } else {
    writeDigits(static_cast<unsigned long long>(number));
  }
  return *this;
}


NextIoTJsonWriter& NextIoTJsonWriter::unsignedNumber(unsigned long long number) {
  separate();
  writeDigits(number);
  return *this;
}


void NextIoTJsonWriter::writeDigits(unsigned long long number) {
  char digits[24];
  size_t length = 0;
  do {
    digits[length++] = static_cast<char>('0' + number % 10);
    number /= 10;
  } while (number);
  while (length) out_ += digits[--length];
}


NextIoTJsonWriter& NextIoTJsonWriter::realNumber(double number, bool single) {
  if (!isfinite(number)) return null();
  separate();
  // The shortest of a few precisions that reads back as the same number, so
  // 23.5 stays "23.5" and 0.1f is not written as 0.100000001.
  char text[32];
  const int tries[] = {single ? 7 : 15, single ? 8 : 16, single ? 9 : 17};
  for (int digits : tries) {
    snprintf(text, sizeof(text), "%.*g", digits, number);
    const double back = strtod(text, nullptr);
    if (single ? static_cast<float>(back) == static_cast<float>(number) : back == number) break;
  }
  out_ += text;
  return *this;
}
