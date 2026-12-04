#pragma once

#include "au/AuCommon.h"
#include "au/AuByteSource.h"
#include "au/DoubleEncoding.h"
#include "au/Handlers.h"
#include "au/ParseError.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <iomanip>
#include <string>
#include <string_view>
#include <utility>
#include <cstddef>
#include <chrono>
#include <type_traits>
#include <variant>

// TODO add position/expectation info to all error messages

namespace au {

class StringBuilder {
  std::string str_;
  size_t maxLen_;

public:
  StringBuilder(size_t maxLen) : maxLen_(maxLen) {}

  void onStringStart(size_t, size_t len) {
    if (len > maxLen_)
      throw std::length_error("String too long");
    str_.reserve(len);
  }
  void onStringFragment(std::string_view frag) {
    str_.insert(str_.end(), frag.data(), frag.data() + frag.size());
  }
  void onStringEnd() {}

  const std::string &str() const { return str_; }
};

class BaseParser {
protected:
  static constexpr int AU_FORMAT_VERSION = FormatVersion1::AU_FORMAT_VERSION;
  static constexpr int MAX_FORMAT_VERSION = MAX_SUPPORTED_FORMAT_VERSION;

  AuByteSource &source_;

  explicit BaseParser(AuByteSource &source)
      : source_(source) {}

  void expect(char e) const {
    auto c = source_.next();
    if (c == e) return;
    AU_THROW("Unexpected character: " << c);
  }

  uint32_t readBackref() const {
    uint32_t val;
    source_.read<uint32_t>(&val, sizeof(val));
    return val;
  }

  double readDouble() const {
    double val;
    static_assert(sizeof(val) == 8, "sizeof(double) must be 8");
    source_.read(&val, sizeof(val));
    return val;
  }

  time_point readTime() const {
    uint64_t nanos;
    source_.read(&nanos, sizeof(nanos));
    std::chrono::nanoseconds n(nanos);
    return time_point() + n;
  }

  uint64_t readVarint() const {
    auto shift = 0u;
    uint64_t result = 0;
    while (true) {
      if (shift >= 64u)
        AU_THROW("Bad varint encoding");
      auto next = source_.next();
      if (next.isEof())
        AU_THROW("Unexpected end of file");
      auto i = next.byteValue();
      const auto valueMask = std::byte(0x7f);
      const auto moreMask = std::byte(0x80);
      result |= static_cast<uint64_t>(i & valueMask) << shift;
      shift += 7;
      if ((i & moreMask) != moreMask) break;
    }
    return result;
  }

  uint64_t parseFormatVersion() const {
    uint64_t version;
    auto c = source_.next();
    if ((c.charValue() & ~0x1f) == marker::SmallInt::Positive) {
      version = c.charValue() & 0x1f;
    } else if (c == marker::Varint) {
      version = readVarint();
    } else {
      AU_THROW("Expected version number");
    }

    // note: this would be one possible place to check that the format is one
    // of multiple supported versions, return the version number, and then
    // dispatch to one of several value parsers. i think that would currently
    // do the right thing for tail as well as for other use sites.

    if (version < AU_FORMAT_VERSION || version > MAX_FORMAT_VERSION) {
      throw bad_version(AU_STR("Bad format version: expected "
                               << AU_FORMAT_VERSION << "-"
                               << MAX_FORMAT_VERSION << ", got " << version));
    }
    return version;
  }

  template <typename Handler>
  void parseFullString(Handler &handler) const {
    size_t sov = source_.pos();
    auto c = source_.next();
    if ((c.uint8Value() & ~0x1fu) == 0x20) {
      parseString(sov, c.uint8Value() & 0x1fu, handler);
    } else if (c == marker::String) {
      parseString(sov, handler);
    } else {
      AU_THROW("Expected a string");
    }
  }

  template<typename Handler>
  void parseString(size_t pos, size_t len, Handler &handler) const {
    handler.onStringStart(pos, len);
    source_.readFunc(len, [&](std::string_view fragment) {
      handler.onStringFragment(fragment);
    });
    handler.onStringEnd();
  }

  template<typename Handler>
  void parseString(size_t pos, Handler &handler) const {
    auto len = readVarint();
    parseString(pos, len, handler);
  }

  void term() const {
    expect(marker::RecordEnd);
    expect('\n');
  }
};

struct TooDeeplyNested : std::runtime_error {
  TooDeeplyNested() : runtime_error("File too deeply nested") {}
};

template<typename Handler>
class ValueParser : BaseParser {
  Handler &handler_;
  /** A positive value that when multiplied by -1 represents the most negative
  number we support (std::numeric_limits<int64_t>::min() * -1). */
  static constexpr uint64_t NEG_INT_LIMIT =
    static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1;

  // TODO was 8192, reduced to avoid stack overflow with clang asan. it's known
  // that clang asan has ~3x stack overhead, so if this is ok, probably best
  // to put it back to 8192 by default and reduce it only for asan builds...
public:
  static inline constexpr size_t MaxDepth = 2048;
private:
  mutable size_t depth{0};
  /// Doubles decoded so far in the current value record, for the compact
  /// double back-references. Reset at the start of every top-level value.
  mutable doubleenc::DoubleHistory doubles_;
  struct DepthRaii {
    const ValueParser &parent;
    explicit DepthRaii(const ValueParser &vp) : parent(vp) {
      parent.depth++;
      if (parent.depth > MaxDepth)
        throw TooDeeplyNested();
    }
    ~DepthRaii() { parent.depth--; }
  };

public:
  ValueParser(AuByteSource &source, Handler &handler)
      : BaseParser(source), handler_(handler) {}

  void value() const {
    if (depth == 0) doubles_.clear();
    size_t sov = source_.pos();
    auto c = source_.next();
    if (c.isEof())
      AU_THROW("Unexpected EOF at start of value");
    if (c.charValue() & 0x80) {
      handler_.onDictRef(sov, c.uint8Value() & ~0x80u);
      return;
    }
    {
      auto val = c.uint8Value() & ~0xe0u;
      if (c.charValue() & marker::SmallInt::Negative) {
        if (c.charValue() & 0x20)
          handler_.onUint(sov, val);
        else
          handler_.onInt(sov, -static_cast<int>(val));
        return;
      }
      if (c.uint8Value() & 0x20) {
        parseString(sov, val, handler_);
        return;
      }
    }
    switch (c.charValue()) {
      case marker::True:
        handler_.onBool(sov, true);
        break;
      case marker::False:
        handler_.onBool(sov, false);
        break;
      case marker::Null:
        handler_.onNull(sov);
        break;
      case marker::Varint:
        handler_.onUint(sov, readVarint());
        break;
      case marker::NegVarint: {
        auto i = readVarint();
        if (i > NEG_INT_LIMIT) {
          AU_THROW("Signed int overflows int64_t: (-)" << i << " 0x"
                << std::setfill('0') << std::setw(16) << std::hex << i);
        }
        handler_.onInt(sov, -static_cast<int64_t>(i));
        break;
      }
      case marker::PosInt64: {
        uint64_t val;
        source_.read(&val, sizeof(val));
        handler_.onUint(sov, val);
        break;
      }
      case marker::NegInt64: {
        uint64_t val;
        source_.read(&val, sizeof(val));
        if (val > NEG_INT_LIMIT) {
          AU_THROW("Signed int overflows int64_t: (-)" << val << " 0x"
                << std::setfill('0') << std::setw(16) << std::hex << val);
        }
        // 0 should be encoded as PosInt64, so we expect val >= 1 for NegInt64.
        handler_.onInt(sov, -static_cast<int64_t>(val - 1) - 1);
        break;
      }
      case marker::Double:
      case marker::DoubleRepeat:
      case marker::DoubleBackref:
      case marker::DoubleZero:
        compactDouble(sov, c.charValue());
        break;
      case marker::Timestamp:
        handler_.onTime(sov, readTime());
        break;
      case marker::DictRef:
        handler_.onDictRef(sov, readVarint());
        break;
      case marker::String:
        parseString(sov, handler_);
        break;
      case marker::Binary:
        parseBinary(sov);
        break;
      case marker::ArrayStart:
        parseArray();
        break;
      case marker::ObjectStart:
        parseObject();
        break;
      default:
        if (c.charValue() >= marker::DoubleDecimal
            && c.charValue() <= marker::DoubleDecimalLast) {
          decimalDouble(sov, c.charValue());
          break;
        }
        unexpectedValue(c);
    }
  }

private:
  // value() recurses once per level of nesting, and nesting is allowed to go
  // MaxDepth deep, so its stack frame has to stay small. Anything that needs
  // much stack of its own goes in a separate, non-inlined function. (In a
  // clang asan debug build, inlining these took the frame from ~1000 bytes to
  // ~1300, and overflowed the stack at MaxDepth.)

  [[gnu::noinline]] void compactDouble(size_t sov, char marker) const {
    switch (marker) {
      case marker::Double:        onDouble(sov, readDouble(), marker); break;
      case marker::DoubleRepeat:  onDouble(sov, doubleBack(0), marker); break;
      case marker::DoubleBackref:
        onDouble(sov, doubleBack(readVarint()), marker);
        break;
      default:                    onDouble(sov, 0.0, marker); break;
    }
  }

  [[gnu::noinline]] void decimalDouble(size_t sov, char marker) const {
    const auto scale = static_cast<unsigned>(marker - marker::DoubleDecimal);
    const auto significand = doubleenc::unzigzag(readVarint());
    // the encoder only writes significands below 2^53, where the conversion
    // is exact. anything else wasn't written by us.
    if (significand >= static_cast<int64_t>(doubleenc::TWO53)
        || significand <= -static_cast<int64_t>(doubleenc::TWO53))
      AU_THROW("Decimal double significand out of range: " << significand);
    onDouble(sov, doubleenc::reconstructDecimal(scale, significand), marker);
  }

  [[noreturn, gnu::noinline]] static void unexpectedValue(
      AuByteSource::Byte c) {
    AU_THROW("Unexpected character at start of value: " << c);
  }

  /** Handlers that care how a double was stored (au stats) can define
   * onDoubleEncoding(char marker), which is called just before onDouble with
   * the marker byte the double was encoded with. Others pay nothing. */
  void onDouble(size_t sov, double d, char encoding) const {
    doubles_.push(doubleenc::bitsOf(d));
    if constexpr (requires(std::remove_reference_t<Handler> &h) {
                    h.onDoubleEncoding(encoding);
                  })
      handler_.onDoubleEncoding(encoding);
    handler_.onDouble(sov, d);
  }

  /** A handler that predates binary values, and so has no onBinary*
   * callbacks, gets them as strings, which is how such data was written
   * before there was a binary type. */
  [[gnu::noinline]] void parseBinary(size_t sov) const {
    if constexpr (requires(std::remove_reference_t<Handler> &h,
                           std::string_view sv) {
                    h.onBinaryStart(sov, size_t{});
                    h.onBinaryFragment(sv);
                    h.onBinaryEnd();
                  }) {
      const auto len = readVarint();
      handler_.onBinaryStart(sov, len);
      source_.readFunc(len, [&](std::string_view fragment) {
        handler_.onBinaryFragment(fragment);
      });
      handler_.onBinaryEnd();
    } else {
      parseString(sov, handler_);
    }
  }

  double doubleBack(uint64_t back) const {
    if (back >= doubles_.available())
      AU_THROW("Double back-reference " << back << " out of range, only "
               << doubles_.available() << " available");
    const uint64_t bits = doubles_.back(back);
    double d;
    std::memcpy(&d, &bits, sizeof(d));
    return d;
  }

  void key() const {
    size_t sov = source_.pos();
    auto c = source_.next();
    if (c.isEof())
      AU_THROW("Unexpected EOF at start of key");
    if (c.charValue() & 0x80) {
      handler_.onDictRef(sov, c.uint8Value() & ~0x80u);
      return;
    }
    auto val = c.uint8Value() & ~0xe0u;
    if ((c.uint8Value() & ~0x1f) == 0x20) {
      parseString(sov, val, handler_);
      return;
    }
    switch (c.charValue()) {
      case marker::DictRef:
        handler_.onDictRef(sov, readVarint());
        break;
      case marker::String:
        parseString(sov, handler_);
        break;
      default:
        AU_THROW("Unexpected character at start of key: " << c);
    }
  }

  void parseArray() const {
    DepthRaii raii(*this);
    handler_.onArrayStart();
    while (source_.peek() != marker::ArrayEnd) value();
    expect(marker::ArrayEnd);
    handler_.onArrayEnd();
  }

  void parseObject() const {
    DepthRaii raii(*this);
    handler_.onObjectStart();
    while (source_.peek() != marker::ObjectEnd) {
      key();
      value();
    }
    expect(marker::ObjectEnd);
    handler_.onObjectEnd();
  }
};

template<typename Handler>
class RecordParser : BaseParser {
  Handler &handler_;

public:
  RecordParser(AuByteSource &source, Handler &handler)
      : BaseParser(source), handler_(handler) {}

  void parseStream(bool expectHeader = true) const {
    if (expectHeader) checkHeader();
    while (!source_.peek().isEof()) record();
  }

  bool parseUntilValue() {
    while (!source_.peek().isEof())
      if (record()) return true;
    return false;
  }

  bool record() const {
    auto c = source_.next();
    if (c.isEof()) AU_THROW("Unexpected EOF at start of record");
    handler_.onRecordStart(source_.pos() - 1);
    switch (c.charValue()) {
      case 'H': {   // Header / metadata
        expect('A');
        expect('U');
        auto version = parseFormatVersion();
        StringBuilder sb(FormatVersion1::MAX_METADATA_SIZE);
        parseFullString(sb);
        handler_.onHeader(version, sb.str());
        term();
        break;
      }
      case 'C':     // Clear dictionary
        parseFormatVersion();
        term();
        handler_.onDictClear();
        break;
      case 'A': {   // Add dictionary entry
        auto backref = readBackref();
        handler_.onDictAddStart(backref);
        while (source_.peek() != marker::RecordEnd)
          parseFullString(handler_);
        term();
        break;
      }
      case 'V': {   // Add value
        auto backref = readBackref();
        auto len = readVarint();
        auto startOfValue = source_.pos();
        handler_.onValue(backref, len - 2, source_);
        term();
        if (source_.pos() - startOfValue != len)
          AU_THROW("could be a parse error, or internal error: value handler "
                "didn't skip value!");
        return true;
      }
      default:
        AU_THROW("Unexpected character at start of record: " << c);
    }
    return false;
  }

private:
  struct HeaderHandler : NoopRecordHandler {
    bool headerSeen = false;
    size_t pos = 0;
    uint64_t version = 0;
    std::string metadata;
    void onRecordStart(size_t absPos) override { pos = absPos; }
    void onHeader(uint64_t v, const std::string &m) override {
      headerSeen = true;
      version = v;
      metadata = m;
    }
  };

  void checkHeader() const {
    // this is a special case. empty files should be considered ok, even
    // though they don't have a header/magic bytes, etc...
    if (source_.peek().isEof()) return;
    HeaderHandler hh;
    try {
      RecordParser<HeaderHandler>(source_, hh).record();
    } catch (const au::bad_version &) {
      // we read a version, so it really is an au file, just not a readable
      // one. worth saying so rather than claiming it isn't au at all.
      throw;
    } catch (const au::parse_error &) {
      // don't care what it was...
    }
    if (!hh.headerSeen)
      AU_THROW("This file doesn't appear to start with an au header record");
    // the header was consumed checking it, so pass it on to the real handler
    // as though it had been parsed normally; otherwise it would never see the
    // first header, and so never learn the file's format version.
    handler_.onRecordStart(hh.pos);
    handler_.onHeader(hh.version, hh.metadata);
  }
};

template<typename Handler>
ValueParser(AuByteSource &source, Handler &handler) -> ValueParser<Handler>;
template<typename Handler>
RecordParser(AuByteSource &source, Handler &handler) -> RecordParser<Handler>;

}
