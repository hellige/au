#include "au/AuEncoder.h"
#include "DoubleAnalysis.h"
#include "au/BufferByteSource.h"
#include "JsonOutputHandler.h"

#include "gtest/gtest.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <sstream>
#include <vector>

namespace au {

struct AuEncoderTest : public ::testing::Test {
  AuEncoder au;
  std::vector<char> storage;
  static AuEncoderTest *test;

  AuEncoderTest() { test = this; }

  size_t store(std::string_view s1, std::string_view s2) {
    storage.insert(storage.end(), s1.begin(), s1.end());
    storage.insert(storage.end(), s2.begin(), s2.end());
    return s1.size() + s2.size();
  }

  static size_t write(std::string_view s1, std::string_view s2) {
    return (AuEncoderTest::test->store)(s1, s2);
  }

  /** Encodes the contents of the Au buffer as JSON and returns it.
   * @param stripEndl If true, trip the "\n" from the end of the result string.
   * @return
   */
  std::string getJson(bool stripEndl = true) {
    std::stringstream ss;
    JsonOutputHandler handler(ss);
    Dictionary dictionary;
    AuRecordHandler recordHandler(dictionary, handler);
    BufferByteSource source(storage.data(), storage.size());
    RecordParser(source, recordHandler).parseStream();
    if (stripEndl) {
      auto res = ss.str();
      return res.substr(0, res.size() - 1);
    }
    return ss.str();
  }

  void printJson() {
    std::cout << getJson();
  }

  void dumpHex() {
    std::cout << std::hex;
    for (auto c : storage) {
      std::cout << std::setw(2) << std::setfill('0') << +c << " ";
    }
    std::cout << "\n";
  }
};

AuEncoderTest *AuEncoderTest::test;

TEST_F(AuEncoderTest, creation) {
  AuEncoder au;
}

TEST_F(AuEncoderTest, smallInt) {
  au.encode([](AuWriter &writer) {
    writer.value(2);
  }, AuEncoderTest::write);
  ASSERT_EQ("2", getJson());
  dumpHex();
}

TEST_F(AuEncoderTest, smallNegInt) {
  auto exponent = [] () -> std::int8_t {
    return -9;
  };
  au.encode([&](AuWriter &writer) {
    writer.value(exponent());
  }, AuEncoderTest::write);
  ASSERT_EQ("-9", getJson());
}

TEST_F(AuEncoderTest, bigNegInt) {
  auto exponent = [] () -> std::int32_t {
    return -99999;
  };
  au.encode([&](AuWriter &writer) {
    writer.value(exponent());
  }, AuEncoderTest::write);
  ASSERT_EQ("-99999", getJson());
}

TEST_F(AuEncoderTest, reallyBigNegInt) {
    au.encode([&](AuWriter &writer) {
    writer.value(std::numeric_limits<int64_t>::min());
  }, AuEncoderTest::write);
  ASSERT_EQ("-9223372036854775808", getJson());
}

TEST_F(AuEncoderTest, bigInt) {
  au.encode([](AuWriter &writer) {
    writer.value(299792458);
  }, AuEncoderTest::write);
  ASSERT_EQ("299792458", getJson());
}

TEST_F(AuEncoderTest, emptyString) {
  au.encode([](AuWriter &writer) {
    writer.value(std::string_view());
  }, AuEncoderTest::write);
  ASSERT_EQ("\"\"", getJson());
}

TEST_F(AuEncoderTest, array1) {
  au.encode([](AuWriter &writer) {
    writer.array(1, 1, 2, 3, 5, 8, 13, 21, 34, 55, 89, 144);
  }, AuEncoderTest::write);
  ASSERT_EQ("[1,1,2,3,5,8,13,21,34,55,89,144]", getJson());
}

TEST_F(AuEncoderTest, MixedObjectValue) {
  std::vector<int> vec{1, 2, 3, 5, 7};
  au.encode(
    [&](AuWriter &writer) {
      writer.map(
          "SimpleKey", "AStringValue",
          "listOfNumbers", writer.arrayVals([&]() {
            for (auto val : vec) {
              writer.value(val);
            }
          })
      );
    }, AuEncoderTest::write);

  ASSERT_EQ(R"_({"SimpleKey":"AStringValue","listOfNumbers":[1,2,3,5,7]})_",
      getJson());
  //printJson();
}

TEST_F(AuEncoderTest, MixedObjectValue2) {
  au.encode(
      [&](AuWriter &writer) {
        writer.mapVals([&](auto &sink) {

          sink("SimpleKey", "AStringValue");
          sink("Numeric", 42);

        })
        (); // mapVals returns a function that needs to be called...
      }, AuEncoderTest::write);

  ASSERT_EQ(R"_({"SimpleKey":"AStringValue","Numeric":42})_",
            getJson());
  //printJson();
}

TEST_F(AuEncoderTest, MixedObjectMap) {
  std::vector<int> vec{1, 5, 7};
  au.encode(
      [&](AuWriter &writer) {
        writer.map(
            "SimpleKey", "AStringValue",
            "listOfObjects", writer.arrayVals([&]() {
              for (auto val : vec) {
                writer.map("val", val);
              }
            })
        );
      }, AuEncoderTest::write);

  ASSERT_EQ(R"_({"SimpleKey":"AStringValue","listOfObjects":[{"val":1},{"val":5},{"val":7}]})_",
            getJson());
  //printJson();
}

TEST_F(AuEncoderTest, MultiRecord) {
  au.encode([&](AuWriter &writer) {
    writer.map("1st", "record", "key", 3.141);
  }, AuEncoderTest::write);
  au.encode([&](AuWriter &writer) {
    writer.map("2nd", "record", "transcends", 2.71828);
  }, AuEncoderTest::write);
  ASSERT_EQ(R"_({"1st":"record","key":3.141})_" "\n"
            R"_({"2nd":"record","transcends":2.71828})_", getJson());
}

namespace {

/** Interns a stable string so the dictionary stops growing after the first few
 * records, which is what leaves the backref running unchecked. */
std::vector<char> encodeWithBackrefThreshold(size_t threshold, int records) {
  AuEncoder au("", 0, 50, 0, AuStringIntern::Config{}, threshold);
  std::vector<char> storage;
  for (int n = 0; n < records; n++) {
    au.encode([&](AuWriter &w) {
      w.startMap();
      w.key("n");
      w.value(n);
      w.key("stable");
      w.value(std::string_view("a value long enough to get interned"));
      w.endMap();
    }, [&](std::string_view a, std::string_view b) {
      storage.insert(storage.end(), a.begin(), a.end());
      storage.insert(storage.end(), b.begin(), b.end());
      return a.size() + b.size();
    });
  }
  return storage;
}

std::string decodeToJson(const std::vector<char> &storage) {
  std::stringstream ss;
  JsonOutputHandler handler(ss);
  Dictionary dictionary;
  AuRecordHandler recordHandler(dictionary, handler);
  BufferByteSource source(storage.data(), storage.size());
  RecordParser(source, recordHandler).parseStream();
  return ss.str();
}

}

/** Backrefs are stored in 32 bits, so the encoder emits a dictionary record
 * once enough bytes have accumulated since the last one. Driving that with a
 * tiny threshold gets the same coverage as encoding gigabytes.
 *
 * Note this also pins down *which* record it emits: a dict clear works, while
 * an empty dict-add does not, because readers only extend a dictionary's range
 * when strings are added to it. */
TEST(AuEncoderBackref, ExtraDictionaryRecordsDoNotBreakDecoding) {
  const auto relaxed = encodeWithBackrefThreshold(1u << 20, 500);
  const auto frequent = encodeWithBackrefThreshold(256, 500);

  EXPECT_GT(frequent.size(), relaxed.size())
      << "a small threshold should have forced extra dictionary records";
  EXPECT_EQ(decodeToJson(relaxed), decodeToJson(frequent));
}

TEST(AuEncoderBackref, NarrowingIsChecked) {
  constexpr size_t limit = std::numeric_limits<uint32_t>::max();
  EXPECT_EQ(0u, AuEncoder::checkedBackref(0));
  EXPECT_EQ(limit, AuEncoder::checkedBackref(limit));
  EXPECT_THROW(AuEncoder::checkedBackref(limit + 1), std::runtime_error);
  EXPECT_THROW(AuEncoder::checkedBackref(1ull << 40), std::runtime_error);
}

TEST(AuEncoderBackref, DefaultThresholdLeavesRoomForALargeRecord) {
  constexpr size_t limit = 1ull << 32;
  EXPECT_LT(AuEncoder::DEFAULT_BACKREF_THRESHOLD, limit);
  EXPECT_GE(limit - AuEncoder::DEFAULT_BACKREF_THRESHOLD, 1ull << 30)
      << "a single record could push past the limit after the last check";
}

namespace {

std::string keyName(size_t i) {
  const auto digits = std::to_string(i);
  return "key_" + std::string(6 - digits.size(), '0') + digits;
}

/** Encodes one record: an object of `count` distinct keys, each long enough to
 * be interned. */
void encodeKeys(AuEncoder &au, std::vector<char> &storage, size_t first,
                size_t count) {
  au.encode([&](AuWriter &w) {
    w.startMap();
    for (size_t i = first; i < first + count; i++) {
      w.key(keyName(i));
      w.value(i);
    }
    w.endMap();
  }, [&](std::string_view a, std::string_view b) {
    storage.insert(storage.end(), a.begin(), a.end());
    storage.insert(storage.end(), b.begin(), b.end());
    return a.size() + b.size();
  });
}

std::string keysJson(size_t first, size_t count) {
  std::string json = "{";
  for (size_t i = first; i < first + count; i++) {
    if (i > first) json += ',';
    json += "\"" + keyName(i) + "\":" + std::to_string(i);
  }
  return json + "}\n";
}

/** Where two strings first differ, without printing all of both. */
std::string firstDifference(const std::string &expected,
                            const std::string &actual) {
  size_t at = 0;
  while (at < expected.size() && at < actual.size() &&
         expected[at] == actual[at])
    at++;
  return "first difference at offset " + std::to_string(at) + ": expected '" +
         expected.substr(at, 40) + "' but got '" + actual.substr(at, 40) + "'";
}

}

/** The dictionary is sized for clearThreshold * 1.2 entries (1680 by default),
 * but nothing stops a record from adding more. The indices the record being
 * written already holds, and the ones already written to the file, must survive
 * that. None of these schedule a re-index, so only the encoder running out of
 * room can renumber the dictionary. */
TEST(AuEncoderDictionary, ARecordWithMoreKeysThanTheDictionaryWasSizedForRoundTrips) {
  for (size_t keys : {1400u, 1401u, 1679u, 1680u, 1681u, 1700u, 5000u}) {
    AuEncoder au("", 0, 50, 0);
    std::vector<char> storage;
    encodeKeys(au, storage, 0, keys);
    const auto expected = keysJson(0, keys);
    const auto actual = decodeToJson(storage);
    EXPECT_TRUE(expected == actual)
        << keys << " keys: " << firstDifference(expected, actual);
  }
}

TEST(AuEncoderDictionary, ALaterRecordThatPassesTheCapacityRoundTrips) {
  AuEncoder au("", 0, 50, 0);
  std::vector<char> storage;
  encodeKeys(au, storage, 0, 1000);
  encodeKeys(au, storage, 1000, 700);
  const auto expected = keysJson(0, 1000) + keysJson(1000, 700);
  const auto actual = decodeToJson(storage);
  EXPECT_TRUE(expected == actual) << firstDifference(expected, actual);
}

/** Purging after every record drops each entry seen once from the lookup, but
 * not from the numbered list. */
TEST(AuEncoderDictionary, APurgeBeforeTheRecordThatPassesTheCapacityRoundTrips) {
  AuEncoder au("", 1, 2, 0);
  std::vector<char> storage;
  encodeKeys(au, storage, 0, 1000);
  encodeKeys(au, storage, 1000, 700);
  const auto expected = keysJson(0, 1000) + keysJson(1000, 700);
  const auto actual = decodeToJson(storage);
  EXPECT_TRUE(expected == actual) << firstDifference(expected, actual);
}

TEST(AuEncoderDictionary, ARecordAfterAHugeOneRoundTrips) {
  AuEncoder au("", 0, 50, 0);
  std::vector<char> storage;
  encodeKeys(au, storage, 0, 5000);
  encodeKeys(au, storage, 0, 10);     // the same keys again, after a clear
  encodeKeys(au, storage, 9000, 10);  // and new ones
  const auto expected = keysJson(0, 5000) + keysJson(0, 10) + keysJson(9000, 10);
  const auto actual = decodeToJson(storage);
  EXPECT_TRUE(expected == actual) << firstDifference(expected, actual);
}

}

namespace au {

namespace {

using Bits = uint64_t;

Bits bitsOf(double d) { return doubleenc::bitsOf(d); }

/// Collects the decoded doubles of every value record, bit-for-bit.
struct DoubleCollector : NoopValueHandler {
  std::vector<Bits> seen;
  void onDouble(size_t, double d) override { seen.push_back(bitsOf(d)); }
};

struct CollectingRecordHandler : NoopRecordHandler {
  DoubleCollector values;
  void onValue(size_t, size_t, AuByteSource &source) override {
    ValueParser(source, values).value();
  }
};

std::vector<char> encodeRecords(
    AuEncoder::Doubles doubles,
    const std::vector<std::vector<double>> &records) {
  AuEncoder au("", 0, 50, 0, AuStringIntern::Config{},
               AuEncoder::DEFAULT_BACKREF_THRESHOLD, doubles);
  std::vector<char> storage;
  for (auto &record : records) {
    au.encode([&](AuWriter &w) {
      w.startArray();
      for (double d : record) w.value(d);
      w.endArray();
    }, [&](std::string_view a, std::string_view b) {
      storage.insert(storage.end(), a.begin(), a.end());
      storage.insert(storage.end(), b.begin(), b.end());
      return a.size() + b.size();
    });
  }
  return storage;
}

std::vector<Bits> decodeDoubles(const std::vector<char> &storage) {
  CollectingRecordHandler handler;
  BufferByteSource source(storage.data(), storage.size());
  RecordParser(source, handler).parseStream();
  return handler.values.seen;
}

std::vector<Bits> allBits(const std::vector<std::vector<double>> &records) {
  std::vector<Bits> out;
  for (auto &r : records) for (double d : r) out.push_back(bitsOf(d));
  return out;
}

/// The bytes of the first value record's payload, between the value record
/// header and its terminator.
std::string firstValue(const std::vector<char> &storage) {
  std::string s(storage.data(), storage.size());
  // the header, a dict clear, then the value record: 'V', 4 backref bytes, a
  // varint length which includes the 2-byte terminator
  auto p = s.find('V') + 5;
  size_t len = 0;
  for (unsigned shift = 0;; shift += 7) {
    const auto b = static_cast<unsigned char>(s[p++]);
    len |= static_cast<size_t>(b & 0x7f) << shift;
    if (!(b & 0x80)) break;
  }
  return s.substr(p, len - 2);
}

std::vector<std::vector<double>> awkwardRecords() {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  double nanPayload;
  const Bits payload = 0x7ff8dead0000beefull;
  std::memcpy(&nanPayload, &payload, sizeof(nanPayload));
  return {
    {0.0, -0.0, 0.0, -0.0, -0.0},
    {nan, nan, -nan, nanPayload, nanPayload, inf, -inf, inf},
    {1.0, 0.1, 0.1, 0.3, 0.1 + 0.2, 0.30000000000000004, 0.3},
    {0.74651091, 1265.625, -4.5, 1e-12, 1.5e-12, 1e-13, 123456789.123},
    {std::numeric_limits<double>::max(), std::numeric_limits<double>::min(),
     std::numeric_limits<double>::denorm_min(), 9007199254740991.0,
     9007199254740992.0, -9007199254740993.0, 1e300, -1e-300},
    {},
    {M_PI, M_E, M_PI, M_E},
  };
}

}

TEST(AuCompactDoubles, RoundTripsBitExactly) {
  const auto records = awkwardRecords();
  const auto expected = allBits(records);
  EXPECT_EQ(expected, decodeDoubles(encodeRecords(AuEncoder::Doubles::Raw,
                                                  records)));
  EXPECT_EQ(expected, decodeDoubles(encodeRecords(AuEncoder::Doubles::Compact,
                                                  records)));
}

TEST(AuCompactDoubles, RoundTripsRandomBitPatternsAndDecimals) {
  std::mt19937_64 gen(2718);
  std::uniform_int_distribution<int> places(0, 14);
  std::uniform_real_distribution<double> unit(-2.0, 2.0);
  std::vector<std::vector<double>> records;
  for (int r = 0; r < 200; r++) {
    std::vector<double> record;
    for (int i = 0; i < 400; i++) {
      switch (gen() % 4) {
        case 0: {
          Bits b = gen();
          double d;
          std::memcpy(&d, &b, sizeof(d));
          record.push_back(d);
          break;
        }
        case 1: {
          double scale = std::pow(10.0, places(gen));
          record.push_back(std::round(unit(gen) * 1e4 * scale) / scale);
          break;
        }
        case 2:  // repeat something earlier, sometimes beyond the window
          if (!record.empty())
            record.push_back(record[gen() % record.size()]);
          break;
        default:
          record.push_back(unit(gen));
      }
    }
    records.push_back(std::move(record));
  }
  const auto compact = encodeRecords(AuEncoder::Doubles::Compact, records);
  EXPECT_EQ(allBits(records), decodeDoubles(compact));
  EXPECT_LT(compact.size(),
            encodeRecords(AuEncoder::Doubles::Raw, records).size());
}

TEST(AuCompactDoubles, IsTheDefault) {
  AuEncoder au;
  std::vector<char> storage;
  au.encode([](AuWriter &w) { w.value(0.5); },
            [&](std::string_view a, std::string_view b) {
              storage.insert(storage.end(), a.begin(), a.end());
              storage.insert(storage.end(), b.begin(), b.end());
              return a.size() + b.size();
            });
  EXPECT_EQ('\x62', storage[3]);
  // 0.5 as 5 / 10^1, with zigzag(5) == 10
  EXPECT_EQ((std::string{static_cast<char>(marker::DoubleDecimal + 1),
                         static_cast<char>(10)}),
            firstValue(storage));
}

TEST(AuCompactDoubles, RawWritesVersion1) {
  const auto raw = encodeRecords(AuEncoder::Doubles::Raw, {{1.5}});
  const auto compact = encodeRecords(AuEncoder::Doubles::Compact, {{1.5}});
  EXPECT_EQ(allBits({{1.5}}), decodeDoubles(raw));
  EXPECT_EQ('\x61', raw[3]);
  EXPECT_EQ('\x62', compact[3]);
  // the dict clear carries the version too
  EXPECT_NE(std::string::npos,
            std::string(compact.data(), compact.size()).find("C\x62"));
}

TEST(AuCompactDoubles, WireFormat) {
  const auto bytes = firstValue(encodeRecords(
      AuEncoder::Doubles::Compact,
      {{0.0, 0.0, 1.5, 0.74651091, 1.5, -0.0, M_PI}}));
  std::string expected;
  expected += marker::ArrayStart;
  expected += marker::DoubleZero;
  expected += marker::DoubleRepeat;
  expected += static_cast<char>(marker::DoubleDecimal + 1);   // 15 / 10
  expected += static_cast<char>(30);                         // zigzag(15)
  expected += static_cast<char>(marker::DoubleDecimal + 8);   // 74651091e-8
  {
    uint64_t z = doubleenc::zigzag(74651091);
    while (z >= 0x80) { expected += static_cast<char>((z & 0x7f) | 0x80); z >>= 7; }
    expected += static_cast<char>(z);
  }
  // 1.5 again: a 2-byte decimal and a 2-byte backref tie, the decimal wins
  expected += static_cast<char>(marker::DoubleDecimal + 1);
  expected += static_cast<char>(30);
  expected += marker::Double;                                // -0.0 is raw
  {
    double d = -0.0;
    expected.append(reinterpret_cast<const char *>(&d), sizeof(d));
  }
  expected += marker::Double;                                // so is pi
  {
    double d = M_PI;
    expected.append(reinterpret_cast<const char *>(&d), sizeof(d));
  }
  expected += marker::ArrayEnd;
  EXPECT_EQ(expected, bytes);
}

TEST(AuCompactDoubles, BackrefsToExpensiveValues) {
  const auto bytes = firstValue(encodeRecords(
      AuEncoder::Doubles::Compact, {{M_PI, 0.0, M_PI}}));
  std::string expected;
  expected += marker::ArrayStart;
  expected += marker::Double;
  {
    double d = M_PI;
    expected.append(reinterpret_cast<const char *>(&d), sizeof(d));
  }
  expected += marker::DoubleZero;
  expected += marker::DoubleBackref;
  expected += static_cast<char>(1);
  expected += marker::ArrayEnd;
  EXPECT_EQ(expected, bytes);
}

/** A value record must be decodable without having seen the ones before it,
 * which is what tail, bisect and grep's context rewind rely on. */
TEST(AuCompactDoubles, HistoryDoesNotCrossRecords) {
  const auto bytes = encodeRecords(AuEncoder::Doubles::Compact,
                                   {{M_PI}, {M_PI}, {M_PI, M_PI}});
  const std::string s(bytes.data(), bytes.size());
  std::string rawPi;
  rawPi += marker::Double;
  {
    double d = M_PI;
    rawPi.append(reinterpret_cast<const char *>(&d), sizeof(d));
  }
  size_t count = 0;
  for (auto p = s.find(rawPi); p != std::string::npos;
       p = s.find(rawPi, p + 1))
    count++;
  EXPECT_EQ(3u, count) << "each record must restate pi in full";
  EXPECT_EQ(allBits({{M_PI}, {M_PI}, {M_PI, M_PI}}), decodeDoubles(bytes));
}

TEST(AuCompactDoubles, DecoderRejectsBadBackrefs) {
  for (std::string value : {
         std::string{marker::DoubleRepeat},
         std::string{marker::DoubleBackref, 1},
         std::string{marker::ArrayStart, marker::DoubleZero,
                     marker::DoubleBackref, 1, marker::ArrayEnd},
       }) {
    DoubleCollector handler;
    BufferByteSource source(value.data(), value.size());
    EXPECT_THROW(ValueParser(source, handler).value(), parse_error)
        << "for " << value.size() << " bytes";
  }
}

TEST(AuCompactDoubles, DecoderRejectsOversizedSignificand) {
  std::string value{static_cast<char>(marker::DoubleDecimal)};
  uint64_t z = doubleenc::zigzag(int64_t(1) << 53);
  while (z >= 0x80) { value += static_cast<char>((z & 0x7f) | 0x80); z >>= 7; }
  value += static_cast<char>(z);
  DoubleCollector handler;
  BufferByteSource source(value.data(), value.size());
  EXPECT_THROW(ValueParser(source, handler).value(), parse_error);
}

TEST(AuCompactDoubles, NestedDoublesShareTheRecordHistory) {
  AuEncoder au("", 0, 50, 0, AuStringIntern::Config{},
               AuEncoder::DEFAULT_BACKREF_THRESHOLD, AuEncoder::Doubles::Compact);
  std::vector<char> storage;
  au.encode([&](AuWriter &w) {
    w.map("a", M_PI, "b", w.arrayVals([&] { w.value(M_E); w.value(M_PI); }),
          "c", M_E);
  }, [&](std::string_view a, std::string_view b) {
    storage.insert(storage.end(), a.begin(), a.end());
    storage.insert(storage.end(), b.begin(), b.end());
    return a.size() + b.size();
  });
  EXPECT_EQ(allBits({{M_PI, M_E, M_PI, M_E}}), decodeDoubles(storage));
  // two raw doubles, two backrefs
  EXPECT_LT(storage.size(), 60u);
}

}

namespace au {

namespace {

struct HeaderRecorder : NoopRecordHandler {
  std::vector<std::pair<size_t, uint64_t>> headers;  //< position, version
  size_t pos = 0;
  void onRecordStart(size_t p) override { pos = p; }
  void onHeader(uint64_t version, const std::string &) override {
    headers.emplace_back(pos, version);
  }
};

struct EncodingRecorder {
  std::vector<char> markers;
  size_t doubles = 0;
  void onDoubleEncoding(char m) { markers.push_back(m); }
  void onDouble(size_t, double) { doubles++; }
  void onObjectStart() {}
  void onObjectEnd() {}
  void onArrayStart() {}
  void onArrayEnd() {}
  void onNull(size_t) {}
  void onBool(size_t, bool) {}
  void onInt(size_t, int64_t) {}
  void onUint(size_t, uint64_t) {}
  void onTime(size_t, time_point) {}
  void onDictRef(size_t, size_t) {}
  void onStringStart(size_t, size_t) {}
  void onStringFragment(std::string_view) {}
  void onStringEnd() {}
};

}

/** The header is consumed while checking that the input is au at all, but
 * the handler must still see it, or it can't know the format version. */
TEST(AuHeaders, FirstHeaderReachesTheHandler) {
  auto v1 = encodeRecords(AuEncoder::Doubles::Raw, {{1.5}});
  auto v2 = encodeRecords(AuEncoder::Doubles::Compact, {{1.5}});
  std::vector<char> both(v1);
  both.insert(both.end(), v2.begin(), v2.end());

  HeaderRecorder handler;
  BufferByteSource source(both.data(), both.size());
  RecordParser(source, handler).parseStream();
  ASSERT_EQ(2u, handler.headers.size());
  EXPECT_EQ(std::make_pair(size_t(0), uint64_t(1)), handler.headers[0]);
  EXPECT_EQ(std::make_pair(v1.size(), uint64_t(2)), handler.headers[1]);
}

TEST(AuCompactDoubles, DecoderReportsEachDoublesEncoding) {
  const auto bytes = firstValue(encodeRecords(
      AuEncoder::Doubles::Compact,
      {{M_PI, M_PI, 0.0, M_PI, 0.25, -0.0}}));
  EncodingRecorder handler;
  BufferByteSource source(bytes.data(), bytes.size());
  ValueParser(source, handler).value();
  EXPECT_EQ((std::vector<char>{
                marker::Double, marker::DoubleRepeat, marker::DoubleZero,
                marker::DoubleBackref,
                static_cast<char>(marker::DoubleDecimal + 2), marker::Double}),
            handler.markers);
  EXPECT_EQ(6u, handler.doubles);
}

/** au stats --doubles projects the version 2 size by running the encoder's
 * own choice over the decoded values, so on a version 2 file the projection
 * must equal what is actually stored. */
TEST(AuCompactDoubles, AnalysisProjectionMatchesTheEncoder) {
  std::mt19937_64 gen(77);
  std::uniform_real_distribution<double> unit(0.0, 2.0);
  std::vector<std::vector<double>> records;
  for (int r = 0; r < 100; r++) {
    std::vector<double> rec;
    for (int i = 0; i < 300; i++) {
      switch (gen() % 4) {
        case 0: rec.push_back(std::round(unit(gen) * 1e8) / 1e8); break;
        case 1: rec.push_back(unit(gen)); break;
        case 2: rec.push_back(0.0); break;
        default:
          if (!rec.empty()) rec.push_back(rec[gen() % rec.size()]);
      }
    }
    records.push_back(std::move(rec));
  }

  DoubleAnalysis analysis;
  size_t actual = 0;
  for (auto &rec : records) {
    analysis.onRecordStart();
    for (double d : rec) analysis.onDouble("k", d, false, 1, 0);
    analysis.onRecordEnd();
    const auto payload = firstValue(
        encodeRecords(AuEncoder::Doubles::Compact, {rec}));
    actual += payload.size() - 2;  // array start and end
  }
  std::ostringstream os;
  analysis.reportJson(os, "x", 1);
  EXPECT_NE(std::string::npos,
            os.str().find("\"bytesCompact\":" + std::to_string(actual)))
      << os.str().substr(0, 300);
}

}

namespace au {

/** Scales 0-10 have markers; 0x1e is binary and 0x1f reserved, so anything
 * needing scale 11 or 12 must go raw rather than spill into them. */
TEST(AuCompactDoubles, ScalesAboveTenAreStoredRaw) {
  const double scale10 = 1.2345678901;     // 12345678901e-10
  const double scale11 = 0.12345678901;    // 12345678901e-11
  const double scale12 = 0.123456789012;   // 123456789012e-12
  unsigned scale;
  int64_t significand;
  ASSERT_TRUE(doubleenc::findDecimal(scale11, scale, significand));
  ASSERT_EQ(11u, scale);
  ASSERT_TRUE(doubleenc::findDecimal(scale12, scale, significand));
  ASSERT_EQ(12u, scale);

  const auto storage = encodeRecords(AuEncoder::Doubles::Compact,
                                     {{scale10, scale11, scale12}});
  const auto bytes = firstValue(storage);
  EXPECT_EQ(static_cast<char>(marker::DoubleDecimal + 10), bytes[1]);
  EXPECT_EQ(static_cast<char>(0x1d), bytes[1]);
  const size_t afterScale10 =
      2 + doubleenc::varintLen(doubleenc::zigzag(12345678901));
  EXPECT_EQ(marker::Double, bytes[afterScale10]);
  EXPECT_EQ(marker::Double, bytes[afterScale10 + 9]);
  EXPECT_EQ(marker::ArrayEnd, bytes[afterScale10 + 18]);
  EXPECT_EQ(allBits({{scale10, scale11, scale12}}), decodeDoubles(storage));
}

TEST(AuCompactDoubles, ReservedMarkerIsRejected) {
  const std::string value{'\x1f', 0};
  DoubleCollector handler;
  BufferByteSource source(value.data(), value.size());
  EXPECT_THROW(ValueParser(source, handler).value(), parse_error);
}

}
