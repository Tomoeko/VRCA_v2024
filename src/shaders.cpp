// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shaders.hpp"
#include "unity_common_bridge.h"
#include "vrca/publication.hpp"
#include <fstream>
#include <memory>

namespace vrca {
std::string shaderlab_string(std::string_view text) {
    std::string result = "\"";
    for (unsigned char character : text) {
        if (character < 32 && character != '\r' && character != '\n' && character != '\t') {
            throw Error("ShaderLab string contains an unsupported control byte");
        }
        if (character == '"' || character == '\\') {
            result += '\\';
        }
        result += char(character);
    }
    result += '"';
    return result;
}
std::string restore_shaderlab_descriptions(std::string source, const Asset& asset) {
    const auto* form = asset.value ? asset.value->find("m_ParsedForm") : nullptr;
    const auto* info = form ? form->find("m_PropInfo") : nullptr;
    const auto* properties = info ? info->find("m_Props") : nullptr;
    const auto* values = properties ? properties->array() : nullptr;
    if (!values || values->kind != ValueKind::array) {
        throw Error("shader has no decoded property descriptions");
    }
    std::size_t cursor = 0;
    std::size_t block_end = source.npos;
    for (const auto& property : values->children) {
        const auto* description = property.find("m_Description");
        const auto* name = property.find("m_Name");
        if (!description || !name) {
            throw Error("shader property has no name or description");
        }
        const auto text = description->string();
        if (text.find_first_of("\r\n\t") == text.npos) {
            continue;
        }
        if (cursor == 0) {
            cursor = source.find("\n    Properties\n    {");
            block_end = source.find("\n    SubShader", cursor);
            if (cursor == source.npos || block_end == source.npos) {
                throw Error("cannot locate the emitted ShaderLab Properties block");
            }
        }
        const auto token = std::string(name->string()) + " (\"";
        auto position = source.find(token, cursor);
        while (position != source.npos && position < block_end && position > 0 &&
               source[position - 1] != ' ' && source[position - 1] != '\t' &&
               source[position - 1] != '\n') {
            position = source.find(token, position + token.size());
        }
        if (position == source.npos || position >= block_end) {
            throw Error("cannot locate an emitted ShaderLab property description");
        }
        const auto start = position + token.size() - 1;
        auto end = start + 1;
        while (end < block_end && source[end] != '"') {
            if (source[end] == '\\') {
                ++end;
            }
            ++end;
        }
        if (end >= block_end) {
            throw Error("unterminated emitted ShaderLab property description");
        }
        const auto replacement = shaderlab_string(text);
        const auto length = end - start + 1;
        source.replace(start, length, replacement);
        block_end = block_end - length + replacement.size();
        cursor = start + replacement.size();
    }
    return source;
}
ShaderCandidate recover_shader_source(const AssetFile& file, const Asset& asset) {
    if (asset.class_id != 48 || !asset.value) {
        throw Error("shader source recovery requires a decoded Shader object");
    }
#ifndef VRCA_WITH_DXBC
    (void)file;
    return {{}, "shader source recovery requires DXBCSandbox at configure time"};
#else
    const auto& schema = file.file.schemas.at(asset.object.type_index);
    char diagnostic[256] = {0};
    std::unique_ptr<char, decltype(&vrca_free_text)> source(
        vrca_shader_candidate(file.file.bytes.data(), file.file.bytes.size(), schema.wire_offset,
                              file.file.bytes.data() + asset.object.offset, asset.object.size,
                              file.file.big_endian, file.file.engine_version.c_str(), diagnostic),
        vrca_free_text);
    if (!source) {
        return {{}, diagnostic};
    }
    try {
        return {restore_shaderlab_descriptions(source.get(), asset), diagnostic};
    } catch (const Error& error) {
        return {{}, error.what()};
    }
#endif
}
void export_shader_candidates(const Inventory& inventory, const std::filesystem::path& output) {
#ifndef VRCA_WITH_DXBC
    (void)inventory;
    (void)output;
    throw Error("shader candidates require a DXBCSandbox checkout at configure time");
#else
    StagedDirectory staged(output);
    std::ofstream report(staged.path() / "shaders.json");
    report.exceptions(std::ios::failbit | std::ios::badbit);
    report << "{\"schema\":\"vrca.shader-candidates\",\"version\":1,\"source_sha256\":"
           << json_string(inventory.source_hash) << ",\"byte_exact\":false,\"shaders\":[";
    bool first = true;
    for (std::size_t i = 0; i < inventory.files.size(); ++i) {
        const auto& file = inventory.files[i];
        const auto directory = staged.path() / std::to_string(i);
        std::filesystem::create_directory(directory);
        for (const auto& asset : file.assets) {
            if (asset.class_id != 48) {
                continue;
            }
            const auto candidate = recover_shader_source(file, asset);
            if (!first) {
                report << ',';
            }
            first = false;
            std::string name;
            if (asset.value) {
                const auto* form = asset.value->find("m_ParsedForm");
                const auto* field = form ? form->find("m_Name") : nullptr;
                if (field) {
                    name = field->text;
                }
            }
            report << "{\"member\":" << json_string(file.member_path)
                   << ",\"path_id\":" << asset.object.path_id << ",\"name\":" << json_string(name)
                   << ",\"source_emitted\":" << (!candidate.source.empty() ? "true" : "false")
                   << ",\"diagnostic\":" << json_string(candidate.diagnostic) << '}';
            if (!candidate.source.empty()) {
                std::ofstream shader(directory /
                                     (std::to_string(asset.object.path_id) + ".shader"));
                shader.exceptions(std::ios::failbit | std::ios::badbit);
                shader << candidate.source;
            }
        }
    }
    report << "]}\n";
    report.close();
    staged.publish();
#endif
}
} // namespace vrca
