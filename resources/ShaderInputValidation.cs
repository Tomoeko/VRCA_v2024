// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using UnityEditor;
using UnityEngine;

// Compiles supplied sources in an isolated recovery validation project. The
// CLI still decides acceptance by comparing every original released container.
public static class VrcaShaderInputValidation
{
    [Serializable] private sealed class Request
    {
        public string source_sha256;
        public string[] library_roots;
        public Root[] source_roots;
    }
    [Serializable] private sealed class Root
    {
        public string target_guid, asset_path, name;
        public long path_id;
    }
    [Serializable] private sealed class Preparation { public PreparationRoot[] roots; }
    [Serializable] private sealed class PreparationRoot
    {
        public string target_guid, name, asset_path, material_path, keywords, material_guid;
        public long path_id;
        public bool requires_lock;
    }
    [Serializable] private sealed class Rules
    {
        public string schema, source_sha256;
        public int version;
        public Rule[] shaders;
    }
    [Serializable] private sealed class Rule
    {
        public string guid, name;
        public long path_id;
        public Variant[] rows;
    }
    [Serializable] private sealed class Variant
    {
        public int subshader, pass, stage, tier, ordinal;
        public string[] keywords;
    }
    private static string Hash(byte[] bytes)
    {
        using (var digest = SHA256.Create())
        { return BitConverter.ToString(digest.ComputeHash(bytes)).Replace("-", "").ToLowerInvariant(); }
    }
    private static string HashFile(string path) { return Hash(File.ReadAllBytes(path)); }
    private static void ValidatePath(string path)
    {
        if (!path.StartsWith("Assets/", StringComparison.Ordinal) ||
            path.Split('/').Any(part => part.Length == 0 || part == "." || part == "..") ||
            path.IndexOfAny(new[] {'\\', '\t', '\r', '\n', '\0', ':'}) >= 0)
        { throw new InvalidDataException("Invalid shader snapshot path: " + path); }
        string at = path;
        while (!string.IsNullOrEmpty(at))
        {
            if ((File.GetAttributes(at) & FileAttributes.ReparsePoint) != 0)
            { throw new InvalidDataException("Linked shader snapshot input: " + path); }
            at = Path.GetDirectoryName(at);
        }
    }
    private static SortedDictionary<string, byte[]> Snapshot(Request request)
    {
        var paths = new HashSet<string>(StringComparer.Ordinal);
        foreach (string root in request.library_roots.Concat(request.source_roots.Select(value => value.asset_path)))
        {
            // Unity removes orphaned metadata from source-only snapshots. It
            // cannot affect compilation when its referenced asset is absent.
            if (root.EndsWith(".meta", StringComparison.Ordinal) &&
                !File.Exists(root) && !File.Exists(root.Substring(0, root.Length - 5)) &&
                !Directory.Exists(root.Substring(0, root.Length - 5))) { continue; }
            ValidatePath(root);
            if (root.EndsWith(".meta", StringComparison.Ordinal))
            {
                string asset = root.Substring(0, root.Length - 5);
                if (File.Exists(asset)) { ValidatePath(asset); paths.Add(asset); }
            }
            var files = Directory.Exists(root) ? Directory.GetFiles(root, "*", SearchOption.AllDirectories) : new[] {root};
            foreach (string file in files)
            {
                string path = file.Replace('\\', '/');
                ValidatePath(path);
                // Retain the complete explicitly supplied library, including
                // Editor resources and unconventional include extensions.
                paths.Add(path);
            }
            string parent = root;
            while (!string.IsNullOrEmpty(parent) && parent != "Assets")
            {
                if (File.Exists(parent + ".meta")) { paths.Add(parent + ".meta"); }
                parent = Path.GetDirectoryName(parent).Replace('\\', '/');
            }
        }
        // Include the importer's actual dependencies, including unconventional
        // include extensions, generated settings, textures and their metas.
        foreach (string dependency in AssetDatabase.GetDependencies(request.source_roots.Select(value => value.asset_path).ToArray(), true))
        {
            if (dependency.StartsWith("Packages/", StringComparison.Ordinal))
            { throw new InvalidDataException("Shader package dependency must be supplied explicitly: " + dependency); }
            if (!dependency.StartsWith("Assets/", StringComparison.Ordinal)) { continue; }
            ValidatePath(dependency);
            if (!File.Exists(dependency)) { continue; }
            paths.Add(dependency);
            string parent = dependency;
            while (!string.IsNullOrEmpty(parent) && parent != "Assets")
            {
                if (File.Exists(parent + ".meta")) { paths.Add(parent + ".meta"); }
                parent = Path.GetDirectoryName(parent).Replace('\\', '/');
            }
        }
        var snapshot = new SortedDictionary<string, byte[]>(StringComparer.Ordinal);
        var portableNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long total = 0;
        foreach (string path in paths)
        {
            ValidatePath(path);
            long length = new FileInfo(path).Length;
            total += length;
            if (length > 128L * 1024 * 1024 || total > 1024L * 1024 * 1024 ||
                snapshot.Count >= 65500 || !portableNames.Add(path))
            { throw new InvalidDataException("Shader snapshot budget or path collision"); }
            snapshot.Add(path, File.ReadAllBytes(path));
        }
        return snapshot;
    }
    private static string CompilerIdentity()
    {
        string includes = Path.Combine(EditorApplication.applicationContentsPath, "CGIncludes");
        var rows = Directory.GetFiles(includes, "*", SearchOption.AllDirectories)
            .OrderBy(path => path, StringComparer.Ordinal)
            .Select(path => path.Substring(includes.Length + 1).Replace('\\', '/') + "\t" + HashFile(path) + "\n");
        string compiler = Path.Combine(EditorApplication.applicationContentsPath, "Tools/UnityShaderCompiler");
        if (!File.Exists(compiler)) { compiler += ".exe"; }
        return "Unity " + Application.unityVersion + "; StandaloneWindows64 D3D11; compiler=" +
            HashFile(compiler) + "; CGIncludes=" + Hash(Encoding.UTF8.GetBytes(string.Concat(rows)));
    }
    public static void Prepare()
    {
        var plan = JsonUtility.FromJson<Preparation>(File.ReadAllText("Recovery/shader-input-plan.json"));
        if (plan == null || plan.roots == null || plan.roots.Length == 0)
        { throw new InvalidDataException("Supplied shader preparation plan is missing"); }
        // Lock optimizers bake colors according to the active project color
        // space. Apply the pinned Windows SDK settings before generating code.
        VrcaShaderValidation.ConfigureWindowsPlayer();
        using (var output = new StreamWriter(File.Open("Recovery/shader-selected.tsv", FileMode.CreateNew, FileAccess.Write), new UTF8Encoding(false)))
        {
            output.NewLine = "\n";
            output.WriteLine("vrca.shader-selected\t1");
            foreach (var root in plan.roots)
            {
                ValidatePath(root.asset_path);
                var shader = AssetDatabase.LoadAssetAtPath<Shader>(root.asset_path);
                if (shader == null || VrcaShaderVariantFilter.IsRecoveryDummy(root.asset_path))
                { throw new InvalidDataException("Supplied candidate shader is unavailable: " + root.asset_path); }
                string selected = root.asset_path;
                if (root.requires_lock)
                {
                    ValidatePath(root.material_path);
                    var material = AssetDatabase.LoadAssetAtPath<Material>(root.material_path);
                    if (material == null || AssetDatabase.AssetPathToGUID(root.material_path) != root.material_guid)
                    { throw new InvalidDataException("Original locked-material identity is unavailable"); }
                    var optimizer = AppDomain.CurrentDomain.GetAssemblies().Select(assembly => assembly.GetType("Thry.ShaderOptimizer", false)).FirstOrDefault(type => type != null);
                    var config = AppDomain.CurrentDomain.GetAssemblies().Select(assembly => assembly.GetType("Thry.Config", false)).FirstOrDefault(type => type != null);
                    if (optimizer == null || config == null) { throw new InvalidDataException("Supplied Poiyomi optimizer Editor assembly is unavailable"); }
                    var singleton = config.GetProperty("Singleton", BindingFlags.Public | BindingFlags.Static);
                    var keywordFix = config.GetField("fixKeywordsWhenLocking", BindingFlags.Public | BindingFlags.Instance);
                    var lockMethod = optimizer.GetMethods(BindingFlags.Public | BindingFlags.Static)
                        .SingleOrDefault(method => method.Name == "SetLockedForAllMaterials" && method.GetParameters().Length == 6);
                    if (singleton == null || keywordFix == null || lockMethod == null)
                    { throw new InvalidDataException("Supplied optimizer API is unsupported"); }
                    keywordFix.SetValue(singleton.GetValue(null), false);
                    material.shader = shader;
                    material.shaderKeywords = root.keywords.Split(new[] {' '}, StringSplitOptions.RemoveEmptyEntries);
                    material.SetFloat("_ShaderOptimizerEnabled", 0);
                    EditorUtility.SetDirty(material); AssetDatabase.SaveAssets();
                    var success = lockMethod.Invoke(null, new object[] {new[] {material}, 1, false, false, false, null});
                    if (!(success is bool) || !(bool)success) { throw new InvalidDataException("Supplied optimizer failed for " + root.path_id); }
                    AssetDatabase.SaveAssets(); AssetDatabase.Refresh();
                    var candidates = Directory.GetFiles("Assets/ShaderInputMaterials", "*.shader", SearchOption.AllDirectories)
                        .Where(path => { var value = AssetDatabase.LoadAssetAtPath<Shader>(path); return value != null && value.name.StartsWith("Hidden/Locked/", StringComparison.Ordinal) && value.name.EndsWith("/" + root.material_guid, StringComparison.Ordinal); }).ToArray();
                    if (candidates.Length == 1) { selected = candidates[0].Replace('\\', '/'); }
                    else
                    {
                        // The official optimizer may reuse a shader for equal materials.
                        selected = AssetDatabase.GetAssetPath(material.shader);
                        if (!selected.StartsWith("Assets/ShaderInputMaterials/", StringComparison.Ordinal))
                        { throw new InvalidDataException("Generated locked shader cannot be identified uniquely"); }
                    }
                }
                ValidatePath(selected);
                output.WriteLine(root.path_id + "\t" + selected);
            }
        }
    }
    public static void Build()
    {
        var request = JsonUtility.FromJson<Request>(File.ReadAllText("Recovery/shader-source-request.json"));
        if (request == null || request.source_roots == null || request.source_roots.Length == 0 || request.library_roots == null)
        { throw new InvalidDataException("No supplied shader source request"); }
        string[] paths = request.source_roots.Select(value => value.asset_path).ToArray();
        if (paths.Distinct(StringComparer.OrdinalIgnoreCase).Count() != paths.Length ||
            request.source_roots.Select(value => value.target_guid).Distinct().Count() != paths.Length)
        { throw new InvalidDataException("Repeated shader source root or target"); }
        foreach (var root in request.source_roots)
        {
            ValidatePath(root.asset_path);
            AssetDatabase.ImportAsset(root.asset_path, ImportAssetOptions.ForceUpdate |
                ImportAssetOptions.ForceSynchronousImport | ImportAssetOptions.DontDownloadFromCacheServer);
            var shader = AssetDatabase.LoadAssetAtPath<Shader>(root.asset_path);
            if (shader == null || shader.name != root.name || VrcaShaderVariantFilter.IsRecoveryDummy(root.asset_path))
            { throw new InvalidDataException("Invalid supplied shader source: " + root.asset_path); }
        }
        VrcaShaderValidation.ConfigureWindowsPlayer();
        var graphics = new SerializedObject(AssetDatabase.LoadAllAssetsAtPath("ProjectSettings/GraphicsSettings.asset")[0]);
        var included = graphics.FindProperty("m_AlwaysIncludedShaders"); included.arraySize = paths.Length;
        for (int i = 0; i < paths.Length; ++i)
        { included.GetArrayElementAtIndex(i).objectReferenceValue = AssetDatabase.LoadAssetAtPath<Shader>(paths[i]); }
        graphics.ApplyModifiedPropertiesWithoutUndo(); AssetDatabase.SaveAssets();
        var before = Snapshot(request);
        string compilerIdentity = CompilerIdentity();
        string destination = "ShaderInputBundles";
        const string option = "-vrcaShaderOutput=";
        var options = Environment.GetCommandLineArgs().Where(value => value.StartsWith(option, StringComparison.Ordinal)).ToArray();
        if (options.Length > 1) { throw new ArgumentException("Repeated shader output option"); }
        if (options.Length == 1) { destination = options[0].Substring(option.Length); }
        if (string.IsNullOrEmpty(destination) || Directory.Exists(destination) || File.Exists(destination))
        { throw new IOException("Invalid or existing shader evidence destination"); }
        var rulesText = File.ReadAllText("Recovery/shader-variants.json");
        var rules = JsonUtility.FromJson<Rules>(rulesText);
        if (rules.source_sha256 != request.source_sha256) { throw new InvalidDataException("Source identity mismatch"); }
        foreach (var root in request.source_roots)
        {
            var rule = rules.shaders.Single(value => value.path_id == root.path_id && value.name == root.name);
            rule.guid = AssetDatabase.AssetPathToGUID(root.asset_path);
        }
        Directory.CreateDirectory(destination);
        try
        {
            File.WriteAllText("Recovery/shader-variants.json", JsonUtility.ToJson(rules));
            VrcaShaderVariantFilter.Begin(paths, "Validation/" + Path.GetFileName(destination) + "-variants.jsonl");
            try
            {
                var build = new AssetBundleBuild {assetBundleName = "shaders", assetNames = paths,
                    addressableNames = request.source_roots.Select(value => "Assets/Recovered/Shader/" + value.path_id + ".shader").ToArray()};
                if (BuildPipeline.BuildAssetBundles(destination, new[] {build}, BuildAssetBundleOptions.ForceRebuildAssetBundle,
                    BuildTarget.StandaloneWindows64) == null) { throw new InvalidDataException("Supplied source compilation failed"); }
            }
            finally { VrcaShaderVariantFilter.Finish(); }
        }
        finally { File.WriteAllText("Recovery/shader-variants.json", rulesText); }
        var after = Snapshot(request);
        if (before.Count != after.Count || CompilerIdentity() != compilerIdentity ||
            before.Any(pair => !after.ContainsKey(pair.Key) || !pair.Value.SequenceEqual(after[pair.Key])))
        { throw new InvalidDataException("Shader source/include closure or compiler changed during compilation"); }
        foreach (var pair in before)
        {
            string path = Path.Combine(destination, "Sources", pair.Key);
            Directory.CreateDirectory(Path.GetDirectoryName(path)); File.WriteAllBytes(path, pair.Value);
        }
        using (var output = new StreamWriter(File.Open(Path.Combine(destination, "recovery-evidence.tsv"), FileMode.CreateNew, FileAccess.Write), new UTF8Encoding(false)))
        {
            output.NewLine = "\n";
            output.WriteLine("vrca.shader-build-evidence\t2");
            output.WriteLine("source_sha256\t" + request.source_sha256);
            output.WriteLine("bundle_sha256\t" + HashFile(Path.Combine(destination, "shaders")));
            output.WriteLine("compiler\t" + compilerIdentity);
            foreach (var root in request.source_roots)
            {
                output.WriteLine("shader\t" + root.target_guid + "\t" + Hash(before[root.asset_path]));
                output.WriteLine("external\t" + root.target_guid + "\t" + root.asset_path + "\t" + AssetDatabase.AssetPathToGUID(root.asset_path));
            }
            foreach (var pair in before) { output.WriteLine("file\t" + pair.Key + "\t" + Hash(pair.Value)); }
        }
    }
}
