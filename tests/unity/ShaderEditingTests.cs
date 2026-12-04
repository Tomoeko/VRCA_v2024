// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Security.Cryptography;
using System.Text;

public static class VrcaShaderEditingTests
{
    private static string Hash(string text)
    {
        using (var hash = SHA256.Create())
        { return BitConverter.ToString(hash.ComputeHash(Encoding.UTF8.GetBytes(text))).Replace("-", "").ToLowerInvariant(); }
    }
    private static void Check(bool condition, string message)
    {
        if (!condition) { throw new InvalidDataException(message); }
    }
    private static void Reject(Action operation)
    {
        bool rejected = false;
        try { operation(); }
        catch (InvalidDataException) { rejected = true; }
        Check(rejected, "Invalid shader metadata was accepted");
    }
    public static void Run()
    {
        const string prefix = "/* Shader \"Fake\" {} */ Shader \"Controlled\" { Properties {";
        const string properties = "\n// } is a comment\n _Texture (\"brace } and \\\"quote\\\"\", 2D) = \"\" {}\n _Amount (\"\", Float) = 1\n";
        const string suffix = "\nCGINCLUDE\nfloat4 untouched() { return 1; }\nENDCG\nSubShader { Pass {} } }";
        const string replacement = "\n _Amount (\"Original\r\nDescription\", Float) = -0\n";
        string source = prefix + properties + "}" + suffix;
        string propertyHash = Hash(properties);
        string bodyHash = Hash(suffix);
        string result = VrcaShaderEditing.Restore(source, "Controlled", propertyHash, bodyHash, replacement);
        Check(result == prefix + replacement + "}" + suffix, "Restoration changed shader identity or program source");
        Check(VrcaShaderEditing.Restore(source, "Wrong", propertyHash, bodyHash, replacement) == source, "Wrong shader identity accepted");
        Check(VrcaShaderEditing.Restore(source + "\n", "Controlled", propertyHash, bodyHash, replacement) == source + "\n", "Edited shader body accepted");
        string edited = prefix + properties.Replace("Amount", "UserLabel") + "}" + suffix;
        Check(VrcaShaderEditing.Restore(edited, "Controlled", propertyHash, bodyHash, replacement) == edited, "User property edits were overwritten");
        Check(VrcaShaderEditing.Restore(result, "Controlled", propertyHash, bodyHash, replacement) == result, "Restoration is not idempotent");
        Reject(() => VrcaShaderEditing.Restore(source, "Controlled", propertyHash, bodyHash, "} SubShader {} Properties {"));
        Reject(() => VrcaShaderEditing.Restore(source, "Controlled", propertyHash, bodyHash, "_X (\"unterminated"));
        Reject(() => VrcaShaderEditing.Restore("/* unclosed", "Controlled", propertyHash, bodyHash, replacement));
        File.WriteAllText("passed.json", "{\"checks\":8,\"passed\":true}\n");
    }
}
