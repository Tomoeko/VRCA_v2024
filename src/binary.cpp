// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/binary.hpp"
#include "unity_common_bridge.h"
#include <bit>
#include <fstream>
#include <limits>

namespace vrca {
Reader::Reader(ByteView bytes, bool big_endian, std::size_t origin)
    : _bytes(bytes), _big_endian(big_endian), _origin(origin) {}
std::size_t Reader::position() const {
    return _position;
}
std::size_t Reader::remaining() const {
    return _bytes.size() - _position;
}
void Reader::seek(std::size_t position) {
    if (position > _bytes.size()) {
        throw Error("seek exceeds input at byte " + std::to_string(position));
    }
    _position = position;
}
void Reader::align(std::size_t alignment) {
    if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
        _origin > std::numeric_limits<std::size_t>::max() - _position) {
        throw Error("invalid alignment");
    }
    const auto padding = (alignment - ((_origin + _position) % alignment)) % alignment;
    (void)take(padding);
}
ByteView Reader::take(std::size_t count) {
    if (count > remaining()) {
        throw Error("truncated input at byte " + std::to_string(_position));
    }
    auto result = _bytes.subspan(_position, count);
    _position += count;
    return result;
}
std::uint64_t Reader::uint_value(std::size_t width) {
    if (width == 0 || width > 8) {
        throw Error("invalid integer width");
    }
    const auto bytes = take(width);
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) {
        value |= std::uint64_t(bytes[_big_endian ? width - i - 1 : i]) << (8 * i);
    }
    return value;
}
std::int64_t Reader::int_value(std::size_t width) {
    auto bits = uint_value(width);
    if (width < 8 && (bits & (std::uint64_t(1) << (width * 8 - 1))) != 0) {
        bits |= ~std::uint64_t(0) << (width * 8);
    }
    return std::bit_cast<std::int64_t>(bits);
}
std::size_t Reader::count(std::size_t maximum) {
    const auto value = int_value(4);
    if (value < 0 || std::uint64_t(value) > maximum) {
        throw Error("count exceeds supported limit at byte " + std::to_string(_position - 4));
    }
    return static_cast<std::size_t>(value);
}
std::string Reader::cstring(std::size_t maximum) {
    std::string result;
    while (result.size() <= maximum) {
        const auto value = uint_value(1);
        if (value == 0) {
            return result;
        }
        result += static_cast<char>(value);
    }
    throw Error("unterminated or excessive string");
}
std::string Reader::string(std::size_t maximum) {
    auto bytes = take(count(maximum));
    std::string result(bytes.begin(), bytes.end());
    align(4);
    return result;
}
Bytes read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw Error("cannot read " + path.string());
    }
    const auto length = file.tellg();
    if (length < 0 || std::uint64_t(length) > 2ULL * 1024 * 1024 * 1024) {
        throw Error("input exceeds 2 GiB limit: " + path.string());
    }
    Bytes bytes(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()))) {
        throw Error("incomplete file read: " + path.string());
    }
    return bytes;
}
std::string sha256(ByteView bytes) {
    char result[65];
    vrca_sha256(bytes.data(), bytes.size(), result);
    return result;
}
std::string hex(ByteView bytes) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}
std::string json_string(std::string_view text) {
    std::string result = "\"";
    for (const unsigned char value : text) {
        if (value == '"' || value == '\\') {
            result += '\\';
            result += static_cast<char>(value);
        } else if (value < 32) {
            result += "\\u00";
            const std::uint8_t byte = value;
            result += hex(ByteView(&byte, 1));
        } else {
            result += static_cast<char>(value);
        }
    }
    return result + '"';
}
bool supported_engine(std::string_view version) {
    return version == "2019.4.31f1" || version == "2022.3.6f1" || version == "2022.3.22f1" ||
           version == "2022.3.22f1-DWR" || version == "2022.3.22f1-DWRL";
}
} // namespace vrca
