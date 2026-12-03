// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using UnityEditor;
using UnityEngine;
using UnityEngine.Rendering;

public static class VrcaShaderValidation
{
    [Serializable] private sealed class ConversionIdentity
    {
        public string source_sha256;
    }
    [Serializable] private sealed class ShaderReport { public ShaderEntry[] shaders; }
    [Serializable] private sealed class ShaderEntry { public string asset_path; public long path_id; }

    private static string HashFile(string path)
    {
        using (var hash = SHA256.Create())
        using (var input = File.OpenRead(path))
        {
            return BitConverter.ToString(hash.ComputeHash(input)).Replace("-", "").ToLowerInvariant();
        }
    }

    private static bool IsHash(string text, int length)
    {
        return text != null && text.Length == length &&
            text.All(c => (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    public static string[] ShaderPaths()
    {
        if (File.Exists("Recovery/shaders.json"))
        {
            var report = JsonUtility.FromJson<ShaderReport>(File.ReadAllText("Recovery/shaders.json"));
            if (report == null || report.shaders == null) { throw new InvalidDataException("Invalid recovered shader inventory"); }
            return report.shaders.Select(value => value.asset_path).OrderBy(path => path, StringComparer.Ordinal).ToArray();
        }
        return AssetDatabase.GetAllAssetPaths()
            .Where(path => path.StartsWith("Assets/Recovered/", StringComparison.Ordinal) &&
                           path.EndsWith(".shader", StringComparison.Ordinal))
            .OrderBy(path => path, StringComparer.Ordinal).ToArray();
    }

    public static void Inspect()
    {
        InspectTo("Validation/shader-import.tsv");
    }

    private static void InspectTo(string reportPath, bool inspectMaterials = true)
    {
        Directory.CreateDirectory("Validation");
        int errors = 0;
        using (var output = new StreamWriter(File.Open(reportPath, FileMode.CreateNew, FileAccess.Write)))
        {
            foreach (string path in ShaderPaths())
            {
                Shader shader = AssetDatabase.LoadAssetAtPath<Shader>(path);
                output.WriteLine(path + "\t" + (shader == null ? "NULL" : shader.name));
                if (shader == null)
                {
                    ++errors;
                    continue;
                }
                foreach (var message in ShaderUtil.GetShaderMessages(shader))
                {
                    output.WriteLine(message.severity + "\t" + message.message);
                    if (message.severity == UnityEditor.Rendering.ShaderCompilerMessageSeverity.Error)
                    {
                        ++errors;
                    }
                }
            }
            foreach (string guid in inspectMaterials
                ? AssetDatabase.FindAssets("t:Material", new[] {"Assets/Recovered"})
                : Array.Empty<string>())
            {
                string path = AssetDatabase.GUIDToAssetPath(guid);
                Material material = AssetDatabase.LoadAssetAtPath<Material>(path);
                output.WriteLine("material\t" + path + "\t" +
                                 (material == null || material.shader == null || string.IsNullOrEmpty(material.shader.name) ? "NULL" : material.shader.name));
                if (material == null || material.shader == null || string.IsNullOrEmpty(material.shader.name))
                {
                    ++errors;
                }
            }
        }
        if (errors != 0)
        {
            throw new InvalidDataException("Shader or material import errors: " + errors);
        }
    }

    public static void ConfigureWindowsPlayer()
    {
        if (!BuildPipeline.IsBuildTargetSupported(BuildTargetGroup.Standalone, BuildTarget.StandaloneWindows64))
        {
            throw new InvalidDataException("Windows build target module is unavailable");
        }
        // The pinned SDK configures XR loaders and keeps the intended stereo domain.
        var environment = AppDomain.CurrentDomain.GetAssemblies()
            .Select(assembly => assembly.GetType("VRC.Editor.EnvConfig", false))
            .FirstOrDefault(type => type != null);
        if (environment == null)
        {
            throw new InvalidDataException("The pinned VRChat SDK environment is unavailable");
        }
        var configurePlayer = environment.GetMethod("ConfigurePlayerSettings", Type.EmptyTypes);
        if (configurePlayer == null)
        {
            throw new InvalidDataException("VRChat SDK player configuration API is unavailable");
        }
        configurePlayer.Invoke(null, null);
        var configure = environment.GetMethod("SetVRSDKs", new[] {typeof(BuildTargetGroup), typeof(string[])});
        if (configure == null)
        {
            throw new InvalidDataException("VRChat SDK XR configuration API is unavailable");
        }
        configure.Invoke(null, new object[] {BuildTargetGroup.Standalone, new[] {"Oculus"}});
        PlayerSettings.enable360StereoCapture = false;
        PlayerSettings.SetUseDefaultGraphicsAPIs(BuildTarget.StandaloneWindows64, false);
        PlayerSettings.SetGraphicsAPIs(BuildTarget.StandaloneWindows64, new[] {GraphicsDeviceType.Direct3D11});
        string[] paths = ShaderPaths();
        var graphics = new SerializedObject(AssetDatabase.LoadAllAssetsAtPath("ProjectSettings/GraphicsSettings.asset")[0]);
        graphics.FindProperty("m_FogStripping").intValue = 1;
        graphics.FindProperty("m_FogKeepLinear").boolValue = true;
        graphics.FindProperty("m_FogKeepExp").boolValue = true;
        graphics.FindProperty("m_FogKeepExp2").boolValue = true;
        graphics.FindProperty("m_InstancingStripping").intValue = 0;
        SerializedProperty included = graphics.FindProperty("m_AlwaysIncludedShaders");
        included.arraySize = paths.Length;
        for (int i = 0; i < paths.Length; ++i)
        {
            included.GetArrayElementAtIndex(i).objectReferenceValue = AssetDatabase.LoadAssetAtPath<Shader>(paths[i]);
        }
        graphics.ApplyModifiedPropertiesWithoutUndo();
        AssetDatabase.SaveAssets();
    }

    public static void Build()
    {
        if (File.Exists("Recovery/shader-source-request.json"))
        {
            VrcaShaderInputValidation.Build();
            return;
        }
        ConfigureWindowsPlayer();
        string[] paths = ShaderPaths();
        if (paths.Length == 0)
        {
            throw new InvalidDataException("No recovered shader sources were found");
        }
        var identity = JsonUtility.FromJson<ConversionIdentity>(File.ReadAllText("Recovery/conversion.json"));
        if (identity == null || !IsHash(identity.source_sha256, 64))
        {
            throw new InvalidDataException("Original VRCA source hash is unavailable");
        }
        string[] sourceHashes = paths.Select(HashFile).ToArray();
        string[] sourceGuids = paths.Select(AssetDatabase.AssetPathToGUID).ToArray();
        if (sourceGuids.Any(guid => !IsHash(guid, 32)) || sourceGuids.Distinct().Count() != paths.Length)
        {
            throw new InvalidDataException("Shader source GUIDs are invalid or duplicated");
        }
        string destination = "ShaderBundles";
        const string outputOption = "-vrcaShaderOutput=";
        string[] outputs = Environment.GetCommandLineArgs().Where(argument => argument.StartsWith(outputOption, StringComparison.Ordinal)).ToArray();
        if (outputs.Length > 1)
        {
            throw new ArgumentException("Repeated shader output option");
        }
        if (outputs.Length == 1)
        {
            destination = outputs[0].Substring(outputOption.Length);
            if (string.IsNullOrEmpty(destination))
            {
                throw new ArgumentException("Shader output directory is empty");
            }
        }
        if (Directory.Exists(destination) || File.Exists(destination))
        {
            throw new IOException("Shader bundle destination already exists");
        }
        Directory.CreateDirectory(destination);
        var bundle = new AssetBundleBuild {assetBundleName = "shaders", assetNames = paths};
        string auditPath = "Validation/" + Path.GetFileName(destination) + "-variants.jsonl";
        VrcaShaderVariantFilter.Begin(paths, auditPath);
        Exception buildFailure = null;
        try
        {
            if (BuildPipeline.BuildAssetBundles(destination, new[] {bundle},
                    BuildAssetBundleOptions.ForceRebuildAssetBundle, BuildTarget.StandaloneWindows64) == null)
            {
                throw new InvalidDataException("Windows shader bundle build failed");
            }
        }
        catch (Exception error)
        {
            buildFailure = error;
            throw;
        }
        finally
        {
            try
            {
                VrcaShaderVariantFilter.Finish();
            }
            catch (Exception auditError)
            {
                if (buildFailure == null)
                {
                    throw;
                }
                Debug.LogException(auditError);
            }
        }
        InspectTo("Validation/" + Path.GetFileName(destination) + "-import.tsv", false);
        for (int i = 0; i < paths.Length; ++i)
        {
            if (HashFile(paths[i]) != sourceHashes[i] || AssetDatabase.AssetPathToGUID(paths[i]) != sourceGuids[i])
            {
                throw new InvalidDataException("Shader source changed during compilation: " + paths[i]);
            }
        }
        using (var output = new StreamWriter(File.Open(Path.Combine(destination, "recovery-evidence.tsv"),
            FileMode.CreateNew, FileAccess.Write), new System.Text.UTF8Encoding(false)))
        {
            output.NewLine = "\n";
            output.WriteLine("vrca.shader-build-evidence\t1");
            output.WriteLine("source_sha256\t" + identity.source_sha256);
            output.WriteLine("bundle_sha256\t" + HashFile(Path.Combine(destination, "shaders")));
            for (int i = 0; i < paths.Length; ++i)
            {
                if (!VrcaShaderVariantFilter.IsRecoveryDummy(paths[i]))
                {
                    output.WriteLine("shader\t" + sourceGuids[i] + "\t" + sourceHashes[i]);
                }
            }
        }
    }
}
