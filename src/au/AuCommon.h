#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace au {

using time_point =
  std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>;

namespace FormatVersion1 {

constexpr uint32_t AU_FORMAT_VERSION = 1;
constexpr size_t MAX_METADATA_SIZE = 16 * 1024;

}

/** Version 2 is version 1 plus the compact double markers and the binary
 * marker below. A version 1 stream never contains those bytes, so a reader of
 * version 2 reads both, and a version 1 reader rejects a version 2 file
 * cleanly at its header instead of choking on the first new marker.
 * AuEncoder writes version 2 by default, and version 1 only when asked for
 * raw doubles; it is then up to the caller not to write binary values. */
namespace FormatVersion2 {

constexpr uint32_t AU_FORMAT_VERSION = 2;

}

/// Newest version this build can read; it reads every version back to 1.
constexpr uint32_t MAX_SUPPORTED_FORMAT_VERSION =
    FormatVersion2::AU_FORMAT_VERSION;

namespace marker {

enum M {
  Null,
  True,
  False,
  Double,
  Timestamp,
  String,
  Varint,
  NegVarint,
  PosInt64,
  NegInt64,
  DictRef,
  ArrayStart,
  ArrayEnd,
  ObjectStart,
  ObjectEnd,
  RecordEnd,

  // Compact doubles, format version 2 and up. See au/DoubleEncoding.h.
  DoubleRepeat = 0x10,   //< same bits as the previous double in this record
  DoubleBackref = 0x11,  //< varint distance to an earlier double in the record
  DoubleZero = 0x12,     //< +0.0
  DoubleDecimal = 0x13,  //< + scale; zigzag varint significand follows
  DoubleDecimalLast = 0x1d, //< scale 10

  // Format version 2 and up: varint length, then that many raw bytes.
  Binary = 0x1e,
  // 0x1f is reserved.
};

enum SmallInt : uint8_t {
  Positive = 0x60,
  Negative = 0x40
};

}

}
