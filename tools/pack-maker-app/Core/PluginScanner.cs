using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace PackMaker.Core
{
    /// <summary>Reads the NPCs and head parts a mod's plugin adds. Skips every other group, so big plugins stay quick.</summary>
    public sealed class PluginScanner
    {
        const int MaxRecordBytes = 64 * 1024 * 1024;
        public readonly List<Person> People = new List<Person>();
        public readonly List<string> HeadPartIds = new List<string>();

        public static PluginScanner Scan(string path)
        {
            var result = new PluginScanner();
            string plugin = Path.GetFileName(path);
            using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var r = new BinaryReader(file))
            {
                if (file.Length < 24 || Tag(r) != "TES4") return result;
                uint headerSize = r.ReadUInt32(), flags = r.ReadUInt32();
                if (24 + headerSize > file.Length) return result;
                file.Position = 24;
                bool localized = (flags & 0x80) != 0;
                uint mask = (flags & 0x100) != 0 || plugin.EndsWith(".esl", StringComparison.OrdinalIgnoreCase) ? 0xFFFu : (flags & 0x400) != 0 ? 0xFFFFu : 0xFFFFFFu;
                var masters = Fields(r.ReadBytes((int)headerSize)).Where(f => f.Key == "MAST").Select(f => Text(f.Value)).ToList();
                int starfield = masters.FindIndex(m => m.Equals("Starfield.esm", StringComparison.OrdinalIgnoreCase));

                while (file.Position + 24 <= file.Length)
                {
                    long start = file.Position;
                    if (Tag(r) != "GRUP") break;
                    uint size = r.ReadUInt32();
                    string label = Tag(r);
                    if (size < 24 || start + size > file.Length) break;
                    long end = start + size;
                    file.Position = start + 24;
                    while ((label == "NPC_" || label == "HDPT") && file.Position + 24 <= end)
                    {
                        string type = Tag(r);
                        uint length = r.ReadUInt32(), recordFlags = r.ReadUInt32(), raw = r.ReadUInt32();
                        file.Position += 8;
                        if (file.Position + length > end) break;
                        // Only what this plugin adds: changes to another plugin's record belong to that plugin.
                        if (type != label || raw >> 24 < masters.Count || length > MaxRecordBytes) { file.Position += length; continue; }
                        var data = r.ReadBytes((int)length);
                        if ((recordFlags & 0x40000) != 0) data = Inflate(data);
                        result.Add(type, plugin, raw & mask, Fields(data), localized, starfield);
                    }
                    file.Position = end;
                }
            }
            return result;
        }

        void Add(string type, string plugin, uint id, IEnumerable<KeyValuePair<string, byte[]>> fields, bool localized, int starfield)
        {
            string editorId = "", name = "";
            uint? stats = null, race = null;
            foreach (var f in fields)
            {
                if (f.Key == "EDID") editorId = Text(f.Value);
                else if (f.Key == "FULL" && !localized) name = Text(f.Value).Trim();
                else if (f.Key == "ACBS" && f.Value.Length >= 4) stats = BitConverter.ToUInt32(f.Value, 0);
                else if (f.Key == "RNAM" && f.Value.Length == 4) race = BitConverter.ToUInt32(f.Value, 0);
            }
            if (type == "HDPT")
            {
                if (editorId.Length > 0) HeadPartIds.Add(editorId);
                return;
            }
            if (stats == null || id == 0 || Regex.IsMatch(editorId, "AUDIOONLY|NOAPPEARANCEDATA", RegexOptions.IgnoreCase)) return;
            People.Add(new Person
            {
                Name = name.Length > 0 ? name : Readable(editorId, id),
                Plugin = plugin,
                FormId = id,
                Sex = (stats.Value & 1) != 0 ? 'F' : 'M',
                IsHuman = race.HasValue && race.Value >> 24 == starfield && (race.Value & 0xFFFFFF) == 0x347D,
                Group = "mod",
                Place = plugin,
                EditorId = editorId,
            });
        }

        static string Readable(string editorId, uint id)
        {
            string s = Regex.Replace(Regex.Replace(editorId, "^[^_]+_", "").Replace('_', ' '), "([a-z])([A-Z])", "$1 $2").Trim();
            return s.Length > 0 ? s : $"NPC {id:X8}";
        }

        static string Tag(BinaryReader r) => Encoding.ASCII.GetString(r.ReadBytes(4));
        static string Text(byte[] b) => Encoding.UTF8.GetString(b).TrimEnd('\0');

        static byte[] Inflate(byte[] data)
        {
            if (data.Length < 6) return new byte[0];
            // A 4-byte size and a 2-byte zlib header come before the deflate data.
            uint expected = BitConverter.ToUInt32(data, 0);
            if (expected > MaxRecordBytes) throw new InvalidDataException("Compressed plugin record exceeds size limit.");
            using (var input = new DeflateStream(new MemoryStream(data, 6, data.Length - 6), CompressionMode.Decompress))
            using (var output = new MemoryStream((int)Math.Min(expected, 65536u)))
            {
                var buf = new byte[16384];
                int read;
                while ((read = input.Read(buf, 0, buf.Length)) > 0)
                {
                    if (output.Length + read > MaxRecordBytes) throw new InvalidDataException("Decompressed plugin record exceeds size limit.");
                    output.Write(buf, 0, read);
                }
                return output.ToArray();
            }
        }

        static IEnumerable<KeyValuePair<string, byte[]>> Fields(byte[] b)
        {
            int at = 0;
            long big = -1;
            while (at + 6 <= b.Length)
            {
                string tag = Encoding.ASCII.GetString(b, at, 4);
                long length = big >= 0 ? big : BitConverter.ToUInt16(b, at + 4);
                at += 6;
                big = -1;
                if (at + length > b.Length) yield break;
                // XXXX holds the real size of the next field when it doesn't fit in 16 bits.
                if (tag == "XXXX" && length >= 4) big = BitConverter.ToUInt32(b, at);
                else
                {
                    var value = new byte[length];
                    Array.Copy(b, at, value, 0, length);
                    yield return new KeyValuePair<string, byte[]>(tag, value);
                }
                at += (int)length;
            }
        }
    }
}
