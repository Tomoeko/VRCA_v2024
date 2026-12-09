// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using UnityEditor;
using UnityEngine;

public static class VrcaAnimationCache
{
    [Serializable]
    private sealed class Manifest
    {
        public string schema, source_sha256;
        public int version;
        public Entry[] clips;
    }
    [Serializable]
    private sealed class Entry
    {
        public long path_id;
        public string path, guid, asset_sha256, meta_sha256;
        public uint source_muscle_clip_bytes;
        public uint[] range_bits, transform_bits;
    }
    [Serializable]
    private sealed class Identity
    {
        public string source_sha256;
    }
    [Serializable]
    private sealed class Audit
    {
        public long path_id;
        public string path, status;
        public int changed_fields;
        public long cache_bytes;
    }
    internal sealed class CodeWindow
    {
        public ulong address;
        public int bytes;
        public string sha256;
    }
    [DllImport("vrca_unity_cache", CallingConvention = CallingConvention.Cdecl)]
    private static extern int vrca_read_animation_cache(IntPtr clip, uint profile,
                                                        uint[] expectedRange,
                                                        [Out] uint[] transforms,
                                                        out UIntPtr cacheBytes);
    [DllImport("vrca_unity_cache", CallingConvention = CallingConvention.Cdecl)]
    private static extern int vrca_restore_animation_cache(IntPtr clip, uint profile,
                                                           uint[] expectedRange, uint[] current,
                                                           uint[] original,
                                                           UIntPtr expectedCacheBytes);

    private static string Hash(byte[] bytes)
    {
        using (var hash = SHA256.Create())
        {
            return BitConverter.ToString(hash.ComputeHash(bytes))
                .Replace("-", "")
                .ToLowerInvariant();
        }
    }
    private static string HashFile(string path)
    {
        using (var hash = SHA256.Create())
        using (var input = File.OpenRead(path))
        {
            return BitConverter.ToString(hash.ComputeHash(input))
                .Replace("-", "")
                .ToLowerInvariant();
        }
    }
    private static bool Hex(string value, int length)
    {
        return value != null && value.Length == length &&
               value.All(c => (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }

    // Fingerprint the build UUID and complete functions that establish the
    // native allocation/range layout. Re-signing the app does not change these.
    // Whole-file hashes would unnecessarily bind this to a local code signature.
    internal static bool MatchesMachOProfile(Stream input, string uuid, CodeWindow[] windows)
    {
        if (!Hex(uuid, 32) || windows == null || windows.Length == 0 || windows.Length > 16)
        {
            throw new InvalidDataException("Invalid native Editor image profile");
        }
        if (!input.CanRead || !input.CanSeek || input.Length < 32)
        {
            throw new InvalidDataException("Native Editor image has no readable Mach-O header");
        }
        input.Position = 0;
        using (var reader = new BinaryReader(input, System.Text.Encoding.UTF8, true))
        {
            if (reader.ReadUInt32() != 0xfeedfacf || reader.ReadUInt32() != 0x0100000c)
                return false;
            if (reader.ReadUInt32() != 0 || reader.ReadUInt32() != 2)
                return false;
            uint commands = reader.ReadUInt32(), commandBytes = reader.ReadUInt32();
            if (commands > 4096 || commandBytes > 16 * 1024 * 1024 ||
                commandBytes > input.Length - 32)
            {
                throw new InvalidDataException("Native Editor load commands exceed image bounds");
            }
            long commandEnd = 32 + (long)commandBytes, cursor = 32;
            string actualUuid = null;
            var segments = new List<Tuple<ulong, ulong, ulong>>();
            for (uint index = 0; index < commands; ++index)
            {
                if (cursor > commandEnd - 8)
                {
                    throw new InvalidDataException("Native Editor load command is truncated");
                }
                input.Position = cursor;
                uint kind = reader.ReadUInt32(), size = reader.ReadUInt32();
                if (size < 8 || size > commandEnd - cursor)
                {
                    throw new InvalidDataException("Native Editor load command has invalid size");
                }
                if (kind == 0x1b)
                {
                    if (size != 24 || actualUuid != null)
                    {
                        throw new InvalidDataException("Native Editor build UUID is ambiguous");
                    }
                    actualUuid = BitConverter.ToString(reader.ReadBytes(16))
                                     .Replace("-", "")
                                     .ToLowerInvariant();
                }
                if (kind == 0x19)
                {
                    if (size < 72)
                    {
                        throw new InvalidDataException("Native Editor segment is truncated");
                    }
                    input.Position = cursor + 24;
                    ulong address = reader.ReadUInt64();
                    ulong virtualBytes = reader.ReadUInt64();
                    ulong offset = reader.ReadUInt64(), bytes = reader.ReadUInt64();
                    if (bytes > virtualBytes || offset > (ulong)input.Length ||
                        bytes > (ulong)input.Length - offset)
                    {
                        throw new InvalidDataException(
                            "Native Editor segment exceeds image bounds");
                    }
                    segments.Add(Tuple.Create(address, offset, bytes));
                }
                cursor += size;
            }
            if (cursor != commandEnd || actualUuid != uuid)
                return false;
            foreach (var window in windows)
            {
                if (window == null || window.bytes <= 0 || window.bytes > 16384 ||
                    !Hex(window.sha256, 64))
                {
                    throw new InvalidDataException("Invalid native function fingerprint");
                }
                var matches =
                    segments
                        .Where(segment => window.address >= segment.Item1 &&
                                          window.address - segment.Item1 <= segment.Item3 &&
                                          (ulong)window.bytes <=
                                              segment.Item3 - (window.address - segment.Item1))
                        .ToArray();
                if (matches.Length != 1)
                    return false;
                input.Position =
                    checked((long)(matches[0].Item2 + window.address - matches[0].Item1));
                byte[] bytes = reader.ReadBytes(window.bytes);
                if (bytes.Length != window.bytes || Hash(bytes) != window.sha256)
                    return false;
            }
            return true;
        }
    }
    private static bool SupportedEditor()
    {
        if (Application.unityVersion != "2022.3.22f1" || IntPtr.Size != 8 ||
            Application.platform != RuntimePlatform.OSXEditor)
            return false;
        using (var input = File.OpenRead(
                   Path.Combine(EditorApplication.applicationContentsPath, "MacOS/Unity")))
        {
            return MatchesMachOProfile(
                input, "ab2b6b64b43536479e325c0985aa6344",
                new[] {
                    new CodeWindow {
                        address = 0x102530ef0, bytes = 904,
                        sha256 = "d3124b09fecaa86b169857dd69bca59fb4651df89d2276727bf30acb5df0e703"
                    },
                    new CodeWindow {
                        address = 0x102531388, bytes = 172,
                        sha256 = "75544f4608173c519f192942bba4433556dbe8d08ef7a0137e6ef573d4196bfc"
                    }
                });
        }
    }
    private static void Validate(Entry entry, HashSet<long> ids, HashSet<string> paths,
                                 HashSet<string> guids)
    {
        if (entry == null || entry.path_id == 0 || entry.path == null ||
            !entry.path.StartsWith("Assets/Recovered/AnimationClip/", StringComparison.Ordinal) ||
            !entry.path.EndsWith(".anim", StringComparison.Ordinal) || entry.path.Contains('\\') ||
            entry.path.Contains('\0') ||
            entry.path.Split('/').Any(part => part == "" || part == "." || part == "..") ||
            !Hex(entry.guid, 32) || entry.guid.All(c => c == '0') || !Hex(entry.asset_sha256, 64) ||
            !Hex(entry.meta_sha256, 64) || entry.source_muscle_clip_bytes == 0 ||
            entry.source_muscle_clip_bytes > 16 * 1024 * 1024 || entry.range_bits == null ||
            entry.range_bits.Length != 2 || entry.transform_bits == null ||
            entry.transform_bits.Length != 20 || !ids.Add(entry.path_id) ||
            !paths.Add(entry.path) || !guids.Add(entry.guid) ||
            AssetDatabase.GUIDToAssetPath(entry.guid) != entry.path)
        {
            throw new InvalidDataException("Invalid recovered animation cache entry");
        }
    }
    public static bool Restore(bool requireUnchanged = true)
    {
        const string path = "Recovery/animation-caches.json";
        if (!File.Exists(path))
        {
            throw new InvalidDataException("Required animation cache manifest is missing");
        }
        if (new FileInfo(path).Length > 16 * 1024 * 1024)
        {
            throw new InvalidDataException("Animation cache manifest exceeds its byte limit");
        }
        var manifest = JsonUtility.FromJson<Manifest>(File.ReadAllText(path));
        var identity = JsonUtility.FromJson<Identity>(File.ReadAllText("Recovery/conversion.json"));
        if (manifest == null || manifest.schema != "vrca.animation-caches" ||
            manifest.version != 1 || !Hex(manifest.source_sha256, 64) || identity == null ||
            manifest.source_sha256 != identity.source_sha256 || manifest.clips == null ||
            manifest.clips.Length > 65536)
        {
            throw new InvalidDataException("Animation cache source identity is invalid");
        }
        var ids = new HashSet<long>();
        var paths = new HashSet<string>(StringComparer.Ordinal);
        var guids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var entry in manifest.clips)
            Validate(entry, ids, paths, guids);
        Directory.CreateDirectory("Validation");
        using (var report = new StreamWriter("Validation/animation-cache-last.jsonl", false))
        {
            if (manifest.clips.Length == 0)
                return true;
            if (!SupportedEditor())
            {
                report.WriteLine(
                    JsonUtility.ToJson(new Audit { status = "unsupported-native-profile" }));
                if (requireUnchanged)
                {
                    throw new InvalidDataException(
                        "Animation cache restoration has no verified native Editor profile");
                }
                return false;
            }
            var nativePointer =
                typeof(UnityEngine.Object)
                    .GetField("m_CachedPtr", BindingFlags.Instance | BindingFlags.NonPublic);
            var setter =
                typeof(AnimationUtility)
                    .GetMethod("SetAnimationClipSettingsNoDirty",
                               BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic);
            if (nativePointer == null || setter == null)
            {
                throw new InvalidDataException("Native animation cache access is unavailable");
            }
            bool restoredAll = true;
            foreach (var entry in manifest.clips)
            {
                var clip = AssetDatabase.LoadAssetAtPath<AnimationClip>(entry.path);
                if (clip == null || clip.legacy)
                {
                    throw new InvalidDataException(
                        "Recovered nonlegacy animation clip is unavailable: " + entry.path);
                }
                var audit = new Audit { path_id = entry.path_id, path = entry.path };
                if (EditorUtility.IsDirty(clip) || HashFile(entry.path) != entry.asset_sha256 ||
                    HashFile(entry.path + ".meta") != entry.meta_sha256)
                {
                    audit.status = "edited-clip-skipped";
                    report.WriteLine(JsonUtility.ToJson(audit));
                    if (requireUnchanged)
                    {
                        throw new InvalidDataException("Recovered animation was edited: " +
                                                       entry.path);
                    }
                    restoredAll = false;
                    continue;
                }
                setter.Invoke(
                    null, new object[] { clip, AnimationUtility.GetAnimationClipSettings(clip) });
                IntPtr pointer = (IntPtr)nativePointer.GetValue(clip);
                var current = new uint[20];
                UIntPtr bytes;
                int status =
                    vrca_read_animation_cache(pointer, 1, entry.range_bits, current, out bytes);
                if (status != 0)
                {
                    throw new InvalidDataException("Native animation cache read failed (" + status +
                                                   "): " + entry.path);
                }
                audit.cache_bytes = checked((long)bytes.ToUInt64());
                audit.changed_fields =
                    current.Where((value, index) => value != entry.transform_bits[index]).Count();
                if (audit.changed_fields != 0)
                {
                    status = vrca_restore_animation_cache(pointer, 1, entry.range_bits, current,
                                                          entry.transform_bits, bytes);
                    if (status != 0)
                    {
                        throw new InvalidDataException(
                            "Native animation cache restoration failed (" + status +
                            "): " + entry.path);
                    }
                }
                var actual = new uint[20];
                UIntPtr actualBytes;
                status = vrca_read_animation_cache(pointer, 1, entry.range_bits, actual,
                                                   out actualBytes);
                if (status != 0 || actualBytes != bytes ||
                    !actual.SequenceEqual(entry.transform_bits) || EditorUtility.IsDirty(clip) ||
                    HashFile(entry.path) != entry.asset_sha256 ||
                    HashFile(entry.path + ".meta") != entry.meta_sha256)
                {
                    throw new InvalidDataException("Native animation cache verification failed: " +
                                                   entry.path);
                }
                audit.status =
                    audit.changed_fields == 0 ? "already-original" : "original-cache-restored";
                report.WriteLine(JsonUtility.ToJson(audit));
            }
            return restoredAll;
        }
    }
}

#if VRC_SDK_VRCSDK3
public sealed class VrcaAnimationCacheAvatarBuild
    : VRC.SDKBase.Editor.BuildPipeline.IVRCSDKPreprocessAvatarCallback
{
    public int callbackOrder => int.MaxValue;
    public bool OnPreprocessAvatar(GameObject avatar)
    {
        VrcaAnimationCache.Restore(false);
        return true;
    }
}
#endif
