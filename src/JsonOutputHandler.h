#pragma once

#include "au/AuDecoder.h"
#include "au/Utf8.h"
#include "BinaryFormat.h"
#include "Dictionary.h"
#include "AuRecordHandler.h"

#include <rapidjson/rapidjson.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef PRIu64
#define PRIu64 "lu"
#endif

namespace au {

class JsonOutputHandler {
  std::ostream &out;
  rapidjson::StringBuffer buffer_;
  std::vector<char> str_;
  /** How the writer reads a string's bytes; the output is ASCII, so anything
   * else becomes a \\u escape. A string that's valid UTF-8 is decoded as UTF-8.
   * Anything else is taken a byte at a time as Latin-1 characters, which is
   * lossless, and is how every string used to be written, so arbitrary bytes
   * stored as a string come out just as they always have.
   *
   * The mode is chosen per string before writing it (see writeString()). It
   * lives here, rather than in a second writer for UTF-8, because the writer
   * also tracks the commas and nesting of the value being written. Pure ASCII
   * is by far the common case, and bytewise decoding is much the faster. */
  struct SourceDecode {
    typedef char Ch;
    static constexpr bool supportUnicode = false;
    static inline thread_local bool utf8 = false;

    template<typename InputStream>
    static bool Decode(InputStream &is, unsigned *codepoint) {
      const auto c = static_cast<unsigned char>(is.Take());
      if (!utf8 || c < 0x80) {
        *codepoint = c;
        return true;
      }
      // already validated, so this is a well-formed 2-4 byte sequence
      const unsigned len = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
      unsigned cp = c & (0x7fu >> len);
      for (unsigned i = 1; i < len; i++)
        cp = cp << 6 | (static_cast<unsigned char>(is.Take()) & 0x3fu);
      *codepoint = cp;
      return true;
    }
  };

  struct OurWriter : rapidjson::Writer<decltype(buffer_),
      SourceDecode,
      rapidjson::ASCII<>> {
    template<typename... Args>
    explicit OurWriter(Args &&... args)
        : Writer(std::forward<Args>(args)...) {}

    void Raw(std::string_view raw) {
      Prefix(rapidjson::kNullType);
      for (auto c : raw) os_->Put(c);
    }
  };

  void writeString(std::string_view s) {
    SourceDecode::utf8 = !utf8::isAscii(s) && utf8::isValid(s);
    writer_.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
  }

  OurWriter writer_;
  Dictionary::Dict *dictionary_ = nullptr;
  const bool signedOnly_;
  BinaryFormat binaryFormat_ = BinaryFormat::Base64;
  std::string binary_;

public:
  explicit JsonOutputHandler(
          std::ostream &out = std::cout, bool signedOnly = false)
      : out(out),
        buffer_(nullptr, 1u << 16),
        writer_(buffer_),
        signedOnly_(signedOnly) {
    str_.reserve(1u << 16);
  }

  JsonOutputHandler(BinaryFormat binaryFormat, std::ostream &out = std::cout)
      : JsonOutputHandler(out) {
    binaryFormat_ = binaryFormat;
  }

  void onValue(AuByteSource &source, Dictionary::Dict &dictionary) {
    buffer_.Clear();
    writer_.Reset(buffer_);
    dictionary_ = &dictionary;
    ValueParser<JsonOutputHandler> parser(source, *this);
    parser.value();
    if (!writer_.IsComplete()) {
      AU_THROW("rapidjson writer does not report a complete value after parse of"
            " au value!");
    }
    if (buffer_.GetSize()) {
      out
          << std::string_view(buffer_.GetString(), buffer_.GetSize())
          << std::endl;
    }
  }

  void startJsonValue() {
    buffer_.Clear();
    writer_.Reset(buffer_);
    dictionary_ = nullptr;
  }

  void endJsonValue() {
    if (!writer_.IsComplete()) {
      AU_THROW("rapidjson writer does not report a complete value after parse of"
            " au value!");
    }
    if (buffer_.GetSize()) {
      out
          << std::string_view(buffer_.GetString(), buffer_.GetSize())
          << std::endl;
    }
  }

  void onObjectStart() { writer_.StartObject(); }
  void onObjectEnd() { writer_.EndObject(); }
  void onArrayStart() { writer_.StartArray(); }
  void onArrayEnd() { writer_.EndArray(); }
  void onNull(size_t) { writer_.Null(); }
  void onBool(size_t, bool v) { writer_.Bool(v); }
  void onInt(size_t, int64_t v) { writer_.Int64(v); }
  void onUint(size_t, uint64_t v) {
      if (signedOnly_)
          writer_.Int64(static_cast<int64_t>(v));
      else
          writer_.Uint64(v);
  }
  void onDouble(size_t, double v) {
    using namespace std::literals;
    if (std::isfinite(v)) writer_.Double(v);
    else if (std::isnan(v)) writer_.Raw("NaN"sv);
    else if (v < 0) writer_.Raw("-Infinity"sv);
    else writer_.Raw("Infinity"sv);
  }

  void onTime(size_t, time_point timestamp) {
    using namespace std::chrono;

    auto nanos = timestamp.time_since_epoch();
    auto s = duration_cast<seconds>(nanos); // Because to_time_t might round
    auto tp = system_clock::time_point(s);
    std::time_t tt = system_clock::to_time_t(tp);
    std::tm *tm = gmtime(&tt);

    //                   12345678901234567890123456
    char strTime[sizeof("yyyy-mm-ddThh:mm:ss.mmmuuunnn")];
    strftime(strTime, 21, "%FT%T.", tm);

    // Isolate the sub-second (fractional portion)
    uint64_t fraction = static_cast<uint64_t>(
            duration_cast<nanoseconds>(nanos - s).count());
    snprintf(strTime + 20, 10, "%09" PRIu64, fraction);
    writer_.String(strTime,
                   static_cast<rapidjson::SizeType>(sizeof(strTime) - 1));
  }

  void onDictRef(size_t, size_t idx) {
    writeString(dictionary_->at(idx));
  }

  void onStringStart(size_t, size_t len) {
    str_.clear();
    str_.reserve(len);
  }

  void onStringEnd() {
    writeString(std::string_view(str_.data(), str_.size()));
  }

  void onStringFragment(std::string_view frag) {
    str_.insert(str_.end(), frag.data(), frag.data() + frag.size());
  }

  void onBinaryStart(size_t, size_t len) {
    str_.clear();
    str_.reserve(len);
  }

  void onBinaryFragment(std::string_view frag) {
    str_.insert(str_.end(), frag.data(), frag.data() + frag.size());
  }

  /// Every BinaryFormat is plain ASCII, so the writer only has to escape
  /// backslashes, and the result is valid json whatever the bytes were.
  void onBinaryEnd() {
    formatBinary(binary_, std::string_view(str_.data(), str_.size()),
                 binaryFormat_);
    writeString(binary_);
  }

  std::string str() {
    return std::string(buffer_.GetString(), buffer_.GetSize());
  }
};

}
