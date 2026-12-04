#pragma once

#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace au {

/** How binary values are rendered when decoding to json, which has no binary
 * type. Every format yields plain ASCII, which is then written as an ordinary
 * json string, so the result can't be told apart from a string value that
 * happens to look the same. The same is already true of timestamps. */
enum class BinaryFormat {
  Base64,   //< RFC 4648, standard alphabet, padded
  Hex,      //< two lowercase hex digits per byte
  Escaped   //< printable ASCII as is, backslash as \\\\, anything else as \\xNN
};

inline std::optional<BinaryFormat> parseBinaryFormat(std::string_view s) {
  if (s == "base64") return BinaryFormat::Base64;
  if (s == "hex") return BinaryFormat::Hex;
  if (s == "escaped") return BinaryFormat::Escaped;
  return std::nullopt;
}

/// For command-line arguments: complains about anything unrecognized.
inline std::optional<BinaryFormat> parseBinaryFormatArg(std::string_view s) {
  auto format = parseBinaryFormat(s);
  if (!format)
    std::cerr << "unknown binary format '" << s
              << "': expected base64, hex or escaped" << std::endl;
  return format;
}

namespace binaryformat {

inline void appendBase64(std::string &out, std::string_view bytes) {
  static constexpr char ALPHABET[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  auto at = [&](size_t i) {
    return static_cast<unsigned>(static_cast<unsigned char>(bytes[i]));
  };
  size_t i = 0;
  for (; i + 3 <= bytes.size(); i += 3) {
    const unsigned v = at(i) << 16 | at(i + 1) << 8 | at(i + 2);
    out += ALPHABET[v >> 18 & 63];
    out += ALPHABET[v >> 12 & 63];
    out += ALPHABET[v >> 6 & 63];
    out += ALPHABET[v & 63];
  }
  const size_t rest = bytes.size() - i;
  if (rest == 1) {
    const unsigned v = at(i) << 16;
    out += ALPHABET[v >> 18 & 63];
    out += ALPHABET[v >> 12 & 63];
    out += "==";
  } else if (rest == 2) {
    const unsigned v = at(i) << 16 | at(i + 1) << 8;
    out += ALPHABET[v >> 18 & 63];
    out += ALPHABET[v >> 12 & 63];
    out += ALPHABET[v >> 6 & 63];
    out += '=';
  }
}

inline void appendHexByte(std::string &out, unsigned char c) {
  static constexpr char DIGITS[] = "0123456789abcdef";
  out += DIGITS[c >> 4];
  out += DIGITS[c & 15];
}

inline void appendHex(std::string &out, std::string_view bytes) {
  for (char c : bytes) appendHexByte(out, static_cast<unsigned char>(c));
}

/** Reversible: a backslash always starts either \\\\ or \\xNN, so the
 * bytes `\\xa3` (four of them) and the single byte 0xa3 come out
 * differently. */
inline void appendEscaped(std::string &out, std::string_view bytes) {
  for (char ch : bytes) {
    const auto c = static_cast<unsigned char>(ch);
    if (c == '\\') {
      out += "\\\\";
    } else if (c >= 0x20 && c <= 0x7e) {
      out += static_cast<char>(c);
    } else {
      out += "\\x";
      appendHexByte(out, c);
    }
  }
}

}

/// Replaces the contents of out with bytes rendered in the given format.
inline void formatBinary(std::string &out, std::string_view bytes,
                         BinaryFormat format) {
  out.clear();
  switch (format) {
    case BinaryFormat::Base64:
      out.reserve((bytes.size() + 2) / 3 * 4);
      binaryformat::appendBase64(out, bytes);
      break;
    case BinaryFormat::Hex:
      out.reserve(bytes.size() * 2);
      binaryformat::appendHex(out, bytes);
      break;
    case BinaryFormat::Escaped:
      out.reserve(bytes.size());
      binaryformat::appendEscaped(out, bytes);
      break;
    default: break;  //< unreachable, every format is handled above
  }
}

inline std::string formatBinary(std::string_view bytes, BinaryFormat format) {
  std::string out;
  formatBinary(out, bytes, format);
  return out;
}

}
