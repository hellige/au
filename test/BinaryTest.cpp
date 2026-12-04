#include "BinaryFormat.h"
#include "JsonOutputHandler.h"
#include "AuOutputHandler.h"
#include "AuRecordHandler.h"
#include "DocumentParser.h"
#include "GrepHandler.h"
#include "Tail.h"
#include "au/AuEncoder.h"
#include "au/BufferByteSource.h"
#include "au/helpers/KeyValueHandler.h"

#include <gmock/gmock.h>

#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace au {

using namespace std::string_literals;

namespace {

/// Every byte value, so formats are tested on all of them.
std::string allBytes() {
  std::string s;
  for (int i = 0; i < 256; i++) s += static_cast<char>(i);
  return s;
}

std::string unescape(std::string_view escaped) {
  std::string out;
  for (size_t i = 0; i < escaped.size(); i++) {
    if (escaped[i] != '\\') { out += escaped[i]; continue; }
    if (escaped.at(i + 1) == '\\') { out += '\\'; i++; continue; }
    EXPECT_EQ('x', escaped.at(i + 1)) << "bad escape at " << i;
    out += static_cast<char>(
        std::stoi(std::string(escaped.substr(i + 2, 2)), nullptr, 16));
    i += 3;
  }
  return out;
}

std::string base64Decode(std::string_view in) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::string out;
  unsigned buf = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=') break;
    buf = buf << 6 | static_cast<unsigned>(val(c));
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += static_cast<char>(buf >> bits & 0xff);
    }
  }
  return out;
}

using Writes = std::function<void(AuWriter &)>;

std::vector<char> encode(const std::vector<Writes> &records,
                         AuEncoder::Doubles doubles =
                             AuEncoder::Doubles::Compact) {
  AuEncoder au("", 0, 50, 0, AuStringIntern::Config{},
               AuEncoder::DEFAULT_BACKREF_THRESHOLD, doubles);
  std::vector<char> storage;
  for (auto &f : records) {
    au.encode(f, [&](std::string_view a, std::string_view b) {
      storage.insert(storage.end(), a.begin(), a.end());
      storage.insert(storage.end(), b.begin(), b.end());
      return a.size() + b.size();
    });
  }
  return storage;
}

std::string toJson(const std::vector<char> &storage,
                   BinaryFormat format = BinaryFormat::Base64) {
  std::stringstream ss;
  JsonOutputHandler handler(format, ss);
  Dictionary dictionary;
  AuRecordHandler recordHandler(dictionary, handler);
  BufferByteSource source(storage.data(), storage.size());
  RecordParser(source, recordHandler).parseStream();
  return ss.str();
}

const std::string SAMPLE = "ab\xa3\xb2\x00\x01\"\\cd"s;

}

TEST(BinaryFormat, Base64) {
  EXPECT_EQ("", formatBinary("", BinaryFormat::Base64));
  EXPECT_EQ("Zg==", formatBinary("f", BinaryFormat::Base64));
  EXPECT_EQ("Zm8=", formatBinary("fo", BinaryFormat::Base64));
  EXPECT_EQ("Zm9v", formatBinary("foo", BinaryFormat::Base64));
  EXPECT_EQ("Zm9vYmFy", formatBinary("foobar", BinaryFormat::Base64));
  EXPECT_EQ("/w==", formatBinary("\xff", BinaryFormat::Base64));
  const auto all = allBytes();
  for (size_t len = 0; len <= all.size(); len++) {
    const auto b = all.substr(all.size() - len);
    EXPECT_EQ(b, base64Decode(formatBinary(b, BinaryFormat::Base64)))
        << "for length " << len;
  }
}

TEST(BinaryFormat, Hex) {
  EXPECT_EQ("", formatBinary("", BinaryFormat::Hex));
  EXPECT_EQ("00ff10a3", formatBinary("\x00\xff\x10\xa3"s, BinaryFormat::Hex));
  EXPECT_EQ(512u, formatBinary(allBytes(), BinaryFormat::Hex).size());
}

TEST(BinaryFormat, Escaped) {
  EXPECT_EQ("this has two random bytes here: \\xa3\\xb2",
            formatBinary("this has two random bytes here: \xa3\xb2",
                         BinaryFormat::Escaped));
  EXPECT_EQ("\\x00\\x1f \\x7f\\xff",
            formatBinary("\x00\x1f\x20\x7f\xff"s, BinaryFormat::Escaped));
  EXPECT_EQ("C:\\\\path", formatBinary("C:\\path", BinaryFormat::Escaped));
}

/** The point of escaping backslashes: the four bytes `\\xa3` and the single
 * byte 0xa3 must not come out the same. */
TEST(BinaryFormat, EscapedIsUnambiguous) {
  EXPECT_NE(formatBinary("\\xa3", BinaryFormat::Escaped),
            formatBinary("\xa3", BinaryFormat::Escaped));
  EXPECT_EQ("\\\\xa3", formatBinary("\\xa3", BinaryFormat::Escaped));
  const auto all = allBytes();
  EXPECT_EQ(all, unescape(formatBinary(all, BinaryFormat::Escaped)));
  std::mt19937 gen(5);
  for (int i = 0; i < 200; i++) {
    std::string s;
    for (int j = 0; j < 30; j++) s += "\\x a3"[gen() % 5];
    EXPECT_EQ(s, unescape(formatBinary(s, BinaryFormat::Escaped)));
  }
}

TEST(BinaryFormat, ParsesNames) {
  EXPECT_EQ(BinaryFormat::Base64, parseBinaryFormat("base64"));
  EXPECT_EQ(BinaryFormat::Hex, parseBinaryFormat("hex"));
  EXPECT_EQ(BinaryFormat::Escaped, parseBinaryFormat("escaped"));
  EXPECT_EQ(std::nullopt, parseBinaryFormat("Base64"));
  EXPECT_EQ(std::nullopt, parseBinaryFormat(""));
}

TEST(BinaryValues, WireFormat) {
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  writer.value(Binary(SAMPLE));
  EXPECT_EQ("\x1e\x0a"s + SAMPLE, std::string(buf.str()));
}

TEST(BinaryValues, AreNeverInterned) {
  const std::string bytes(40, 'x');
  const auto storage = encode(std::vector<Writes>(
      50, [&](AuWriter &w) { w.value(Binary(bytes)); }));
  const std::string s(storage.data(), storage.size());
  size_t count = 0;
  for (auto p = s.find(bytes); p != std::string::npos; p = s.find(bytes, p + 1))
    count++;
  EXPECT_EQ(50u, count);
}

TEST(BinaryValues, ConstructionFromSpansAndPointers) {
  const unsigned char uc[] = {0xa3, 0x00, 0xb2};
  const std::byte b[] = {std::byte{0xa3}, std::byte{0x00}, std::byte{0xb2}};
  const auto expected = "\xa3\x00\xb2"s;
  EXPECT_EQ(expected, Binary(uc, sizeof(uc)).bytes());
  EXPECT_EQ(expected, Binary(std::span<const unsigned char>(uc)).bytes());
  EXPECT_EQ(expected, Binary(std::span<const std::byte>(b)).bytes());
  EXPECT_EQ(expected, Binary(std::string_view(expected)).bytes());
}

TEST(BinaryValues, DecodeToJsonInEachFormat) {
  const auto storage = encode({[](AuWriter &w) {
    w.map("bin", Binary(SAMPLE), "str", "plain", "n", 5);
  }});
  EXPECT_EQ(R"({"bin":"YWKjsgABIlxjZA==","str":"plain","n":5})" "\n",
            toJson(storage));
  EXPECT_EQ(R"({"bin":"6162a3b20001225c6364","str":"plain","n":5})" "\n",
            toJson(storage, BinaryFormat::Hex));
  // the escaped text itself is ab\xa3\xb2\x00\x01"\\cd, and json then escapes
  // each of its backslashes and the quote once more
  EXPECT_EQ(R"({"bin":"ab\\xa3\\xb2\\x00\\x01\"\\\\cd","str":"plain","n":5})"
            "\n",
            toJson(storage, BinaryFormat::Escaped));
  EXPECT_EQ(base64Decode("YWKjsgABIlxjZA=="), SAMPLE);
}

TEST(BinaryValues, EmptyAndLarge) {
  const std::string big(100000, '\xee');
  const auto storage = encode({[&](AuWriter &w) {
    w.array(Binary(""), Binary(big), Binary(""));
  }});
  EXPECT_EQ("[\"\",\"" + formatBinary(big, BinaryFormat::Base64) + "\",\"\"]\n",
            toJson(storage));
}

/// Binary values mustn't disturb what follows: doubles' history, dict refs.
TEST(BinaryValues, MixWithEverythingElse) {
  const auto storage = encode({[](AuWriter &w) {
    w.map("a", 1.5, "b", Binary("\x01"), "c", 1.5, "d", Binary(""),
          "e", w.arrayVals([&] { w.value(Binary("\xff")); w.value(M_PI); }),
          "f", M_PI);
  }});
  EXPECT_EQ(R"({"a":1.5,"b":"AQ==","c":1.5,"d":"","e":["/w==",)"
            R"(3.141592653589793],"f":3.141592653589793})" "\n",
            toJson(storage));
}

TEST(BinaryValues, ReEncodingPreservesThem) {
  const auto storage = encode({[](AuWriter &w) {
    w.map("bin", Binary(SAMPLE), "str", "plain");
  }});
  // cat -e: decode, and write it all out again as au
  std::stringstream reencoded;
  {
    auto *old = std::cout.rdbuf(reencoded.rdbuf());
    AuOutputHandler handler;
    Dictionary dictionary;
    AuRecordHandler recordHandler(dictionary, handler);
    BufferByteSource source(storage.data(), storage.size());
    RecordParser(source, recordHandler).parseStream();
    std::cout.rdbuf(old);
  }
  const auto s = reencoded.str();
  EXPECT_NE(std::string::npos, s.find("\x1e\x0a"s + SAMPLE));
  EXPECT_EQ(toJson(storage),
            toJson(std::vector<char>(s.begin(), s.end())));
}

/// Handlers written before binary existed see the bytes as a string.
TEST(BinaryValues, LegacyHandlersGetAString) {
  struct Legacy {
    std::vector<std::string> strings;
    std::string cur;
    void onObjectStart() {}
    void onObjectEnd() {}
    void onArrayStart() {}
    void onArrayEnd() {}
    void onNull(size_t) {}
    void onBool(size_t, bool) {}
    void onInt(size_t, int64_t) {}
    void onUint(size_t, uint64_t) {}
    void onDouble(size_t, double) {}
    void onTime(size_t, time_point) {}
    void onDictRef(size_t, size_t) {}
    void onStringStart(size_t, size_t) { cur.clear(); }
    void onStringFragment(std::string_view f) { cur += f; }
    void onStringEnd() { strings.push_back(cur); }
  };
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  writer.array(Binary(SAMPLE), "s");
  Legacy handler;
  BufferByteSource source(buf.str().data(), buf.str().size());
  ValueParser(source, handler).value();
  EXPECT_EQ((std::vector<std::string>{SAMPLE, "s"}), handler.strings);
}

TEST(BinaryValues, KeyValueHandlerKeepsThemDistinct) {
  const auto storage = encode({[](AuWriter &w) {
    w.map("bin", Binary(SAMPLE), "str", "plain");
  }});
  std::vector<std::pair<std::string, KeyValueHandler::ValType>> seen;
  KeyValueHandler handler([&](const std::string &k,
                              KeyValueHandler::ValType v) {
    seen.emplace_back(k, std::move(v));
  });
  Dictionary dictionary;
  AuRecordHandler recordHandler(dictionary, handler);
  BufferByteSource source(storage.data(), storage.size());
  RecordParser(source, recordHandler).parseStream();
  ASSERT_EQ(2u, seen.size());
  EXPECT_EQ("/bin", seen[0].first);
  EXPECT_EQ(KeyValueHandler::ValType(KeyValueHandler::Bytes{SAMPLE}),
            seen[0].second);
  EXPECT_EQ("/str", seen[1].first);
  EXPECT_EQ(KeyValueHandler::ValType(std::string("plain")), seen[1].second);
}

TEST(BinaryValues, DocumentParserUsesBase64) {
  const auto storage = encode({[](AuWriter &w) {
    w.map("bin", Binary(SAMPLE));
  }});
  Dictionary dictionary;
  BufferByteSource source(storage.data(), storage.size());
  DocumentParser parser;
  parser.parse(source, dictionary);
  EXPECT_STREQ("YWKjsgABIlxjZA==", parser.document()["bin"].GetString());
}

/** Grep doesn't match binary values, but must still count them as values,
 * or a following key would be taken for a value and vice versa. */
TEST(BinaryValues, GrepSkipsThemButKeepsKeysInStep) {
  // with a dict ref for the keys, and inline strings for the values
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  writer.map("bin", Binary("target"), "key", "target", "after", "x");
  const std::string value(buf.str());

  auto matches = [&](std::optional<std::string> key, std::string pat,
                     bool substring) {
    Pattern pattern;
    if (key) pattern.keyPattern = *key;
    pattern.strPattern = Pattern::StrPattern{pat, !substring};
    GrepHandler handler(pattern);
    Dictionary dictionary;
    auto &dict = dictionary.clear(0);
    for (auto &k : intern.dict()) dict.add(0, k);
    BufferByteSource source(value.data(), value.size());
    handler.onValue(source, dict);
    return handler.matched();
  };
  EXPECT_FALSE(matches("bin", "target", false));
  EXPECT_FALSE(matches("bin", "targ", true));
  EXPECT_TRUE(matches("key", "target", false));
  EXPECT_TRUE(matches(std::nullopt, "target", false));
  // the keys after the binary value are still recognized as keys
  EXPECT_TRUE(matches("after", "x", false));
  EXPECT_FALSE(matches(std::nullopt, "after", false))
      << "a key was mistaken for a value";
}

TEST(BinaryValues, TailValidatorBoundsChecksThem) {
  Dictionary dictionary;
  auto &dict = dictionary.clear(0);
  auto validate = [&](const std::string &value, size_t claimedLen) {
    BufferByteSource source(value.data(), value.size());
    ValidatingHandler validator(dict, source, claimedLen);
    ValueParser(source, validator).value();
  };
  const auto value = "\x1e\x06" "abcdef"s;
  EXPECT_NO_THROW(validate(value, value.size()));
  // a value record shorter than the binary value claims to be
  EXPECT_THROW(validate(value, value.size() - 1), std::runtime_error);
}

}
