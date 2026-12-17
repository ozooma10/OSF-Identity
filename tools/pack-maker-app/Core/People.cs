using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace PackMaker.Core
{
    /// <summary>An NPC a look can be given to.</summary>
    public sealed class Person
    {
        public string Name { get; set; } = "";
        public string Plugin = "";
        public uint FormId;
        /// <summary>'F', 'M', or '?' for an NPC entered by ID.</summary>
        public char Sex = '?';
        public bool IsHuman = true;
        /// <summary>companion, constellation, crew, named, mod or id.</summary>
        public string Group = "named";
        /// <summary>Where they're from, to tell people with the same name apart.</summary>
        public string Place { get; set; } = "";
        public string EditorId { get; set; } = "";

        public string Key => KeyOf(Plugin, FormId);
        public static string KeyOf(string plugin, uint id) => $"{plugin.ToLowerInvariant()}/{id:X8}";

        public bool Fits(Preset p) => Group == "id" || (Sex == p.Sex && IsHuman == p.IsHuman);

        static readonly Regex Reserved = new Regex(@"^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)", RegexOptions.IgnoreCase);

        public static bool IsPluginName(string name) =>
            name.Length > 4 && name.Length <= 260 && name[0] != '.' && !Reserved.IsMatch(name)
            && name.All(c => c >= 0x20 && c != 0x7F && "<>:\"/\\|?*".IndexOf(c) < 0)
            && Regex.IsMatch(name, @"\.es[mpl]\z", RegexOptions.IgnoreCase);

        public static bool TryFormId(string text, out uint id)
        {
            id = 0;
            return text.Length >= 1 && text.Length <= 8 && text.All(Uri.IsHexDigit)
                && uint.TryParse(text, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out id) && id <= 0x00FFFFFF;
        }

        /// <summary>Reads "Plugin.esm|5983", so an NPC missing from the list can still be used.</summary>
        public static Person? FromText(string text)
        {
            var parts = text.Trim().Split('|');
            return parts.Length == 2 && IsPluginName(parts[0].Trim()) && TryFormId(parts[1].Trim(), out uint id) && id != 0
                ? Unknown(parts[0].Trim(), id) : null;
        }

        public static Person Unknown(string plugin, uint id) =>
            new Person { Name = $"NPC {id:X8}", Plugin = plugin, FormId = id, Group = "id", Place = plugin };

        /// <summary>Why a pack can't have this name, or null if it can.</summary>
        public static string? PackNameProblem(string name)
        {
            if (name.Trim().Length == 0) return "Give the pack a name.";
            if (name != name.Trim() || name.StartsWith(".") || name.EndsWith(".")) return "The name can't start or end with a space or a dot.";
            // The plugin reads folder names in the system code page, so stay within plain ASCII.
            if (name.Any(c => c < 0x20 || c > 0x7E || "<>:\"/\\|?*".IndexOf(c) >= 0)) return "Use only plain letters, numbers, spaces and simple punctuation in the name.";
            if (name.Length > 100) return "That name is too long.";
            return Reserved.IsMatch(name) ? "Windows doesn't allow that name." : null;
        }
    }

    /// <summary>The built-in list of NPCs, face textures and face sliders, plus NPCs from installed mods.</summary>
    public sealed class Catalog
    {
        public readonly List<Person> People = new List<Person>();
        /// <summary>Plugins from Bethesda, with readable names.</summary>
        public readonly Dictionary<string, string> Official = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<char, HashSet<uint>> sliders = new Dictionary<char, HashSet<uint>>();
        readonly HashSet<string> textures;
        readonly Dictionary<string, string> dlcTextures = new Dictionary<string, string>();

        public Catalog()
        {
            JsonNode doc;
            using (var stream = typeof(Catalog).Assembly.GetManifestResourceStream("catalog.json")!)
            using (var reader = new StreamReader(stream, Encoding.UTF8)) doc = JsonNode.Parse(reader.ReadToEnd());
            foreach (var p in doc["plugins"]!.Items) Official[p["id"]!.Text] = p["label"]!.Text;
            foreach (var n in doc["npcs"]!.Items)
            {
                Person.TryFormId(n["id"]!.Text, out uint id);
                People.Add(new Person { Name = n["n"]!.Text, Plugin = n["p"]!.Text, FormId = id, Sex = n["s"]!.Text[0], Group = n["g"]!.Text, Place = n["tag"]!.Text, EditorId = n["e"]!.Text });
            }
            foreach (var m in doc["vanillaFaceSliders"]!.Members)
                sliders[m.Key[0]] = new HashSet<uint>(m.Value.Items.Select(i => uint.Parse(i.Text, CultureInfo.InvariantCulture)));
            textures = new HashSet<string>(doc["vanillaFaceTexHashes"]!.Items.Select(i => i.Text));
            foreach (var m in doc["dlcFaceTexHashes"]!.Members)
                foreach (var h in m.Value.Items) dlcTextures[h.Text] = m.Key;
        }

        public Person Find(string plugin, uint id)
        {
            string key = Person.KeyOf(plugin, id);
            return People.FirstOrDefault(p => p.Key == key) ?? Person.Unknown(plugin, id);
        }

        /// <summary>Sliders the game itself doesn't have. Identity skips the whole preset if one is missing, even at 0.</summary>
        public List<uint> ExtraSliders(Preset p) => p.IsHuman ? p.Sliders.Keys.Where(id => !sliders[p.Sex].Contains(id)).ToList() : new List<uint>();

        /// <summary>The plugin a face texture comes from, or null if it isn't from the game.</summary>
        public string? TextureOwner(string path)
        {
            uint h = 0x811c9dc5;
            foreach (byte b in Encoding.UTF8.GetBytes(path.ToLowerInvariant().Replace('\\', '/'))) h = unchecked((h ^ b) * 0x01000193);
            string hash = h.ToString("x8");
            return textures.Contains(hash) ? "Starfield.esm" : dlcTextures.TryGetValue(hash, out var dlc) ? dlc : null;
        }

        static readonly HashSet<string> Titles = new HashSet<string>(("supervisor captain commander admiral doctor dr chief general director sergeant corporal lieutenant deputy agent ambassador " +
            "brother sister administrator cdr exam proctor crew engineer purser diplomat functionary").Split(' '));

        /// <summary>Guesses who a preset is for: the file name first, then the name saved inside it.</summary>
        public Person? Guess(string fileName, Preset preset)
        {
            var people = People.Where(p => p.Fits(preset)).ToList();
            string stem = Path.GetFileNameWithoutExtension(fileName).Trim();
            if (stem.Length >= 4 && Person.TryFormId(stem, out uint id) && id != 0)
            {
                var byId = people.Where(p => p.FormId == id).ToList();
                var match = byId.FirstOrDefault(p => p.Plugin.Equals("Starfield.esm", StringComparison.OrdinalIgnoreCase)) ?? (byId.Count == 1 ? byId[0] : null);
                if (match != null) return match;
            }
            return Match(stem, people) ?? Match(preset.InnerName, people);
        }

        static string Letters(string s) => Regex.Replace(s.ToLowerInvariant(), "[^a-z0-9]+", "");

        static Person? Match(string text, List<Person> people)
        {
            if (text.Length == 0) return null;
            var exact = people.FirstOrDefault(p => p.EditorId.Equals(text, StringComparison.OrdinalIgnoreCase));
            if (exact != null) return exact;
            string words = Regex.Replace(text.ToLowerInvariant(), @"[_\-.]+", " ");
            string letters = Letters(text);
            bool IsCrew(Person p) => p.Group == "companion" || p.Group == "constellation" || p.Group == "crew";

            // Companions and crew also match on their first name alone.
            foreach (var p in people.Where(IsCrew))
            {
                string full = p.Name.ToLowerInvariant(), compact = Letters(p.Name);
                if (words.Contains(full) || (compact.Length >= 5 && letters.Contains(compact))) return p;
                var tokens = full.Split(' ').Select(t => Regex.Replace(t, "^[^a-z0-9']+|[^a-z0-9']+$", "")).Where(t => t.Length > 0).ToList();
                string? first = tokens.FirstOrDefault(t => !Titles.Contains(t)) ?? tokens.FirstOrDefault();
                if (first != null && first.Length >= 3 && Regex.IsMatch(words, $@"\b{Regex.Escape(first)}\b")) return p;
            }
            return people.Where(p => !IsCrew(p)).FirstOrDefault(p =>
                (p.Name.Length >= 5 && words.Contains(p.Name.ToLowerInvariant())) || (Letters(p.Name).Length >= 6 && letters.Contains(Letters(p.Name))));
        }
    }
}
