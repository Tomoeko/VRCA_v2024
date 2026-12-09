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
Bytes text_asset_file(std::string_view engine = "2022.3.6f1", unsigned format_version = 22) {
    Bytes metadata;
    cstring(metadata, engine);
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
    align(metadata, 4); // Both header layouts are four-byte aligned.
    integer(metadata, 1, 8);
    integer(metadata, 0, format_version == 22 ? 8 : 4);
    integer(metadata, 16, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    integer(metadata, 0, 4);
    cstring(metadata, "");
    const auto header_size = format_version == 22 ? 48 : 20;
    const auto data_offset = (header_size + metadata.size() + 15) / 16 * 16;
    Bytes header;
    if (format_version == 22) {
        header.resize(8);
        integer(header, format_version, 4, true);
        integer(header, 0, 4, true);
        integer(header, metadata.size(), 8, true);
        integer(header, data_offset + 16, 8, true);
        integer(header, data_offset, 8, true);
        integer(header, 0, 8);
    } else {
        integer(header, metadata.size(), 4, true);
        integer(header, data_offset + 16, 4, true);
        integer(header, format_version, 4, true);
        integer(header, data_offset, 4, true);
        integer(header, 0, 4);
    }
    header.insert(header.end(), metadata.begin(), metadata.end());
    header.resize(data_offset);
    integer(header, 3, 4);
    header.insert(header.end(), {'o', 'n', 'e', 0});
    integer(header, 4, 4);
    header.insert(header.end(), {'t', 'e', 'x', 't'});
    return header;
}
Bytes bundle_file(const Bytes& payload, std::string_view name = "CAB-controlled",
                  std::string_view engine = "2022.3.22f1-DWR") {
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
    cstring(header, engine);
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
void test_engine_profiles() {
    for (const auto engine : {"2022.3.6f1", "2022.3.22f1", "2022.3.22f1-DWR", "2022.3.22f1-DWRL"}) {
        const auto serialized = text_asset_file(engine);
        const auto bundle = vrca::read_bundle(bundle_file(serialized, "CAB-profile", engine));
        const auto inventory = vrca::inspect_bundle(bundle, "controlled-source");
        check(inventory.failed_objects == 0 && inventory.files.size() == 1,
              "supported player profile inventory");
        check(bundle.engine_version == engine &&
                  inventory.files.front().file.engine_version == engine,
              "player stamps retained exactly");
    }
    for (const auto engine : {"2022.3.22f1-DWRLX", "2022.3.22f1-DWRL-extra", "2022.3.23f1",
                              "2021.3.35f1", "2022.3.22f1-dwrl", ""}) {
        const auto serialized = text_asset_file(engine);
        reject([&] { (void)vrca::read_serialized_file(serialized); });
        reject([&] {
            (void)vrca::read_bundle(bundle_file(text_asset_file(), "CAB-profile", engine));
        });
    }
}
void test_decode_limits() {
    const auto bytes = text_asset_file();
    const auto file = vrca::read_serialized_file(bytes);
    const auto& object = file.objects.front();
    const auto decoded = vrca::decode_object(file, object, {3, 1});
    check(decoded.find("m_Name")->string() == "one" && decoded.find("m_Script")->string() == "text",
          "exact object value and depth budgets");
    reject([&] { (void)vrca::decode_object(file, object, {2, 1}); });
    reject([&] { (void)vrca::decode_object(file, object, {0, 1}); });
    reject([&] { (void)vrca::decode_object(file, object, {3, 0}); });
    reject([&] { (void)vrca::decode_object(file, object, {3, 129}); });
    check(vrca::decode_object(file, object).find("m_Name")->string() == "one",
          "default decode remains usable after rejected limits");
}
void test_v21_inventory() {
    const auto serialized = text_asset_file("2019.4.31f1", 21);
    const auto bundle = vrca::read_bundle(bundle_file(serialized));
    const auto inventory = vrca::inspect_bundle(bundle, "controlled-legacy-source");
    const auto& file = inventory.files.front();
    check(inventory.failed_objects == 0 && file.file.format_version == 21 &&
              file.file.engine_version == "2019.4.31f1" &&
              bundle.engine_version == "2022.3.22f1-DWR",
          "legacy serialized version remains distinct from bundle stamp");
    check(file.assets.front().value->find("m_Script")->string() == "text",
          "legacy object offset and payload");
    for (std::size_t size = 0; size < serialized.size(); ++size) {
        reject([&] { (void)vrca::read_serialized_file(vrca::ByteView(serialized).first(size)); });
    }
    reject([&] { (void)vrca::read_serialized_file(text_asset_file("2022.3.22f1", 21)); });
    reject([&] { (void)vrca::read_serialized_file(text_asset_file("2019.4.31f1", 22)); });
    auto changed = serialized;
    changed[16] = 2;
    reject([&] { (void)vrca::read_serialized_file(changed); });
    changed = serialized;
    changed[12] = 0xff;
    reject([&] { (void)vrca::read_serialized_file(changed); });
    changed = serialized;
    changed[0] = 0xff;
    reject([&] { (void)vrca::read_serialized_file(changed); });
}
void test_streamed_resources() {
    vrca::Bundle bundle;
    bundle.payload = {9, 1, 2, 3, 8};
    bundle.members.push_back({"controlled.resource", 0, 5, 0});
    const auto resource =
        vrca::streamed_resource(bundle, "archive:/CAB-controlled/controlled.resource", 1, 3);
    check(resource.size() == 3 && resource[0] == 1 && resource[2] == 3,
          "streamed resource borrows the exact bounded member range");
    check(vrca::streamed_resource(bundle, "controlled.resource", 5, 0).empty(),
          "empty streamed resource range may end at the member boundary");
    for (const auto path :
         {"", "archive:/CAB-controlled", "archive://controlled.resource",
          "archive:/CAB-controlled/../controlled.resource", "../controlled.resource",
          "/controlled.resource", "C:/controlled.resource", "folder\\controlled.resource",
          "folder/controlled.resource"}) {
        reject([&] { (void)vrca::streamed_resource(bundle, path, 0, 1); });
    }
    const std::string embedded_nul("controlled.resource\0extra", 25);
    reject([&] { (void)vrca::streamed_resource(bundle, embedded_nul, 0, 1); });
    reject([&] { (void)vrca::streamed_resource(bundle, "controlled.resource", 6, 0); });
    reject([&] { (void)vrca::streamed_resource(bundle, "controlled.resource", 4, 2); });
    reject([&] { (void)vrca::streamed_resource(bundle, "controlled.resource", 0, UINT64_MAX); });
    bundle.members.push_back(bundle.members[0]);
    reject([&] { (void)vrca::streamed_resource(bundle, "controlled.resource", 0, 1); });
    bundle.members.pop_back();
    bundle.members[0].flags = 4;
    reject([&] { (void)vrca::streamed_resource(bundle, "controlled.resource", 0, 1); });
}
} // namespace
int main() {
    try {
        test_binary();
        test_roundtrip_inventory();
        test_engine_profiles();
        test_decode_limits();
        test_v21_inventory();
        test_streamed_resources();
        std::cout << "Core reader tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
