// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_editor.hpp"

namespace vrca {
namespace {
std::string line_endings(std::string_view source, std::string_view newline) {
    std::string result;
    for (const char value : source) {
        if (value == '\n') {
            result += newline;
        } else {
            result += value;
        }
    }
    return result;
}
} // namespace

std::string restore_legacy_thry_drawers(std::string_view source) {
    constexpr std::string_view declaration =
        "public class ThryRGBAPackerDrawer : MaterialPropertyDrawer";
    const auto type = source.find(declaration);
    if (type == source.npos || source.find(declaration, type + declaration.size()) != source.npos ||
        source.find("ThryRGBAPackerDrawer(float firstTextureIsRGB") != source.npos) {
        return std::string(source);
    }
    constexpr std::string_view current =
        R"thry(        public ThryRGBAPackerDrawer(string label1, string label2, string colorspace, string alphaIsTransparency) : this(label1, label2, null, null, colorspace, alphaIsTransparency)
        {
            _firstTextureIsRGB = true;
        }

)thry";
    // Historical numeric flags are RGB-first and sRGB, not transparency. Keep
    // current RGB/alpha configuration and distinguish legacy four-channel labels.
    constexpr std::string_view compatible =
        R"thry(        private static bool IsTextureConfiguration(string colorspace, string alphaIsTransparency)
        {
            return (string.Equals(colorspace, "linear", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(colorspace, "sRGB", StringComparison.OrdinalIgnoreCase)) &&
                   (string.Equals(alphaIsTransparency, "true", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(alphaIsTransparency, "false", StringComparison.OrdinalIgnoreCase));
        }

        // Older shaders use four channel labels; newer shaders use RGB/alpha
        // labels followed by color-space and transparency settings.
        public ThryRGBAPackerDrawer(string label1, string label2, string colorspace, string alphaIsTransparency)
            : this(label1, label2,
                IsTextureConfiguration(colorspace, alphaIsTransparency) ? null : colorspace,
                IsTextureConfiguration(colorspace, alphaIsTransparency) ? null : alphaIsTransparency,
                IsTextureConfiguration(colorspace, alphaIsTransparency) ? colorspace : "linear",
                IsTextureConfiguration(colorspace, alphaIsTransparency) ? alphaIsTransparency : "false")
        {
            _firstTextureIsRGB = IsTextureConfiguration(colorspace, alphaIsTransparency);
        }

        public ThryRGBAPackerDrawer(string label1, string label2, string label3, string label4, float sRGB)
            : this(label1, label2, label3, label4, sRGB == 1 ? "sRGB" : "linear", "false") { }

        public ThryRGBAPackerDrawer(string label1, string label2, float sRGB)
            : this(label1, label2, null, null, sRGB) { }

        public ThryRGBAPackerDrawer(string label1, string label2, string label3, float sRGB)
            : this(label1, label2, label3, null, sRGB) { }

        public ThryRGBAPackerDrawer(string label1, string label2)
            : this(label1, label2, null, null, 0f) { }

        public ThryRGBAPackerDrawer(string label1, string label2, string label3)
            : this(label1, label2, label3, null, 0f) { }

        public ThryRGBAPackerDrawer(float firstTextureIsRGB, string label1, string label2)
            : this(firstTextureIsRGB, label1, label2, 0f) { }

        // Legacy numeric flags mean RGB-first and sRGB, respectively. Unity
        // supplies numeric ShaderLab drawer arguments as floats.
        public ThryRGBAPackerDrawer(float firstTextureIsRGB, string label1, string label2, float sRGB)
            : this(label1, label2, null, null, sRGB)
        {
            _firstTextureIsRGB = firstTextureIsRGB == 1;
        }

)thry";
    const auto newline = source.find("\r\n") == source.npos ? "\n" : "\r\n";
    const auto expected = line_endings(current, newline);
    const auto position = source.find(expected);
    if (position == source.npos ||
        source.find(expected, position + expected.size()) != source.npos) {
        return std::string(source);
    }
    std::string result(source);
    result.replace(position, expected.size(), line_endings(compatible, newline));
    return result;
}

std::string adapt_thry_editor(std::string_view path, std::string_view source) {
    if (path.find("/ThryEditor/Editor/") == path.npos) {
        return std::string(source);
    }
    if (path.ends_with("/Drawers.cs")) {
        return restore_legacy_thry_drawers(source);
    }
    std::string result(source);
    const auto replace_once = [&](std::string_view before, std::string_view after) {
        const auto position = result.find(before);
        if (position != result.npos &&
            result.find(before, position + before.size()) == result.npos) {
            result.replace(position, before.size(), after);
        }
    };
    if (path.ends_with("/GradiantEditor.cs") &&
        source.find("class GradientEditor : EditorWindow") != source.npos &&
        source.find("private void DiscardChanges()") != source.npos) {
        const std::string_view method = "DiscardChanges()";
        const auto first = result.find(method);
        const auto second = result.find(method, first + method.size());
        if (second != result.npos && result.find(method, second + method.size()) == result.npos &&
            result.find("DiscardGradientChanges") == result.npos) {
            result.replace(second, method.size(), "DiscardGradientChanges()");
            result.replace(first, method.size(), "DiscardGradientChanges()");
        }
    } else if (path.ends_with("/HelperWeb.cs") && source.find("class WebHelper") != source.npos &&
               source.find("request.result == UnityWebRequest.Result.ProtocolError") ==
                   source.npos) {
        constexpr std::string_view predicate = "if (request.isHttpError || request.isNetworkError)";
        constexpr std::string_view compatible =
            "#if UNITY_2020_2_OR_NEWER\n"
            "                    if (request.result == UnityWebRequest.Result.ProtocolError ||\n"
            "                        request.result == UnityWebRequest.Result.ConnectionError)\n"
            "#else\n"
            "                    if (request.isHttpError || request.isNetworkError)\n"
            "#endif";
        replace_once(predicate,
                     line_endings(compatible, source.find("\r\n") == source.npos ? "\n" : "\r\n"));
    } else if (path.ends_with("/ShaderOptimizer.cs") &&
               source.find("class ShaderOptimizer") != source.npos) {
        replace_once("const bool DEBUG_IF_DEF_REMOVAL = false;",
                     "static readonly bool DEBUG_IF_DEF_REMOVAL = false;");
    }
    return result;
}
} // namespace vrca
