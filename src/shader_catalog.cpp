// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_catalog.hpp"
#include "vrca/project.hpp"
#include "vrca/publication.hpp"
#include "vrca/shader_editor.hpp"
#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <fstream>
#include <set>
#include <sstream>

namespace vrca {
namespace {
enum class TokenKind { word, quoted, punctuation, end };
struct Token {
    TokenKind kind = TokenKind::end;
    std::string text;
};
class Lexer {
  public:
    explicit Lexer(std::string_view source) : source_(source) {}
    [[nodiscard]] std::size_t position() const {
        return position_;
    }
    [[nodiscard]] std::size_t token_begin() const {
        return token_begin_;
    }
    Token next() {
        while (position_ < source_.size()) {
            const auto c = source_[position_];
            if (c == ' ' || c == '\r' || c == '\n' || c == '\t') {
                ++position_;
            } else if (source_.substr(position_, 2) == "//") {
                const auto end = source_.find('\n', position_ + 2);
                position_ = end == source_.npos ? source_.size() : end + 1;
            } else if (source_.substr(position_, 2) == "/*") {
                const auto end = source_.find("*/", position_ + 2);
                if (end == source_.npos) {
                    throw Error("unterminated comment in shader source input");
                }
                position_ = end + 2;
            } else {
                break;
            }
        }
        if (position_ == source_.size()) {
            return {};
        }
        if (++tokens_ > 4'000'000) {
            throw Error("shader declaration token budget exceeded");
        }
        token_begin_ = position_;
        const auto c = source_[position_++];
        if (c == '"') {
            std::string text;
            while (position_ < source_.size()) {
                const auto value = source_[position_++];
                if (value == '"') {
                    return {TokenKind::quoted, std::move(text)};
                }
                if (value == '\\') {
                    if (position_ == source_.size()) {
                        break;
                    }
                    const auto escaped = source_[position_++];
                    // ShaderLab does not interpret JSON Unicode escapes. Keep
                    // unknown escapes literal rather than fabricating text.
                    if (escaped != '"' && escaped != '\\') {
                        text += '\\';
                    }
                    text += escaped;
                } else {
                    text += value;
                }
            }
            throw Error("unterminated quoted shader source input");
        }
        const auto word = [](char value) {
            return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
                   (value >= '0' && value <= '9') || value == '_' || value == '.' || value == '-';
        };
        if (word(c)) {
            const auto start = position_ - 1;
            while (position_ < source_.size() && word(source_[position_])) {
                ++position_;
            }
            return {TokenKind::word, std::string(source_.substr(start, position_ - start))};
        }
        return {TokenKind::punctuation, std::string(1, c)};
    }

  private:
    std::string_view source_;
    std::size_t position_ = 0;
    std::size_t tokens_ = 0;
    std::size_t token_begin_ = 0;
};
std::string bytes_text(const Bytes& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
std::string meta_guid(const Bytes& bytes) {
    std::istringstream lines(bytes_text(bytes));
    std::string line;
    std::string guid;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("guid: ")) {
            const auto value = line.substr(6);
            if (!guid.empty() || value.size() != 32 ||
                value.find_first_not_of("0123456789abcdef") != value.npos) {
                throw Error("invalid or repeated shader input meta GUID");
            }
            guid = value;
        }
    }
    return guid;
}
std::string family_name(std::string name) {
    constexpr std::string_view prefix = "Hidden/Locked/";
    if (name.starts_with(prefix)) {
        name.erase(0, prefix.size());
        const auto slash = name.find_last_of('/');
        if (slash != name.npos) {
            name.resize(slash);
        }
    }
    constexpr std::string_view old = "/Old Versions/";
    const auto at = name.find(old);
    if (at != name.npos) {
        const auto end = name.find('/', at + old.size());
        if (end != name.npos) {
            name.erase(at, end - at);
        }
    }
    return name;
}
struct Target {
    std::string member, name, version;
    std::int64_t id = 0;
    std::int64_t material_id = 0;
    std::string keywords;
    std::set<std::string> properties;
    std::set<std::string> original_names, original_guids;
};
std::vector<Target> targets(const Inventory& inventory) {
    std::vector<Target> result;
    for (const auto& file : inventory.files) {
        for (const auto& asset : file.assets) {
            if (asset.class_id != 48 || !asset.value) {
                continue;
            }
            const auto* form = asset.value->find("m_ParsedForm");
            const auto* name = form ? form->find("m_Name") : nullptr;
            const auto* info = form ? form->find("m_PropInfo") : nullptr;
            const auto* props = info ? info->find("m_Props") : nullptr;
            const auto* values = props ? props->array() : nullptr;
            if (!name || !values || values->kind != ValueKind::array) {
                throw Error("source Shader property metadata is unavailable");
            }
            Target target;
            target.member = file.member_path;
            target.id = asset.object.path_id;
            target.name = name->string();
            for (const auto& property : values->children) {
                const auto* property_name = property.find("m_Name");
                if (!property_name) {
                    throw Error("source Shader property has no name");
                }
                target.properties.emplace(property_name->string());
                if (property_name->string() == "shader_master_label") {
                    const auto* description = property.find("m_Description");
                    if (!description) {
                        throw Error("source Shader version property has no description");
                    }
                    target.version = description->string();
                } else if (property_name->string() == "_lilToonVersion") {
                    const auto* value = property.find("m_DefValue[0]");
                    if (value && value->width == 4 && value->kind == ValueKind::floating) {
                        std::ostringstream text;
                        text << std::bit_cast<float>(std::uint32_t(value->bits));
                        target.version = "lilToon:" + text.str();
                    }
                }
            }
            for (const auto& material : file.assets) {
                if (material.class_id != 21 || !material.value) {
                    continue;
                }
                const auto* shader = material.value->find("m_Shader");
                const auto pointer = shader ? as_pptr(*shader) : std::nullopt;
                if (!pointer || pointer->file_id != 0 || pointer->path_id != target.id) {
                    continue;
                }
                const bool first_material = target.material_id == 0;
                if (first_material) {
                    target.material_id = material.object.path_id;
                }
                const auto* tags = material.value->find("stringTagMap");
                const auto* entries = tags ? tags->array() : nullptr;
                if (!entries || entries->kind != ValueKind::array) {
                    continue;
                }
                for (const auto& pair : entries->children) {
                    const auto* key = pair.find("first");
                    const auto* value = pair.find("second");
                    if (!key || !value) {
                        throw Error("source material tag map is malformed");
                    }
                    if (key->string() == "OriginalShader") {
                        target.original_names.emplace(value->string());
                    } else if (key->string() == "OriginalShaderGUID") {
                        target.original_guids.emplace(value->string());
                    } else if (first_material && key->string() == "OriginalKeywords") {
                        target.keywords = value->string();
                    }
                }
            }
            result.push_back(std::move(target));
        }
    }
    return result;
}
std::string preserve_recovered_materials(std::string source) {
    constexpr std::string_view guard =
        "            // VRCA recovery: preserve original material values during automatic "
        "migration.\n"
        "            "
        "if(UnityEditor.AssetDatabase.GetAssetPath(material).StartsWith(\"Assets/Recovered/\", "
        "System.StringComparison.Ordinal)) return;\n";
    constexpr std::string_view declaration =
        "internal static void MigrateMaterial(Material material)";
    const auto method = source.find(declaration);
    if (method == source.npos ||
        source.find(declaration, method + declaration.size()) != source.npos) {
        throw Error("unsupported lilToon automatic material migration entry point");
    }
    auto body = method + declaration.size();
    while (body < source.size() && std::isspace(static_cast<unsigned char>(source[body]))) {
        ++body;
    }
    if (body == source.size() || source[body] != '{') {
        throw Error("unsupported lilToon automatic material migration body");
    }
    const std::string newline = source.find("\r\n") == source.npos ? "\n" : "\r\n";
    std::string adapted_guard;
    for (const char c : guard) {
        adapted_guard += c == '\n' ? newline : std::string(1, c);
    }
    const auto inserted = newline + adapted_guard;
    if (source.substr(body + 1, inserted.size()) != inserted) {
        source.insert(body + 1, inserted);
    }
    return source;
}
} // namespace

std::optional<ShaderSource> inspect_shader_source(std::string_view source) {
    if (source.find('\0') != source.npos) {
        throw Error("NUL in shader source input");
    }
    const std::size_t prefix = source.starts_with("\xef\xbb\xbf") ? 3 : 0;
    if (prefix) {
        source.remove_prefix(3);
    }
    Lexer lexer(source);
    auto token = lexer.next();
    while (token.kind != TokenKind::end &&
           (token.kind != TokenKind::word || token.text != "Shader")) {
        token = lexer.next();
    }
    if (token.kind == TokenKind::end) {
        return std::nullopt;
    }
    auto name = lexer.next();
    if (name.kind != TokenKind::quoted) {
        throw Error("Shader declaration has no quoted name");
    }
    ShaderSource result;
    result.name_token = {lexer.token_begin() + prefix, lexer.position() - lexer.token_begin()};
    result.recovery_dummy = source.starts_with("// VRCA recovery dummy:");
    result.name = std::move(name.text);
    token = lexer.next();
    while (token.kind != TokenKind::end &&
           (token.kind != TokenKind::word ||
            (token.text != "Properties" && token.text != "SubShader"))) {
        token = lexer.next();
    }
    if (token.text != "Properties") {
        return result;
    }
    if (lexer.next().text != "{") {
        throw Error("Shader Properties declaration has no opening brace");
    }
    const auto property_begin = lexer.position() + prefix;
    std::size_t property_end = property_begin;
    unsigned braces = 1;
    unsigned brackets = 0;
    token = lexer.next();
    while (token.kind != TokenKind::end && braces != 0) {
        if (token.kind == TokenKind::punctuation && token.text == "{") {
            ++braces;
        } else if (token.kind == TokenKind::punctuation && token.text == "}") {
            --braces;
            if (braces == 0) {
                property_end = lexer.position() + prefix - 1;
            }
        } else if (token.kind == TokenKind::punctuation && token.text == "[") {
            ++brackets;
        } else if (token.kind == TokenKind::punctuation && token.text == "]") {
            if (brackets == 0) {
                throw Error("unbalanced shader property attributes");
            }
            --brackets;
        } else if (braces == 1 && brackets == 0 && token.kind == TokenKind::word) {
            ShaderSourceProperty property;
            property.name = token.text;
            auto next = lexer.next();
            if (next.text != "(") {
                token = std::move(next);
                continue;
            }
            auto description = lexer.next();
            if (description.kind != TokenKind::quoted || lexer.next().text != ",") {
                throw Error("invalid ShaderLab property description");
            }
            property.description = std::move(description.text);
            property.type = lexer.next().text;
            unsigned parentheses = 1;
            next = lexer.next();
            while (next.kind != TokenKind::end && parentheses != 0) {
                if (next.text == "(") {
                    ++parentheses;
                } else if (next.text == ")") {
                    --parentheses;
                }
                next = lexer.next();
            }
            if (parentheses != 0 || next.text != "=") {
                throw Error("invalid ShaderLab property type/default");
            }
            auto value = lexer.next();
            property.default_literal = value.text;
            if (property.name == "shader_master_label") {
                result.version_label = property.description;
            } else if (property.name == "_lilToonVersion") {
                result.version_label = "lilToon:" + property.default_literal;
            }
            result.properties.push_back(std::move(property));
        }
        token = lexer.next();
    }
    if (braces != 0 || brackets != 0) {
        throw Error("unterminated ShaderLab Properties block");
    }
    result.property_content = std::pair(property_begin, property_end - property_begin);
    return result;
}
ShaderLibrary read_shader_library(const std::filesystem::path& input, bool complete_snapshot) {
    ShaderLibrary library;
    library.input = read_shader_input(input, complete_snapshot);
    std::map<std::string, const ShaderInputFile*> files;
    for (const auto& file : library.input.files) {
        files.emplace(file.path, &file);
    }
    for (const auto& file : library.input.files) {
        if (!file.path.ends_with(".shader")) {
            continue;
        }
        auto shader = inspect_shader_source(bytes_text(file.bytes));
        if (!shader) {
            continue;
        }
        shader->path = file.path;
        if (const auto found = files.find(file.path + ".meta"); found != files.end()) {
            shader->guid = meta_guid(found->second->bytes);
        }
        library.shaders.push_back(std::move(*shader));
    }
    return library;
}
ShaderInputPlan install_shader_inputs(const Inventory& inventory,
                                      const std::vector<std::filesystem::path>& inputs,
                                      const std::filesystem::path& validation_project) {
    if (inputs.empty() || inventory.failed_objects != 0) {
        throw Error("shader source installation requires inputs and a complete inventory");
    }
    std::vector<ShaderLibrary> libraries;
    for (const auto& input : inputs) {
        libraries.push_back(read_shader_library(input, true));
    }
    std::vector<std::map<std::string, std::string>> installed(libraries.size());
    std::map<std::string, std::string> hashes;
    ShaderInputPlan plan;
    std::set<std::string> replaced_dummies;
    std::ostringstream provenance;
    provenance << "{\"schema\":\"vrca.supplied-shader-inputs\",\"version\":1,\"libraries\":[";
    const auto is_dummy = [](const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        std::string line;
        std::getline(input, line);
        return line.starts_with("// VRCA recovery dummy:");
    };
    for (std::size_t index = 0; index < libraries.size(); ++index) {
        const auto& library = libraries[index];
        if (index) {
            provenance << ',';
        }
        provenance << "{\"origin\":" << json_string(library.input.origin)
                   << ",\"format\":" << json_string(library.input.format)
                   << ",\"sha256\":" << json_string(library.input.source_hash) << '}';
        const bool package_root = std::any_of(
            library.input.files.begin(), library.input.files.end(), [](const auto& file) {
                return file.path.starts_with("_PoiyomiShaders/") ||
                       file.path.starts_with("lilToon/");
            });
        for (const auto& file : library.input.files) {
            std::string path;
            if (file.path.starts_with("Assets/")) {
                path = file.path;
            } else if (package_root && (file.path.starts_with("_PoiyomiShaders") ||
                                        file.path.starts_with("lilToon"))) {
                path = "Assets/" + file.path;
            } else {
                path = "Assets/ShaderInputs/Library" + std::to_string(index) + '/' + file.path;
            }
            path = shader_input_path(path);
            installed[index].emplace(file.path, path);
            const auto hash = sha256(file.bytes);
            const auto [previous, inserted] = hashes.emplace(path, hash);
            if (!inserted) {
                if (previous->second != hash) {
                    throw Error("conflicting shader library versions at " + path);
                }
                continue;
            }
            const auto destination = validation_project / path;
            if (std::filesystem::exists(destination)) {
                const bool replace_dummy =
                    path.ends_with(".shader")
                        ? is_dummy(destination)
                        : path.ends_with(".shader.meta") &&
                              replaced_dummies.contains(path.substr(0, path.size() - 5));
                if (!replace_dummy && read_file(destination) != file.bytes) {
                    throw Error("shader input collides with a generated validation file: " + path);
                }
                if (replace_dummy && path.ends_with(".shader")) {
                    replaced_dummies.insert(path);
                }
            }
            std::filesystem::create_directories(destination.parent_path());
            std::ofstream output(destination, std::ios::binary);
            output.exceptions(std::ios::failbit | std::ios::badbit);
            output.write(reinterpret_cast<const char*>(file.bytes.data()),
                         std::streamsize(file.bytes.size()));
            plan.installed_paths.push_back(path);
        }
    }
    std::sort(plan.installed_paths.begin(), plan.installed_paths.end());
    provenance << "],\"editor_adaptations\":[";
    bool adaptation_written = false;
    const auto installed_paths = plan.installed_paths;
    for (const auto& path : installed_paths) {
        if (path.find("/ThryEditor/Editor/") == path.npos || !path.ends_with(".cs")) {
            continue;
        }
        const auto original = read_file(validation_project / path);
        const auto adapted = adapt_thry_editor(path, bytes_text(original));
        if (adapted == bytes_text(original)) {
            continue;
        }
        const auto original_hash = sha256(original);
        const auto backup = "Assets/ShaderInputs/EditorOriginals/" + original_hash + ".cs.txt";
        std::filesystem::create_directories((validation_project / backup).parent_path());
        const auto backup_path = validation_project / backup;
        if (std::filesystem::exists(backup_path)) {
            if (read_file(backup_path) != original) {
                throw Error("shader editor original copy collides with supplied content");
            }
        } else {
            std::ofstream retained(backup_path, std::ios::binary);
            retained.exceptions(std::ios::failbit | std::ios::badbit);
            retained.write(reinterpret_cast<const char*>(original.data()),
                           std::streamsize(original.size()));
        }
        auto output = std::ofstream(validation_project / path, std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << adapted;
        if (std::find(plan.installed_paths.begin(), plan.installed_paths.end(), backup) ==
            plan.installed_paths.end()) {
            plan.installed_paths.push_back(backup);
        }
        if (adaptation_written) {
            provenance << ',';
        }
        const auto adapted_bytes =
            ByteView(reinterpret_cast<const std::uint8_t*>(adapted.data()), adapted.size());
        provenance << "{\"path\":" << json_string(path)
                   << ",\"original_sha256\":" << json_string(original_hash)
                   << ",\"installed_sha256\":" << json_string(sha256(adapted_bytes))
                   << ",\"original_copy\":" << json_string(backup)
                   << ",\"reason\":\"Thry Editor API and legacy drawer compatibility\"}";
        adaptation_written = true;
    }
    std::sort(plan.installed_paths.begin(), plan.installed_paths.end());
    constexpr std::string_view migration_path = "Assets/lilToon/Editor/lilStartup.cs";
    if (hashes.contains(std::string(migration_path))) {
        const auto path = validation_project / migration_path;
        const auto original = read_file(path);
        const auto adapted = preserve_recovered_materials(bytes_text(original));
        const auto adapted_bytes =
            ByteView(reinterpret_cast<const std::uint8_t*>(adapted.data()), adapted.size());
        if (adapted != bytes_text(original)) {
            std::ofstream output(path, std::ios::binary);
            output.exceptions(std::ios::failbit | std::ios::badbit);
            output << adapted;
        }
        if (adaptation_written) {
            provenance << ',';
        }
        provenance << "{\"path\":" << json_string(migration_path)
                   << ",\"original_sha256\":" << json_string(sha256(original))
                   << ",\"installed_sha256\":" << json_string(sha256(adapted_bytes))
                   << ",\"reason\":\"Preserve recovered material values during automatic lilToon "
                      "migration\"}";
    }
    provenance << "]}\n";
    plan.provenance_json = provenance.str();
    for (const auto& target : targets(inventory)) {
        const ShaderSource* selected = nullptr;
        std::size_t selected_library = 0;
        std::size_t best_score = 0;
        bool ambiguous = false;
        for (std::size_t index = 0; index < libraries.size(); ++index) {
            for (const auto& shader : libraries[index].shaders) {
                if (shader.recovery_dummy) {
                    continue;
                }
                const bool name = shader.name == target.name;
                const bool guid =
                    !shader.guid.empty() && target.original_guids.contains(shader.guid);
                const bool original = target.original_names.contains(shader.name);
                const bool family = family_name(shader.name) == family_name(target.name);
                if (!name && !guid && !original && !family) {
                    continue;
                }
                const std::size_t score =
                    (name ? 10000 : 0) + (guid ? 2000 : 0) + (original ? 1000 : 0) +
                    (family ? 100 : 0) +
                    (!target.version.empty() && shader.version_label == target.version ? 500 : 0);
                if (score > best_score) {
                    selected = &shader;
                    selected_library = index;
                    best_score = score;
                    ambiguous = false;
                } else if (score == best_score) {
                    ambiguous = true;
                }
            }
        }
        if (!selected) {
            continue;
        }
        if (ambiguous) {
            throw Error("ambiguous supplied shader versions for " + target.name);
        }
        ShaderInputSelection selection;
        selection.path_id = target.id;
        selection.material_id = target.material_id;
        selection.target_guid = source_asset_guid(inventory.source_hash, target.member, target.id);
        selection.name = target.name;
        selection.asset_path = installed[selected_library].at(selected->path);
        selection.keywords = target.keywords;
        selection.requires_lock =
            target.name.starts_with("Hidden/Locked/") && selected->name != target.name;
        if (selection.requires_lock) {
            selection.material_guid = target.name.substr(target.name.find_last_of('/') + 1);
            if (selection.material_id == 0 || selection.material_guid.size() != 32 ||
                selection.material_guid.find_first_not_of("0123456789abcdef") !=
                    selection.material_guid.npos) {
                throw Error("locked shader has no original material identity: " + target.name);
            }
        }
        plan.selections.push_back(std::move(selection));
    }
    if (plan.selections.empty()) {
        throw Error("no candidate shader declarations match the source bundle");
    }
    return plan;
}
void export_shader_input_catalog(const Inventory& inventory,
                                 const std::vector<std::filesystem::path>& inputs,
                                 const std::filesystem::path& output) {
    if (inputs.empty() || inventory.failed_objects != 0) {
        throw Error("shader input discovery requires inputs and a complete source inventory");
    }
    std::vector<ShaderLibrary> libraries;
    std::set<std::string> identities;
    for (const auto& path : inputs) {
        auto library = read_shader_library(path);
        if (!identities.insert(library.input.source_hash).second) {
            throw Error("repeated shader library content identity");
        }
        libraries.push_back(std::move(library));
    }
    const auto subjects = targets(inventory);
    StagedDirectory staged(output);
    std::ofstream report(staged.path() / "shader-inputs.json", std::ios::binary);
    report.exceptions(std::ios::failbit | std::ios::badbit);
    report << "{\"schema\":\"vrca.shader-inputs\",\"version\":1,\"source_sha256\":"
           << json_string(inventory.source_hash) << ",\"byte_exact\":false,\"libraries\":[";
    for (std::size_t index = 0; index < libraries.size(); ++index) {
        if (index) {
            report << ',';
        }
        const auto& library = libraries[index];
        report << "{\"index\":" << index << ",\"origin\":" << json_string(library.input.origin)
               << ",\"format\":" << json_string(library.input.format)
               << ",\"sha256\":" << json_string(library.input.source_hash) << ",\"files\":[";
        for (std::size_t i = 0; i < library.input.files.size(); ++i) {
            if (i) {
                report << ',';
            }
            const auto& file = library.input.files[i];
            const auto path = staged.path() / "Libraries" / std::to_string(index) / file.path;
            std::filesystem::create_directories(path.parent_path());
            if (std::filesystem::exists(path)) {
                throw Error("shader input paths collide on the destination filesystem: " +
                            file.path);
            }
            std::ofstream destination(path, std::ios::binary);
            destination.exceptions(std::ios::failbit | std::ios::badbit);
            destination.write(reinterpret_cast<const char*>(file.bytes.data()),
                              std::streamsize(file.bytes.size()));
            report << "{\"path\":" << json_string(file.path) << ",\"bytes\":" << file.bytes.size()
                   << ",\"sha256\":" << json_string(sha256(file.bytes)) << '}';
        }
        report << "],\"shaders\":[";
        for (std::size_t i = 0; i < library.shaders.size(); ++i) {
            if (i) {
                report << ',';
            }
            const auto& shader = library.shaders[i];
            report << "{\"path\":" << json_string(shader.path)
                   << ",\"name\":" << json_string(shader.name)
                   << ",\"guid\":" << json_string(shader.guid)
                   << ",\"version_label\":" << json_string(shader.version_label)
                   << ",\"properties\":" << shader.properties.size() << '}';
        }
        report << "]}";
    }
    report << "],\"targets\":[";
    for (std::size_t index = 0; index < subjects.size(); ++index) {
        if (index) {
            report << ',';
        }
        const auto& target = subjects[index];
        report << "{\"member\":" << json_string(target.member) << ",\"path_id\":" << target.id
               << ",\"name\":" << json_string(target.name)
               << ",\"version_label\":" << json_string(target.version) << ",\"candidates\":[";
        bool first = true;
        for (std::size_t library_index = 0; library_index < libraries.size(); ++library_index) {
            for (const auto& shader : libraries[library_index].shaders) {
                const bool exact_name = shader.name == target.name;
                const bool original_name = target.original_names.contains(shader.name);
                const bool guid =
                    !shader.guid.empty() && target.original_guids.contains(shader.guid);
                const bool family = family_name(shader.name) == family_name(target.name);
                if (!exact_name && !original_name && !guid && !family) {
                    continue;
                }
                std::set<std::string> property_names;
                for (const auto& property : shader.properties) {
                    property_names.insert(property.name);
                }
                std::size_t common = 0;
                for (const auto& property : target.properties) {
                    common += property_names.contains(property);
                }
                if (!first) {
                    report << ',';
                }
                first = false;
                report << "{\"library\":" << library_index
                       << ",\"path\":" << json_string(shader.path)
                       << ",\"exact_name\":" << (exact_name ? "true" : "false")
                       << ",\"original_name\":" << (original_name ? "true" : "false")
                       << ",\"original_guid\":" << (guid ? "true" : "false")
                       << ",\"family\":" << (family ? "true" : "false") << ",\"version_matches\":"
                       << (!target.version.empty() && target.version == shader.version_label
                               ? "true"
                               : "false")
                       << ",\"matching_property_names\":" << common
                       << ",\"missing_property_names\":" << target.properties.size() - common
                       << ",\"requires_lock_reconstruction\":"
                       << (target.name.starts_with("Hidden/Locked/") && !exact_name ? "true"
                                                                                    : "false")
                       << ",\"byte_exact\":false}";
            }
        }
        report << "]}";
    }
    report << "]}\n";
    report.close();
    staged.publish();
}
} // namespace vrca
