// SPDX-License-Identifier: GPL-3.0-only
// Copy into Assets/Editor, then invoke VrcaValidation.Inspect or BuildControllers in batch mode.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using UnityEditor;
using UnityEditor.Animations;
using UnityEngine;

public static class VrcaValidation
{
    private static IEnumerable<string> AssetPaths()
    {
        return AssetDatabase.GetAllAssetPaths()
            .Where(path => path.StartsWith("Assets/Recovered/", StringComparison.Ordinal)
                && !AssetDatabase.IsValidFolder(path))
            .Union(VrcaShaderValidation.ShaderPaths(), StringComparer.Ordinal)
            .OrderBy(path => path, StringComparer.Ordinal);
    }

    public static void Inspect()
    {
        Directory.CreateDirectory("Validation");
        using (var report = new StreamWriter(File.Open("Validation/integrity.tsv", FileMode.CreateNew, FileAccess.Write)))
        {
            report.WriteLine("path\ttype\tdetails");
            foreach (var path in AssetPaths())
            {
                var asset = AssetDatabase.LoadMainAssetAtPath(path);
                if (asset == null)
                {
                    throw new InvalidDataException("Recovered asset did not import: " + path);
                }
                var details = "";
                if (asset is Mesh mesh)
                    details = $"vertices={mesh.vertexCount} submeshes={mesh.subMeshCount} blendshapes={mesh.blendShapeCount}";
                if (asset is Texture2D texture)
                    details = $"size={texture.width}x{texture.height} format={texture.format}";
                if (asset is AnimationClip clip)
                    details = $"curves={AnimationUtility.GetCurveBindings(clip).Length} length={clip.length:R}";
                if (asset is AnimatorController controller)
                {
                    var machines = new HashSet<AnimatorStateMachine>();
                    var states = new HashSet<AnimatorState>();
                    foreach (var layer in controller.layers)
                        Collect(layer.stateMachine, machines, states);
                    var transitions = states.Sum(state => state.transitions.Length)
                        + machines.Sum(machine => machine.anyStateTransitions.Length);
                    var behaviours = states.Sum(state => state.behaviours.Length)
                        + machines.Sum(machine => machine.behaviours.Length);
                    if (states.Any(state => state.behaviours.Any(value => value == null))
                        || machines.Any(machine => machine.behaviours.Any(value => value == null)))
                        throw new InvalidDataException("Missing controller behaviour: " + path);
                    details = $"layers={controller.layers.Length} parameters={controller.parameters.Length} machines={machines.Count} states={states.Count} transitions={transitions} behaviours={behaviours}";
                }
                if (asset is Avatar avatar)
                {
                    if (!avatar.isValid)
                    {
                        throw new InvalidDataException("Recovered Avatar is invalid: " + path);
                    }
                    details = $"valid={avatar.isValid} human={avatar.isHuman}";
                }
                if (asset is GameObject gameObject)
                {
                    var transforms = gameObject.GetComponentsInChildren<Transform>(true);
                    int missing = transforms.Sum(item => GameObjectUtility.GetMonoBehavioursWithMissingScriptCount(item.gameObject));
                    if (missing != 0)
                    {
                        throw new InvalidDataException("Missing scripts in recovered prefab: " + path);
                    }
                    details = $"transforms={transforms.Length} missingScripts="
                        + missing;
                }
                report.WriteLine(path + "\t" + (asset == null ? "NULL" : asset.GetType().FullName) + "\t" + details);
            }
        }
    }

    // This creates a local Unity bundle for recovery validation. It does not
    // upload an avatar or reproduce unavailable VRChat server/client build steps.
    public static void BuildAvatar()
    {
        const string destination = "AvatarBundles";
        if (Directory.Exists(destination) || File.Exists(destination))
        {
            throw new IOException("Avatar bundle destination already exists");
        }
        VrcaShaderValidation.ConfigureWindowsPlayer();
        Inspect();
        VrcaShaderValidation.Inspect();
        string[] paths = AssetPaths().ToArray();
        if (!paths.Any(path => path.EndsWith(".prefab", StringComparison.Ordinal)))
        {
            throw new InvalidDataException("No recovered avatar prefab was found");
        }
        Directory.CreateDirectory(destination);
        File.WriteAllLines(Path.Combine(destination, "inputs.txt"), paths);
        var build = new AssetBundleBuild {assetBundleName = "avatar", assetNames = paths};
        VrcaMeshCache.Restore();
        VrcaAnimationCache.Restore();
        VrcaShaderVariantFilter.Begin(paths.Where(path => path.EndsWith(".shader", StringComparison.Ordinal)).ToArray(),
            "Validation/AvatarBundles-variants.jsonl");
        try
        {
            if (BuildPipeline.BuildAssetBundles(destination, new[] {build},
                BuildAssetBundleOptions.ChunkBasedCompression | BuildAssetBundleOptions.ForceRebuildAssetBundle,
                BuildTarget.StandaloneWindows64) == null)
            {
                throw new InvalidDataException("Recovered avatar bundle build failed");
            }
        }
        finally
        {
            VrcaShaderVariantFilter.Finish();
        }
    }

    private static void Collect(AnimatorStateMachine machine, HashSet<AnimatorStateMachine> machines,
        HashSet<AnimatorState> states)
    {
        if (machine == null || !machines.Add(machine))
            throw new InvalidDataException("Missing or shared state machine");
        foreach (var child in machine.states)
        {
            if (child.state == null || !states.Add(child.state))
                throw new InvalidDataException("Missing or shared Animator state");
        }
        foreach (var child in machine.stateMachines)
            Collect(child.stateMachine, machines, states);
    }

    public static void BuildData()
    {
        const string destination = "DataBundles";
        if (Directory.Exists(destination) || File.Exists(destination))
            throw new IOException("Data bundle destination already exists");
        if (!BuildPipeline.IsBuildTargetSupported(BuildTargetGroup.Standalone,
                BuildTarget.StandaloneWindows64))
            throw new InvalidDataException("Windows build target module is unavailable");
        var paths = AssetPaths().Where(path =>
        {
            var type = AssetDatabase.GetMainAssetTypeAtPath(path);
            return type == typeof(Mesh) || type == typeof(Texture2D)
                || type == typeof(Cubemap) || type == typeof(Avatar) || type == typeof(AvatarMask);
        }).ToArray();
        if (paths.Length == 0)
            throw new InvalidDataException("No recovered data assets were found");
        Directory.CreateDirectory(destination);
        File.WriteAllLines(destination + "/inputs.txt", paths);
        var bundle = new AssetBundleBuild {assetBundleName = "data", assetNames = paths};
        if (BuildPipeline.BuildAssetBundles(destination, new[] {bundle},
                BuildAssetBundleOptions.UncompressedAssetBundle | BuildAssetBundleOptions.ForceRebuildAssetBundle,
                BuildTarget.StandaloneWindows64) == null)
            throw new InvalidDataException("Windows data bundle build failed");
    }

    public static void BuildControllers()
    {
        VrcaShaderValidation.ConfigureWindowsPlayer();
        Inspect();
        var paths = AssetPaths().Where(path => path.EndsWith(".controller", StringComparison.Ordinal)).ToArray();
        Directory.CreateDirectory("ControllerBundles");
        File.WriteAllLines("ControllerBundles/inputs.txt", paths);
        for (var index = 0; index < paths.Length; ++index)
        {
            var path = paths[index];
            var directory = "ControllerBundles/" + index;
            Directory.CreateDirectory(directory);
            var build = new AssetBundleBuild
            {
                assetBundleName = "controller",
                assetNames = new[] { path }.Concat(AssetDatabase.GetDependencies(path, true)
                    .Where(dependency => dependency != path
                        && dependency.StartsWith("Assets/Recovered/", StringComparison.Ordinal)))
                    .OrderBy(dependency => dependency, StringComparer.Ordinal).ToArray()
            };
            VrcaAnimationCache.Restore();
            if (BuildPipeline.BuildAssetBundles(directory, new[] { build },
                BuildAssetBundleOptions.UncompressedAssetBundle | BuildAssetBundleOptions.ForceRebuildAssetBundle,
                BuildTarget.StandaloneWindows64) == null)
                throw new InvalidDataException("Controller bundle build failed: " + path);
            var bundle = AssetBundle.LoadFromFile(directory + "/controller");
            if (bundle == null)
                throw new InvalidDataException("Rebuilt controller bundle does not load: " + path);
            try
            {
                if (bundle.LoadAsset<RuntimeAnimatorController>(path) == null)
                    throw new InvalidDataException("Rebuilt controller asset does not load: " + path);
            }
            finally
            {
                bundle.Unload(true);
            }
        }
    }
}
