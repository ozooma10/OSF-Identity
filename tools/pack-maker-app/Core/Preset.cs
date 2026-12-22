using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;

namespace PackMaker.Core
{
    public sealed class PresetException : Exception
    {
        public readonly string Code;
        public PresetException(string code, string message) : base(message) { Code = code; }
    }

    /// <summary>
    /// A CharGenMenu .json or Creation Kit .npc preset that passed the same checks as
    /// src/Config/Preset.cpp, plus what the app needs to know about it.
    /// </summary>
    public sealed class Preset
    {
        public const int MaxBytes = 32 * 1024 * 1024;
        const double TintSteps = 128.0;

        public string Extension = ".json";
        public byte[] Bytes = new byte[0];
        public char Sex;
        public bool IsHuman;
        public string Race = "";
        public string InnerName = "";
        public bool HasBody;
        /// <summary>Plugins a .json preset depends on, without Starfield.esm.</summary>
        public List<string> Plugins = new List<string>();
        /// <summary>Head part editor IDs of an .npc preset, which doesn't record plugins.</summary>
        public List<string> HeadPartIds = new List<string>();
        public List<string> Textures = new List<string>();
        public Dictionary<uint, double> Sliders = new Dictionary<uint, double>();
        /// <summary>Harmless format mistakes that were corrected while loading.</summary>
        public List<string> Repairs = new List<string>();

        public static bool IsPresetName(string name) =>
            name.EndsWith(".json", StringComparison.OrdinalIgnoreCase) || name.EndsWith(".npc", StringComparison.OrdinalIgnoreCase);

        public static string Hash(byte[] bytes)
        {
            using (var sha = SHA256.Create()) return string.Concat(sha.ComputeHash(bytes).Select(b => b.ToString("x2")));
        }

        /// <summary>Checks a preset, correcting mistakes that have exactly one right answer.</summary>
        /// <exception cref="PresetException">Identity wouldn't accept it.</exception>
        public static Preset Load(string fileName, byte[] bytes)
        {
            string ext = Path.GetExtension(fileName).ToLowerInvariant();
            if (ext != ".json" && ext != ".npc") throw Fail("invalid_extension", "It isn't a .json or .npc preset.");
            var repairs = new List<string>();
            while (true)
            {
                try
                {
                    var preset = Check(ext, bytes);
                    preset.Repairs = repairs;
                    return preset;
                }
                catch (PresetException e)
                {
                    string? done = Repair(e.Code, ref ext, ref bytes);
                    if (done == null || repairs.Contains(done)) throw;
                    repairs.Add(done);
                }
            }
        }

        // ---- Checks (mirror src/Config/Preset.cpp and JsonSchema.h) ----

        static PresetException Fail(string code, string message) => new PresetException(code, message);

        static JsonNode Decode(byte[] bytes)
        {
            if (bytes.Length == 0 || bytes.Length > MaxBytes) throw Fail("invalid_size", "The file is empty or too big.");
            if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) throw Fail("utf8_bom", "The file starts with a byte-order mark.");
            string text;
            try { text = new UTF8Encoding(false, true).GetString(bytes); }
            catch (ArgumentException) { throw Fail("invalid_utf8", "The file isn't UTF-8 text."); }
            try { return JsonNode.Parse(text); }
            catch (FormatException e) { throw Fail("invalid_json", $"The file is damaged: {e.Message}."); }
        }

        static Preset Check(string ext, byte[] bytes)
        {
            var doc = Decode(bytes);
            if (!doc.IsObject) throw Fail("invalid_json", "The file isn't a preset.");
            var preset = ext == ".json" ? CheckJson(doc) : CheckNpc(doc);
            preset.Extension = ext;
            preset.Bytes = bytes;
            return preset;
        }

        static JsonNode Keys(JsonNode? node, string where, string required, string optional = "")
        {
            if (node == null || !node.IsObject) throw Fail("invalid_type", $"{where} is missing or damaged.");
            var need = required.Split(' ');
            var opt = optional.Length == 0 ? new string[0] : optional.Split(' ');
            foreach (var key in need)
                if (node[key] == null) throw Fail("missing_key", $"{where} has no “{key}”.");
            foreach (var m in node.Members)
                if (!need.Contains(m.Key) && !opt.Contains(m.Key)) throw Fail("unknown_key", $"{where} has an unknown value, “{m.Key}”.");
            return node;
        }

        static bool Clean(string s) => s.All(c => c >= 0x20 && c != 0x7F);

        static string Str(JsonNode parent, string key, bool allowEmpty = true)
        {
            var n = parent[key];
            if (n == null || !n.IsString || !Clean(n.Text) || (!allowEmpty && n.Text.Length == 0)) throw Fail("invalid_string", $"“{key}” isn't valid text.");
            return n.Text;
        }

        static string Name(string key)
        {
            if (key.Length == 0 || !Clean(key)) throw Fail("invalid_string", "A face slider has an invalid name.");
            return key;
        }

        static long Int(JsonNode? n, string name, long min, long max)
        {
            if (n == null || !n.TryInteger(out long v) || v < min || v > max) throw Fail("invalid_integer", $"“{name}” isn't a whole number from {min} to {max}.");
            return v;
        }

        static double Num(JsonNode? n, string name, double min, double max)
        {
            if (n == null || n.Kind != JsonKind.Number) throw Fail("number_out_of_range", $"“{name}” isn't a number.");
            if (!n.TryDouble(out double v) || v < min || v > max) throw Fail("number_out_of_range", $"“{name}” isn't between {min} and {max}.");
            return v;
        }

        static List<JsonNode> Arr(JsonNode parent, string key)
        {
            var n = parent[key];
            if (n == null || !n.IsArray) throw Fail("invalid_type", $"“{key}” isn't a list.");
            return n.Items;
        }

        static List<KeyValuePair<string, JsonNode>> Obj(JsonNode parent, string key)
        {
            var n = parent[key];
            if (n == null || !n.IsObject) throw Fail("invalid_type", $"“{key}” isn't a group of values.");
            return n.Members;
        }

        // The JSON reader keeps the raw members so edits can preserve the file.
        // Validate only the last value of each key, just like the game and web editor.
        static Dictionary<string, JsonNode> LastValues(List<KeyValuePair<string, JsonNode>> members)
        {
            var values = new Dictionary<string, JsonNode>(StringComparer.Ordinal);
            foreach (var member in members) values[member.Key] = member.Value;
            return values;
        }

        static char SexOf(JsonNode doc, string key)
        {
            string s = Str(doc, key);
            if (s != "Female" && s != "Male") throw Fail("unsupported_value", $"“{key}” must be Male or Female.");
            return s[0];
        }

        static bool Body(JsonNode? n)
        {
            if (n == null || n.Kind == JsonKind.Null) return false;
            if (!n.IsArray || (n.Items.Count != 0 && n.Items.Count != 5)) throw Fail("count_out_of_range", "The body shape must have five values.");
            foreach (var v in n.Items) Num(v, "body shape", -1, 1);
            return n.Items.Count == 5;
        }

        static void Intensity(JsonNode layer, bool stepped)
        {
            double v = Num(layer["Intensity"], "Intensity", 0, 1) * TintSteps;
            if (stepped && Math.Abs(v - Math.Round(v)) > 1e-6) throw Fail("tint_steps", "A face layer's strength isn't a 1/128 step.");
        }

        static bool TryFormRef(string text, out string plugin, out uint id)
        {
            plugin = "";
            id = 0;
            int bar = text.IndexOf('|');
            if (bar <= 0 || text.IndexOf('|', bar + 1) >= 0) return false;
            plugin = text.Substring(0, bar);
            return Person.IsPluginName(plugin) && Person.TryFormId(text.Substring(bar + 1), out id);
        }

        static Preset CheckJson(JsonNode doc)
        {
            var version = doc["Version"];
            if (version == null && doc["RaceFormID"] != null) throw Fail("wrong_extension", "This is a Creation Kit preset and should end in .npc.");
            if (version != null && (!version.TryInteger(out long v) || v != 2)) throw Fail("unsupported_version", "It wasn't saved by CharGenMenu 2. Open it in CharGenMenu and save it again.");
            Keys(doc, "The preset", "AdditionalSliders Dependencies EyeColor EyebrowColor FacialHairColor Gender HairColor HeadPartData HeadParts JewelryColor Morphs Name Pronoun Race ShapeBlendData SkinTone Teeth Version Weight unk470", "BodyMorphRegionValues");
            foreach (var key in "EyeColor EyebrowColor FacialHairColor HairColor JewelryColor Teeth unk470".Split(' ')) Str(doc, key);
            Int(doc["Pronoun"], "Pronoun", 0, 255);
            Int(doc["SkinTone"], "SkinTone", 0, 255);

            var p = new Preset { InnerName = Str(doc, "Name").Trim(), Sex = SexOf(doc, "Gender") };

            var plugins = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var d in Arr(doc, "Dependencies"))
            {
                if (!d.IsString || !Person.IsPluginName(d.Text)) throw Fail("invalid_plugin_name", "It lists a required plugin with an invalid name.");
                if (!plugins.Add(d.Text)) throw Fail("dependencies", $"It lists {d.Text} twice.");
                if (!d.Text.Equals("Starfield.esm", StringComparison.OrdinalIgnoreCase)) p.Plugins.Add(d.Text);
            }
            if (!TryFormRef(Str(doc, "Race"), out string racePlugin, out uint raceId)) throw Fail("invalid_form_reference", "Its race isn't valid.");
            if (!plugins.Contains(racePlugin)) throw Fail("dependencies", $"It doesn't list {racePlugin} as required.");
            p.Race = $"{racePlugin}|{raceId:X}";
            p.IsHuman = p.Race.Equals("Starfield.esm|347D", StringComparison.OrdinalIgnoreCase);

            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var h in Arr(doc, "HeadParts"))
            {
                if (!h.IsString || !TryFormRef(h.Text, out string plugin, out uint id)) throw Fail("invalid_form_reference", "It has an invalid head part.");
                if (!plugins.Contains(plugin)) throw Fail("dependencies", $"It doesn't list {plugin} as required.");
                if (!seen.Add($"{plugin}|{id:X}")) throw Fail("duplicate_headpart", "It lists the same head part twice.");
            }

            p.HasBody = Body(doc["BodyMorphRegionValues"]);
            foreach (var m in Keys(doc["Weight"], "Weight", "Heavy Muscular Thin").Members) Num(m.Value, m.Key, 0, 1);
            foreach (var m in LastValues(Obj(doc, "ShapeBlendData"))) Num(m.Value, Name(m.Key), 0, 1);
            var regionIds = new HashSet<uint>();
            foreach (var region in LastValues(Obj(doc, "Morphs")))
            {
                if (!TryUInt(region.Key, out uint id) || !region.Value.IsObject) throw Fail("invalid_integer", "A face region has an invalid number.");
                if (!regionIds.Add(id)) throw Fail("duplicate_numeric_id", $"Morphs contains more than one spelling of region ID {id}.");
                foreach (var m in LastValues(region.Value.Members)) Num(m.Value, Name(m.Key), -1, 1);
            }
            foreach (var m in LastValues(Obj(doc, "AdditionalSliders")))
            {
                if (!TryUInt(m.Key, out uint id) || id == 0) throw Fail("invalid_integer", "A face slider has an invalid number.");
                if (p.Sliders.ContainsKey(id)) throw Fail("duplicate_numeric_id", $"AdditionalSliders contains more than one spelling of slider ID {id}.");
                p.Sliders.Add(id, Num(m.Value, "face slider", -1, 1));
            }
            foreach (var layer in Arr(doc, "HeadPartData"))
            {
                Keys(layer, "A face layer", "Color Group Intensity Name Texture Type unk04");
                Str(layer, "Group", false);
                Str(layer, "Name", false);
                string tex = Str(layer, "Texture", false);
                Int(layer["Type"], "Type", 1, 2);
                Intensity(layer, true);
                if (!IsTexturePath(tex)) throw Fail("invalid_texture_path", $"A face layer uses an invalid texture path, “{tex}”.");
                foreach (var m in Keys(layer["Color"], "A face layer's color", "a b g r").Members) Int(m.Value, m.Key, 0, 255);
                Int(layer["unk04"], "unk04", 0, uint.MaxValue);
                p.Textures.Add(tex.Replace('\\', '/'));
            }
            return p;
        }

        static Preset CheckNpc(JsonNode doc)
        {
            if (doc["Version"] != null && doc["RaceFormID"] == null) throw Fail("wrong_extension", "This is a CharGenMenu preset and should end in .json.");
            Keys(doc, "The preset", "BodyMorphRegionValuesA BrowHairColor EyeColor FacialBoneRegionDataA FacialHairColor FacialMorphSliderDataA HairColor JewelryColor MiscHeadPartsA MorphWeights NPCFormEditorID PostBlendFaceCustomization RaceFormID Sex SkinTone TeethCustomization UniqueHeadPartsA");
            foreach (var key in "BrowHairColor EyeColor FacialHairColor HairColor JewelryColor TeethCustomization".Split(' ')) Str(doc, key);

            string editorId = Str(doc, "NPCFormEditorID");
            var p = new Preset { InnerName = editorId.Trim(), Sex = SexOf(doc, "Sex"), Race = Str(doc, "RaceFormID", false) };
            // CharGenMenu's .npc export leaves the editor ID empty and writes padding into SkinTone.
            bool fromCharGen = editorId.Length == 0;
            Int(doc["SkinTone"], "SkinTone", 0, fromCharGen ? uint.MaxValue : 255);
            p.IsHuman = p.Race.Equals("HumanRace", StringComparison.OrdinalIgnoreCase);
            p.HasBody = Body(doc["BodyMorphRegionValuesA"]);
            foreach (var m in Keys(doc["MorphWeights"], "MorphWeights", "x y z").Members) Num(m.Value, m.Key, 0, 1);
            foreach (var key in new[] { "MiscHeadPartsA", "UniqueHeadPartsA" })
                foreach (var h in Arr(doc, key))
                {
                    if (!h.IsString || !Clean(h.Text)) throw Fail("invalid_string", "It has an invalid head part.");
                    if (h.Text.Length > 0) p.HeadPartIds.Add(h.Text);
                }
            foreach (var m in Arr(doc, "FacialMorphSliderDataA"))
            {
                Keys(m, "A face shape", "Name Value");
                Str(m, "Name", false);
                Num(m["Value"], "Value", 0, 1);
            }
            foreach (var r in Arr(doc, "FacialBoneRegionDataA"))
            {
                Keys(r, "A face region", "RegionID SlidersA");
                Int(r["RegionID"], "RegionID", int.MinValue, uint.MaxValue);
                foreach (var s in Arr(r, "SlidersA"))
                {
                    Keys(s, "A face slider", "GroupName ID Value");
                    string group = Str(s, "GroupName");
                    uint id = SliderId(s);
                    if (id == 0 && group.Length == 0) throw Fail("missing_slider_group", "A face slider with ID 0 needs a GroupName.");
                    p.AddSlider(id, Num(s["Value"], "Value", -1, 1));
                }
            }
            foreach (var layer in Arr(Keys(doc["PostBlendFaceCustomization"], "PostBlendFaceCustomization", "LayersA"), "LayersA"))
            {
                Keys(layer, "A face layer", "Intensity ModulationValue Name Value");
                Str(layer, "Name", false);
                Str(Keys(layer["Value"], "A face layer's value", "Value"), "Value");
                var mod = Keys(layer["ModulationValue"], "A face layer's color", "Value", "CustomColorValue");
                Str(mod, "Value");
                var color = mod["CustomColorValue"];
                if (color != null && color.Kind != JsonKind.Null)
                    foreach (var m in Keys(color, "A face layer's color", "Blue Green Red Rough").Members) Int(m.Value, m.Key, 0, 255);
                Intensity(layer, fromCharGen);
            }
            return p;
        }

        // The Creation Kit writes 32-bit IDs as signed numbers.
        static uint SliderId(JsonNode slider) => unchecked((uint)Int(slider["ID"], "ID", int.MinValue, uint.MaxValue));

        void AddSlider(uint id, double value)
        {
            if (id == 0) return;
            if (!Sliders.TryGetValue(id, out double old) || Math.Abs(value) > Math.Abs(old)) Sliders[id] = value;
        }

        static bool TryUInt(string s, out uint value) => uint.TryParse(s, NumberStyles.None, CultureInfo.InvariantCulture, out value);

        static bool IsTexturePath(string raw)
        {
            string t = raw.Replace('\\', '/');
            return t.StartsWith("textures/", StringComparison.OrdinalIgnoreCase) && t.EndsWith(".dds", StringComparison.OrdinalIgnoreCase)
                && t.IndexOfAny(":*?\"<>|".ToCharArray()) < 0 && !t.Contains("//") && !t.Contains("/./") && !t.Contains("/../");
        }

        // ---- Changes ----

        static byte[] Encode(JsonNode doc) => new UTF8Encoding(false).GetBytes(doc.Write());

        static string? Repair(string code, ref string ext, ref byte[] bytes)
        {
            switch (code)
            {
                case "utf8_bom":
                    bytes = bytes.Skip(3).ToArray();
                    return "removed a byte-order mark";
                case "wrong_extension":
                    ext = ext == ".json" ? ".npc" : ".json";
                    return $"changed the file type to {ext}";
                case "dependencies":
                case "duplicate_headpart":
                case "tint_steps":
                    break;
                default:
                    return null;
            }

            var doc = Decode(bytes);
            string done;
            if (code == "dependencies")
            {
                var names = Arr(doc, "Dependencies").Select(d => d.Text).ToList();
                foreach (var text in new[] { doc["Race"]!.Text }.Concat(Arr(doc, "HeadParts").Select(h => h.Text)))
                    if (TryFormRef(text, out string plugin, out _)) names.Add(plugin);
                doc["Dependencies"]!.Items = names.Distinct(StringComparer.OrdinalIgnoreCase).Select(JsonNode.Of).ToList();
                done = "completed the list of required plugins";
            }
            else if (code == "duplicate_headpart")
            {
                var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                Arr(doc, "HeadParts").RemoveAll(h => TryFormRef(h.Text, out string plugin, out uint id) && !seen.Add($"{plugin}|{id:X}"));
                done = "removed a repeated head part";
            }
            else
            {
                foreach (var layer in ext == ".json" ? Arr(doc, "HeadPartData") : Arr(doc["PostBlendFaceCustomization"]!, "LayersA"))
                    if (layer["Intensity"] is JsonNode n && n.Kind == JsonKind.Number) layer.Set("Intensity", JsonNode.Number(Math.Round(n.AsDouble() * TintSteps) / TintSteps));
                done = "rounded the strength of face layers";
            }
            bytes = Encode(doc);
            return done;
        }

        public Preset WithoutSliders(ICollection<uint> ids)
        {
            var doc = Decode(Bytes);
            if (Extension == ".json") Obj(doc, "AdditionalSliders").RemoveAll(m => ids.Contains(uint.Parse(m.Key, CultureInfo.InvariantCulture)));
            else
                Arr(doc, "FacialBoneRegionDataA").RemoveAll(r =>
                    Arr(r, "SlidersA").RemoveAll(s => ids.Contains(SliderId(s))) > 0 && Arr(r, "SlidersA").Count == 0);
            return Load("preset" + Extension, Encode(doc));
        }
    }
}
