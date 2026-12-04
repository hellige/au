#include "au/Utf8.h"
#include "au/AuEncoder.h"
#include "au/BufferByteSource.h"
#include "AuRecordHandler.h"
#include "GrepHandler.h"
#include "JsonOutputHandler.h"

#include <gmock/gmock.h>

#include <sstream>
#include <string>

namespace au {

using namespace std::string_literals;

namespace {

/// What au cat prints for a single string value.
std::string jsonOf(std::string_view s) {
  std::stringstream ss;
  JsonOutputHandler handler(ss);
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  writer.value(s, false);
  BufferByteSource source(buf.str().data(), buf.str().size());
  Dictionary dictionary;
  handler.onValue(source, dictionary.clear(0));
  auto out = ss.str();
  return out.substr(0, out.size() - 1);  // the newline
}

}

TEST(Utf8, IsAscii) {
  EXPECT_TRUE(utf8::isAscii(""));
  EXPECT_TRUE(utf8::isAscii("\x00\x7f"s));
  // the word-at-a-time loop and the byte-at-a-time tail both catch it
  for (size_t len = 1; len <= 20; len++) {
    for (size_t at = 0; at < len; at++) {
      std::string s(len, 'a');
      EXPECT_TRUE(utf8::isAscii(s));
      s[at] = '\x80';
      EXPECT_FALSE(utf8::isAscii(s)) << len << " " << at;
    }
  }
}

TEST(Utf8, Validation) {
  EXPECT_TRUE(utf8::isValid(""));
  EXPECT_TRUE(utf8::isValid("plain ascii"));
  EXPECT_TRUE(utf8::isValid("caf\xc3\xa9"));
  EXPECT_TRUE(utf8::isValid("\xe6\x97\xa5\xe6\x9c\xac"));     // 日本
  EXPECT_TRUE(utf8::isValid("\xf0\x9f\x98\x80"));             // U+1F600
  EXPECT_TRUE(utf8::isValid("\xf4\x8f\xbf\xbf"));             // U+10FFFF
  EXPECT_TRUE(utf8::isValid("\xef\xbf\xbf"));                 // U+FFFF
  EXPECT_TRUE(utf8::isValid("\x00"s));

  EXPECT_FALSE(utf8::isValid("\xa3"));                        // lone continuation
  EXPECT_FALSE(utf8::isValid("\xc3"));                        // truncated
  EXPECT_FALSE(utf8::isValid("\xe6\x97"));                    // truncated
  EXPECT_FALSE(utf8::isValid("\xc3\x28"));                    // bad continuation
  EXPECT_FALSE(utf8::isValid("\xc0\xaf"));                    // overlong '/'
  EXPECT_FALSE(utf8::isValid("\xe0\x80\xaf"));                // overlong '/'
  EXPECT_FALSE(utf8::isValid("\xf0\x82\x82\xac"));            // overlong €
  EXPECT_FALSE(utf8::isValid("\xed\xa0\x80"));                // surrogate D800
  EXPECT_FALSE(utf8::isValid("\xed\xbf\xbf"));                // surrogate DFFF
  EXPECT_FALSE(utf8::isValid("\xf4\x90\x80\x80"));            // > U+10FFFF
  EXPECT_FALSE(utf8::isValid("\xf8\x88\x80\x80\x80"));        // 5-byte form
  EXPECT_FALSE(utf8::isValid("\xff"));
}

/** The bug this fixes: au enc stores UTF-8 text as UTF-8, and au cat used to
 * decode each byte of it as a Latin-1 character. */
TEST(JsonStrings, Utf8TextComesOutAsText) {
  EXPECT_EQ(R"("caf\u00E9")", jsonOf("caf\xc3\xa9"));
  EXPECT_EQ(R"("\u65E5\u672C")", jsonOf("\xe6\x97\xa5\xe6\x9c\xac"));
  // above the BMP: a surrogate pair, as json requires
  EXPECT_EQ(R"("\uD83D\uDE00")", jsonOf("\xf0\x9f\x98\x80"));
}

TEST(JsonStrings, OutputIsAlwaysAscii) {
  for (auto s : {"caf\xc3\xa9"s, "\xa3\xb2\x00\x01"s, "\xf0\x9f\x98\x80"s}) {
    for (char c : jsonOf(s))
      EXPECT_LT(static_cast<unsigned char>(c), 0x80u) << "for " << s;
  }
}

/** Bytes that aren't UTF-8 are written exactly as they always were: each one
 * as a Latin-1 character, which loses nothing. */
TEST(JsonStrings, InvalidUtf8IsWrittenAsLatin1) {
  EXPECT_EQ(R"("ab\u00A3\u00B2\u0000\u0001\"cd")",
            jsonOf("ab\xa3\xb2\x00\x01\"cd"s));
  // one bad byte decides for the whole string, so valid sequences in it are
  // taken byte by byte too, rather than half one way and half the other
  EXPECT_EQ(R"("caf\u00C3\u00A9\u00FF")", jsonOf("caf\xc3\xa9\xff"));
  // the same for a surrogate, which is invalid in UTF-8
  EXPECT_EQ(R"("\u00ED\u00A0\u0080")", jsonOf("\xed\xa0\x80"));
}

TEST(JsonStrings, AsciiUnchanged) {
  EXPECT_EQ(R"("plain")", jsonOf("plain"));
  EXPECT_EQ(R"("tab\there\u0001\"q\"\\")", jsonOf("tab\there\x01\"q\"\\"));
  EXPECT_EQ(R"("")", jsonOf(""));
}

/// Dictionary entries (keys, and interned values) go the same way.
TEST(JsonStrings, DictionaryStringsToo) {
  AuEncoder au;
  std::vector<char> storage;
  for (int i = 0; i < 20; i++) {
    au.encode([](AuWriter &w) {
      w.map("cl\xc3\xa9", w.arrayVals([&] {
        w.value("na\xc3\xafve value"s, true);
        w.value("bytes \xa3\xb2"s, true);
      }));
    }, [&](std::string_view a, std::string_view b) {
      storage.insert(storage.end(), a.begin(), a.end());
      storage.insert(storage.end(), b.begin(), b.end());
      return a.size() + b.size();
    });
  }
  std::stringstream ss;
  JsonOutputHandler handler(ss);
  Dictionary dictionary;
  AuRecordHandler recordHandler(dictionary, handler);
  BufferByteSource source(storage.data(), storage.size());
  RecordParser(source, recordHandler).parseStream();
  std::string line;
  std::getline(ss, line);
  EXPECT_EQ(R"({"cl\u00E9":["na\u00EFve value","bytes \u00A3\u00B2"]})",
            line);
  // and every record the same, from the dictionary as much as inline
  for (int i = 1; i < 20; i++) {
    std::string next;
    ASSERT_TRUE(std::getline(ss, next));
    EXPECT_EQ(line, next);
  }
}

/// Grep matches the stored bytes, so UTF-8 patterns find UTF-8 text.
TEST(JsonStrings, GrepMatchesUtf8Bytes) {
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  writer.map("k", "un caf\xc3\xa9 noir");
  const std::string value(buf.str());
  auto matches = [&](std::string pat) {
    Pattern pattern;
    pattern.strPattern = Pattern::StrPattern{pat, false};
    GrepHandler handler(pattern);
    Dictionary dictionary;
    auto &dict = dictionary.clear(0);
    for (auto &k : intern.dict()) dict.add(0, k);
    BufferByteSource source(value.data(), value.size());
    handler.onValue(source, dict);
    return handler.matched();
  };
  EXPECT_TRUE(matches("caf\xc3\xa9"));
  EXPECT_FALSE(matches("caf\\u00E9"));
}

}
