// SPDX-License-Identifier: GPL-3.0-only
using System;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using UnityEditor;
using UnityEngine;

public static class VrcaAnimationCacheTests
{
    [Serializable]
    private sealed class Entry
    {
        public long path_id;
        public string path, guid, asset_sha256, meta_sha256;
        public uint source_muscle_clip_bytes;
        public uint[] range_bits, transform_bits;
    }
    [Serializable]
    private sealed class Manifest
    {
        public string schema, source_sha256;
        public int version;
        public Entry[] clips;
    }
    [Serializable]
    private sealed class Report
    {
        public string schema = "vrca.animation-cache-managed-tests";
        public int version = 1, passed;
        public bool nativeProfileVerified;
    }
    private static int passed;
    private static void Check(bool value, string message)
    {
        if (!value)
            throw new InvalidDataException(message);
        ++passed;
    }
    private static void Reject(Action action)
    {
        bool rejected = false;
        try
        {
            action();
        }
        catch (InvalidDataException)
        {
            rejected = true;
        }
        Check(rejected, "Invalid cache input was accepted");
    }
    private static string Hash(byte[] bytes)
    {
        using (var sha = SHA256.Create())
        {
            return BitConverter.ToString(sha.ComputeHash(bytes))
                .Replace("-", "")
                .ToLowerInvariant();
        }
    }
    private static byte[] Image()
    {
        byte[] image = new byte[1024];
        uint random = 0x6a91e247;
        for (int i = 256; i < 896; ++i)
        {
            random ^= random << 13;
            random ^= random >> 17;
            random ^= random << 5;
            image[i] = (byte)random;
        }
        using (var stream = new MemoryStream(image))
        using (var writer = new BinaryWriter(stream))
        {
            writer.Write(0xfeedfacfU);
            writer.Write(0x0100000cU);
            writer.Write(0U);
            writer.Write(2U);
            writer.Write(2U);
            writer.Write(96U);
            writer.Write(0U);
            writer.Write(0U);
            writer.Write(0x19U);
            writer.Write(72U);
            writer.Write(new byte[16]);
            writer.Write(0x100008000UL);
            writer.Write(640UL);
            writer.Write(256UL);
            writer.Write(640UL);
            writer.Write(7U);
            writer.Write(5U);
            writer.Write(0U);
            writer.Write(0U);
            writer.Write(0x1bU);
            writer.Write(24U);
            writer.Write(new byte[] { 0x93, 0xa1, 0x57, 0x48, 0xdc, 0x26, 0x4e, 0xb8, 0x81, 0x32,
                                      0x64, 0x0f, 0x2b, 0x79, 0x5d, 0xc1 });
        }
        return image;
    }
    private static void ProfileChecks()
    {
        const string uuid = "93a15748dc264eb88132640f2b795dc1";
        byte[] image = Image();
        var windows = new[] {
            new VrcaAnimationCache.CodeWindow { address = 0x100008010UL, bytes = 64,
                                                sha256 = Hash(image.Skip(272).Take(64).ToArray()) },
            new VrcaAnimationCache.CodeWindow { address = 0x1000080c0UL, bytes = 80,
                                                sha256 = Hash(image.Skip(448).Take(80).ToArray()) }
        };
        Func<byte[], bool> matches = value =>
            VrcaAnimationCache.MatchesMachOProfile(new MemoryStream(value), uuid, windows);
        Check(matches(image), "Controlled Mach-O profile did not match");
        byte[] changed = (byte[])image.Clone();
        changed[112] ^= 1;
        Check(!matches(changed), "Changed build UUID was accepted");
        changed = (byte[])image.Clone();
        changed[281] ^= 1;
        Check(!matches(changed), "Changed function bytes were accepted");
        changed = (byte[])image.Clone();
        changed[4] ^= 1;
        Check(!matches(changed), "Another architecture was accepted");
        changed = (byte[])image.Clone();
        Buffer.BlockCopy(BitConverter.GetBytes(4U), 0, changed, 36, 4);
        Reject(() => matches(changed));
        changed = (byte[])image.Clone();
        Buffer.BlockCopy(BitConverter.GetBytes(4096UL), 0, changed, 72, 8);
        Reject(() => matches(changed));
        Reject(() => matches(new byte[31]));
        Reject(() => VrcaAnimationCache.MatchesMachOProfile(new MemoryStream(image), uuid,
                                                            new VrcaAnimationCache.CodeWindow[0]));
        changed = (byte[])image.Clone();
        Buffer.BlockCopy(image, 104, changed, 176, 24);
        Buffer.BlockCopy(image, 32, changed, 104, 72);
        Buffer.BlockCopy(BitConverter.GetBytes(3U), 0, changed, 16, 4);
        Buffer.BlockCopy(BitConverter.GetBytes(168U), 0, changed, 20, 4);
        Check(!matches(changed), "Overlapping native code mappings were accepted");
    }
    private static void ManifestChecks()
    {
        const string path = "Recovery/animation-caches.json";
        string original = File.ReadAllText(path);
        var manifest = JsonUtility.FromJson<Manifest>(original);
        if (manifest.clips == null || manifest.clips.Length != 1)
            throw new InvalidDataException("Tests require one synthetic recovered clip");
        var entry = manifest.clips[0];
        byte[] asset = File.ReadAllBytes(entry.path),
               meta = File.ReadAllBytes(entry.path + ".meta");
        try
        {
            Check(VrcaAnimationCache.Restore(),
                  "Verified native Editor/cache profile did not restore");
            File.Delete(path);
            Reject(() => VrcaAnimationCache.Restore());
            File.WriteAllText(path, original);
            manifest.source_sha256 = new string('0', 64);
            File.WriteAllText(path, JsonUtility.ToJson(manifest));
            Reject(() => VrcaAnimationCache.Restore());
            manifest = JsonUtility.FromJson<Manifest>(original);
            manifest.clips[0].path = "Assets/Recovered/AnimationClip/../Controlled.anim";
            File.WriteAllText(path, JsonUtility.ToJson(manifest));
            Reject(() => VrcaAnimationCache.Restore());
            manifest = JsonUtility.FromJson<Manifest>(original);
            manifest.clips[0].guid = "6413e9b24a804d80b6a9315a7d24c019";
            File.WriteAllText(path, JsonUtility.ToJson(manifest));
            Reject(() => VrcaAnimationCache.Restore());
            File.WriteAllText(path, original);
            File.AppendAllText(entry.path, "\n# controlled changed source\n");
            Check(!VrcaAnimationCache.Restore(false), "Edited animation was restored");
            Reject(() => VrcaAnimationCache.Restore());
            File.WriteAllBytes(entry.path, asset);
            File.AppendAllText(entry.path + ".meta", "\n# controlled changed metadata\n");
            Check(!VrcaAnimationCache.Restore(false), "Edited animation metadata was restored");
            Reject(() => VrcaAnimationCache.Restore());
        }
        finally
        {
            File.WriteAllText(path, original);
            File.WriteAllBytes(entry.path, asset);
            File.WriteAllBytes(entry.path + ".meta", meta);
        }
        Check(Hash(File.ReadAllBytes(entry.path)) == entry.asset_sha256 &&
                  Hash(File.ReadAllBytes(entry.path + ".meta")) == entry.meta_sha256,
              "Controlled asset did not retain its original bytes");
    }
    public static void Run()
    {
        try
        {
            ProfileChecks();
            ManifestChecks();
            string[] args = Environment.GetCommandLineArgs();
            string output = args[Array.IndexOf(args, "-cacheTestsReport") + 1];
            File.WriteAllText(
                output, JsonUtility.ToJson(
                            new Report { passed = passed, nativeProfileVerified = true }, true));
            EditorApplication.Exit(0);
        }
        catch (Exception error)
        {
            Debug.LogException(error);
            EditorApplication.Exit(1);
        }
    }
}
