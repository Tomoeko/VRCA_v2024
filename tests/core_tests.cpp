// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/inventory.hpp"
#include "vrca/project.hpp"
#include <functional>
#include <iostream>
#include <sstream>

namespace {
using vrca::Bytes;
void check(bool condition, std::string_view message) {
    if (!condition) {
        throw vrca::Error(std::string(message));
    }
}
void reject(const std::function<void()>& operation) {
    bool rejected = false;
    try {
        operation();
    } catch (const vrca::Error&) {
        rejected = true;
    }
    check(rejected, "invalid input was accepted");
}
void integer(Bytes& bytes, std::uint64_t value, std::size_t width, bool big = false) {
    for (std::size_t i = 0; i < width; ++i) {
        bytes.push_back(std::uint8_t(value >> (8 * (big ? width - i - 1 : i))));
    }
}
void cstring(Bytes& bytes, std::string_view text) {
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.push_back(0);
}
void align(Bytes& bytes, std::size_t alignment) {
    while (bytes.size() % alignment) {
        bytes.push_back(0);
    }
}
Bytes text_asset_file() {
    Bytes metadata;
    cstring(metadata, "2022.3.6f1");
    integer(metadata, 5, 4);
    integer(metadata, 1, 1);
    integer(metadata, 1, 4);
    integer(metadata, 49, 4);
    integer(metadata, 0, 1);
    integer(metadata, 65535, 2);
    metadata.resize(metadata.size() + 16);
    Bytes strings;
    auto string_offset = [&](std::string_view text) {
        const auto offset = strings.size();
        cstring(strings, text);
        return offset;
    };
    Bytes nodes;
    const auto node = [&](std::string_view type, std::string_view name, unsigned level,
                          unsigned flags, std::int32_t size, unsigned index) {
        integer(nodes, 1, 2);
        integer(nodes, level, 1);
        integer(nodes, flags, 1);
        integer(nodes, string_offset(type), 4);
        integer(nodes, string_offset(name), 4);
        integer(nodes, std::uint32_t(size), 4);
        integer(nodes, index, 4);
        integer(nodes, 0, 4);
        integer(nodes, 0, 8);
    };
    node("TextAsset", "Base", 0, 0, -1, 0);
    for (unsigned field = 0; field < 2; ++field) {
        node("string", field == 0 ? "m_Name" : "m_Script", 1, 0, -1, 1 + 4 * field);
        node("Array", "Array", 2, 1, -1, 2 + 4 * field);
        node("int", "size", 3, 0, 4, 3 + 4 * field);
        node("char", "data", 3, 0, 1, 4 + 4 * field);
    }
    integer(metadata, 9, 4);
    integer(metadata, strings.size(), 4);
    metadata.insert(metadata.end(), nodes.begin(), nodes.end());
    metadata.insert(metadata.end(), strings.begin(), strings.end());
    integer(metadata, 0, 4);
    integer(metadata, 1, 4);
    align(metadata, 4); // The 48-byte header is also four-byte aligned.
    integer(metadata, 1, 8);
    integer(metadata, 0, 8);
    integer(metadata, 16, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    cstring(metadata, "");
    Bytes header(8);
    integer(header, 22, 4, true);
    integer(header, 0, 4, true);
    integer(header, metadata.size(), 8, true);
    const auto data_offset = (48 + metadata.size() + 15) / 16 * 16;
    integer(header, data_offset + 16, 8, true);
    integer(header, data_offset, 8, true);
    integer(header, 0, 8);
    header.insert(header.end(), metadata.begin(), metadata.end());
    header.resize(data_offset);
    integer(header, 3, 4);
    header.insert(header.end(), {'o', 'n', 'e', 0});
    integer(header, 4, 4);
    header.insert(header.end(), {'t', 'e', 'x', 't'});
    return header;
}
Bytes bundle_file(const Bytes& payload, std::string_view name = "CAB-controlled") {
    Bytes directory(16);
    integer(directory, 1, 4, true);
    integer(directory, payload.size(), 4, true);
    integer(directory, payload.size(), 4, true);
    integer(directory, 0, 2, true);
    integer(directory, 1, 4, true);
    integer(directory, 0, 8, true);
    integer(directory, payload.size(), 8, true);
    integer(directory, 4, 4, true);
    cstring(directory, name);
    Bytes header;
    cstring(header, "UnityFS");
    integer(header, 8, 4, true);
    cstring(header, "5.x.x");
    cstring(header, "2022.3.22f1-DWR");
    const auto size_offset = header.size();
    integer(header, 0, 8, true);
    integer(header, directory.size(), 4, true);
    integer(header, directory.size(), 4, true);
    integer(header, 0xc0, 4, true);
    align(header, 16);
    header.insert(header.end(), payload.begin(), payload.end());
    header.insert(header.end(), directory.begin(), directory.end());
    for (std::size_t i = 0; i < 8; ++i) {
        header[size_offset + i] = std::uint8_t(header.size() >> (8 * (7 - i)));
    }
    return header;
}
void test_binary() {
    const Bytes bytes = {0xff, 0xfe, 0, 0};
    vrca::Reader reader(bytes);
    check(reader.int_value(1) == -1 && reader.int_value(1) == -2, "signed decoding");
    reject([&] { (void)reader.take(3); });
    reject([&] { reader.align(3); });
    check(vrca::json_string("a\n\"\\") == "\"a\\u000a\\\"\\\\\"", "JSON escaping");
    check(vrca::sha256({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "empty SHA256");
}
void test_roundtrip_inventory() {
    const auto serialized = text_asset_file();
    const auto bytes = bundle_file(serialized);
    const auto bundle = vrca::read_bundle(bytes);
    const auto inventory = vrca::inspect_bundle(bundle, vrca::sha256(bytes));
    check(inventory.failed_objects == 0 && inventory.files.size() == 1, "complete inventory");
    const auto& asset = inventory.files.front().assets.front();
    check(asset.name == "one" && asset.value->find("m_Script")->string() == "text",
          "TextAsset fields");
    check(inventory.files.front().file.engine_version == "2022.3.6f1", "inner engine identity");
    check(bundle.engine_version == "2022.3.22f1-DWR", "outer engine identity");
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        reject([&] { (void)vrca::read_bundle(vrca::ByteView(bytes).first(size)); });
    }
    for (std::size_t size = 0; size < serialized.size(); ++size) {
        reject([&] { (void)vrca::read_serialized_file(vrca::ByteView(serialized).first(size)); });
    }
    auto changed = bytes;
    changed.back() = 'x';
    reject([&] { (void)vrca::read_bundle(changed); });
}
} // namespace
int main() {
    try {
        test_binary();
        test_roundtrip_inventory();
        std::cout << "Core reader tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
