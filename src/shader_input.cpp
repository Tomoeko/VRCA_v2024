// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_input.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <zlib.h>

namespace vrca {
namespace {
constexpr std::size_t kMaxFile = 128 * 1024 * 1024;
constexpr std::size_t kMaxExpanded = 1024 * 1024 * 1024;
constexpr std::size_t kMaxEntries = 100000;

std::string ascii_lower(std::string text) {
    for (auto& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = char(c - 'A' + 'a');
        }
    }
    return text;
}
std::string string_bytes(ByteView bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
Bytes expand(ByteView input, int window_bits, std::size_t limit) {
    if (input.size() > std::numeric_limits<uInt>::max()) {
        throw Error("compressed shader input exceeds zlib's input limit");
    }
    z_stream stream{};
    if (inflateInit2(&stream, window_bits) != Z_OK) {
        throw Error("cannot initialize shader archive decompression");
    }
    struct End {
        z_stream& stream;
        ~End() {
            inflateEnd(&stream);
        }
    } end{stream};
    stream.next_in = const_cast<Bytef*>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    Bytes output;
    std::array<std::uint8_t, 65536> block{};
    int status = Z_OK;
    while (status != Z_STREAM_END) {
        stream.next_out = block.data();
        stream.avail_out = static_cast<uInt>(block.size());
        const auto before = stream.total_in;
        status = inflate(&stream, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END) {
            throw Error("corrupt or truncated compressed shader archive");
        }
        const auto count = block.size() - stream.avail_out;
        if (count > limit - output.size()) {
            throw Error("shader archive expansion exceeds the byte limit");
        }
        output.insert(output.end(), block.begin(), block.begin() + std::ptrdiff_t(count));
        if (status != Z_STREAM_END && count == 0 && stream.total_in == before) {
            throw Error("shader archive decompression made no progress");
        }
    }
    if (stream.avail_in != 0) {
        throw Error("trailing compressed data or concatenated gzip members are unsupported");
    }
    return output;
}
std::uint32_t checksum(ByteView bytes) {
    if (bytes.size() > std::numeric_limits<uInt>::max()) {
        throw Error("shader archive checksum input exceeds the limit");
    }
    return static_cast<std::uint32_t>(crc32(0, bytes.data(), static_cast<uInt>(bytes.size())));
}
void add_file(std::vector<ShaderInputFile>& files, std::set<std::string>& names, std::string path,
              ByteView bytes, std::size_t& total, bool complete_snapshot = false) {
    path = shader_input_path(path);
    if (!names.insert(ascii_lower(path)).second) {
        throw Error("duplicate or case-colliding shader input path: " + path);
    }
    if (files.size() == kMaxEntries || bytes.size() > kMaxFile ||
        bytes.size() > kMaxExpanded - total) {
        throw Error("shader input exceeds file, entry or total byte limits");
    }
    total += bytes.size();
    if (complete_snapshot || shader_support_file(path)) {
        files.push_back({std::move(path), Bytes(bytes.begin(), bytes.end())});
    }
}
std::vector<ShaderInputFile> read_zip(ByteView bytes, bool complete_snapshot) {
    if (bytes.size() < 22) {
        throw Error("truncated ZIP shader input");
    }
    const auto first = bytes.size() > 65557 ? bytes.size() - 65557 : 0;
    std::optional<std::size_t> end;
    for (std::size_t offset = bytes.size() - 22;; --offset) {
        Reader reader(bytes.subspan(offset));
        if (reader.uint_value(4) == 0x06054b50) {
            reader.seek(20);
            if (reader.uint_value(2) == bytes.size() - offset - 22) {
                end = offset;
                break;
            }
        }
        if (offset == first) {
            break;
        }
    }
    if (!end) {
        throw Error("ZIP end directory was not found");
    }
    Reader directory(bytes.subspan(*end));
    directory.seek(4);
    if (directory.uint_value(2) != 0 || directory.uint_value(2) != 0) {
        throw Error("multi-disk ZIP shader inputs are unsupported");
    }
    const auto disk_count = directory.uint_value(2);
    const auto count = directory.uint_value(2);
    const auto size = directory.uint_value(4);
    const auto offset = directory.uint_value(4);
    if (count == 65535 || size == 0xffffffff || offset == 0xffffffff || disk_count != count ||
        offset > *end || size != *end - offset) {
        throw Error("invalid ZIP directory or unsupported ZIP64 shader input");
    }
    Reader entries(bytes.subspan(std::size_t(offset), std::size_t(size)));
    std::vector<ShaderInputFile> files;
    std::set<std::string> names;
    std::size_t total = 0;
    for (std::uint64_t index = 0; index < count; ++index) {
        if (entries.uint_value(4) != 0x02014b50) {
            throw Error("invalid ZIP central directory signature");
        }
        const auto made_by = entries.uint_value(2);
        (void)entries.uint_value(2);
        const auto flags = entries.uint_value(2);
        const auto method = entries.uint_value(2);
        (void)entries.take(4);
        const auto crc = entries.uint_value(4);
        const auto compressed = entries.uint_value(4);
        const auto expanded = entries.uint_value(4);
        const auto name_size = entries.uint_value(2);
        const auto extra_size = entries.uint_value(2);
        const auto comment_size = entries.uint_value(2);
        const auto disk = entries.uint_value(2);
        (void)entries.uint_value(2);
        const auto attributes = entries.uint_value(4);
        const auto local_offset = entries.uint_value(4);
        const auto raw_name = string_bytes(entries.take(std::size_t(name_size)));
        (void)entries.take(std::size_t(extra_size + comment_size));
        if (disk != 0 || (flags & ~std::uint64_t(0x080e)) != 0 || (flags & 1) != 0 ||
            ((made_by >> 8) == 3 && ((attributes >> 16) & 0170000) == 0120000) ||
            compressed == 0xffffffff || expanded == 0xffffffff || local_offset >= offset) {
            throw Error("encrypted, linked or unsupported ZIP shader entry");
        }
        const bool folder =
            !raw_name.empty() && (raw_name.back() == '/' || raw_name.back() == '\\');
        const auto path = shader_input_path(
            folder ? std::string_view(raw_name).substr(0, raw_name.size() - 1) : raw_name);
        Reader local(bytes.subspan(std::size_t(local_offset), std::size_t(offset - local_offset)));
        if (local.uint_value(4) != 0x04034b50) {
            throw Error("invalid ZIP local header signature");
        }
        (void)local.uint_value(2);
        if (local.uint_value(2) != flags || local.uint_value(2) != method) {
            throw Error("ZIP local flags or method differ from the central directory");
        }
        (void)local.take(4);
        const auto local_crc = local.uint_value(4);
        const auto local_compressed = local.uint_value(4);
        const auto local_expanded = local.uint_value(4);
        const auto local_name_size = local.uint_value(2);
        const auto local_extra_size = local.uint_value(2);
        if (string_bytes(local.take(std::size_t(local_name_size))) != raw_name ||
            ((flags & 8) == 0 &&
             (local_crc != crc || local_compressed != compressed || local_expanded != expanded))) {
            throw Error("ZIP local entry identity differs from the central directory");
        }
        (void)local.take(std::size_t(local_extra_size));
        const auto payload = local.take(std::size_t(compressed));
        if (expanded > kMaxFile || expanded > kMaxExpanded - total) {
            throw Error("ZIP shader entry exceeds expansion limits");
        }
        Bytes content;
        if (method == 0) {
            content.assign(payload.begin(), payload.end());
        } else if (method == 8) {
            content = expand(payload, -MAX_WBITS, std::size_t(expanded));
        } else {
            throw Error("unsupported ZIP shader compression method");
        }
        if (content.size() != expanded || checksum(content) != crc) {
            throw Error("ZIP shader entry length or CRC differs");
        }
        if (folder) {
            if (!content.empty()) {
                throw Error("ZIP directory has a nonempty payload");
            }
        } else {
            add_file(files, names, path, content, total, complete_snapshot);
        }
    }
    if (entries.remaining() != 0) {
        throw Error("unexpected ZIP directory tail");
    }
    return files;
}
std::string tar_text(ByteView bytes) {
    const auto zero = std::find(bytes.begin(), bytes.end(), std::uint8_t(0));
    return string_bytes(bytes.first(std::size_t(zero - bytes.begin())));
}
std::uint64_t tar_octal(ByteView bytes) {
    auto text = tar_text(bytes);
    const auto first = text.find_first_not_of(' ');
    const auto last = text.find_last_not_of(' ');
    if (first == text.npos) {
        return 0;
    }
    const auto value = std::string_view(text).substr(first, last - first + 1);
    std::uint64_t result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result, 8);
    if (error != std::errc() || end != value.data() + value.size()) {
        throw Error("invalid tar octal field");
    }
    return result;
}
std::vector<ShaderInputFile> read_tar(ByteView bytes, bool unity_package, bool complete_snapshot) {
    struct Entry {
        std::string path;
        ByteView bytes;
    };
    std::vector<Entry> entries;
    std::set<std::string> archive_names;
    std::size_t offset = 0;
    std::string long_name;
    bool ended = false;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < 512) {
            throw Error("truncated tar shader header");
        }
        const auto header = bytes.subspan(offset, 512);
        if (std::all_of(header.begin(), header.end(), [](auto value) { return value == 0; })) {
            if (bytes.size() - offset < 1024 ||
                !std::all_of(
                    bytes.begin() + std::ptrdiff_t(offset), bytes.end(),
                    [](auto value) { return value == 0; })) {
                throw Error("invalid tar terminator or trailing entries");
            }
            ended = true;
            break;
        }
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < header.size(); ++i) {
            sum += i >= 148 && i < 156 ? 32 : header[i];
        }
        if (sum != tar_octal(header.subspan(148, 8))) {
            throw Error("tar shader header checksum differs");
        }
        const auto length = tar_octal(header.subspan(124, 12));
        if (length > kMaxFile || length > bytes.size() - offset - 512) {
            throw Error("tar shader entry exceeds remaining data or file limit");
        }
        const auto content = bytes.subspan(offset + 512, std::size_t(length));
        const auto padded = (std::size_t(length) + 511) & ~std::size_t(511);
        if (padded > bytes.size() - offset - 512) {
            throw Error("truncated tar shader entry padding");
        }
        offset += 512 + padded;
        const auto type = header[156];
        std::string name = tar_text(header.first(100));
        const auto prefix = tar_text(header.subspan(345, 155));
        if (!prefix.empty()) {
            name = prefix + '/' + name;
        }
        if (type == 'L') {
            if (!long_name.empty()) {
                throw Error("repeated tar long name");
            }
            long_name = tar_text(content);
            continue;
        }
        if (!long_name.empty()) {
            name = std::move(long_name);
            long_name.clear();
        }
        if (name.starts_with("./")) {
            name.erase(0, 2);
        }
        if (type == '5') {
            if (!name.empty() && name.back() == '/') {
                name.pop_back();
            }
            if (!name.empty() && name != ".") {
                (void)shader_input_path(name);
            }
            if (!content.empty()) {
                throw Error("tar directory has a nonempty payload");
            }
            continue;
        }
        if (type != 0 && type != '0') {
            throw Error("tar shader input contains a link, extension or unsupported entry type");
        }
        name = shader_input_path(name);
        if (entries.size() == kMaxEntries || !archive_names.insert(ascii_lower(name)).second) {
            throw Error("duplicate tar shader path or excessive entry count");
        }
        entries.push_back({std::move(name), content});
    }
    if (!ended || !long_name.empty()) {
        throw Error("tar shader input has no complete terminator");
    }
    std::vector<ShaderInputFile> files;
    std::set<std::string> names;
    std::size_t total = 0;
    if (!unity_package) {
        for (const auto& entry : entries) {
            add_file(files, names, entry.path, entry.bytes, total, complete_snapshot);
        }
        return files;
    }
    std::map<std::string, std::string> paths;
    for (const auto& entry : entries) {
        const auto slash = entry.path.find('/');
        if (slash != 32 ||
            entry.path.substr(0, slash).find_first_not_of("0123456789abcdef") !=
                std::string::npos ||
            entry.path.find('/', slash + 1) != std::string::npos) {
            throw Error("invalid Unity package GUID entry path");
        }
        if (entry.path.substr(slash + 1) == "pathname") {
            auto path = string_bytes(entry.bytes);
            while (!path.empty() &&
                   (path.back() == '\0' || path.back() == '\r' || path.back() == '\n')) {
                path.pop_back();
            }
            paths.emplace(entry.path.substr(0, slash), shader_input_path(path));
        }
    }
    for (const auto& entry : entries) {
        const auto kind = entry.path.substr(33);
        if (kind != "asset" && kind != "asset.meta") {
            continue;
        }
        const auto found = paths.find(entry.path.substr(0, 32));
        if (found == paths.end()) {
            throw Error("Unity package asset has no pathname");
        }
        add_file(files, names, found->second + (kind == "asset.meta" ? ".meta" : ""), entry.bytes,
                 total, complete_snapshot);
    }
    return files;
}
} // namespace

std::string shader_input_path(std::string_view path) {
    if (path.empty() || path.size() > 4096) {
        throw Error("shader input path is empty or excessive");
    }
    std::string result(path);
    std::replace(result.begin(), result.end(), '\\', '/');
    if (result.front() == '/' || result.back() == '/') {
        throw Error("shader input path must name a relative file");
    }
    std::size_t start = 0;
    while (start < result.size()) {
        const auto end = result.find('/', start);
        const auto part = std::string_view(result).substr(
            start, end == result.npos ? result.size() - start : end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' ||
            part.back() == ' ' || std::any_of(part.begin(), part.end(), [](unsigned char c) {
                return c < 32 ||
                       std::string_view(":<>\"|?*").find(char(c)) != std::string_view::npos;
            })) {
            throw Error("unsafe or nonportable shader input path");
        }
        const auto stem = ascii_lower(std::string(part.substr(0, part.find('.'))));
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
            (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
             stem[3] >= '1' && stem[3] <= '9')) {
            throw Error("reserved device name in shader input path");
        }
        if (end == result.npos) {
            break;
        }
        start = end + 1;
    }
    return result;
}
bool shader_support_file(std::string_view path) {
    const auto lower = ascii_lower(std::string(path));
    const auto filename =
        lower.substr(lower.find_last_of('/') == lower.npos ? 0 : lower.find_last_of('/') + 1);
    if (filename.starts_with("license") || filename.starts_with("copying") ||
        filename.starts_with("notice")) {
        return true;
    }
    constexpr std::string_view extensions[] = {
        ".shader", ".cginc",        ".hlsl",     ".hlslinc",     ".cg",  ".compute",
        ".glsl",   ".lilcontainer", ".lilblock", ".lilinternal", ".cs",  ".asmdef",
        ".asmref", ".dll",          ".meta",     ".json",        ".txt", ".md"};
    return std::any_of(std::begin(extensions), std::end(extensions),
                       [&](auto ext) { return lower.ends_with(ext); });
}
ShaderInput decode_shader_archive(ByteView bytes, std::string_view format, bool complete_snapshot) {
    ShaderInput result;
    result.format = format;
    result.source_hash = sha256(bytes);
    if (format == "zip") {
        result.files = read_zip(bytes, complete_snapshot);
    } else if (format == "unitypackage" || format == "tar.gz") {
        const auto expanded = expand(bytes, MAX_WBITS + 16, kMaxExpanded);
        result.files = read_tar(expanded, format == "unitypackage", complete_snapshot);
    } else {
        throw Error("unsupported shader archive format");
    }
    std::sort(result.files.begin(), result.files.end(),
              [](const auto& a, const auto& b) { return a.path < b.path; });
    return result;
}
ShaderInput read_shader_input(const std::filesystem::path& path, bool complete_snapshot) {
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(path))) {
        throw Error("shader input root cannot be a symbolic link");
    }
    ShaderInput result;
    result.origin = std::filesystem::absolute(path).lexically_normal().string();
    if (std::filesystem::is_directory(path)) {
        result.format = "directory";
        std::set<std::string> names;
        std::size_t total = 0;
        std::size_t count = 0;
        for (auto iterator = std::filesystem::recursive_directory_iterator(path);
             iterator != std::filesystem::recursive_directory_iterator(); ++iterator) {
            const auto& entry = *iterator;
            if (++count > kMaxEntries) {
                throw Error("shader input directory exceeds the entry limit");
            }
            if (entry.is_symlink()) {
                throw Error("symbolic link in shader input folder");
            }
            const auto name = entry.path().filename().string();
            if (entry.is_directory() &&
                (name == ".git" || name == "Library" || name == "Temp" || name == "obj")) {
                iterator.disable_recursion_pending();
                continue;
            }
            if (!entry.is_regular_file()) {
                continue;
            }
            const auto relative =
                shader_input_path(entry.path().lexically_relative(path).generic_string());
            if (!complete_snapshot && !shader_support_file(relative)) {
                continue;
            }
            if (entry.file_size() > kMaxFile) {
                throw Error("shader input file exceeds the byte limit");
            }
            const auto bytes = read_file(entry.path());
            add_file(result.files, names, relative, bytes, total, complete_snapshot);
        }
        std::sort(result.files.begin(), result.files.end(),
                  [](const auto& a, const auto& b) { return a.path < b.path; });
        std::string identity;
        for (const auto& file : result.files) {
            identity += std::to_string(file.path.size()) + ':' + file.path + ':' +
                        sha256(file.bytes) + '\n';
        }
        result.source_hash = sha256(
            ByteView(reinterpret_cast<const std::uint8_t*>(identity.data()), identity.size()));
        return result;
    }
    const auto bytes = read_file(path);
    const auto name = ascii_lower(path.filename().string());
    if (name.ends_with(".zip")) {
        result = decode_shader_archive(bytes, "zip", complete_snapshot);
    } else if (name.ends_with(".unitypackage")) {
        result = decode_shader_archive(bytes, "unitypackage", complete_snapshot);
    } else if (name.ends_with(".tar.gz") || name.ends_with(".tgz")) {
        result = decode_shader_archive(bytes, "tar.gz", complete_snapshot);
    } else {
        throw Error("shader input must be a folder, ZIP, Unity package or gzip tar archive");
    }
    result.origin = std::filesystem::absolute(path).lexically_normal().string();
    return result;
}
} // namespace vrca
