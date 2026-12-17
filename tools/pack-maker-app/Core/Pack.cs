using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

namespace PackMaker.Core
{
    /// <summary>One person in a pack and the look they get.</summary>
    public sealed class PackEntry
    {
        public Person Person = new Person();
        /// <summary>Null when the file can't be used; see <see cref="Error"/>.</summary>
        public Preset? Preset;
        public string? Error;
        /// <summary>What the pack file holds, kept as is when the preset can't be read.</summary>
        public byte[] RawBytes = new byte[0];
        public string RawExtension = "";

        /// <summary>The CharGenMenu preset it was made from, as a path under Chargen/Presets. Empty for files from elsewhere.</summary>
        public string Source = "";
        /// <summary>Hash of that preset when it was added, to notice newer versions.</summary>
        public string SourceHash = "";
        public string FileName = "";

        public string PresetName => Path.GetFileNameWithoutExtension(FileName);

        public static PackEntry FromBytes(Person person, string fileName, byte[] bytes, string source = "") => new PackEntry
        {
            Person = person,
            FileName = fileName,
            Preset = Preset.Load(fileName, bytes),
            Source = source,
            SourceHash = source.Length > 0 ? Preset.Hash(bytes) : "",
        };
    }

    /// <summary>An appearance pack, saved as its own mod in MO2.</summary>
    public sealed class Pack
    {
        public const string Root = @"SFSE\Plugins\OSF\Identity\Packs";
        // Identity ignores files directly in a pack folder, so the app's notes can live with the pack.
        internal const string NotesFile = "pack-maker.json";

        public string Name = "";
        public string Version = "";
        /// <summary>Link to presets from other mods (.ref files) instead of copying them.</summary>
        public bool Linked;
        public List<PackEntry> Entries = new List<PackEntry>();

        /// <summary>The MO2 mod folder, or empty before the first save.</summary>
        public string ModDir = "";
        string savedName = "";
        HashSet<string> savedFiles = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        public string ModName => Path.GetFileName(ModDir);
        public bool IsSaved => ModDir.Length > 0;

        // ---- Finding and loading ----

        /// <summary>Packs owned by the author, not downloaded from Nexus or managed by Vortex.</summary>
        public static List<Pack> FindOwn(ModManager manager, Catalog catalog)
        {
            var presets = manager.Presets();
            var packs = new List<Pack>();
            foreach (var (modDir, dir) in manager.OwnPackDirectories())
                packs.Add(Load(modDir, dir, presets, catalog));
            return packs.OrderBy(p => p.Name, StringComparer.OrdinalIgnoreCase).ToList();
        }

        static Pack Load(string modDir, string packDir, List<PresetFile> presets, Catalog catalog)
        {
            var pack = new Pack { ModDir = modDir, Name = Path.GetFileName(packDir) };
            pack.savedName = pack.Name;
            var sources = JsonNode.NewObject();
            try
            {
                string path = Path.Combine(packDir, NotesFile);
                if (File.Exists(path))
                {
                    var notes = JsonNode.Parse(File.ReadAllText(path));
                    pack.Version = notes["version"]?.Text ?? "";
                    pack.Linked = notes["linked"]?.Text == "true";
                    sources = notes["sources"] ?? sources;
                }
            }
            catch (FormatException) { }

            foreach (var (plugin, id, file) in PresetFiles(packDir))
            {
                string key = Person.KeyOf(plugin, id);
                var entry = new PackEntry { Person = catalog.Find(plugin, id), RawBytes = File.ReadAllBytes(file), RawExtension = Path.GetExtension(file).ToLowerInvariant(), FileName = Path.GetFileName(file) };
                pack.savedFiles.Add(file);
                // Identity ignores both files when a person has two, so keep the first and let the next save clean up.
                if (pack.Entries.Any(e => e.Person.Key == key)) continue;
                pack.Entries.Add(entry);
                string source = sources[key]?["file"]?.Text ?? "";
                if (source.Length > 0)
                {
                    entry.Source = source;
                    entry.SourceHash = sources[key]?["hash"]?.Text ?? "";
                    entry.FileName = Path.GetFileName(source);
                }
                try
                {
                    if (entry.RawExtension != ".ref") entry.Preset = Preset.Load("x" + entry.RawExtension, entry.RawBytes);
                    else
                    {
                        pack.Linked = true;
                        entry.Source = Encoding.UTF8.GetString(entry.RawBytes).Trim('﻿', ' ', '\t', '\r', '\n').Replace('\\', '/');
                        entry.FileName = Path.GetFileName(entry.Source);
                        var target = presets.FirstOrDefault(p => p.Relative.Equals(entry.Source, StringComparison.OrdinalIgnoreCase));
                        if (target == null) { entry.Error = $"The original preset, {entry.Source}, isn't in your mod list."; continue; }
                        var bytes = File.ReadAllBytes(target.Path);
                        var original = Preset.Load(target.Path, bytes);
                        // A link uses the original file as it is, so a mistake in it can't be corrected here.
                        if (original.Repairs.Count > 0) { entry.Error = $"The original preset, {entry.Source}, has a mistake that Identity doesn't accept."; continue; }
                        entry.Preset = original;
                        entry.SourceHash = Preset.Hash(bytes);
                    }
                }
                catch (PresetException e) { entry.Error = e.Message; }
            }
            return pack;
        }

        static IEnumerable<(string Plugin, uint Id, string Path)> PresetFiles(string packDir)
        {
            foreach (var dir in Directory.EnumerateDirectories(packDir).Where(d => Person.IsPluginName(Path.GetFileName(d))))
                foreach (var file in Directory.EnumerateFiles(dir))
                    if ((Preset.IsPresetName(file) || file.EndsWith(".ref", StringComparison.OrdinalIgnoreCase)) && Person.TryFormId(Path.GetFileNameWithoutExtension(file), out uint id))
                        yield return (Path.GetFileName(dir), id, file);
        }

        /// <summary>Other active packs that change the same people, by <see cref="Person.Key"/>.</summary>
        public static Dictionary<string, List<string>> ActivePackPeople(ModManager manager)
        {
            var result = new Dictionary<string, List<string>>();
            foreach (var dir in manager.ActivePackDirectories())
                foreach (var (plugin, id, _) in PresetFiles(dir))
                {
                    string key = Person.KeyOf(plugin, id);
                    if (!result.TryGetValue(key, out var names)) result[key] = names = new List<string>();
                    if (!names.Contains(Path.GetFileName(dir), StringComparer.OrdinalIgnoreCase)) names.Add(Path.GetFileName(dir));
                }
            return result;
        }

        // ---- Files ----

        /// <summary>The installed mod a look came from, or null for the author's own files.</summary>
        public static ModFolder? SourceMod(PackEntry e, List<PresetFile> presets)
        {
            var file = e.Source.Length == 0 ? null : presets.FirstOrDefault(p => p.Relative.Equals(e.Source, StringComparison.OrdinalIgnoreCase));
            return file?.Folder.Kind == ModFolder.Source.Mod ? file.Folder : null;
        }

        /// <summary>Whether a .ref to the original preset would give exactly this look.</summary>
        public static bool CanLink(PackEntry e, List<PresetFile> presets) =>
            e.Preset != null && SourceMod(e, presets) != null && e.SourceHash == Preset.Hash(e.Preset.Bytes)
            && e.Preset.Extension == Path.GetExtension(e.Source).ToLowerInvariant();

        /// <summary>The preset files, by path inside the pack folder. This is both what is saved and what is released.</summary>
        public List<(PackEntry Entry, string Path, byte[] Bytes)> Files(List<PresetFile> presets) => Entries.Select(e =>
        {
            bool link = Linked && CanLink(e, presets);
            string ext = link ? ".ref" : e.Preset?.Extension ?? e.RawExtension;
            byte[] bytes = link ? Encoding.UTF8.GetBytes(e.Source + "\n") : e.Preset?.Bytes ?? e.RawBytes;
            return (e, $@"{e.Person.Plugin}\{e.Person.FormId:X8}{ext}", bytes);
        }).ToList();

        /// <summary>Saves the pack to MO2 (as its own mod) or Vortex (under Starfield Data).</summary>
        /// <exception cref="IOException">Nothing can be saved under this name, or a file couldn't be written.</exception>
        public void Save(ModManager manager)
        {
            string? problem = Person.PackNameProblem(Name);
            if (problem != null) throw new IOException(problem);

            string modDir, packDir;
            if (!IsSaved)
                (modDir, packDir) = manager.PrepareNewPackPaths(Name);
            else
            {
                modDir = ModDir;
                packDir = Path.Combine(modDir, Root, Name);
            }
            if (IsSaved && !Name.Equals(savedName, StringComparison.Ordinal))
            {
                // Only the pack folder changes name: in MO2 renaming the mod would drop it from the mod list.
                string old = Path.Combine(modDir, Root, savedName);
                if (!Name.Equals(savedName, StringComparison.OrdinalIgnoreCase) && Directory.Exists(packDir)) throw new IOException($"There's already a pack called “{Name}”. Pick another name.");
                if (Directory.Exists(old))
                {
                    string temp = old + ".renaming";
                    Directory.Move(old, temp);
                    try { Directory.Move(temp, packDir); }
                    catch
                    {
                        try { if (Directory.Exists(temp) && !Directory.Exists(old)) Directory.Move(temp, old); } catch { }
                        throw;
                    }
                    savedFiles = new HashSet<string>(savedFiles.Select(f => packDir + f.Substring(old.Length)), StringComparer.OrdinalIgnoreCase);
                }
                savedName = Name;
            }

            var files = Files(manager.Presets()).ToDictionary(f => Path.Combine(packDir, f.Path), f => f.Bytes, StringComparer.OrdinalIgnoreCase);
            Directory.CreateDirectory(packDir);
            ModDir = modDir;
            savedName = Name;
            foreach (var f in files)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(f.Key)!);
                if (!File.Exists(f.Key) || !File.ReadAllBytes(f.Key).SequenceEqual(f.Value)) File.WriteAllBytes(f.Key, f.Value);
            }
            foreach (var gone in savedFiles.Where(f => !files.ContainsKey(f) && File.Exists(f)))
            {
                File.Delete(gone);
                string dir = Path.GetDirectoryName(gone)!;
                if (!Directory.EnumerateFileSystemEntries(dir).Any()) Directory.Delete(dir);
            }
            savedFiles = new HashSet<string>(files.Keys, StringComparer.OrdinalIgnoreCase);
            File.WriteAllText(Path.Combine(packDir, NotesFile), Notes().Write());

            manager.AfterSavePack(modDir, packDir);
        }

        JsonNode Notes()
        {
            var sources = JsonNode.NewObject();
            foreach (var e in Entries.Where(e => e.Source.Length > 0))
            {
                var source = JsonNode.NewObject();
                source.Set("file", JsonNode.Of(e.Source));
                source.Set("hash", JsonNode.Of(e.SourceHash));
                sources.Set(e.Person.Key, source);
            }
            var notes = JsonNode.NewObject();
            notes.Set("version", JsonNode.Of(Version));
            notes.Set("linked", JsonNode.Of(Linked));
            notes.Set("sources", sources);
            return notes;
        }
    }
}
