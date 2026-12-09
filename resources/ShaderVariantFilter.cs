// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Rendering;
using UnityEngine;
using UnityEngine.Rendering;

// Restricts generated combinations to the stored source domain. It does not
// remove source rows from the independent native byte-comparison ledger.
public sealed class VrcaShaderVariantFilter : IPreprocessShaders
{
    [Serializable]
    private sealed class RulesFile
    {
        public string schema;
        public int version;
        public string source_sha256;
        public ShaderRule[] shaders;
    }
    [Serializable]
    private sealed class ShaderRule
    {
        public string guid;
        public string name;
        public VariantRule[] rows;
    }
    [Serializable]
    private sealed class VariantRule
    {
        public int subshader;
        public int pass;
        public int stage;
        public int tier;
        public string[] keywords;
    }
    [Serializable]
    private sealed class Audit
    {
        public string schema = "vrca.shader-filter";
        public int version = 1;
        public string source_sha256;
        public string guid;
        public string shader;
        public int subshader;
        public int pass;
        public int stage;
        public int source_rows;
        public int source_states;
        public int input_rows;
        public int kept_rows;
        public int removed_rows;
        public int missing_states;
        public string[] missing_keys;
    }
    private sealed class Domain
    {
        public readonly HashSet<string>[] allowed = NewSets();
        public readonly HashSet<string>[] seen = NewSets();
        public readonly Audit audit = new Audit();

        private static HashSet<string>[] NewSets()
        {
            return Enumerable.Range(0, 4).Select(_ => new HashSet<string>(StringComparer.Ordinal)).ToArray();
        }
        public bool Keep(string key, int tier)
        {
            if (allowed[3].Contains(key))
            {
                seen[3].Add(key);
                return true;
            }
            if (allowed[tier].Contains(key))
            {
                seen[tier].Add(key);
                return true;
            }
            return false;
        }
    }
    private sealed class ShaderDomain
    {
        public string name;
        public readonly Dictionary<(int subshader, int pass, int stage), Domain> groups =
            new Dictionary<(int, int, int), Domain>();
    }
    private static Dictionary<string, ShaderDomain> shaders;
    private static HashSet<string> dummyShaders;
    private static HashSet<string> requested;
    private static HashSet<string> requestedDummies;
    private static StreamWriter report;

    public int callbackOrder => int.MaxValue;

    public static bool IsRecoveryDummy(string path)
    {
        using (var input = new StreamReader(path))
        {
            string firstLine = input.ReadLine();
            return firstLine != null && firstLine.StartsWith("// VRCA recovery dummy:", StringComparison.Ordinal);
        }
    }

    private static string Key(string[] keywords)
    {
        if (keywords == null || keywords.Any(keyword => string.IsNullOrEmpty(keyword) || keyword.IndexOf('\u001f') >= 0))
        {
            throw new InvalidDataException("Invalid shader keyword rule");
        }
        var ordered = (string[])keywords.Clone();
        Array.Sort(ordered, StringComparer.Ordinal);
        if (ordered.Distinct(StringComparer.Ordinal).Count() != ordered.Length)
        {
            throw new InvalidDataException("Repeated shader keyword in a rule");
        }
        return string.Join("\u001f", ordered);
    }
    private static void Load()
    {
        if (shaders != null)
        {
            return;
        }
        var loaded = new Dictionary<string, ShaderDomain>(StringComparer.Ordinal);
        dummyShaders = new HashSet<string>(StringComparer.Ordinal);
        const string path = "Recovery/shader-variants.json";
        if (!File.Exists(path))
        {
            shaders = loaded;
            return;
        }
        if (new FileInfo(path).Length > 64 * 1024 * 1024)
        {
            throw new InvalidDataException("Recovered shader rule file exceeds 64 MiB");
        }
        RulesFile rules = JsonUtility.FromJson<RulesFile>(File.ReadAllText(path));
        if (rules == null || rules.schema != "vrca.shader-variants" || rules.version != 1 ||
            rules.shaders == null || rules.source_sha256 == null || rules.source_sha256.Length != 64)
        {
            throw new InvalidDataException("Unsupported recovered shader variant rules");
        }
        foreach (ShaderRule shader in rules.shaders)
        {
            if (shader.guid == null || shader.guid.Length != 32 || shader.rows == null ||
                string.IsNullOrEmpty(shader.name) || loaded.ContainsKey(shader.guid))
            {
                throw new InvalidDataException("Invalid recovered shader identity");
            }
            var domain = new ShaderDomain {name = shader.name};
            foreach (VariantRule row in shader.rows)
            {
                if (row.subshader < 0 || row.pass < 0 || row.stage < 0 || row.stage > 5 || row.tier < 0 || row.tier > 3)
                {
                    throw new InvalidDataException("Invalid shader stage or tier rule");
                }
                var identity = (row.subshader, row.pass, row.stage);
                if (!domain.groups.TryGetValue(identity, out Domain group))
                {
                    group = new Domain();
                    group.audit.source_sha256 = rules.source_sha256;
                    group.audit.guid = shader.guid;
                    group.audit.shader = shader.name;
                    group.audit.subshader = row.subshader;
                    group.audit.pass = row.pass;
                    group.audit.stage = row.stage;
                    domain.groups.Add(identity, group);
                }
                ++group.audit.source_rows;
                group.allowed[row.tier].Add(Key(row.keywords));
            }
            foreach (Domain group in domain.groups.Values)
            {
                group.audit.source_states = group.allowed.Sum(set => set.Count);
                if (group.allowed[3].Count != 0 && group.allowed.Take(3).Any(set => set.Count != 0))
                {
                    throw new InvalidDataException("Mixed generic and specific shader tier domains");
                }
            }
            loaded.Add(shader.guid, domain);
            string sourcePath = AssetDatabase.GUIDToAssetPath(shader.guid);
            if (!string.IsNullOrEmpty(sourcePath) && File.Exists(sourcePath))
            {
                if (IsRecoveryDummy(sourcePath))
                {
                    dummyShaders.Add(shader.guid);
                }
            }
        }
        shaders = loaded;
    }
    public static void Begin(string[] paths, string reportPath)
    {
        if (report != null)
        {
            throw new InvalidDataException("A shader build audit is already active");
        }
        // A validation project may have replaced dummies with candidate sources.
        shaders = null;
        Load();
        if (!File.Exists("Recovery/shader-variants.json") || report != null)
        {
            throw new InvalidDataException("Shader rules are unavailable or a build audit is already active");
        }
        requested = new HashSet<string>(paths.Select(AssetDatabase.AssetPathToGUID), StringComparer.Ordinal);
        requestedDummies = new HashSet<string>(paths.Where(IsRecoveryDummy)
            .Select(AssetDatabase.AssetPathToGUID), StringComparer.Ordinal);
        dummyShaders.UnionWith(requestedDummies);
        requested.ExceptWith(requestedDummies);
        foreach (string guid in requested)
        {
            if (!shaders.ContainsKey(guid))
            {
                throw new InvalidDataException("A recovered shader has no original variant rules");
            }
            foreach (Domain group in shaders[guid].groups.Values)
            {
                group.audit.input_rows = 0;
                group.audit.kept_rows = 0;
                group.audit.removed_rows = 0;
                foreach (HashSet<string> seen in group.seen)
                {
                    seen.Clear();
                }
            }
        }
        Directory.CreateDirectory(Path.GetDirectoryName(reportPath));
        report = new StreamWriter(File.Open(reportPath, FileMode.CreateNew, FileAccess.Write));
    }
    public static void Finish()
    {
        if (report == null)
        {
            return;
        }
        try
        {
            foreach (string guid in requestedDummies.OrderBy(value => value, StringComparer.Ordinal))
            {
                report.WriteLine("{\"schema\":\"vrca.dummy-shader-build\",\"version\":1,\"guid\":\"" + guid +
                    "\",\"original_variant_domain_applied\":false,\"original_programs_verified\":false}");
            }
            foreach (string guid in requested.OrderBy(value => value, StringComparer.Ordinal))
            {
                foreach (var pair in shaders[guid].groups.OrderBy(value => value.Key))
                {
                    Domain group = pair.Value;
                    var missing = new List<string>();
                    for (int tier = 0; tier < 4; ++tier)
                    {
                        foreach (string key in group.allowed[tier].Except(group.seen[tier]).OrderBy(value => value, StringComparer.Ordinal))
                        {
                            missing.Add(tier + ":" + key);
                        }
                    }
                    group.audit.missing_states = missing.Count;
                    group.audit.missing_keys = missing.ToArray();
                    report.WriteLine(JsonUtility.ToJson(group.audit));
                }
            }
        }
        finally
        {
            report.Dispose();
            report = null;
            requested = null;
            requestedDummies = null;
        }
    }
    private static int Stage(ShaderType type)
    {
        switch (type)
        {
            case ShaderType.Vertex: return 0;
            case ShaderType.Fragment: return 1;
            case ShaderType.Geometry: return 2;
            case ShaderType.Hull: return 3;
            case ShaderType.Domain: return 4;
            case ShaderType.RayTracing: return 5;
            default: throw new InvalidDataException("Unsupported shader stage in recovered build");
        }
    }
    private static int Tier(GraphicsTier tier)
    {
        switch (tier)
        {
            case GraphicsTier.Tier1: return 0;
            case GraphicsTier.Tier2: return 1;
            case GraphicsTier.Tier3: return 2;
            default: throw new InvalidDataException("Unsupported graphics tier");
        }
    }
    public void OnProcessShader(Shader shader, ShaderSnippetData snippet, IList<ShaderCompilerData> data)
    {
        Load();
        string guid = AssetDatabase.AssetPathToGUID(AssetDatabase.GetAssetPath(shader));
        if (dummyShaders.Contains(guid))
        {
            return;
        }
        if (!shaders.TryGetValue(guid, out ShaderDomain domain))
        {
            return;
        }
        if (shader.name != domain.name)
        {
            throw new InvalidDataException("Recovered shader identity changed");
        }
        var identity = (checked((int)snippet.pass.SubshaderIndex), checked((int)snippet.pass.PassIndex), Stage(snippet.shaderType));
        domain.groups.TryGetValue(identity, out Domain group);
        for (int i = data.Count - 1; i >= 0; --i)
        {
            ShaderCompilerData row = data[i];
            if (row.buildTarget != BuildTarget.StandaloneWindows64 || row.shaderCompilerPlatform != ShaderCompilerPlatform.D3D)
            {
                continue;
            }
            string key = Key(row.shaderKeywordSet.GetShaderKeywords().Select(keyword => keyword.name).ToArray());
            if (group != null)
            {
                ++group.audit.input_rows;
            }
            if (group != null && group.Keep(key, Tier(row.graphicsTier)))
            {
                ++group.audit.kept_rows;
            }
            else
            {
                data.RemoveAt(i);
                if (group != null)
                {
                    ++group.audit.removed_rows;
                }
            }
        }
    }
}
