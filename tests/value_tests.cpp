// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/value.hpp"
#include <algorithm>
#include <functional>
#include <iostream>

namespace {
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
    check(rejected, "invalid managed value input was accepted");
}
void integer(vrca::Bytes& bytes, std::uint64_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
    }
}
void text(vrca::Bytes& bytes, std::string_view value) {
    integer(bytes, value.size(), 4);
    bytes.insert(bytes.end(), value.begin(), value.end());
    while (bytes.size() % 4 != 0) {
        bytes.push_back(0);
    }
}
void node(vrca::Schema& schema, std::string type, std::string name, unsigned level,
          std::int32_t size, unsigned flags = 0, unsigned meta_flags = 0) {
    schema.nodes.push_back({std::move(type), std::move(name), size, meta_flags, 1,
                            static_cast<std::uint8_t>(level), static_cast<std::uint8_t>(flags), 0});
}
void string_node(vrca::Schema& schema, std::string name, unsigned level) {
    node(schema, "string", std::move(name), level, -1);
    node(schema, "Array", "Array", level + 1, -1, 1, 0x4000);
    node(schema, "int", "size", level + 2, 4);
    node(schema, "char", "data", level + 2, 1);
}
void registry(vrca::Schema& schema) {
    node(schema, "ManagedReferencesRegistry", "references", 1, -1, 4);
    node(schema, "int", "version", 2, 4);
    node(schema, "vector", "RefIds", 2, -1);
    node(schema, "Array", "Array", 3, -1, 1, 0x4000);
    node(schema, "int", "size", 4, 4);
    node(schema, "ReferencedObject", "data", 4, -1);
    node(schema, "SInt64", "rid", 5, 8);
    node(schema, "ReferencedManagedType", "type", 5, -1);
    for (const auto name : {"class", "ns", "asm"}) {
        string_node(schema, name, 6);
    }
    node(schema, "ReferencedObjectData", "data", 5, 0);
}
void finish(vrca::Schema& schema) {
    for (std::size_t i = 0; i < schema.nodes.size(); ++i) {
        auto end = i + 1;
        while (end < schema.nodes.size() && schema.nodes[end].level > schema.nodes[i].level) {
            ++end;
        }
        schema.nodes[i].end = end;
    }
}
struct Fixture {
    static constexpr std::uint64_t kRid = 0x6ed17a25;
    static constexpr std::uint32_t kWeight = 0x3e923a71;
    static constexpr std::int64_t kTransform = 0x25a9716b;
    vrca::Bytes bytes;
    vrca::SerializedFile file;
    explicit Fixture(unsigned version = 2, std::uint64_t null_rid = std::uint64_t(-2)) {
        vrca::Schema host;
        node(host, "ProbeHost", "Base", 0, -1);
        node(host, "Object", "sources", 1, -1, 8);
        node(host, "Array", "Array", 2, -1, 1);
        node(host, "int", "size", 3, 4);
        node(host, "managedRefArrayItem", "data", 3, 8, 2);
        node(host, "SInt64", "rid", 4, 8);
        registry(host);
        finish(host);
        file.schemas.push_back(std::move(host));

        vrca::Schema payload;
        payload.reference_class = "ProbePayload";
        payload.reference_namespace = "Fixture.Values";
        payload.reference_assembly = "FixtureAssembly";
        node(payload, "ProbePayload", "Base", 0, -1);
        node(payload, "float", "weight", 1, 4);
        node(payload, "PPtr<Transform>", "target", 1, 12);
        node(payload, "int", "m_FileID", 2, 4);
        node(payload, "SInt64", "m_PathID", 2, 8);
        node(payload, "managedReference", "next", 1, 8, 2);
        node(payload, "SInt64", "rid", 2, 8);
        registry(payload);
        finish(payload);
        file.reference_schemas.push_back(payload);
        payload.reference_namespace = "Fixture.Other";
        file.reference_schemas.push_back(std::move(payload));

        integer(bytes, 2, 4);
        integer(bytes, kRid, 8);
        integer(bytes, std::uint64_t(-2), 8);
        integer(bytes, version, 4);
        integer(bytes, 2, 4);
        integer(bytes, kRid, 8);
        text(bytes, "ProbePayload");
        text(bytes, "Fixture.Values");
        text(bytes, "FixtureAssembly");
        integer(bytes, kWeight, 4);
        integer(bytes, 0, 4);
        integer(bytes, kTransform, 8);
        integer(bytes, kRid, 8);
        integer(bytes, null_rid, 8);
        text(bytes, "");
        text(bytes, "");
        text(bytes, "");
        file.bytes = bytes;
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    vrca::Value decode() const {
        return vrca::decode_object(file, {0x3d917, 0, file.bytes.size(), 0});
    }
};
void check_registry_values() {
    Fixture fixture;
    const auto value = fixture.decode();
    const auto* sources = value.find("sources")->array();
    check(sources->children.size() == 2 &&
              sources->children[0].find("rid")->bits == Fixture::kRid &&
              sources->children[1].find("rid")->integer() == -2,
          "managed array preserves shared and null RID slots");
    const auto* references = value.find("references");
    check(references->find("version")->integer() == 2, "registry version preserved");
    const auto* rows = references->find("RefIds")->array();
    check(rows->children.size() == 2, "registry row count preserved");
    const auto* payload = rows->children[0].find("data");
    check(payload->children.size() == 3, "selected payload omits its own registry schema");
    check(payload->find("weight")->bits == Fixture::kWeight, "payload float bits preserved");
    const auto target = vrca::as_pptr(*payload->find("target"));
    check(target && target->file_id == 0 && target->path_id == Fixture::kTransform,
          "selected payload object pointer preserved");
    check(payload->find("next")->find("rid")->bits == Fixture::kRid,
          "self-reference retained without recursive inlining");
    check(rows->children[1].find("rid")->integer() == -2 &&
              rows->children[1].find("data")->children.empty(),
          "explicit null row has no serialized payload");
    for (std::size_t size = 0; size < fixture.bytes.size(); ++size) {
        reject([&] { (void)vrca::decode_object(fixture.file, {0x3d917, 0, size, 0}); });
    }
    reject([&] {
        (void)vrca::decode_object(fixture.file, {0x3d917, 0, fixture.bytes.size(), 0}, {8, 128});
    });
    fixture.bytes.push_back(0);
    fixture.file.bytes = fixture.bytes;
    reject([&] { (void)fixture.decode(); });
}
void check_rejections() {
    Fixture old_version(1);
    reject([&] { (void)old_version.decode(); });
    Fixture wrong_null(2, std::uint64_t(-1));
    reject([&] { (void)wrong_null.decode(); });
    Fixture duplicate;
    duplicate.file.reference_schemas.push_back(duplicate.file.reference_schemas.front());
    reject([&] { (void)duplicate.decode(); });
    Fixture missing;
    missing.file.reference_schemas.erase(missing.file.reference_schemas.begin());
    reject([&] { (void)missing.decode(); });
    Fixture wrong_assembly;
    wrong_assembly.file.reference_schemas.front().reference_assembly = "OtherAssembly";
    reject([&] { (void)wrong_assembly.decode(); });
    Fixture empty_identity;
    auto empty_type = empty_identity.file.reference_schemas.front();
    empty_type.reference_class.clear();
    empty_type.reference_namespace.clear();
    empty_type.reference_assembly.clear();
    empty_identity.file.reference_schemas.push_back(std::move(empty_type));
    reject([&] { (void)empty_identity.decode(); });
    Fixture bad_boundary;
    bad_boundary.file.reference_schemas.front().nodes[1].end = 1;
    reject([&] { (void)bad_boundary.decode(); });
    Fixture bad_registry;
    const auto found = std::find_if(bad_registry.file.reference_schemas.front().nodes.begin(),
                                    bad_registry.file.reference_schemas.front().nodes.end(),
                                    [](const vrca::Node& field) { return field.type_flags == 4; });
    found->type_flags = 6;
    reject([&] { (void)bad_registry.decode(); });
}
} // namespace
int main() {
    try {
        check_registry_values();
        check_rejections();
        std::cout << "Managed value decoding tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
