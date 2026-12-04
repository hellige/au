#pragma once

#include "AuRecordHandler.h"
#include "Dictionary.h"
#include "au/AuDecoder.h"
#include "au/Handlers.h"

#include <functional>
#include <string>
#include <variant>
#include <vector>

/** @file This pair of handlers can be used to process all _scalar_ key-value
 * pairs in an au file via a callback. If the value is not one of the ValType
 * types, the callback will not be called. Usage:
 *
 *      au::BufferByteSource auBuf(someDataBuffer, bufferLen);
 *      KeyValueRecHandler handler(
 *        [](const std::string &key, au::KeyValueHandler::ValType val) {
 *          // Do something with the key:value
 *        }, auBuf);
 */

namespace au {
struct KeyValueHandler : public au::NoopValueHandler {
  au::Dictionary::Dict *dict_ = nullptr;
  std::vector<char> str_;

  /// The bytes of a binary value, kept distinct from a string.
  struct Bytes {
    std::string bytes;
    bool operator==(const Bytes &) const = default;
  };

  using ValType =
      std::variant<std::nullptr_t, uint64_t, int64_t, double, bool,
                   std::string, time_point, Bytes>;
  using CallbackType = std::function<void(const std::string &path, ValType v)>;
  CallbackType callback_;

  enum class Context : uint8_t { BARE, OBJECT, ARRAY };
  struct ContextMarker {
    Context context;
    size_t counter = 0;
    std::string parent;
    std::string key;
    ContextMarker(Context context, const std::string &parent,
                  const std::string &key)
        : context(context), parent(parent), key(key) {}
    std::string path() const { return parent + "/" + key; }
  };
  std::vector<ContextMarker> context_;

  KeyValueHandler(const CallbackType &kvCallback)
      : callback_(kvCallback) {
    context_.emplace_back(Context::BARE, "", "");
  }

  void onValue(au::AuByteSource &src, au::Dictionary::Dict &dict) {
    dict_ = &dict;
    au::ValueParser parser(src, *this);
    parser.value();
  }

  bool isKey() const {
    auto &c = context_.back();
    return (c.context == Context::OBJECT) && (c.counter % 2 == 0);
  }

  void incrCounter() {
    context_.back().counter++;
  }

  void callback(ValType val) {
    callback_(context_.back().path(), val);
  }

  void onObjectStart() override {
    auto &c = context_.back();
    if (c.context == Context::BARE) {
      context_.emplace_back(Context::OBJECT, "", "");
    } else {
      context_.emplace_back(Context::OBJECT, c.parent + "/" + c.key, "");
    }
  }
  void onObjectEnd() override {
    context_.pop_back();
    incrCounter();
  }

  void onArrayStart() override {
    auto &c = context_.back();
    context_.emplace_back(Context::ARRAY, c.parent + "/" + c.key, "");
  }
  void onArrayEnd() override {
    context_.pop_back();
    incrCounter();
  }

  void onNull(size_t) override {
    callback(nullptr);
    incrCounter();
  }
  void onBool(size_t, bool b) override {
    callback(b);
    incrCounter();
  }
  void onInt(size_t, int64_t v) override {
    callback(v);
    incrCounter();
  }
  void onUint(size_t, uint64_t v) override {
    callback(v);
    incrCounter();
  }
  void onDouble(size_t, double d) override {
    callback(d);
    incrCounter();
  }
  virtual void onTime(size_t, time_point nanos)
      override {
    callback(nanos);
    incrCounter();
  }

  void onDictRef(size_t, size_t dictIdx) override {
    if (isKey()) {
      context_.back().key = dict_->at(dictIdx);
    } else {
      callback(dict_->at(dictIdx));
    }
    incrCounter();
  }

  void onStringStart(size_t, size_t len) override {
    str_.clear();
    str_.reserve(len);
  }
  void onStringFragment(std::string_view frag) override {
    str_.insert(str_.end(), frag.data(), frag.data() + frag.size());
  }
  void onStringEnd() override {
    std::string_view sv(str_.data(), str_.size());
    if (isKey()) {
      context_.back().key = sv;
    } else {
      callback(std::string(sv));
    }
    incrCounter();
  }

  void onBinaryStart(size_t, size_t len) override {
    str_.clear();
    str_.reserve(len);
  }
  void onBinaryFragment(std::string_view frag) override {
    str_.insert(str_.end(), frag.data(), frag.data() + frag.size());
  }
  void onBinaryEnd() override {
    callback(Bytes{std::string(str_.data(), str_.size())});
    incrCounter();
  }
};

} // namespace
