// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using UnityEditor;
using UnityEngine;

public static class VrcaShaderVariantFilterTests
{
    [Serializable]
    private sealed class Audit
    {
        public string schema, guid;
        public bool original_variant_domain_applied, original_programs_verified;
        public int missing_states, source_rows;
    }
    [Serializable]
    private sealed class Report
    {
        public bool passed;
        public int checks;
    }
    private static int checks;
    private static void Check(bool value, string message)
    {
        if (!value)
        {
            throw new InvalidDataException(message);
        }
        ++checks;
    }
    private static void Reject(Action operation)
    {
        bool rejected = false;
        try
        {
            operation();
        }
        catch (InvalidDataException)
        {
            rejected = true;
        }
        Check(rejected, "Missing or malformed shader rules were accepted");
    }
    private static string ShaderSource(string name)
    {
        return "Shader \"" + name + "\" { SubShader { Pass { CGPROGRAM\n" +
               "#pragma vertex vert\n#pragma fragment frag\n" +
               "float4 vert(float4 p : POSITION) : SV_POSITION { return p; }\n" +
               "float4 frag() : SV_Target { return 0; }\nENDCG\n} } }\n";
    }
    private static string Rules(string rows)
    {
        return "{\"schema\":\"vrca.shader-variants\",\"version\":1,\"source_sha256\":\"" +
               new string('c', 64) + "\",\"complete\":false,\"shaders\":[" + rows +
               ("],\"unresolved_shaders\":[{\"path_id\":-790613,\"error\":\"controlled missing " +
                "domain\"}]}");
    }
    public static void Run()
    {
        try
        {
            const string dummy = "Assets/ControlledFilter/Dummy.shader";
            const string real = "Assets/ControlledFilter/Real.shader";
            Directory.CreateDirectory("Assets/ControlledFilter");
            Directory.CreateDirectory("Recovery");
            File.WriteAllText(dummy, "// VRCA recovery dummy: controlled test\n" +
                                         ShaderSource("Controlled/FilterDummy"));
            File.WriteAllText(real, ShaderSource("Controlled/FilterReal"));
            AssetDatabase.Refresh(ImportAssetOptions.ForceSynchronousImport);
            string dummyGuid = AssetDatabase.AssetPathToGUID(dummy);
            string realGuid = AssetDatabase.AssetPathToGUID(real);
            Check(dummyGuid.Length == 32 && realGuid.Length == 32,
                  "Controlled shaders did not import");
            string rules = Rules("");
            File.WriteAllText("Recovery/shader-variants.json", rules);
            VrcaShaderVariantFilter.Begin(new[] { dummy }, "Validation/dummy.jsonl");
            VrcaShaderVariantFilter.Finish();
            string[] lines = File.ReadAllLines("Validation/dummy.jsonl");
            Check(lines.Length == 1, "Dummy audit was omitted or duplicated");
            var audit = JsonUtility.FromJson<Audit>(lines[0]);
            Check(audit.schema == "vrca.dummy-shader-build" && audit.guid == dummyGuid &&
                      !audit.original_variant_domain_applied && !audit.original_programs_verified,
                  "Dummy build was mistaken for original shader verification");
            Check(File.ReadAllText("Recovery/shader-variants.json") == rules,
                  "Unresolved source rules were modified");
            Reject(() => VrcaShaderVariantFilter.Begin(new[] { real },
                                                       "Validation/real-missing.jsonl"));
            Check(!File.Exists("Validation/real-missing.jsonl"),
                  "Rejected source published an audit");
            string row = "{\"guid\":\"" + realGuid +
                         "\",\"name\":\"Controlled/FilterReal\",\"rows\":[" +
                         "{\"subshader\":0,\"pass\":0,\"stage\":0,\"tier\":3,\"keywords\":[]}]}";
            File.WriteAllText("Recovery/shader-variants.json", Rules(row));
            VrcaShaderVariantFilter.Begin(new[] { dummy, real }, "Validation/mixed.jsonl");
            VrcaShaderVariantFilter.Finish();
            var mixed = Array.ConvertAll(File.ReadAllLines("Validation/mixed.jsonl"),
                                         line => JsonUtility.FromJson<Audit>(line));
            Check(mixed.Length == 2 &&
                      Array.Exists(mixed, x => x.schema == "vrca.dummy-shader-build") &&
                      Array.Exists(mixed, x => x.guid == realGuid && x.source_rows == 1 &&
                                               x.missing_states == 1),
                  "Mixed audit lost either dummy status or an uncompiled original variant");
            File.WriteAllText("Recovery/shader-variants.json",
                              Rules(row.Replace("\"tier\":3", "\"tier\":4")));
            Reject(() =>
                       VrcaShaderVariantFilter.Begin(new[] { dummy }, "Validation/invalid.jsonl"));
            File.WriteAllText(
                "passed.json",
                JsonUtility.ToJson(new Report { passed = true, checks = checks }, true));
            EditorApplication.Exit(0);
        }
        catch (Exception error)
        {
            Debug.LogException(error);
            EditorApplication.Exit(1);
        }
    }
}
