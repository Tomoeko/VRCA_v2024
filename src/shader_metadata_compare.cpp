// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_compare.hpp"
#include <algorithm>
#include <limits>
#include <map>

namespace vrca {
namespace {
using NameTable = std::map<std::uint32_t, std::string>;
constexpr std::string_view kStages[] = {"progVertex", "progFragment", "progGeometry",
                                        "progHull",   "progDomain",   "progRayTracing"};

const Value& field(const Value& parent, std::string_view name) {
    const auto* result = parent.find(name);
    if (!result) {
        throw Error("shader metadata field is missing: " + std::string(name));
    }
    return *result;
}
const std::vector<Value>& array(const Value& value) {
    const auto* result = value.array();
    if (!result || result->kind != ValueKind::array) {
        throw Error("shader metadata field is not an array");
    }
    return result->children;
}
std::uint32_t word(const Value& value) {
    if (value.kind != ValueKind::integer || value.width != 4) {
        throw Error("shader metadata word is not a 32-bit integer");
    }
    return std::uint32_t(value.bits);
}
NameTable names(const Value& pass) {
    NameTable result;
    std::map<std::string, std::uint32_t> reverse;
    const auto& entries = array(field(pass, "m_NameIndices"));
    if (entries.size() > 65536) {
        throw Error("shader parameter name table limit exceeded");
    }
    for (const auto& entry : entries) {
        const auto index = word(field(entry, "second"));
        const auto name = std::string(field(entry, "first").string());
        if (index > std::uint32_t(std::numeric_limits<std::int32_t>::max()) || name.empty() ||
            !result.emplace(index, name).second || !reverse.emplace(name, index).second) {
            throw Error("shader parameter name table is ambiguous or invalid");
        }
    }
    return result;
}
const std::string& resolve(const Value& value, const NameTable& table) {
    const auto found = table.find(word(value));
    if (found == table.end()) {
        throw Error("shader common parameter has a dangling name index");
    }
    return found->second;
}
class ValueComparison {
  public:
    explicit ValueComparison(std::vector<std::string>& differences) : differences_(differences) {}

    void run(const Value& a, const Value& b, const std::string& path,
             const NameTable* names_a = nullptr, const NameTable* names_b = nullptr,
             bool state_root = false, unsigned depth = 0) {
        if (depth > 128 || ++visited_ > 4'000'000) {
            throw Error("shader metadata comparison limit exceeded");
        }
        if (!a.node || !b.node) {
            throw Error("shader metadata comparison needs decoded field names");
        }
        if (a.node->name != b.node->name || a.kind != b.kind) {
            difference(path, "field names or value kinds differ");
            return;
        }
        if (names_a && a.node->name == "m_NameIndex") {
            if (resolve(a, *names_a) != resolve(b, *names_b)) {
                difference(path, "resolved parameter names differ");
            }
            return;
        }
        switch (a.kind) {
        case ValueKind::integer:
        case ValueKind::floating:
            if (a.width != b.width || a.bits != b.bits ||
                a.unsigned_integer != b.unsigned_integer) {
                difference(path, "scalar types or bits differ");
            }
            break;
        case ValueKind::string:
            if (a.text != b.text) {
                difference(path, "strings differ");
            }
            break;
        case ValueKind::bytes:
            if (!std::equal(a.bytes.begin(), a.bytes.end(), b.bytes.begin(), b.bytes.end())) {
                difference(path, "byte arrays differ");
            }
            break;
        case ValueKind::array:
        case ValueKind::structure:
            if (a.children.size() != b.children.size()) {
                difference(path, "field or array counts differ");
            }
            for (std::size_t i = 0; i < std::min(a.children.size(), b.children.size()); ++i) {
                const auto& ca = a.children[i];
                const auto& cb = b.children[i];
                if (!ca.node || !cb.node) {
                    throw Error("shader metadata child has no decoded field name");
                }
                // This one compiler allocation ID is reported separately by the caller.
                // It is never excluded at a nested path or from parameter data.
                if (state_root && ca.node->name == "gpuProgramID" &&
                    cb.node->name == "gpuProgramID") {
                    (void)word(ca);
                    (void)word(cb);
                    continue;
                }
                const auto part = a.kind == ValueKind::array ? std::to_string(i) : ca.node->name;
                run(ca, cb, path + '/' + part, names_a, names_b, false, depth + 1);
            }
            break;
        }
    }

  private:
    std::vector<std::string>& differences_;
    std::size_t visited_ = 0;
    void difference(const std::string& path, std::string_view reason) {
        if (differences_.size() == 4096) {
            throw Error("shader metadata difference limit exceeded");
        }
        differences_.push_back(path + ": " + std::string(reason));
    }
};
const Value& parsed(const Asset& asset) {
    if (asset.class_id != 48 || !asset.value) {
        throw Error("shader metadata comparison requires decoded Shader objects");
    }
    return field(*asset.value, "m_ParsedForm");
}
void validate_state(const Value& state) {
    if (state.kind != ValueKind::structure) {
        throw Error("shader render state is not a structure");
    }
    for (const auto name :
         {"m_Name",        "rtBlend0",        "rtBlend1",         "rtBlend2",   "rtBlend3",
          "rtBlend4",      "rtBlend5",        "rtBlend6",         "rtBlend7",   "rtSeparateBlend",
          "zClip",         "zTest",           "zWrite",           "culling",    "conservative",
          "offsetFactor",  "offsetUnits",     "alphaToMask",      "stencilOp",  "stencilOpFront",
          "stencilOpBack", "stencilReadMask", "stencilWriteMask", "stencilRef", "fogStart",
          "fogEnd",        "fogDensity",      "fogColor",         "fogMode",    "gpuProgramID",
          "m_Tags",        "m_LOD",           "lighting"}) {
        (void)field(state, name);
    }
}
} // namespace

std::vector<std::string> compare_shader_properties(const Asset& source, const Asset& rebuilt) {
    std::vector<std::string> differences;
    ValueComparison comparison(differences);
    comparison.run(field(parsed(source), "m_PropInfo"), field(parsed(rebuilt), "m_PropInfo"),
                   "m_PropInfo");
    return differences;
}

ShaderMetadataComparison compare_shader_metadata(const Asset& source, const Asset& rebuilt) {
    const auto& source_subs = array(field(parsed(source), "m_SubShaders"));
    const auto& rebuilt_subs = array(field(parsed(rebuilt), "m_SubShaders"));
    ShaderMetadataComparison result;
    ValueComparison states(result.render_state_differences);
    ValueComparison parameters(result.common_parameter_differences);
    if (source_subs.size() != rebuilt_subs.size()) {
        result.render_state_differences.push_back("m_SubShaders: counts differ");
        result.common_parameter_differences.push_back("m_SubShaders: counts differ");
    }
    for (std::size_t s = 0; s < std::min(source_subs.size(), rebuilt_subs.size()); ++s) {
        const auto prefix = "m_SubShaders/" + std::to_string(s);
        for (const auto name : {"m_Tags", "m_LOD"}) {
            states.run(field(source_subs[s], name), field(rebuilt_subs[s], name),
                       prefix + '/' + name);
        }
        const auto& source_passes = array(field(source_subs[s], "m_Passes"));
        const auto& rebuilt_passes = array(field(rebuilt_subs[s], "m_Passes"));
        if (source_passes.size() != rebuilt_passes.size()) {
            result.render_state_differences.push_back(prefix + "/m_Passes: counts differ");
            result.common_parameter_differences.push_back(prefix + "/m_Passes: counts differ");
        }
        for (std::size_t p = 0; p < std::min(source_passes.size(), rebuilt_passes.size()); ++p) {
            const auto& a = source_passes[p];
            const auto& b = rebuilt_passes[p];
            const auto path = prefix + "/m_Passes/" + std::to_string(p);
            const auto& sa = field(a, "m_State");
            const auto& sb = field(b, "m_State");
            validate_state(sa);
            validate_state(sb);
            states.run(sa, sb, path + "/m_State", nullptr, nullptr, true);
            const auto original_id = word(field(sa, "gpuProgramID"));
            const auto rebuilt_id = word(field(sb, "gpuProgramID"));
            if (original_id != rebuilt_id) {
                result.generated_program_id_differences.push_back({s, p, original_id, rebuilt_id});
            }
            for (const auto name : {"m_Type", "m_ProgramMask", "m_HasInstancingVariant",
                                    "m_HasProceduralInstancingVariant", "m_UseName", "m_Name",
                                    "m_TextureName", "m_Tags"}) {
                states.run(field(a, name), field(b, name), path + '/' + name);
            }
            ++result.compared_passes;
            const auto names_a = names(a);
            const auto names_b = names(b);
            for (const auto stage : kStages) {
                const auto& pa = field(field(a, stage), "m_CommonParameters");
                const auto& pb = field(field(b, stage), "m_CommonParameters");
                for (const auto name : {"m_VectorParams", "m_MatrixParams", "m_TextureParams",
                                        "m_BufferParams", "m_ConstantBuffers",
                                        "m_ConstantBufferBindings", "m_UAVParams", "m_Samplers"}) {
                    (void)array(field(pa, name));
                    (void)array(field(pb, name));
                }
                parameters.run(pa, pb, path + '/' + std::string(stage) + "/m_CommonParameters",
                               &names_a, &names_b);
                ++result.compared_common_tables;
            }
        }
    }
    return result;
}
} // namespace vrca
