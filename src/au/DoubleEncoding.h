#pragma once

#include "au/AuCommon.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace au {

/** Self-contained candidate encodings for a double: each depends on nothing
 * but the value itself, which is what would let a reader decode a value record
 * found at an arbitrary offset. DoubleAnalysis.h adds the record-local schemes,
 * which need context, but only from within a single record. */
namespace doubleenc {

/// Above this the significand stops fitting in 2^53, so there's nothing to gain.
constexpr unsigned MAX_SCALE = 18;

constexpr double POW10[MAX_SCALE + 1] = {
  1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9,
  1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18
};

/// Integers below this convert to double and back losslessly.
constexpr double TWO53 = 9007199254740992.0;  // 2^53

enum class Tier {
  Zero,
  NegZero,     //< distinct bit pattern, which the decimal path can't produce
  NonFinite,
  Decimal,     //< significand / 10^scale
  Float32,
  Raw          //< marker + 8 bytes, as today
};

struct Encoding {
  Tier tier;
  unsigned scale;       //< only meaningful for Decimal
  int64_t significand;  //< only meaningful for Decimal
  unsigned bytes;       //< total encoded size, marker included
};

/// Marker plus 8 raw bytes.
constexpr unsigned RAW_BYTES = 9;

inline uint64_t bitsOf(double d) {
  uint64_t bits;
  std::memcpy(&bits, &d, sizeof(bits));
  return bits;
}

inline uint64_t zigzag(int64_t v) {
  return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63);
}

inline unsigned varintLen(uint64_t v) {
  unsigned n = 1;
  while (v >= 0x80) { v >>= 7; ++n; }
  return n;
}

/// Largest scale with its own marker in format version 2. Larger scales would
/// need an extra byte in the analysis' model; on the wire they go raw.
constexpr unsigned SCALE_IN_MARKER_LIMIT =
    marker::DoubleDecimalLast - marker::DoubleDecimal;
static_assert(SCALE_IN_MARKER_LIMIT == 10);
static_assert(SCALE_IN_MARKER_LIMIT <= MAX_SCALE);

inline unsigned decimalBytes(unsigned scale, int64_t significand) {
  unsigned n = 1 + varintLen(zigzag(significand));
  if (scale > SCALE_IN_MARKER_LIMIT) n++;
  return n;
}

/** What the decoder would do. POW10[scale] is exactly representable, int64 ->
 * double is exact below 2^53, and IEEE-754 division is correctly rounded, so
 * this is bit-identical on any conforming platform. It must stay a single
 * division: -ffast-math or x87 excess precision would break that. */
inline double reconstructDecimal(unsigned scale, int64_t significand) {
  return static_cast<double>(significand) / POW10[scale];
}

/** Smallest scale reproducing d exactly, if any.
 *
 * Works by verification rather than by trusting the search: we compute a
 * candidate significand and check that reconstructing it gives back the
 * identical bit pattern. The result is therefore correct however good or bad
 * the heuristic is, and the fallback is always the encoding we already have.
 *
 * Only finite, non-zero values should be passed here. */
inline bool findDecimal(double d, unsigned &scale, int64_t &significand,
                        unsigned maxScale = MAX_SCALE) {
  const uint64_t bits = bitsOf(d);
  if (maxScale > MAX_SCALE) maxScale = MAX_SCALE;
  for (unsigned k = 0; k <= maxScale; ++k) {
    const double scaled = d * POW10[k];
    // |scaled| only grows with k, so give up rather than continue. Also
    // catches overflow to infinity.
    if (!(std::fabs(scaled) < TWO53)) return false;
    const auto sig = static_cast<int64_t>(std::nearbyint(scaled));
    // If d is sig / 10^k correctly rounded, then d * 10^k is within a few ulps
    // of sig, i.e. a relative error around 1e-16. This is just a cheap
    // filter, far looser than that, to skip the division at scales which
    // can't verify; the bit-exact check below still decides.
    const double diff = std::fabs(scaled - static_cast<double>(sig));
    if (diff > 1e-9 * std::fabs(scaled) + 1e-9) continue;
    if (bitsOf(reconstructDecimal(k, sig)) == bits) {
      scale = k;
      significand = sig;
      return true;
    }
  }
  return false;
}

/** A decimal form that verifies is not automatically worth using: a value
 * needing 15 significant digits takes 8 varint bytes, which with a marker and
 * an explicit scale comes to 10, worse than storing the 8 raw bytes. */
inline Encoding classify(double d, unsigned maxScale = MAX_SCALE) {
  const uint64_t bits = bitsOf(d);

  if (bits == 0) return {Tier::Zero, 0, 0, 1};
  if (bits == 0x8000000000000000ull) return {Tier::NegZero, 0, 0, RAW_BYTES};
  if (!std::isfinite(d)) return {Tier::NonFinite, 0, 0, RAW_BYTES};

  Encoding best{Tier::Raw, 0, 0, RAW_BYTES};
  if (static_cast<double>(static_cast<float>(d)) == d)
    best = {Tier::Float32, 0, 0, 5};

  unsigned scale;
  int64_t significand;
  if (findDecimal(d, scale, significand, maxScale)) {
    // smallest verifying scale yields the smallest significand, so no larger
    // scale could be more compact
    const unsigned bytes = decimalBytes(scale, significand);
    if (bytes < best.bytes) best = {Tier::Decimal, scale, significand, bytes};
  }
  return best;
}

inline void zeroBytes(uint64_t v, unsigned &leading, unsigned &trailing) {
  if (!v) { leading = 8; trailing = 0; return; }
  leading = static_cast<unsigned>(__builtin_clzll(v)) / 8u;
  trailing = static_cast<unsigned>(__builtin_ctzll(v)) / 8u;
}

/// Marker, a control byte holding leading-zero count and length, then the
/// significant bytes. RAW_BYTES if that wouldn't be an improvement.
inline unsigned xorBytes(uint64_t x) {
  if (!x) return 1;
  unsigned leading, trailing;
  zeroBytes(x, leading, trailing);
  const unsigned significant = 8u - leading - trailing;
  const unsigned n = 2u + significant;
  return n < RAW_BYTES ? n : RAW_BYTES;
}

inline int64_t unzigzag(uint64_t v) {
  return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1);
}

/** The doubles seen so far in the value record being encoded or decoded,
 * which is what DoubleRepeat and DoubleBackref refer to. It only ever holds
 * state from the current record, which a reader always decodes from its
 * start, so a record found at an arbitrary offset is still decodable. It's a
 * fixed ring rather than a vector so that neither side allocates per record.
 */
class DoubleHistory {
public:
  static constexpr size_t WINDOW = 256;
  static_assert((WINDOW & (WINDOW - 1)) == 0, "must be a power of two");

  void clear() { n_ = 0; }
  void push(uint64_t bits) { v_[n_++ & (WINDOW - 1)] = bits; }
  /// How many doubles can be referred back to.
  size_t available() const { return std::min(n_, WINDOW); }
  /// 0 is the most recent. Only valid for back < available().
  uint64_t back(size_t back) const { return v_[(n_ - 1 - back) & (WINDOW - 1)]; }
  /// Doubles pushed since the last clear(), including any that have aged out.
  size_t count() const { return n_; }

private:
  std::array<uint64_t, WINDOW> v_;
  size_t n_ = 0;
};

/** Encoder-side index from a double to where it was last seen in the record,
 * so finding a back-reference is one probe rather than a scan. It's lossy:
 * a hash collision just means a missed match, never a wrong one, since the
 * candidate is always checked against the history. Positions are stamped
 * with a per-record generation, so starting a record is O(1). */
class DoubleIndex {
public:
  static constexpr size_t SLOTS = 1024;

  void clear() {
    if (++generation_ == 0) {  // wrapped; stale stamps could now match
      slots_.fill({});
      generation_ = 1;
    }
  }

  /// Back-reference distance to the most recent d, if the index knows it.
  size_t find(uint64_t bits, const DoubleHistory &history) const {
    const auto &s = slots_[slot(bits)];
    if (s.generation != generation_) return 0;
    const size_t back = history.count() - 1 - s.pos;
    if (back >= history.available() || history.back(back) != bits) return 0;
    return back;
  }

  /// Call before pushing bits onto the history.
  void note(uint64_t bits, const DoubleHistory &history) {
    slots_[slot(bits)] = {generation_, static_cast<uint32_t>(history.count())};
  }

private:
  struct Slot { uint32_t generation = 0; uint32_t pos = 0; };
  static size_t slot(uint64_t bits) {
    return static_cast<size_t>((bits * 0x9E3779B97F4A7C15ull) >> 54);
  }
  static_assert(SLOTS == 1u << 10);
  std::array<Slot, SLOTS> slots_{};
  uint32_t generation_ = 1;
};

/// Everything the encoder tracks about the current record's doubles.
struct DoubleEncoderState {
  DoubleHistory history;
  DoubleIndex index;

  void clear() { history.clear(); index.clear(); }
  void push(uint64_t bits) { index.note(bits, history); history.push(bits); }
};

/// What the encoder actually writes, for format version 2.
struct WireEncoding {
  enum Kind { Repeat, Backref, Zero, Decimal, Raw } kind;
  unsigned scale = 0;       //< Decimal
  int64_t significand = 0;  //< Decimal
  size_t distance = 0;      //< Backref
};

/** Picks the smallest version 2 encoding of d, given the record's history.
 * Every choice is exact: decimals are verified bit-for-bit by findDecimal,
 * and back-references compare bit patterns, so -0.0 and NaN payloads survive
 * (they just go raw unless repeated). */
inline WireEncoding chooseWire(double d, const DoubleHistory &history,
                               const DoubleIndex &index) {
  const uint64_t bits = bitsOf(d);
  const size_t avail = history.available();
  if (avail && history.back(0) == bits) return {WireEncoding::Repeat};
  if (bits == 0) return {WireEncoding::Zero};

  WireEncoding best{WireEncoding::Raw};
  unsigned bestBytes = RAW_BYTES;
  unsigned scale;
  int64_t significand;
  if (std::isfinite(d) && bits != 0x8000000000000000ull
      && findDecimal(d, scale, significand, SCALE_IN_MARKER_LIMIT)) {
    const unsigned bytes = 1 + varintLen(zigzag(significand));
    if (bytes < bestBytes) {
      best = {WireEncoding::Decimal, scale, significand};
      bestBytes = bytes;
    }
  }
  // a backref costs at least 2 bytes, and the nearest match is the cheapest
  if (bestBytes > 2) {
    const size_t back = index.find(bits, history);
    if (back && 1 + varintLen(back) < bestBytes)
      best = {WireEncoding::Backref, 0, 0, back};
  }
  return best;
}

/// Size on the wire, marker included.
inline unsigned wireBytes(const WireEncoding &enc) {
  switch (enc.kind) {
    case WireEncoding::Repeat:
    case WireEncoding::Zero:    return 1;
    case WireEncoding::Backref: return 1 + varintLen(enc.distance);
    case WireEncoding::Decimal: return 1 + varintLen(zigzag(enc.significand));
    case WireEncoding::Raw:     return RAW_BYTES;
    default: break;  //< unreachable, every kind is handled above
  }
  return RAW_BYTES;
}

}

}
