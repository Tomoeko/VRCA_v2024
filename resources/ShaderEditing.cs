// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using UnityEditor;

// Restore original property metadata after a reversible material edit. This
// callback cannot grant shader acceptance and never changes program source.
[InitializeOnLoad]
public static class VrcaShaderEditing
{
    public const string ProfilePath = "Assets/Editor/shader-editing-profiles.tsv";
    private const string TemplatePath = "Recovery/shader-editing.json";
    [Serializable] private sealed class Templates { public Entry[] shaders; }
    [Serializable] private sealed class Entry
    {
        public long path_id;
        public string name, body_sha256, properties;
    }
    private sealed class Parts
    {
        public string name;
        public int begin, end;
    }
    private struct Token
    {
        public string text;
        public int begin, end;
        public bool quoted;
    }
    static VrcaShaderEditing()
    {
        Attach();
        EditorApplication.delayCall += Attach;
    }
    private static void Attach()
    {
        foreach (var assembly in AppDomain.CurrentDomain.GetAssemblies())
        {
            var type = assembly.GetType("Thry.ShaderOptimizer", false);
            var field = type == null ? null : type.GetField("RecoverySourceFilter", BindingFlags.Public | BindingFlags.Static);
            if (field == null || field.FieldType != typeof(Func<string, string>)) { continue; }
            if (field.GetValue(null) == null) { field.SetValue(null, new Func<string, string>(Filter)); }
        }
    }
    private static string Hash(string text)
    {
        using (var hash = SHA256.Create())
        { return BitConverter.ToString(hash.ComputeHash(Encoding.UTF8.GetBytes(text))).Replace("-", "").ToLowerInvariant(); }
    }
    private static Token Next(string source, ref int at)
    {
        while (at < source.Length)
        {
            if (char.IsWhiteSpace(source[at]) || source[at] == '\ufeff') { ++at; continue; }
            if (at + 1 < source.Length && source[at] == '/' && source[at + 1] == '/')
            { while (at < source.Length && source[at] != '\n') { ++at; } continue; }
            if (at + 1 < source.Length && source[at] == '/' && source[at + 1] == '*')
            {
                int end = source.IndexOf("*/", at + 2, StringComparison.Ordinal);
                if (end < 0) { throw new InvalidDataException("Unterminated shader comment"); }
                at = end + 2; continue;
            }
            break;
        }
        var result = new Token {begin = at};
        if (at == source.Length) { result.text = ""; result.end = at; return result; }
        char first = source[at++];
        if (first == '"')
        {
            result.quoted = true;
            var value = new StringBuilder();
            bool closed = false;
            while (at < source.Length)
            {
                char next = source[at++];
                if (next == '"') { closed = true; break; }
                if (next == '\\')
                {
                    if (at == source.Length) { break; }
                    next = source[at++];
                    if (next == 'n') { next = '\n'; }
                    else if (next == 'r') { next = '\r'; }
                    else if (next == 't') { next = '\t'; }
                }
                value.Append(next);
            }
            if (!closed) { throw new InvalidDataException("Unterminated shader string"); }
            result.text = value.ToString();
        }
        else if (char.IsLetterOrDigit(first) || first == '_')
        {
            while (at < source.Length && (char.IsLetterOrDigit(source[at]) || source[at] == '_')) { ++at; }
            result.text = source.Substring(result.begin, at - result.begin);
        }
        else { result.text = first.ToString(); }
        result.end = at; return result;
    }
    private static Parts Inspect(string source)
    {
        if (source.Length > 128 * 1024 * 1024) { throw new InvalidDataException("Shader editing source budget"); }
        int at = 0;
        Token token;
        do { token = Next(source, ref at); } while (token.end != token.begin && (token.quoted || token.text != "Shader"));
        if (token.end == token.begin) { return null; }
        var name = Next(source, ref at);
        if (!name.quoted) { throw new InvalidDataException("Shader name is not quoted"); }
        do
        {
            token = Next(source, ref at);
            if (!token.quoted && token.text == "SubShader") { return null; }
        } while (token.end != token.begin && (token.quoted || token.text != "Properties"));
        if (token.end == token.begin) { return null; }
        token = Next(source, ref at);
        if (token.quoted || token.text != "{") { throw new InvalidDataException("Invalid shader Properties block"); }
        int begin = token.end;
        int depth = 1;
        while (depth != 0)
        {
            token = Next(source, ref at);
            if (token.end == token.begin) { throw new InvalidDataException("Unterminated shader Properties block"); }
            if (token.quoted) { continue; }
            if (token.text == "{") { ++depth; }
            if (token.text == "}") { --depth; }
        }
        return new Parts {name = name.text, begin = begin, end = token.begin};
    }
    // Both fingerprints are required: edits to either the upstream property UI
    // or the generated program body must retain their newly generated metadata.
    public static string Restore(string source, string name, string propertiesHash,
        string bodyHash, string properties)
    {
        if (properties == null) { throw new InvalidDataException("Missing shader property template"); }
        var parts = Inspect(source);
        if (parts == null || parts.name != name || Hash(source.Substring(parts.end + 1)) != bodyHash ||
            Hash(source.Substring(parts.begin, parts.end - parts.begin)) != propertiesHash) { return source; }
        const string prefix = "Shader \"Template\" { Properties {";
        var check = Inspect(prefix + properties + "} SubShader {} }");
        if (check == null || check.begin != prefix.Length || check.end != prefix.Length + properties.Length)
        { throw new InvalidDataException("Shader property template escapes its block"); }
        return source.Substring(0, parts.begin) + properties + source.Substring(parts.end);
    }
    private static string ReadBounded(string path, long limit)
    {
        if (new FileInfo(path).Length > limit) { throw new InvalidDataException("Shader editing metadata budget"); }
        return File.ReadAllText(path);
    }
    private static string Filter(string source)
    {
        if (!File.Exists(TemplatePath) || !File.Exists(ProfilePath)) { return source; }
        var templates = UnityEngine.JsonUtility.FromJson<Templates>(ReadBounded(TemplatePath, 8 * 1024 * 1024));
        if (templates == null || templates.shaders == null || templates.shaders.Length > 4096)
        { throw new InvalidDataException("Invalid shader editing templates"); }
        var profiles = new Dictionary<long, string>();
        var lines = ReadBounded(ProfilePath, 1024 * 1024).Split(new[] {'\n'}, StringSplitOptions.RemoveEmptyEntries);
        if (lines.Length == 0 || lines[0] != "vrca.shader-editing-profiles\t1" || lines.Length > 4097)
        { throw new InvalidDataException("Invalid shader editing profiles"); }
        for (int index = 1; index < lines.Length; ++index)
        {
            var fields = lines[index].Split('\t');
            if (fields.Length != 2 || !long.TryParse(fields[0], NumberStyles.Integer, CultureInfo.InvariantCulture, out long id) ||
                fields[1].Length != 64 || Array.Exists(fields[1].ToCharArray(), c => "0123456789abcdef".IndexOf(c) < 0) || profiles.ContainsKey(id))
            { throw new InvalidDataException("Malformed shader editing profile"); }
            profiles.Add(id, fields[1]);
        }
        var parts = Inspect(source);
        if (parts == null) { return source; }
        Entry selected = null;
        foreach (var entry in templates.shaders)
        {
            if (entry.name != parts.name) { continue; }
            if (selected != null) { throw new InvalidDataException("Ambiguous shader editing template"); }
            selected = entry;
        }
        if (selected == null || !profiles.TryGetValue(selected.path_id, out string propertyHash)) { return source; }
        return Restore(source, selected.name, propertyHash, selected.body_sha256, selected.properties);
    }
}
