using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace PackMaker.Core
{
    /// <summary>Metadata about one Starfield mod read from Vortex's LevelDB state.</summary>
    public sealed class VortexModMeta
    {
        public string ModId = "";
        public string InstallPath = "";
        public string DisplayName = "";
        public string NexusId = "";
        public string Type = "";
        public bool Installed = true;
        public bool Enabled;
    }

    /// <summary>Read-only snapshot of Starfield settings, profile and mods from Vortex's state.v2 LevelDB.</summary>
    public sealed class VortexState
    {
        public string VortexDataDir = "";
        public string? GamePath;
        public string? StagingPath;
        public string? ActiveProfileId;
        public string ProfileName = "";
        public Dictionary<string, VortexModMeta> ModsByInstallPath = new Dictionary<string, VortexModMeta>(StringComparer.OrdinalIgnoreCase);

        /// <summary>Reads Starfield metadata from &lt;vortexDataDir&gt;\state.v2, or null if absent/unreadable.</summary>
        public static VortexState? TryRead(string vortexDataDir)
        {
            string dbDir = Path.Combine(vortexDataDir, "state.v2");
            if (!Directory.Exists(dbDir)) return null;
            try
            {
                var entries = ReadLevelDb(dbDir);
                if (entries.Count == 0) return null;
                return Build(vortexDataDir, entries);
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is InvalidDataException)
            {
                return null;
            }
        }

        static VortexState Build(string vortexDataDir, Dictionary<string, string> kv)
        {
            var state = new VortexState { VortexDataDir = vortexDataDir };

            if (kv.TryGetValue("settings###gameMode###discovered###starfield###path", out var gp))
                state.GamePath = UnquoteString(gp);

            // Resolve staging folder template if overridden, otherwise default to <vortexDataDir>\starfield\mods.
            string? rawInstall = null;
            if (kv.TryGetValue("settings###mods###installPath###starfield", out var sp)) rawInstall = UnquoteString(sp);
            else if (kv.TryGetValue("settings###mods###installPath###base", out var bp)) rawInstall = UnquoteString(bp);
            else if (kv.TryGetValue("settings###mods###installPath", out var dp)) rawInstall = UnquoteString(dp);

            if (!string.IsNullOrWhiteSpace(rawInstall))
            {
                bool hasGameVar = rawInstall!.IndexOf("{GAME}", StringComparison.OrdinalIgnoreCase) >= 0;
                string expanded = rawInstall
                    .Replace("{USERDATA}", vortexDataDir)
                    .Replace("{BASE_DIR}", vortexDataDir)
                    .Replace("{GAME}", "starfield");
                if (!hasGameVar && !kv.ContainsKey("settings###mods###installPath###starfield"))
                    expanded = Path.Combine(expanded, "starfield");
                state.StagingPath = Path.GetFullPath(expanded);
            }
            else
            {
                state.StagingPath = Path.Combine(vortexDataDir, "starfield", "mods");
            }

            // Collect profiles to find the active Starfield profile and its enabled mods.
            var profileGame = new Dictionary<string, string>(StringComparer.Ordinal);
            var profileName = new Dictionary<string, string>(StringComparer.Ordinal);
            var profileLast = new Dictionary<string, long>(StringComparer.Ordinal);
            var profileEnabled = new Dictionary<string, Dictionary<string, bool>>(StringComparer.Ordinal);

            const string profPrefix = "persistent###profiles###";
            foreach (var pair in kv)
            {
                if (!pair.Key.StartsWith(profPrefix, StringComparison.Ordinal)) continue;
                string rest = pair.Key.Substring(profPrefix.Length);
                int sep = rest.IndexOf("###", StringComparison.Ordinal);
                if (sep <= 0) continue;
                string id = rest.Substring(0, sep), field = rest.Substring(sep + 3);
                if (field == "gameId") profileGame[id] = UnquoteString(pair.Value) ?? "";
                else if (field == "name") profileName[id] = UnquoteString(pair.Value) ?? "";
                else if (field == "lastActivated" && long.TryParse(pair.Value.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long ts)) profileLast[id] = ts;
                else if (field.StartsWith("modState###", StringComparison.Ordinal) && field.EndsWith("###enabled", StringComparison.Ordinal))
                {
                    string modId = field.Substring("modState###".Length, field.Length - "modState###".Length - "###enabled".Length);
                    if (!profileEnabled.TryGetValue(id, out var map)) profileEnabled[id] = map = new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);
                    map[modId] = pair.Value.Trim().Equals("true", StringComparison.OrdinalIgnoreCase);
                }
            }

            string? chosenProfile = null;
            if (kv.TryGetValue("settings###profiles###activeProfileId", out var activeRaw))
            {
                string? active = UnquoteString(activeRaw);
                if (active != null && profileGame.TryGetValue(active, out var g) && g.Equals("starfield", StringComparison.OrdinalIgnoreCase))
                    chosenProfile = active;
            }
            if (chosenProfile == null && kv.TryGetValue("settings###profiles###lastActiveProfile###starfield", out var lastRaw))
            {
                string? last = UnquoteString(lastRaw);
                if (!string.IsNullOrEmpty(last)) chosenProfile = last;
            }
            if (chosenProfile == null)
            {
                chosenProfile = profileGame
                    .Where(p => p.Value.Equals("starfield", StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(p => profileLast.TryGetValue(p.Key, out var ts) ? ts : 0)
                    .Select(p => p.Key)
                    .FirstOrDefault();
            }

            state.ActiveProfileId = chosenProfile;
            if (chosenProfile != null && profileName.TryGetValue(chosenProfile, out var pName))
                state.ProfileName = pName;

            var enabledSet = chosenProfile != null && profileEnabled.TryGetValue(chosenProfile, out var em)
                ? em : new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);

            // Collect per-mod metadata for Starfield.
            var rawMods = new Dictionary<string, RawMod>(StringComparer.OrdinalIgnoreCase);
            const string modPrefix = "persistent###mods###starfield###";
            foreach (var pair in kv)
            {
                if (!pair.Key.StartsWith(modPrefix, StringComparison.Ordinal)) continue;
                string rest = pair.Key.Substring(modPrefix.Length);
                int sep = rest.IndexOf("###", StringComparison.Ordinal);
                if (sep <= 0) continue;
                string modId = rest.Substring(0, sep), field = rest.Substring(sep + 3);
                if (!rawMods.TryGetValue(modId, out var raw)) rawMods[modId] = raw = new RawMod { ModId = modId };
                if (field == "installationPath") raw.InstallPath = UnquoteString(pair.Value) ?? "";
                else if (field == "state") raw.State = UnquoteString(pair.Value) ?? "";
                else if (field == "type") raw.Type = UnquoteString(pair.Value) ?? "";
                else if (field == "attributes###modId") raw.NexusId = ParsePositiveInt(pair.Value);
                else if (field == "attributes###source") raw.Source = UnquoteString(pair.Value) ?? "";
                else if (field == "attributes###customFileName") raw.CustomFileName = UnquoteString(pair.Value) ?? "";
                else if (field == "attributes###logicalFileName") raw.LogicalFileName = UnquoteString(pair.Value) ?? "";
                else if (field == "attributes###fileName") raw.FileName = UnquoteString(pair.Value) ?? "";
                else if (field == "attributes###name") raw.Name = UnquoteString(pair.Value) ?? "";
            }

            foreach (var raw in rawMods.Values)
            {
                string installPath = raw.InstallPath.Length > 0 ? raw.InstallPath : raw.ModId;
                string nexusId = raw.NexusId.Length > 0 && (raw.Source.Length == 0 || raw.Source.Equals("nexus", StringComparison.OrdinalIgnoreCase))
                    ? raw.NexusId : "";
                var meta = new VortexModMeta
                {
                    ModId = raw.ModId,
                    InstallPath = installPath,
                    DisplayName = PickDisplayName(raw, installPath),
                    NexusId = nexusId,
                    Type = raw.Type,
                    Installed = raw.State.Length == 0 || raw.State.Equals("installed", StringComparison.OrdinalIgnoreCase),
                    Enabled = enabledSet.TryGetValue(raw.ModId, out bool on) && on,
                };
                state.ModsByInstallPath[installPath] = meta;
            }

            return state;
        }

        sealed class RawMod
        {
            public string ModId = "", InstallPath = "", State = "", Type = "", NexusId = "", Source = "";
            public string CustomFileName = "", LogicalFileName = "", FileName = "", Name = "";
        }

        static string PickDisplayName(RawMod m, string fallback)
        {
            if (m.CustomFileName.Length > 0) return m.CustomFileName;
            string logical = StripArchiveExt(m.LogicalFileName);
            if (logical.Length > 0) return logical;
            if (m.Name.Length > 0)
            {
                var (parsed, _) = ParseNexusFolderName(m.Name);
                return parsed;
            }
            string file = StripArchiveExt(m.FileName);
            if (file.Length > 0) return file;
            return ParseNexusFolderName(fallback).Name;
        }

        static string StripArchiveExt(string name)
        {
            if (name.Length == 0) return "";
            foreach (var ext in new[] { ".zip", ".7z", ".rar" })
                if (name.EndsWith(ext, StringComparison.OrdinalIgnoreCase) && name.Length > ext.Length)
                    return name.Substring(0, name.Length - ext.Length);
            return name;
        }

        /// <summary>Extracts display name and Nexus mod ID from standard Vortex Nexus folder names like "Mod-12345-1-0-1700000000".</summary>
        public static (string Name, string NexusId) ParseNexusFolderName(string folderName)
        {
            // Nexus archives follow "<Name>-<ModId>-<Version>-<10-digit timestamp>".
            var m = Regex.Match(folderName, @"^(.+?)-(\d{1,7})-[A-Za-z0-9._-]+-\d{9,11}$");
            if (m.Success && int.TryParse(m.Groups[2].Value, NumberStyles.Integer, CultureInfo.InvariantCulture, out int id) && id > 0)
                return (m.Groups[1].Value.Trim(), id.ToString(CultureInfo.InvariantCulture));
            return (folderName, "");
        }

        static string? UnquoteString(string raw)
        {
            string s = raw.Trim();
            if (s.Length == 0 || s == "null") return null;
            if (s[0] == '"')
            {
                try { return JsonNode.Parse(s).Text; }
                catch (FormatException) { return s.Trim('"'); }
            }
            return s;
        }

        static string ParsePositiveInt(string raw)
        {
            string? s = UnquoteString(raw);
            return s != null && int.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out int id) && id > 0
                ? id.ToString(CultureInfo.InvariantCulture) : "";
        }

        // ---- Minimal read-only LevelDB reader (MANIFEST + SSTable/Snappy + WAL) ----

        const ulong TableMagic = 0xdb4775248b80fb57UL;
        const int WalBlockSize = 32768;
        const int MaxSnappyBytes = 64 * 1024 * 1024;

        static bool IsInterestingKey(string key)
        {
            if (key.StartsWith("settings###", StringComparison.Ordinal))
            {
                return key == "settings###gameMode###discovered###starfield###path"
                    || key.StartsWith("settings###mods###installPath", StringComparison.Ordinal)
                    || key == "settings###profiles###activeProfileId"
                    || key == "settings###profiles###lastActiveProfile###starfield";
            }
            if (key.StartsWith("persistent###profiles###", StringComparison.Ordinal))
            {
                return key.EndsWith("###gameId", StringComparison.Ordinal)
                    || key.EndsWith("###name", StringComparison.Ordinal)
                    || key.EndsWith("###lastActivated", StringComparison.Ordinal)
                    || (key.Contains("###modState###") && key.EndsWith("###enabled", StringComparison.Ordinal));
            }
            if (key.StartsWith("persistent###mods###starfield###", StringComparison.Ordinal))
            {
                return key.EndsWith("###installationPath", StringComparison.Ordinal)
                    || key.EndsWith("###state", StringComparison.Ordinal)
                    || key.EndsWith("###type", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###modId", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###source", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###name", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###customFileName", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###logicalFileName", StringComparison.Ordinal)
                    || key.EndsWith("###attributes###fileName", StringComparison.Ordinal);
            }
            return false;
        }

        internal static Dictionary<string, string> ReadLevelDb(string dbDir)
        {
            var latest = new Dictionary<string, (ulong Seq, byte Type, string Value)>(StringComparer.Ordinal);
            var (hasManifest, liveTables, logNumber, prevLogNumber) = TryReadManifest(dbDir);

            foreach (var file in Directory.EnumerateFiles(dbDir))
            {
                string ext = Path.GetExtension(file);
                bool isTable = ext.Equals(".ldb", StringComparison.OrdinalIgnoreCase) || ext.Equals(".sst", StringComparison.OrdinalIgnoreCase);
                bool isLog = ext.Equals(".log", StringComparison.OrdinalIgnoreCase);
                if (!isTable && !isLog) continue;

                string stem = Path.GetFileNameWithoutExtension(file);
                bool hasNum = ulong.TryParse(stem, NumberStyles.Integer, CultureInfo.InvariantCulture, out ulong fileNum);
                if (hasManifest && hasNum)
                {
                    if (isTable && !liveTables.Contains(fileNum)) continue;
                    if (isLog && fileNum < logNumber && fileNum != prevLogNumber) continue;
                }

                try
                {
                    byte[] bytes = ReadSharedBytes(file);
                    if (isTable) ReadSst(bytes, latest);
                    else ReadWal(bytes, latest);
                }
                catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is InvalidDataException)
                {
                    // Vortex may compact or unlink a file concurrently; keep whatever else succeeded.
                }
            }

            var result = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var pair in latest)
                if (pair.Value.Type == 1) result[pair.Key] = pair.Value.Value;
            return result;
        }

        static byte[] ReadSharedBytes(string path)
        {
            using (var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var ms = new MemoryStream((int)Math.Min(fs.Length, int.MaxValue)))
            {
                fs.CopyTo(ms);
                return ms.ToArray();
            }
        }

        static (bool Ok, HashSet<ulong> LiveTables, ulong LogNumber, ulong PrevLogNumber) TryReadManifest(string dbDir)
        {
            var live = new HashSet<ulong>();
            ulong logNumber = 0, prevLogNumber = 0;
            try
            {
                string currentPath = Path.Combine(dbDir, "CURRENT");
                if (!File.Exists(currentPath)) return (false, live, 0, 0);
                string manifestName = Encoding.UTF8.GetString(ReadSharedBytes(currentPath)).Trim();
                if (manifestName.Length == 0) return (false, live, 0, 0);
                string manifestPath = Path.Combine(dbDir, manifestName);
                if (!File.Exists(manifestPath)) return (false, live, 0, 0);

                foreach (var rec in ReadWalRecords(ReadSharedBytes(manifestPath)))
                {
                    int p = 0;
                    while (p < rec.Length)
                    {
                        if (!TryReadVarint(rec, ref p, out ulong tag)) break;
                        switch (tag)
                        {
                            case 1: // comparator
                                if (!SkipSlice(rec, ref p)) p = rec.Length;
                                break;
                            case 2: // log_number
                                if (!TryReadVarint(rec, ref p, out logNumber)) p = rec.Length;
                                break;
                            case 3: // next_file_number
                            case 4: // last_sequence
                                if (!TryReadVarint(rec, ref p, out _)) p = rec.Length;
                                break;
                            case 5: // compact_pointer
                                if (!TryReadVarint(rec, ref p, out _) || !SkipSlice(rec, ref p)) p = rec.Length;
                                break;
                            case 6: // deleted_file
                                if (!TryReadVarint(rec, ref p, out _) || !TryReadVarint(rec, ref p, out ulong delNum)) p = rec.Length;
                                else live.Remove(delNum);
                                break;
                            case 7: // new_file
                                if (!TryReadVarint(rec, ref p, out _) || !TryReadVarint(rec, ref p, out ulong addNum)
                                    || !TryReadVarint(rec, ref p, out _) || !SkipSlice(rec, ref p) || !SkipSlice(rec, ref p)) p = rec.Length;
                                else live.Add(addNum);
                                break;
                            case 9: // prev_log_number
                                if (!TryReadVarint(rec, ref p, out prevLogNumber)) p = rec.Length;
                                break;
                            default:
                                p = rec.Length;
                                break;
                        }
                    }
                }
                return (true, live, logNumber, prevLogNumber);
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                return (false, live, 0, 0);
            }
        }

        static void ReadSst(byte[] data, Dictionary<string, (ulong Seq, byte Type, string Value)> latest)
        {
            if (data.Length < 48) return;
            if (ReadUInt64LE(data, data.Length - 8) != TableMagic) return;

            int fp = data.Length - 48;
            if (!TryReadVarint(data, ref fp, out _) || !TryReadVarint(data, ref fp, out _)) return; // metaindex handle
            if (!TryReadVarint(data, ref fp, out ulong idxOff) || !TryReadVarint(data, ref fp, out ulong idxSize)) return;

            foreach (var (_, handle) in ReadBlock(data, idxOff, idxSize))
            {
                int hp = 0;
                if (!TryReadVarint(handle, ref hp, out ulong blkOff) || !TryReadVarint(handle, ref hp, out ulong blkSize)) continue;
                foreach (var (ikey, val) in ReadBlock(data, blkOff, blkSize))
                {
                    if (ikey.Length < 8) continue;
                    ulong tag = ReadUInt64LE(ikey, ikey.Length - 8);
                    ulong seq = tag >> 8;
                    byte type = (byte)(tag & 0xff);
                    if (type > 1) continue;
                    string key = Encoding.UTF8.GetString(ikey, 0, ikey.Length - 8);
                    if (!IsInterestingKey(key)) continue;
                    if (!latest.TryGetValue(key, out var cur) || seq > cur.Seq)
                        latest[key] = (seq, type, type == 1 ? Encoding.UTF8.GetString(val) : "");
                }
            }
        }

        static void ReadWal(byte[] data, Dictionary<string, (ulong Seq, byte Type, string Value)> latest)
        {
            foreach (var rec in ReadWalRecords(data))
            {
                if (rec.Length < 12) continue;
                ulong seq = ReadUInt64LE(rec, 0);
                uint count = ReadUInt32LE(rec, 8);
                int p = 12;
                for (uint i = 0; i < count && p < rec.Length; i++)
                {
                    byte type = rec[p++];
                    if (type > 1) break;
                    if (!TryReadSlice(rec, ref p, out byte[] keyBytes)) break;
                    byte[] valBytes = Array.Empty<byte>();
                    if (type == 1 && !TryReadSlice(rec, ref p, out valBytes)) break;

                    string key = Encoding.UTF8.GetString(keyBytes);
                    if (!IsInterestingKey(key)) continue;
                    ulong entrySeq = seq + i;
                    if (!latest.TryGetValue(key, out var cur) || entrySeq > cur.Seq)
                        latest[key] = (entrySeq, type, type == 1 ? Encoding.UTF8.GetString(valBytes) : "");
                }
            }
        }

        static List<byte[]> ReadWalRecords(byte[] data)
        {
            var records = new List<byte[]>();
            var partial = new MemoryStream();
            bool inPartial = false;
            int pos = 0;
            while (pos + 7 <= data.Length)
            {
                int rem = WalBlockSize - (pos % WalBlockSize);
                if (rem < 7) { pos += rem; continue; }
                ushort length = (ushort)(data[pos + 4] | (data[pos + 5] << 8));
                byte rtype = data[pos + 6];
                pos += 7;
                if (rtype == 0 && length == 0)
                {
                    int skip = WalBlockSize - (pos % WalBlockSize);
                    if (skip < WalBlockSize) pos += skip;
                    continue;
                }
                if (pos + length > data.Length) break;
                switch (rtype)
                {
                    case 1: // Full
                        var full = new byte[length];
                        Buffer.BlockCopy(data, pos, full, 0, length);
                        records.Add(full);
                        inPartial = false;
                        break;
                    case 2: // First
                        partial.SetLength(0);
                        partial.Write(data, pos, length);
                        inPartial = true;
                        break;
                    case 3: // Middle
                        if (inPartial) partial.Write(data, pos, length);
                        break;
                    case 4: // Last
                        if (inPartial)
                        {
                            partial.Write(data, pos, length);
                            records.Add(partial.ToArray());
                            inPartial = false;
                        }
                        break;
                }
                pos += length;
            }
            return records;
        }

        static List<(byte[] Key, byte[] Value)> ReadBlock(byte[] data, ulong offset, ulong size)
        {
            var entries = new List<(byte[], byte[])>();
            if (offset > (ulong)data.Length || size > (ulong)data.Length || offset + size + 5 > (ulong)data.Length) return entries;
            int off = (int)offset, sz = (int)size;
            byte compression = data[off + sz];
            byte[] raw;
            if (compression == 0)
            {
                raw = new byte[sz];
                Buffer.BlockCopy(data, off, raw, 0, sz);
            }
            else if (compression == 1)
            {
                raw = SnappyDecompress(data, off, sz);
            }
            else return entries;

            if (raw.Length < 4) return entries;
            uint restarts = ReadUInt32LE(raw, raw.Length - 4);
            long limitLong = (long)raw.Length - 4L - 4L * restarts;
            if (limitLong < 0 || limitLong > raw.Length) return entries;
            int limit = (int)limitLong;

            byte[] prevKey = Array.Empty<byte>();
            int p = 0;
            while (p < limit)
            {
                if (!TryReadVarint(raw, ref p, out ulong shared) || !TryReadVarint(raw, ref p, out ulong nonShared) || !TryReadVarint(raw, ref p, out ulong valLen))
                    break;
                if (shared > (ulong)prevKey.Length || nonShared > (ulong)(limit - p)) break;
                int sh = (int)shared, nsh = (int)nonShared;
                var key = new byte[sh + nsh];
                if (sh > 0) Buffer.BlockCopy(prevKey, 0, key, 0, sh);
                if (nsh > 0) Buffer.BlockCopy(raw, p, key, sh, nsh);
                p += nsh;

                if (valLen > (ulong)(limit - p)) break;
                int vl = (int)valLen;
                var val = new byte[vl];
                if (vl > 0) Buffer.BlockCopy(raw, p, val, 0, vl);
                p += vl;

                prevKey = key;
                entries.Add((key, val));
            }
            return entries;
        }

        internal static byte[] SnappyDecompress(byte[] src, int offset, int length)
        {
            int pos = offset, end = offset + length;
            if (!TryReadVarint(src, ref pos, out ulong expectedLen) || expectedLen > MaxSnappyBytes)
                throw new InvalidDataException("Invalid Snappy block length.");
            var output = new byte[(int)expectedLen];
            int outPos = 0;

            while (pos < end)
            {
                byte tag = src[pos++];
                int tagType = tag & 3;
                if (tagType == 0)
                {
                    int litLen = tag >> 2;
                    if (litLen < 60) litLen += 1;
                    else
                    {
                        int extraBytes = litLen - 59;
                        if (pos + extraBytes > end) throw new InvalidDataException("Truncated Snappy literal length.");
                        int len = 0;
                        for (int i = 0; i < extraBytes; i++) len |= src[pos++] << (8 * i);
                        litLen = len + 1;
                    }
                    if (litLen < 0 || pos + litLen > end || outPos + litLen > output.Length)
                        throw new InvalidDataException("Snappy literal out of bounds.");
                    Buffer.BlockCopy(src, pos, output, outPos, litLen);
                    pos += litLen;
                    outPos += litLen;
                }
                else
                {
                    int copyLen, copyOffset;
                    if (tagType == 1)
                    {
                        if (pos >= end) throw new InvalidDataException("Truncated Snappy copy-1.");
                        copyLen = ((tag >> 2) & 7) + 4;
                        copyOffset = ((tag & 0xe0) << 3) | src[pos++];
                    }
                    else if (tagType == 2)
                    {
                        if (pos + 2 > end) throw new InvalidDataException("Truncated Snappy copy-2.");
                        copyLen = (tag >> 2) + 1;
                        copyOffset = src[pos] | (src[pos + 1] << 8);
                        pos += 2;
                    }
                    else
                    {
                        if (pos + 4 > end) throw new InvalidDataException("Truncated Snappy copy-4.");
                        copyLen = (tag >> 2) + 1;
                        uint off32 = ReadUInt32LE(src, pos);
                        if (off32 > int.MaxValue) throw new InvalidDataException("Snappy copy-4 offset overflow.");
                        copyOffset = (int)off32;
                        pos += 4;
                    }
                    if (copyOffset <= 0 || copyOffset > outPos || outPos + copyLen > output.Length)
                        throw new InvalidDataException("Snappy copy out of bounds.");
                    for (int i = 0; i < copyLen; i++)
                    {
                        output[outPos] = output[outPos - copyOffset];
                        outPos++;
                    }
                }
            }
            if (outPos != output.Length) throw new InvalidDataException("Snappy output length mismatch.");
            return output;
        }

        static bool TryReadVarint(byte[] data, ref int pos, out ulong value)
        {
            value = 0;
            int shift = 0;
            while (pos < data.Length && shift < 64)
            {
                byte b = data[pos++];
                value |= (ulong)(b & 0x7f) << shift;
                if ((b & 0x80) == 0) return true;
                shift += 7;
            }
            return false;
        }

        static bool SkipSlice(byte[] data, ref int pos)
        {
            if (!TryReadVarint(data, ref pos, out ulong len) || len > (ulong)(data.Length - pos)) return false;
            pos += (int)len;
            return true;
        }

        static bool TryReadSlice(byte[] data, ref int pos, out byte[] slice)
        {
            slice = Array.Empty<byte>();
            if (!TryReadVarint(data, ref pos, out ulong len) || len > (ulong)(data.Length - pos)) return false;
            int n = (int)len;
            slice = new byte[n];
            if (n > 0) Buffer.BlockCopy(data, pos, slice, 0, n);
            pos += n;
            return true;
        }

        static uint ReadUInt32LE(byte[] data, int offset) =>
            (uint)(data[offset] | (data[offset + 1] << 8) | (data[offset + 2] << 16) | (data[offset + 3] << 24));

        static ulong ReadUInt64LE(byte[] data, int offset) =>
            ReadUInt32LE(data, offset) | ((ulong)ReadUInt32LE(data, offset + 4) << 32);
    }
}
