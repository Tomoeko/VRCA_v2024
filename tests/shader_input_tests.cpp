// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_editor.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <zlib.h>

namespace {
using vrca::Bytes;
void check(bool value, std::string_view message) {
    if (!value) {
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
    check(rejected, "malformed shader input was accepted");
}
void integer(Bytes& bytes, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) {
        bytes.push_back(std::uint8_t(value >> (i * 8)));
    }
}
Bytes compress(const Bytes& input, int window) {
    z_stream stream{};
    check(deflateInit2(&stream, 6, Z_DEFLATED, window, 8, Z_DEFAULT_STRATEGY) == Z_OK,
          "fixture compressor init");
    Bytes output(compressBound(static_cast<uLong>(input.size())) + 32);
    stream.next_in = const_cast<Bytef*>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(output.size());
    const auto status = deflate(&stream, Z_FINISH);
    const auto size = stream.total_out;
    deflateEnd(&stream);
    check(status == Z_STREAM_END, "fixture compressor output");
    output.resize(size);
    return output;
}
struct ZipEntry {
    std::string name;
    Bytes bytes;
    unsigned method = 8;
    std::uint32_t mode = 0100644;
};
Bytes zip(const std::vector<ZipEntry>& entries) {
    Bytes output, directory;
    for (const auto& entry : entries) {
        const auto offset = output.size();
        const auto compressed = entry.method == 8 ? compress(entry.bytes, -MAX_WBITS) : entry.bytes;
        const auto crc = crc32(0, entry.bytes.data(), static_cast<uInt>(entry.bytes.size()));
        integer(output, 0x04034b50, 4);
        integer(output, 20, 2);
        integer(output, 0x800, 2);
        integer(output, entry.method, 2);
        integer(output, 0, 4);
        integer(output, crc, 4);
        integer(output, compressed.size(), 4);
        integer(output, entry.bytes.size(), 4);
        integer(output, entry.name.size(), 2);
        integer(output, 0, 2);
        output.insert(output.end(), entry.name.begin(), entry.name.end());
        output.insert(output.end(), compressed.begin(), compressed.end());
        integer(directory, 0x02014b50, 4);
        integer(directory, 0x314, 2);
        integer(directory, 20, 2);
        integer(directory, 0x800, 2);
        integer(directory, entry.method, 2);
        integer(directory, 0, 4);
        integer(directory, crc, 4);
        integer(directory, compressed.size(), 4);
        integer(directory, entry.bytes.size(), 4);
        integer(directory, entry.name.size(), 2);
        integer(directory, 0, 2);
        integer(directory, 0, 2);
        integer(directory, 0, 2);
        integer(directory, 0, 2);
        integer(directory, std::uint64_t(entry.mode) << 16, 4);
        integer(directory, offset, 4);
        directory.insert(directory.end(), entry.name.begin(), entry.name.end());
    }
    const auto offset = output.size();
    output.insert(output.end(), directory.begin(), directory.end());
    integer(output, 0x06054b50, 4);
    integer(output, 0, 4);
    integer(output, entries.size(), 2);
    integer(output, entries.size(), 2);
    integer(output, directory.size(), 4);
    integer(output, offset, 4);
    integer(output, 0, 2);
    return output;
}
void tar_entry(Bytes& output, std::string_view name, const Bytes& content, char type = '0') {
    std::array<std::uint8_t, 512> header{};
    check(name.size() < 100, "short controlled tar name");
    std::copy(name.begin(), name.end(), header.begin());
    const auto octal = [&](std::size_t offset, std::size_t width, std::uint64_t value) {
        char text[32];
        const int size = std::snprintf(text, sizeof(text), "%0*llo", int(width - 1),
                                       static_cast<unsigned long long>(value));
        check(size >= 0 && std::size_t(size) < width, "controlled tar octal field");
        std::copy(text, text + size, header.begin() + std::ptrdiff_t(offset));
    };
    octal(100, 8, 0644);
    octal(108, 8, 0);
    octal(116, 8, 0);
    octal(124, 12, content.size());
    octal(136, 12, 0);
    std::fill(header.begin() + 148, header.begin() + 156, std::uint8_t(' '));
    header[156] = std::uint8_t(type);
    const std::string magic = "ustar";
    std::copy(magic.begin(), magic.end(), header.begin() + 257);
    std::uint64_t sum = 0;
    for (const auto byte : header) {
        sum += byte;
    }
    octal(148, 8, sum);
    output.insert(output.end(), header.begin(), header.end());
    output.insert(output.end(), content.begin(), content.end());
    while (output.size() % 512 != 0) {
        output.push_back(0);
    }
}
Bytes text(std::string_view value) {
    return {value.begin(), value.end()};
}
struct Directory {
    std::filesystem::path path;
    Directory() {
        std::random_device random;
        path = std::filesystem::temp_directory_path() /
               ("vrca-shader-input-" + std::to_string(random()));
        check(std::filesystem::create_directory(path), "exclusive test directory");
    }
    ~Directory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};
void test_paths() {
    check(vrca::shader_input_path("Assets\\Shaders\\A.shader") == "Assets/Shaders/A.shader",
          "portable separators");
    for (const auto value : {"../A.shader", "/A.shader", "C:/A.shader", "a/../../A.shader", "a//b",
                             "a/./b", "a./b", "CON.shader", "a/LPT1.txt"}) {
        reject([&] { (void)vrca::shader_input_path(value); });
    }
    reject([&] { (void)vrca::shader_input_path(std::string("a\0b", 3)); });
}
void test_zip() {
    const auto shader = text("Shader \"Controlled/Original\" { SubShader { Pass {} } }\n");
    const auto source =
        zip({{"Assets/A.shader", shader, 8},
             {"Assets/A.shader.meta", text("guid: 0123456789abcdef0123456789abcdef\n"), 0},
             {"LICENSE", text("Controlled license"), 8}});
    const auto parsed = vrca::decode_shader_archive(source, "zip");
    check(parsed.files.size() == 3 && parsed.files[0].path == "Assets/A.shader" &&
              parsed.files[0].bytes == shader,
          "ZIP stored and deflated source bytes survive exactly");
    check(parsed.source_hash == vrca::sha256(source), "archive provenance is content-bound");
    const auto with_texture =
        zip({{"Assets/A.shader", shader}, {"Assets/Default.png", {0, 1, 2, 3}}});
    const auto source_only = vrca::decode_shader_archive(with_texture, "zip");
    const auto complete = vrca::decode_shader_archive(with_texture, "zip", true);
    check(source_only.files.size() == 1 && complete.files.size() == 2 &&
              complete.files[1].bytes == Bytes({0, 1, 2, 3}),
          "ZIP compiler input retains non-source default texture bytes");
    auto bad = source;
    bad[14] ^= 1;
    reject([&] { (void)vrca::decode_shader_archive(bad, "zip"); });
    bad = source;
    bad.resize(bad.size() - 1);
    reject([&] { (void)vrca::decode_shader_archive(bad, "zip"); });
    for (const auto name : {"../outside.shader", "/outside.shader", "C:/outside.shader"}) {
        const auto hostile = zip({{name, shader}});
        reject([&] { (void)vrca::decode_shader_archive(hostile, "zip"); });
    }
    const auto collision = zip({{"A.shader", shader}, {"a.shader", shader}});
    reject([&] { (void)vrca::decode_shader_archive(collision, "zip"); });
    const auto linked = zip({{"A.shader", text("../outside"), 0, 0120777}});
    reject([&] { (void)vrca::decode_shader_archive(linked, "zip"); });
}
void test_unity_package() {
    const auto shader = text("Shader \"Controlled/Package\" {}\n");
    const std::string guid(32, 'a');
    Bytes tar;
    tar_entry(tar, guid + "/pathname", text("Assets/Shader Folder/Main.shader\n"));
    tar_entry(tar, guid + "/asset", shader);
    tar_entry(tar, guid + "/asset.meta", text("guid: " + guid + '\n'));
    tar_entry(tar, guid + "/preview.png", {1, 2, 3});
    tar.resize(tar.size() + 1024);
    const auto package = compress(tar, MAX_WBITS + 16);
    const auto parsed = vrca::decode_shader_archive(package, "unitypackage");
    check(parsed.files.size() == 2 && parsed.files[0].path == "Assets/Shader Folder/Main.shader" &&
              parsed.files[0].bytes == shader,
          "Unity package GUID layout resolves original logical asset paths without importing "
          "previews");
    Bytes with_texture;
    tar_entry(with_texture, guid + "/pathname", text("Assets/Default.png\n"));
    tar_entry(with_texture, guid + "/asset", {0, 1, 2, 3});
    tar_entry(with_texture, guid + "/asset.meta", text("guid: " + guid + '\n'));
    tar_entry(with_texture, guid + "/preview.png", {4, 5});
    with_texture.resize(with_texture.size() + 1024);
    const auto texture_package = compress(with_texture, MAX_WBITS + 16);
    const auto texture_input = vrca::decode_shader_archive(texture_package, "unitypackage", true);
    check(texture_input.files.size() == 2 && texture_input.files[0].path == "Assets/Default.png" &&
              texture_input.files[0].bytes == Bytes({0, 1, 2, 3}),
          "Unity package compiler input retains assets while excluding package previews");
    auto broken = package;
    broken.back() ^= 1;
    reject([&] { (void)vrca::decode_shader_archive(broken, "unitypackage"); });
    Bytes hostile;
    tar_entry(hostile, guid + "/pathname", text("Assets/../outside.shader"));
    tar_entry(hostile, guid + "/asset", shader);
    hostile.resize(hostile.size() + 1024);
    const auto hostile_package = compress(hostile, MAX_WBITS + 16);
    reject([&] { (void)vrca::decode_shader_archive(hostile_package, "unitypackage"); });
    Bytes link;
    tar_entry(link, "Assets/A.shader", text("outside"), '2');
    link.resize(link.size() + 1024);
    const auto linked_package = compress(link, MAX_WBITS + 16);
    reject([&] { (void)vrca::decode_shader_archive(linked_package, "tar.gz"); });
    auto bad_header = tar;
    bad_header[0] ^= 1;
    const auto bad_package = compress(bad_header, MAX_WBITS + 16);
    reject([&] { (void)vrca::decode_shader_archive(bad_package, "unitypackage"); });
}
void test_directory() {
    Directory directory;
    std::filesystem::create_directories(directory.path / "Includes");
    std::ofstream(directory.path / "Main.shader") << "Shader \"Controlled/Folder\" {}\n";
    std::ofstream(directory.path / "Includes/Common.hlsl") << "float4 value;\n";
    std::ofstream(directory.path / "ignored.png") << "not shader source";
    const auto a = vrca::read_shader_input(directory.path);
    const auto b = vrca::read_shader_input(directory.path);
    check(a.files.size() == 2 && a.source_hash == b.source_hash,
          "directory source snapshots are deterministic and omit unrelated images");
    const auto complete = vrca::read_shader_input(directory.path, true);
    check(complete.files.size() == 3 && complete.source_hash != a.source_hash,
          "compiler dependency snapshots retain unconventional and image dependencies");
    std::ofstream(directory.path / "Includes/Common.hlsl", std::ios::app) << "// changed\n";
    check(vrca::read_shader_input(directory.path).source_hash != a.source_hash,
          "included source changes invalidate directory identity");
    std::error_code error;
    std::filesystem::create_symlink("Main.shader", directory.path / "Linked.shader", error);
    if (!error) {
        reject([&] { (void)vrca::read_shader_input(directory.path); });
    }
}
void test_declarations() {
    const auto shader = vrca::inspect_shader_source(R"source(
// Shader "Wrong/Comment" { Properties {} }
/* Shader "Wrong/Block" {} */
"Shader" "Wrong/Quoted"
Shader "Controlled/Discovery" {
    Properties {
        [HideInInspector] shader_master_label ("Poiyomi 9.8.31", Float) = 0
        [Enum(A, 0, B, 1)] _Mode ("Brackets [ ] and quote \"", Range(0, 1)) = 1
        _Color ("Color", Color) = (1, 0, 0, 1)
        _Texture ("Texture", 2D) = "white" {}
    }
    SubShader { Pass {} }
}
)source");
    check(shader && shader->name == "Controlled/Discovery" && shader->properties.size() == 4 &&
              shader->version_label == "Poiyomi 9.8.31" && shader->properties[1].type == "Range" &&
              shader->properties[1].default_literal == "1" && shader->properties[3].type == "2D",
          "declarations ignore comments, quoted names and drawer punctuation");
    const auto lil = vrca::inspect_shader_source(
        "\xef\xbb\xbfShader \"Hidden/Controlled/LayeredSurface\" { Properties { "
        "_lilToonVersion (\"Version\", Int) = 43 } }");
    check(lil && lil->version_label == "lilToon:43", "lilToon source version and BOM");
    check(!vrca::inspect_shader_source("// Shader \"Comment\" {}\nfloat4 value;"),
          "includes do not fabricate shader declarations");
    reject([] { (void)vrca::inspect_shader_source("Shader unquoted {}"); });
    reject([] { (void)vrca::inspect_shader_source("Shader \"A\" { Properties {"); });
    reject([] { (void)vrca::inspect_shader_source("/* unterminated"); });
    reject([] { (void)vrca::inspect_shader_source(std::string("Shader\0A", 8)); });
    Directory directory;
    std::ofstream(directory.path / "Main.shader") << "Shader \"Controlled/Meta\" {}\n";
    std::ofstream(directory.path / "Main.shader.meta")
        << "fileFormatVersion: 2\nguid: 1234567890abcdef1234567890abcdef\n";
    const auto library = vrca::read_shader_library(directory.path);
    check(library.shaders.size() == 1 &&
              library.shaders[0].guid == "1234567890abcdef1234567890abcdef",
          "source GUID is read from the corresponding meta file");
    std::ofstream(directory.path / "Main.shader.meta", std::ios::app)
        << "guid: 1234567890abcdef1234567890abcdef\n";
    reject([&] { (void)vrca::read_shader_library(directory.path); });
}

void test_editor_compatibility() {
    const std::string original = R"drawer(// Controlled example notice.
public class ThryRGBAPackerDrawer : MaterialPropertyDrawer {
        public ThryRGBAPackerDrawer(string label1, string label2, string colorspace, string alphaIsTransparency) : this(label1, label2, null, null, colorspace, alphaIsTransparency)
        {
            _firstTextureIsRGB = true;
        }

}
)drawer";
    const auto adapted = vrca::restore_legacy_thry_drawers(original);
    check(adapted != original && adapted.starts_with("// Controlled example notice.\n"),
          "recognized drawer receives a compatibility adaptation and retains its notice");
    check(adapted.find("ThryRGBAPackerDrawer(float firstTextureIsRGB") != adapted.npos &&
              adapted.find("_firstTextureIsRGB = firstTextureIsRGB == 1;") != adapted.npos &&
              adapted.find("sRGB == 1 ? \"sRGB\" : \"linear\"") != adapted.npos &&
              adapted.find("IsTextureConfiguration") != adapted.npos,
          "legacy flags and four-channel labels preserve their distinct settings");
    check(vrca::restore_legacy_thry_drawers(adapted) == adapted,
          "compatibility adaptation is idempotent");
    const std::string bom = "\xef\xbb\xbf";
    check(vrca::restore_legacy_thry_drawers(bom + original) == bom + adapted,
          "the original UTF-8 byte-order mark is preserved");
    check(vrca::restore_legacy_thry_drawers(original + original) == original + original,
          "ambiguous drawer declarations are left unchanged");
    check(vrca::restore_legacy_thry_drawers("class DifferentDrawer {}") ==
              "class DifferentDrawer {}",
          "unrelated editor source is unchanged");
    auto unrecognized = original;
    unrecognized.replace(unrecognized.find("_firstTextureIsRGB = true;"),
                         std::string("_firstTextureIsRGB = true;").size(), "ApplyCustomPolicy();");
    check(vrca::restore_legacy_thry_drawers(unrecognized) == unrecognized,
          "unrecognized constructor implementations are preserved");
    std::string windows_original;
    std::string windows_expected;
    for (const char value : original) {
        windows_original += value == '\n' ? "\r\n" : std::string(1, value);
    }
    for (const char value : adapted) {
        windows_expected += value == '\n' ? "\r\n" : std::string(1, value);
    }
    check(vrca::restore_legacy_thry_drawers(windows_original) == windows_expected,
          "Windows line endings are preserved exactly");
    Directory input;
    Directory output;
    const std::string path = "Assets/_PoiyomiShaders/Scripts/ThryEditor/Editor/Drawers.cs";
    std::filesystem::create_directories((input.path / path).parent_path());
    std::ofstream(input.path / path) << original;
    std::ofstream(input.path / "LICENSE.txt") << "Controlled example license\n";
    std::ofstream(input.path / "Main.shader")
        << "Shader \"Controlled/Editor\" { Properties {} SubShader { Pass {} } }\n";
    vrca::Node name_node{.name = "m_Name"};
    vrca::Node props_node{.name = "m_Props"};
    vrca::Node info_node{.name = "m_PropInfo"};
    vrca::Node parsed_node{.name = "m_ParsedForm"};
    vrca::Value name_value{
        .node = &name_node, .kind = vrca::ValueKind::string, .text = "Controlled/Editor"};
    vrca::Value properties{.node = &props_node, .kind = vrca::ValueKind::array};
    vrca::Value info{.node = &info_node, .children = {properties}};
    vrca::Value parsed{.node = &parsed_node, .children = {name_value, info}};
    vrca::Asset shader;
    shader.class_id = 48;
    shader.object.path_id = 37;
    shader.value = vrca::Value{.children = {parsed}};
    vrca::Inventory inventory;
    inventory.source_hash = vrca::sha256(text("controlled-editor-input"));
    inventory.files.emplace_back();
    inventory.files[0].member_path = "CAB-controlled-editor";
    inventory.files[0].assets.push_back(shader);
    const auto plan = vrca::install_shader_inputs(inventory, {input.path}, output.path);
    check(vrca::read_file(input.path / path) == text(original), "source package remains immutable");
    check(vrca::read_file(output.path / path) == text(adapted), "installed drawer is adapted");
    const auto backup =
        "Assets/ShaderInputs/EditorOriginals/" + vrca::sha256(text(original)) + ".cs.txt";
    check(vrca::read_file(output.path / backup) == text(original), "original source is retained");
    check(plan.provenance_json.find(vrca::sha256(text(adapted))) != std::string::npos &&
              plan.provenance_json.find(backup) != std::string::npos,
          "provenance binds both source identities and the retained original");
    Directory collision;
    std::filesystem::create_directories((collision.path / backup).parent_path());
    std::ofstream(collision.path / backup) << "Existing content";
    reject([&] { (void)vrca::install_shader_inputs(inventory, {input.path}, collision.path); });
    check(vrca::read_file(collision.path / backup) == text("Existing content") &&
              vrca::read_file(collision.path / path) == text(original),
          "backup collisions preserve existing content and leave the editor source unadapted");
}

void test_editor_api_compatibility() {
    const std::string prefix = "Assets/Controlled/ThryEditor/Editor/";
    const std::string gradient =
        "class GradientEditor : EditorWindow { private void DiscardChanges() {} "
        "void Reset() { DiscardChanges(); } }";
    const auto renamed = vrca::adapt_thry_editor(prefix + "GradiantEditor.cs", gradient);
    check(renamed.find("DiscardChanges()") == renamed.npos &&
              renamed.find("private void DiscardGradientChanges()") != renamed.npos,
          "gradient reset keeps its private implementation without hiding EditorWindow API");
    const std::string web =
        "class WebHelper { if (request.isHttpError || request.isNetworkError) {} }";
    const auto modern = vrca::adapt_thry_editor(prefix + "HelperWeb.cs", web);
    check(modern.find("UnityWebRequest.Result.ProtocolError") != modern.npos &&
              modern.find("UnityWebRequest.Result.ConnectionError") != modern.npos &&
              modern.find("#else") != modern.npos,
          "web errors retain both original categories and older Unity compatibility");
    const std::string optimizer =
        "class ShaderOptimizer { const bool DEBUG_IF_DEF_REMOVAL = false; }";
    const auto debug = vrca::adapt_thry_editor(prefix + "ShaderOptimizer.cs", optimizer);
    check(debug == "class ShaderOptimizer { static readonly bool DEBUG_IF_DEF_REMOVAL = false; }",
          "debug branches remain disabled without constant unreachable-code diagnostics");
    check(vrca::adapt_thry_editor(prefix + "GradiantEditor.cs", renamed) == renamed &&
              vrca::adapt_thry_editor(prefix + "HelperWeb.cs", modern) == modern &&
              vrca::adapt_thry_editor(prefix + "ShaderOptimizer.cs", debug) == debug,
          "editor API adaptations are idempotent");
    check(vrca::adapt_thry_editor("Assets/Other/ShaderOptimizer.cs", optimizer) == optimizer &&
              vrca::adapt_thry_editor(prefix + "ShaderOptimizer.cs", optimizer + optimizer) ==
                  optimizer + optimizer,
          "unrelated paths and ambiguous bodies remain unchanged");
}
} // namespace
int main() {
    try {
        test_paths();
        test_zip();
        test_unity_package();
        test_directory();
        test_declarations();
        test_editor_compatibility();
        test_editor_api_compatibility();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Shader folder/archive input tests passed\n";
}
