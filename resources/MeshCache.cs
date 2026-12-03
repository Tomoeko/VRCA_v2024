// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using UnityEditor;
using UnityEngine;

// Unity discards this derived cache in Mesh::AwakeFromLoad. Keep its original
// serialized values for unchanged recovered assets when building a new bundle.
// Geometry, executable code and native allocation metadata are never replaced.
public static class VrcaMeshCache
{
    [Serializable] private sealed class Manifest
    {
        public string schema, source_sha256;
        public int version;
        public Entry[] meshes;
    }
    [Serializable] private sealed class Entry
    {
        public long path_id;
        public string path, guid, asset_sha256;
        public uint[] bits;
    }
    [Serializable] private sealed class Identity { public string source_sha256; }
    [Serializable] private sealed class Audit
    {
        public long path_id;
        public string path, status;
        public int bounds;
        public long native_vector_offset;
    }
    [DllImport("vrca_unity_cache", CallingConvention = CallingConvention.Cdecl)]
    private static extern int vrca_restore_mesh_cache(IntPtr mesh, uint[] current, uint[] original,
        UIntPtr words, out UIntPtr matchedOffset);

    private static string HashFile(string path)
    {
        using (var hash = SHA256.Create())
        using (var input = File.OpenRead(path))
        { return BitConverter.ToString(hash.ComputeHash(input)).Replace("-", "").ToLowerInvariant(); }
    }
    private static uint[] CacheWords(SerializedObject serialized, int expectedWords)
    {
        var array = serialized.FindProperty("m_BonesAABB");
        if (array == null || !array.isArray || array.arraySize > 65536 ||
            array.arraySize * 6 != expectedWords)
        { throw new InvalidDataException("Recovered bone-bound cache shape changed"); }
        var words = new uint[expectedWords];
        for (int index = 0; index < words.Length; ++index)
        {
            var scalar = array.GetArrayElementAtIndex(index / 6)
                .FindPropertyRelative(index % 6 < 3 ? "m_Min" : "m_Max")
                .FindPropertyRelative(new[] {"x", "y", "z"}[index % 3]);
            words[index] = BitConverter.ToUInt32(BitConverter.GetBytes(scalar.floatValue), 0);
        }
        return words;
    }
    public static void Restore(bool requireUnchanged = true)
    {
        const string path = "Recovery/mesh-caches.json";
        if (!File.Exists(path)) { return; }
        if (Application.unityVersion != "2022.3.22f1")
        { throw new InvalidDataException("Mesh cache preservation requires Unity 2022.3.22f1"); }
        if (new FileInfo(path).Length > 16 * 1024 * 1024)
        { throw new InvalidDataException("Mesh cache manifest exceeds its byte limit"); }
        var manifest = JsonUtility.FromJson<Manifest>(File.ReadAllText(path));
        var identity = JsonUtility.FromJson<Identity>(File.ReadAllText("Recovery/conversion.json"));
        if (manifest == null || manifest.schema != "vrca.mesh-caches" || manifest.version != 1 ||
            manifest.meshes == null || manifest.meshes.Length > 65536 || identity == null ||
            manifest.source_sha256 != identity.source_sha256)
        { throw new InvalidDataException("Mesh cache source identity is invalid"); }
        var nativePointer = typeof(UnityEngine.Object).GetField("m_CachedPtr",
            BindingFlags.Instance | BindingFlags.NonPublic);
        if (nativePointer == null) { throw new InvalidDataException("Unity native object handle is unavailable"); }
        Directory.CreateDirectory("Validation");
        var seen = new HashSet<string>(StringComparer.Ordinal);
        using (var report = new StreamWriter("Validation/mesh-cache-last.jsonl", false))
        foreach (var entry in manifest.meshes)
        {
            if (entry.path == null || !entry.path.StartsWith("Assets/Recovered/Mesh/", StringComparison.Ordinal) ||
                entry.path.Contains("..") || !seen.Add(entry.path) || entry.guid == null ||
                entry.guid.Length != 32 || AssetDatabase.GUIDToAssetPath(entry.guid) != entry.path ||
                entry.bits == null || entry.bits.Length > 65536 * 6 || entry.bits.Length % 6 != 0)
            { throw new InvalidDataException("Recovered mesh cache entry is invalid"); }
            var mesh = AssetDatabase.LoadAssetAtPath<Mesh>(entry.path);
            if (mesh == null) { throw new InvalidDataException("Recovered mesh is unavailable: " + entry.path); }
            var audit = new Audit {path_id = entry.path_id, path = entry.path, bounds = entry.bits.Length / 6};
            if (EditorUtility.IsDirty(mesh) || HashFile(entry.path) != entry.asset_sha256)
            {
                audit.status = "edited-mesh-skipped";
                report.WriteLine(JsonUtility.ToJson(audit));
                if (requireUnchanged) { throw new InvalidDataException("Recovered mesh was edited: " + entry.path); }
                continue;
            }
            if (entry.bits.Length == 0)
            {
                audit.status = "empty-cache";
                report.WriteLine(JsonUtility.ToJson(audit));
                continue;
            }
            var serialized = new SerializedObject(mesh);
            uint[] current = CacheWords(serialized, entry.bits.Length);
            UIntPtr offset;
            int status = vrca_restore_mesh_cache((IntPtr)nativePointer.GetValue(mesh), current,
                entry.bits, (UIntPtr)entry.bits.Length, out offset);
            if (status != 0)
            { throw new InvalidDataException("Native mesh cache match failed (" + status + "): " + entry.path); }
            serialized.Update();
            uint[] actual = CacheWords(serialized, entry.bits.Length);
            for (int index = 0; index < actual.Length; ++index)
                if (actual[index] != entry.bits[index])
                { throw new InvalidDataException("Native mesh cache verification failed: " + entry.path); }
            // This transient cache repair must not mark geometry dirty or save
            // assets. Edited or unsaved meshes retain Unity's newly computed cache.
            audit.status = "original-cache-restored";
            audit.native_vector_offset = checked((long)offset.ToUInt64());
            report.WriteLine(JsonUtility.ToJson(audit));
        }
    }
}

#if VRC_SDK_VRCSDK3
public sealed class VrcaMeshCacheAvatarBuild : VRC.SDKBase.Editor.BuildPipeline.IVRCSDKPreprocessAvatarCallback
{
    public int callbackOrder => int.MaxValue;
    public bool OnPreprocessAvatar(GameObject avatar)
    {
        VrcaMeshCache.Restore(false);
        return true;
    }
}
#endif
