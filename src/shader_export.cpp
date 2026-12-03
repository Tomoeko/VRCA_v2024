// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_export.hpp"
#include "vrca/project.hpp"
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_compare.hpp"
#include "vrca/shaders.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>

namespace vrca {
namespace {
bool valid_hash(std::string_view text, std::size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == text.npos;
}
const Value& field(const Value& value, std::string_view name) {
    const auto* result = value.find(name);
    if (!result) {
        throw Error("shader field missing: " + std::string(name));
    }
    return *result;
}
const Value& array(const Value& value) {
    const auto* result = value.array();
    if (!result || result->kind != ValueKind::array) {
        throw Error("shader field is not an object array");
    }
    return *result;
}
bool identifier(std::string_view text) {
    const auto initial = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    return !text.empty() && initial(text.front()) &&
           std::all_of(text.begin() + 1, text.end(),
                       [&](char c) { return initial(c) || (c >= '0' && c <= '9'); });
}
// Comments must stay one physical line, including hostile names and descriptions.
std::string comment_text(std::string_view text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (unsigned char c : text) {
        if (c < 32 || c >= 127 || c == '\\') {
            result += "\\x";
            result += digits[c >> 4];
            result += digits[c & 15];
        } else {
            result += char(c);
        }
    }
    return result;
}
std::string property_float(const Value& property, unsigned index) {
    const auto& value = field(property, "m_DefValue[" + std::to_string(index) + "]");
    if (value.kind != ValueKind::floating || value.width != 4 ||
        !std::isfinite(std::bit_cast<float>(std::uint32_t(value.bits)))) {
        throw Error("nonfinite or unsupported property default remains in metadata");
    }
    // ShaderLab's property/range grammar does not accept exponent notation.
    // Shortest fixed notation still round-trips every finite binary32 value.
    char text[256];
    const auto number = std::bit_cast<float>(std::uint32_t(value.bits));
    const auto [end, error] =
        std::to_chars(std::begin(text), std::end(text), number, std::chars_format::fixed);
    if (error != std::errc()) {
        throw Error("cannot express the original property default in ShaderLab");
    }
    return {text, end};
}
bool safe_attribute(std::string_view text) {
    const auto open = text.find('(');
    if (!identifier(text.substr(0, open))) {
        return false;
    }
    if (open == text.npos) {
        return true;
    }
    unsigned depth = 0;
    bool quoted = false;
    for (std::size_t i = open; i < text.size(); ++i) {
        const unsigned char c = text[i];
        if (c < 32 || c == 127) {
            return false;
        }
        if (quoted) {
            if (c == '\\') {
                if (++i == text.size() || static_cast<unsigned char>(text[i]) < 32) {
                    return false;
                }
            } else if (c == '"') {
                quoted = false;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (depth == 0 || (--depth == 0 && i + 1 != text.size())) {
                return false;
            }
        } else if (c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == ';') {
            return false;
        }
    }
    return depth == 0 && !quoted;
}
std::string property_declaration(const Value& property, bool custom_attributes = false) {
    const auto name = field(property, "m_Name").string();
    if (!identifier(name)) {
        throw Error("property name cannot be expressed as a ShaderLab identifier");
    }
    std::ostringstream output;
    const auto flags = field(property, "m_Flags").integer();
    constexpr std::string_view attributes[] = {
        "HideInInspector", "PerRendererData",          "NoScaleOffset", "Normal",   "HDR",
        "Gamma",           "NonModifiableTextureData", "MainTexture",   "MainColor"};
    for (unsigned i = 0; i < std::size(attributes); ++i) {
        if ((std::uint64_t(flags) & (std::uint64_t(1) << i)) != 0) {
            output << '[' << attributes[i] << "] ";
        }
    }
    if (custom_attributes) {
        for (const auto& attribute : array(field(property, "m_Attributes")).children) {
            if (!safe_attribute(attribute.string())) {
                throw Error("shader property attribute cannot be expressed safely");
            }
            output << '[' << attribute.string() << "] ";
        }
    }
    // Custom drawers may require stripped Editor assemblies. Their exact text
    // stays in metadata; standard property flags are expressed above.
    output << name << " (" << shaderlab_string(field(property, "m_Description").string()) << ", ";
    switch (field(property, "m_Type").integer()) {
    case 0:
    case 1:
        output << (field(property, "m_Type").integer() == 0 ? "Color" : "Vector") << ") = (";
        for (unsigned i = 0; i < 4; ++i) {
            if (i) {
                output << ',';
            }
            output << property_float(property, i);
        }
        output << ')';
        break;
    case 2:
        output << "Float) = " << property_float(property, 0);
        break;
    case 3:
        output << "Range(" << property_float(property, 1) << ',' << property_float(property, 2)
               << ")) = " << property_float(property, 0);
        break;
    case 4: {
        const auto& texture = field(property, "m_DefTexture");
        std::string_view type;
        switch (field(texture, "m_TexDim").integer()) {
        case 2:
            type = "2D";
            break;
        case 3:
            type = "3D";
            break;
        case 4:
            type = "Cube";
            break;
        case 5:
            type = "2DArray";
            break;
        case 6:
            type = "CubeArray";
            break;
        default:
            throw Error("texture dimension remains in metadata");
        }
        output << type << ") = " << json_string(field(texture, "m_DefaultName").string()) << " {}";
        break;
    }
    case 5:
        // Unity stores Integer defaults in the same float slots in this layout.
        output << "Integer) = " << property_float(property, 0);
        break;
    default:
        throw Error("unsupported property type remains in metadata");
    }
    return output.str();
}
void write_metadata(std::ostream& output, const Value& value, const std::string& path,
                    std::size_t depth, std::size_t& budget) {
    if (depth > 128 || budget == 0 || !value.node) {
        throw Error("shader metadata exceeds the decoded value budget");
    }
    --budget;
    if (value.kind == ValueKind::structure || value.kind == ValueKind::array) {
        output << "// " << path << " = "
               << (value.kind == ValueKind::structure ? "object" : "array") << '['
               << value.children.size() << "]\n";
        for (std::size_t i = 0; i < value.children.size(); ++i) {
            const auto& child = value.children[i];
            const auto part = value.kind == ValueKind::array
                                  ? std::to_string(i)
                                  : comment_text(json_string(child.node->name));
            write_metadata(output, child, path + '/' + part, depth + 1, budget);
        }
        return;
    }
    std::ostringstream text;
    write_value_json(text, value);
    output << "// " << path << " = " << comment_text(text.str());
    if (value.kind == ValueKind::floating) {
        output << " (float" << value.width * 8 << " bits=" << value.bits << ')';
    }
    output << '\n';
}
std::string dummy_source(const AssetFile& file, const Asset& asset, std::string_view source_hash,
                         std::string_view diagnostic) {
    if (asset.class_id != 48 || !asset.value || asset.object.offset > file.file.bytes.size() ||
        asset.object.size > file.file.bytes.size() - asset.object.offset) {
        throw Error("dummy shader requires a decoded, bounded original Shader payload");
    }
    const auto& form = field(*asset.value, "m_ParsedForm");
    const auto name = field(form, "m_Name").string();
    std::ostringstream output;
    output << "// VRCA recovery dummy: original shader compilation is not verified.\n"
              "// The magenta preview pass does not reproduce the original appearance.\n"
              "// Original properties are editable below. All decoded settings, attributes,\n"
              "// pass states, keywords, bindings and dependencies follow as metadata.\n"
              "// Raw serialized bytes preserve every original bit, including program blobs.\n"
              "// Original custom editors, drawers and fallback are metadata only.\n"
           << "// Reason: " << comment_text(diagnostic) << '\n'
           << "// Source SHA-256: " << comment_text(source_hash) << '\n'
           << "// Serialized member: " << comment_text(file.member_path) << '\n'
           << "// PathID: " << asset.object.path_id << '\n'
           << "// Member byte offset: " << asset.object.offset << '\n'
           << "// Member byte length: " << asset.object.size << '\n'
           << "// Big endian: " << (file.file.big_endian ? "true" : "false") << '\n'
           << "Shader " << json_string(name) << " {\n    Properties {\n";
    const auto& properties = array(field(field(form, "m_PropInfo"), "m_Props"));
    for (const auto& property : properties.children) {
        try {
            output << "        " << property_declaration(property) << '\n';
        } catch (const Error& error) {
            output << "        // " << comment_text(error.what()) << '\n';
        }
    }
    output << "    }\n    SubShader {\n";
    const auto& subshaders = array(field(form, "m_SubShaders"));
    if (!subshaders.children.empty()) {
        const auto& subshader = subshaders.children.front();
        if (const auto* lod = subshader.find("m_LOD")) {
            if (lod->integer() >= 0) {
                output << "        LOD " << lod->integer() << '\n';
            }
        }
        if (const auto* tags = subshader.find("m_Tags")) {
            output << "        Tags {";
            for (const auto& tag : array(field(*tags, "tags")).children) {
                output << ' ' << json_string(field(tag, "first").string()) << '='
                       << json_string(field(tag, "second").string());
            }
            output << " }\n";
        }
    }
    output << R"shader(        Pass {
            Name "VRCA_RECOVERY_DUMMY"
            HLSLPROGRAM
            #pragma vertex vrca_dummy_vertex
            #pragma fragment vrca_dummy_fragment
            #include "UnityCG.cginc"
            float4 vrca_dummy_vertex(float4 position : POSITION) : SV_POSITION {
                return UnityObjectToClipPos(position);
            }
            float4 vrca_dummy_fragment() : SV_Target {
                return float4(1, 0, 1, 1);
            }
            ENDHLSL
        }
    }
    Fallback Off
}
// BEGIN ORIGINAL DECODED SHADER METADATA
)shader";
    std::size_t budget = 4'194'304;
    write_metadata(output, *asset.value, "", 0, budget);
    const auto bytes = file.file.bytes.subspan(asset.object.offset, asset.object.size);
    output << "// END ORIGINAL DECODED SHADER METADATA\n"
           << "// BEGIN ORIGINAL SERIALIZED SHADER HEX sha256=" << sha256(bytes) << '\n';
    for (std::size_t offset = 0; offset < bytes.size(); offset += 32) {
        output << "// "
               << hex(bytes.subspan(offset, std::min<std::size_t>(32, bytes.size() - offset)))
               << '\n';
    }
    output << "// END ORIGINAL SERIALIZED SHADER HEX\n";
    return output.str();
}
} // namespace

std::string restore_shader_properties(std::string source, const Asset& original) {
    const auto declaration = inspect_shader_source(source);
    if (!declaration || !declaration->property_content || original.class_id != 48 ||
        !original.value) {
        throw Error("property restoration requires a declared source and decoded original shader");
    }
    const auto& properties =
        array(field(field(field(*original.value, "m_ParsedForm"), "m_PropInfo"), "m_Props"));
    std::ostringstream replacement;
    replacement << '\n';
    for (const auto& property : properties.children) {
        replacement << "        " << property_declaration(property, true) << '\n';
    }
    replacement << "    ";
    const auto [offset, size] = *declaration->property_content;
    source.replace(offset, size, replacement.str());
    return source;
}
std::string restore_shader_identity(std::string source, const Asset& original) {
    const auto declaration = inspect_shader_source(source);
    if (!declaration || original.class_id != 48 || !original.value) {
        throw Error("shader identity restoration requires a declared source and original Shader");
    }
    const auto& name = field(field(*original.value, "m_ParsedForm"), "m_Name");
    const auto [offset, size] = declaration->name_token;
    source.replace(offset, size, shaderlab_string(name.string()));
    return restore_shader_properties(std::move(source), original);
}

std::unique_ptr<ShaderBuildEvidence>
read_shader_build_evidence(const std::filesystem::path& directory, std::string_view source_hash) {
    std::error_code error;
    const auto size = std::filesystem::file_size(directory / "recovery-evidence.tsv", error);
    if (error || size > 16 * 1024 * 1024) {
        throw Error("shader build evidence is missing or exceeds the file budget");
    }
    std::ifstream input(directory / "recovery-evidence.tsv", std::ios::binary);
    if (!input) {
        throw Error("shader evidence directory has no recovery-evidence.tsv");
    }
    std::string line;
    if (!std::getline(input, line) ||
        (line != "vrca.shader-build-evidence\t1" && line != "vrca.shader-build-evidence\t2")) {
        throw Error("unsupported shader build evidence header");
    }
    const bool external_supported = line == "vrca.shader-build-evidence\t2";
    auto result = std::make_unique<ShaderBuildEvidence>();
    std::string original_hash;
    std::string bundle_hash;
    std::map<std::string, std::string> file_hashes;
    std::size_t count = 0;
    while (std::getline(input, line)) {
        if (++count > 65536 || line.size() > 4096) {
            throw Error("shader build evidence exceeds the row budget");
        }
        const auto split = line.find('\t');
        if (split == line.npos) {
            throw Error("malformed shader build evidence row");
        }
        const auto key = line.substr(0, split);
        const auto value = line.substr(split + 1);
        if (key == "source_sha256" || key == "bundle_sha256") {
            auto& hash = key == "source_sha256" ? original_hash : bundle_hash;
            if (!hash.empty() || !valid_hash(value, 64)) {
                throw Error("invalid or duplicate shader evidence hash");
            }
            hash = value;
        } else if (key == "shader") {
            const auto separator = value.find('\t');
            const auto guid = value.substr(0, separator);
            const auto hash = separator == value.npos ? std::string{} : value.substr(separator + 1);
            if (!valid_hash(guid, 32) || !valid_hash(hash, 64) ||
                !result->source_hashes.emplace(guid, hash).second) {
                throw Error("invalid or duplicate shader evidence source");
            }
        } else if (external_supported && key == "external") {
            const auto separator = value.find('\t');
            const auto second =
                separator == value.npos ? value.npos : value.find('\t', separator + 1);
            if (separator == value.npos || second == value.npos) {
                throw Error("malformed external shader evidence row");
            }
            const auto guid = value.substr(0, separator);
            const auto path =
                shader_input_path(value.substr(separator + 1, second - separator - 1));
            const auto asset_guid = value.substr(second + 1);
            if (!valid_hash(guid, 32) || !valid_hash(asset_guid, 32) ||
                !path.starts_with("Assets/") || !path.ends_with(".shader") ||
                !result->external_sources.emplace(guid, CompiledShaderSource{path, asset_guid})
                     .second) {
                throw Error("invalid or duplicate external shader evidence source");
            }
        } else if (external_supported && key == "file") {
            const auto separator = value.find('\t');
            if (separator == value.npos) {
                throw Error("malformed source snapshot row");
            }
            const auto path = shader_input_path(value.substr(0, separator));
            const auto hash = value.substr(separator + 1);
            if (!path.starts_with("Assets/") || !valid_hash(hash, 64) ||
                !file_hashes.emplace(path, hash).second) {
                throw Error("invalid or duplicate shader source snapshot file");
            }
        } else if (external_supported && key == "compiler") {
            if (!result->compiler_identity.empty() || value.empty() ||
                value.find_first_of("\t\r\n") != value.npos) {
                throw Error("invalid or duplicate shader compiler identity");
            }
            result->compiler_identity = value;
        } else {
            throw Error("unknown shader build evidence row");
        }
    }
    if (!input.eof() || original_hash != source_hash || bundle_hash.empty() ||
        result->source_hashes.empty()) {
        throw Error("shader build evidence is incomplete or belongs to another source bundle");
    }
    if (external_supported) {
        if (result->external_sources.empty() || file_hashes.empty() ||
            result->compiler_identity.empty()) {
            throw Error("external shader evidence has no source snapshot or compiler identity");
        }
        auto library = read_shader_library(directory / "Sources", true);
        if (library.input.files.size() != file_hashes.size()) {
            throw Error("shader source snapshot inventory differs from the compiler ledger");
        }
        for (auto& file : library.input.files) {
            const auto found = file_hashes.find(file.path);
            if (found == file_hashes.end() || sha256(file.bytes) != found->second) {
                throw Error("shader source snapshot changed: " + file.path);
            }
            result->source_files.emplace(file.path, std::move(file.bytes));
        }
        for (const auto& [guid, source] : result->external_sources) {
            const auto hash = result->source_hashes.find(guid);
            const auto file = result->source_files.find(source.path);
            const auto shader =
                std::find_if(library.shaders.begin(), library.shaders.end(),
                             [&](const auto& entry) { return entry.path == source.path; });
            if (hash == result->source_hashes.end() || file == result->source_files.end() ||
                sha256(file->second) != hash->second || shader == library.shaders.end() ||
                shader->guid != source.asset_guid) {
                throw Error("external shader root is not bound to its compiled source and meta");
            }
        }
    }
    const auto bytes = read_file(directory / "shaders");
    if (sha256(bytes) != bundle_hash) {
        throw Error("shader evidence bundle hash differs from the build ledger");
    }
    result->bundle = read_bundle(bytes);
    result->inventory = inspect_bundle(result->bundle, bundle_hash);
    if (result->inventory.failed_objects) {
        throw Error("shader evidence contains undecoded objects");
    }
    return result;
}

ProjectShader recover_project_shader(const AssetFile& file, const Asset& asset,
                                     std::string_view source_hash,
                                     const ShaderBuildEvidence* evidence) {
    std::string diagnostic = "no matching compilation evidence supplied";
    if (evidence) {
        const auto guid = source_asset_guid(source_hash, file.member_path, asset.object.path_id);
        const auto found = evidence->source_hashes.find(guid);
        if (found == evidence->source_hashes.end()) {
            diagnostic = "shader source is absent from the supplied compiler ledger";
        } else {
            try {
                ShaderCandidate candidate;
                const auto external = evidence->external_sources.find(guid);
                if (external != evidence->external_sources.end()) {
                    const auto& content = evidence->source_files.at(external->second.path);
                    candidate.source.assign(reinterpret_cast<const char*>(content.data()),
                                            content.size());
                    const auto declaration = inspect_shader_source(candidate.source);
                    const auto& name = field(field(*asset.value, "m_ParsedForm"), "m_Name");
                    if (!declaration || declaration->name != name.string()) {
                        throw Error(
                            "compiled source declaration differs from the original shader name");
                    }
                } else {
                    candidate = recover_shader_source(file, asset);
                }
                const auto bytes =
                    ByteView(reinterpret_cast<const std::uint8_t*>(candidate.source.data()),
                             candidate.source.size());
                if (candidate.source.empty()) {
                    diagnostic = candidate.diagnostic;
                } else if (sha256(bytes) != found->second) {
                    diagnostic =
                        "DXBCSandbox source differs from the source compiled in the ledger";
                } else {
                    const auto verification =
                        verify_shader_rebuild(file, asset, evidence->inventory);
                    if (verification.exact) {
                        return {std::move(candidate.source), true, verification.diagnostic,
                                external == evidence->external_sources.end()
                                    ? std::nullopt
                                    : std::optional(external->second)};
                    }
                    diagnostic = verification.diagnostic;
                }
            } catch (const Error& error) {
                diagnostic = error.what();
            }
        }
    }
    return {dummy_source(file, asset, source_hash, diagnostic), false, std::move(diagnostic),
            std::nullopt};
}
} // namespace vrca
