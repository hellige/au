#include "JsonOutputHandler.h"
#include "au/AuEncoder.h"
#include "au/BufferByteSource.h"

#include <sstream>

#include "gtest/gtest.h"

namespace au {

TEST(JsonOutputHandler, Time) {
  using namespace std::chrono;
  JsonOutputHandler json;
  json.onTime(0, system_clock::time_point() + nanoseconds(123'456'789));
  EXPECT_EQ(json.str(), R"("1970-01-01T00:00:00.123456789")");
}

}
namespace au {

namespace {

/// depth nested arrays, with a double, a string and a binary value innermost.
std::string nested(size_t depth) {
  AuVectorBuffer buf;
  AuStringIntern intern;
  AuWriter writer(buf, intern);
  for (size_t i = 0; i < depth; i++) writer.startArray();
  writer.value(1.5);
  writer.value(std::string_view("s"));
  writer.value(Binary("b"));
  for (size_t i = 0; i < depth; i++) writer.endArray();
  return std::string(buf.str());
}

}

/** The parser recurses once per level of nesting, so this is what catches a
 * stack frame grown too large to reach MaxDepth, which is easy to do without
 * noticing, and shows up first in sanitizer builds (asan triples stack use).
 * Each handler recursing through the parser gets its own frame size. */
TEST(ValueParserDepth, ParsesUpToTheLimitAndRejectsBeyondIt) {
  constexpr auto limit = ValueParser<NoopValueHandler>::MaxDepth;
  const auto deepest = nested(limit);
  const auto tooDeep = nested(limit + 1);
  {
    std::stringstream ss;
    JsonOutputHandler handler(ss);
    Dictionary dictionary;
    BufferByteSource source(deepest.data(), deepest.size());
    EXPECT_NO_THROW(handler.onValue(source, dictionary.clear(0)));
    EXPECT_NE(std::string::npos, ss.str().find(R"([1.5,"s","Yg=="])"));
  }
  {
    std::stringstream ss;
    JsonOutputHandler handler(ss);
    Dictionary dictionary;
    BufferByteSource source(tooDeep.data(), tooDeep.size());
    EXPECT_THROW(handler.onValue(source, dictionary.clear(0)),
                 TooDeeplyNested);
  }
  for (auto *value : {&deepest, &tooDeep}) {
    NoopValueHandler handler;
    BufferByteSource source(value->data(), value->size());
    if (value == &deepest)
      EXPECT_NO_THROW(ValueParser(source, handler).value());
    else
      EXPECT_THROW(ValueParser(source, handler).value(), TooDeeplyNested);
  }
}

}
