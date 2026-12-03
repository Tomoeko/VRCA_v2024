// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace vrca {
using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;
class Error : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

class Reader {
  public:
    explicit Reader(ByteView bytes, bool big_endian = false, std::size_t origin = 0);
    [[nodiscard]] std::size_t position() const;
    [[nodiscard]] std::size_t remaining() const;
    void seek(std::size_t position);
    void align(std::size_t alignment);
    [[nodiscard]] ByteView take(std::size_t count);
    [[nodiscard]] std::uint64_t uint_value(std::size_t width);
    [[nodiscard]] std::int64_t int_value(std::size_t width);
    [[nodiscard]] std::size_t count(std::size_t maximum = 1'048'576);
    [[nodiscard]] std::string cstring(std::size_t maximum = 1'048'576);
    [[nodiscard]] std::string string(std::size_t maximum = 64 * 1024 * 1024);

  private:
    ByteView _bytes;
    bool _big_endian;
    std::size_t _origin;
    std::size_t _position = 0;
};
[[nodiscard]] Bytes read_file(const std::filesystem::path& path);
[[nodiscard]] std::string sha256(ByteView bytes);
[[nodiscard]] std::string json_string(std::string_view text);
[[nodiscard]] std::string hex(ByteView bytes);
[[nodiscard]] bool supported_engine(std::string_view version);
} // namespace vrca
