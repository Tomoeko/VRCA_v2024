// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/name_references.hpp"
#include "vrca/shader_catalog.hpp"
extern "C" {
#include "common/utf8.h"
}

namespace vrca {
namespace {
bool identifier_start(unsigned char c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool identifier_byte(unsigned char c) {
    return identifier_start(c) || (c >= '0' && c <= '9');
}
std::string controller_name(std::string_view text) {
    if (text.size() > 4096) {
        throw Error("controller reference name exceeds limit");
    }
    std::string name;
    if (!text.empty() && (text.front() == '"' || text.front() == '\'')) {
        const auto quote = text.front();
        bool closed = false;
        for (std::size_t i = 1; i < text.size(); ++i) {
            auto c = text[i];
            if (c == quote) {
                if (quote == '\'' && i + 1 < text.size() && text[i + 1] == quote) {
                    ++i;
                } else {
                    if (i + 1 != text.size()) {
                        throw Error("trailing controller reference scalar data");
                    }
                    closed = true;
                    break;
                }
            } else if (quote == '"' && c == '\\') {
                if (++i == text.size() || (text[i] != '\\' && text[i] != '"')) {
                    throw Error("unsupported controller reference scalar escape");
                }
                c = text[i];
            }
            name += c;
        }
        if (!closed) {
            throw Error("unterminated controller reference scalar");
        }
    } else {
        if (!text.empty() && std::string_view("|>[{&*!#").find(text.front()) != text.npos) {
            throw Error("unsupported controller reference scalar form");
        }
        name = text;
    }
    for (const unsigned char c : name) {
        if (c < 32 || c == 127) {
            throw Error("control character in controller reference name");
        }
    }
    return name;
}
void add_name(std::map<std::string, std::set<std::size_t>>& names, std::string name,
              std::size_t file, std::size_t& occurrences) {
    if (!names.contains(name) && names.size() == 65536) {
        throw Error("reference name domain exceeds limit");
    }
    auto& sources = names[std::move(name)];
    if (!sources.contains(file)) {
        if (occurrences == 1'000'000) {
            throw Error("reference name provenance exceeds limit");
        }
        sources.insert(file);
        ++occurrences;
    }
}
} // namespace

void collect_name_references(NameReferences& names, const ShaderInput& input) {
    for (const auto& file : input.files) {
        const bool controller = file.path.ends_with(".controller");
        const bool shader = file.path.ends_with(".shader") || file.path.ends_with(".hlsl") ||
                            file.path.ends_with(".cginc") || file.path.ends_with(".shaderinc");
        if (!controller && !shader) {
            continue;
        }
        if (file.bytes.size() > 16 * 1024 * 1024 || names.files.size() == 65536) {
            throw Error("name reference source domain exceeds limit");
        }
        const auto index = names.files.size();
        names.files.push_back({input.source_hash, file.path, sha256(file.bytes)});
        const std::string_view text(reinterpret_cast<const char*>(file.bytes.data()),
                                    file.bytes.size());
        if (text.find('\0') != text.npos ||
            (!file.bytes.empty() &&
             common_utf8_validate(file.bytes.data(), file.bytes.size()).status != COMMON_UTF8_OK)) {
            throw Error("invalid UTF-8 text in name reference source");
        }
        if (controller) {
            bool machine = false;
            std::size_t start = 0;
            while (start < text.size()) {
                const auto end = text.find('\n', start);
                auto line =
                    text.substr(start, end == text.npos ? text.size() - start : end - start);
                if (line.ends_with('\r')) {
                    line.remove_suffix(1);
                }
                if (line.starts_with("--- !u!")) {
                    machine = line.starts_with("--- !u!1107 &");
                } else if (machine && line.starts_with("  m_Name:")) {
                    auto value = line.substr(9);
                    if (value.starts_with(' ')) {
                        value.remove_prefix(1);
                    }
                    add_name(names.controller_names, controller_name(value), index,
                             names.occurrences);
                }
                start = end == text.npos ? text.size() : end + 1;
            }
        } else {
            if (file.path.ends_with(".shader")) {
                if (const auto declaration = inspect_shader_source(text)) {
                    for (const auto& property : declaration->properties) {
                        if (property.type == "2D" || property.type == "3D" ||
                            property.type == "Cube" || property.type == "2DArray" ||
                            property.type == "CubeArray" || property.type == "Any") {
                            add_name(names.texture_transforms, property.name + "_ST", index,
                                     names.occurrences);
                        }
                    }
                }
            }
            for (std::size_t i = 0; i < text.size();) {
                if (!identifier_start(static_cast<unsigned char>(text[i]))) {
                    ++i;
                    continue;
                }
                const auto start = i++;
                while (i < text.size() && identifier_byte(static_cast<unsigned char>(text[i]))) {
                    ++i;
                }
                if (i - start > 4096) {
                    throw Error("shader reference identifier exceeds limit");
                }
                add_name(names.shader_identifiers, std::string(text.substr(start, i - start)),
                         index, names.occurrences);
            }
        }
    }
}
NameReferences read_name_references(const std::vector<std::filesystem::path>& inputs) {
    if (inputs.size() > 64) {
        throw Error("name reference input count exceeds limit");
    }
    NameReferences result;
    for (const auto& input : inputs) {
        const auto before = result.files.size();
        collect_name_references(result, read_shader_input(input, true));
        if (result.files.size() == before) {
            throw Error("reference input has no controller or shader source files");
        }
    }
    return result;
}
} // namespace vrca
