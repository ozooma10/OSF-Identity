using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace PackMaker.Core
{
    /// <summary>The MO2 instance this app was started from, seen the way the game sees it.</summary>
    public sealed class Mo2 : ModManager
    {
        public override ModManagerKind Kind => ModManagerKind.Mo2;

        public string InstanceDir = "";
        /// <summary>Where files load from, strongest first: Overwrite, enabled mods, then the game.</summary>
        public List<ModFolder> Folders = new List<ModFolder>();
        readonly HashSet<string> enabledPlugins = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly HashSet<string> knownMods = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        public IEnumerable<ModFolder> Mods => Folders.Where(f => f.Kind == ModFolder.Source.Mod);
        public bool IsModEnabled(string name) => Mods.Any(m => m.Name.Equals(name, StringComparison.OrdinalIgnoreCase));
        /// <summary>False for a mod MO2 will only notice after a refresh.</summary>
        public bool IsModKnown(string name) => knownMods.Contains(name);

        // ---- Reading an instance ----

        /// <param name="instanceDir">The folder with ModOrganizer.ini.</param>
        /// <param name="profile">Overrides the selected profile.</param>
        /// <exception cref="IOException">The folder isn't a usable MO2 instance.</exception>
        public static Mo2 Open(string instanceDir, string? profile = null)
        {
            string iniPath = Path.Combine(instanceDir, "ModOrganizer.ini");
            if (!File.Exists(iniPath)) throw new FileNotFoundException("There's no ModOrganizer.ini in that folder.");
            var ini = IniFile.Read(iniPath);
            string game = ini["General", "gameName"];
            if (game.Length > 0 && !game.Equals("Starfield", StringComparison.OrdinalIgnoreCase)) throw new IOException($"This MO2 instance is for {game}, not Starfield.");

            string baseDir = Full(ini["Settings", "base_directory"], instanceDir, instanceDir);
            string Dir(string key, string name) => Full(ini["Settings", key].Replace("%BASE_DIR%", baseDir), Path.Combine(baseDir, name), instanceDir);

            var mo2 = new Mo2 { InstanceDir = instanceDir, ModsDir = Dir("mod_directory", "mods") };
            string selected = ini["General", "selected_profile"];
            mo2.ProfileName = !string.IsNullOrEmpty(profile) ? profile! : selected.Length > 0 ? selected : "Default";
            string profileDir = Path.Combine(Dir("profiles_directory", "profiles"), mo2.ProfileName);
            string modList = Path.Combine(profileDir, "modlist.txt");
            if (!Directory.Exists(mo2.ModsDir) || !File.Exists(modList)) throw new IOException($"Couldn't read the mod list of the “{mo2.ProfileName}” profile.");

            mo2.Folders.Add(new ModFolder { Kind = ModFolder.Source.Overwrite, Path = Dir("overwrite_directory", "overwrite") });
            // modlist.txt runs from highest to lowest priority.
            foreach (var line in File.ReadAllLines(modList, Encoding.UTF8).Where(l => l.Length > 1 && (l[0] == '+' || l[0] == '-')))
            {
                string name = line.Substring(1).Trim(), path = Path.Combine(mo2.ModsDir, name);
                mo2.knownMods.Add(name);
                if (line[0] == '+' && !name.EndsWith("_separator", StringComparison.OrdinalIgnoreCase) && Directory.Exists(path)) mo2.Folders.Add(new ModFolder { Name = name, Path = path });
            }
            string gamePath = ini["General", "gamePath"];
            if (gamePath.Length > 0)
            {
                mo2.GameDataDir = Path.Combine(gamePath, "Data");
                mo2.Folders.Add(new ModFolder { Kind = ModFolder.Source.Game, Path = mo2.GameDataDir });
            }

            string plugins = Path.Combine(profileDir, "plugins.txt");
            if (File.Exists(plugins))
                foreach (var line in File.ReadAllLines(plugins, Encoding.UTF8).Where(l => l.StartsWith("*"))) mo2.enabledPlugins.Add(line.Substring(1).Trim());
            return mo2;
        }

        static string Full(string value, string fallback, string relativeTo) =>
            Path.GetFullPath(Path.Combine(relativeTo, value.Length > 0 ? value : fallback));

        // ---- Looking things up ----

        /// <summary>The folder that provides a file under Data, or null.</summary>
        public override ModFolder? Provider(string relative) =>
            providers.GetOrAdd(relative, r => Folders.FirstOrDefault(f => File.Exists(Path.Combine(f.Path, r))));
        readonly ConcurrentDictionary<string, ModFolder?> providers = new ConcurrentDictionary<string, ModFolder?>(StringComparer.OrdinalIgnoreCase);

        public override bool IsPluginOn(string plugin) => enabledPlugins.Contains(plugin);

        public override IEnumerable<string> EnabledPlugins => enabledPlugins;

        public override List<PresetFile> Presets()
        {
            var found = new Dictionary<string, PresetFile>(StringComparer.OrdinalIgnoreCase);
            foreach (var folder in Folders)
            {
                string root = Path.Combine(folder.Path, PresetRoot);
                if (!Directory.Exists(root)) continue;
                foreach (var path in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories).Where(Preset.IsPresetName))
                {
                    string relative = path.Substring(root.Length).TrimStart('\\').Replace('\\', '/');
                    if (!found.ContainsKey(relative)) found[relative] = new PresetFile { Relative = relative, Path = path, Folder = folder, Saved = File.GetLastWriteTime(path) };
                }
            }
            return found.Values.OrderByDescending(p => p.Saved).ThenBy(p => p.Relative, StringComparer.OrdinalIgnoreCase).ToList();
        }

        // ---- Packs ----

        public override IEnumerable<(string ModDir, string PackDir)> OwnPackDirectories()
        {
            if (!Directory.Exists(ModsDir)) yield break;
            foreach (var modDir in Directory.EnumerateDirectories(ModsDir))
            {
                string root = Path.Combine(modDir, Pack.Root);
                if (!Directory.Exists(root)) continue;
                bool downloaded = new ModFolder { Path = modDir }.NexusId.Length > 0;
                foreach (var dir in Directory.EnumerateDirectories(root))
                    if (!downloaded || File.Exists(Path.Combine(dir, Pack.NotesFile))) yield return (modDir, dir);
            }
        }

        public override IEnumerable<string> ActivePackDirectories()
        {
            foreach (var folder in Folders)
            {
                string root = Path.Combine(folder.Path, Pack.Root);
                // The game folder also shows MO2's mods while this app runs under MO2, so a pack can turn up twice.
                if (!Directory.Exists(root)) continue;
                foreach (var dir in Directory.EnumerateDirectories(root)) yield return dir;
            }
        }

        public override bool HasPackNameConflict(string name) =>
            Directory.Exists(Path.Combine(ModsDir, name));

        public override (string ModDir, string PackDir) PrepareNewPackPaths(string name)
        {
            string modDir = Path.Combine(ModsDir, name);
            if (Directory.Exists(modDir)) throw new IOException($"MO2 already has a mod called “{name}”. Pick another name.");
            return (modDir, Path.Combine(modDir, Pack.Root, name));
        }

        public override void AfterSavePack(string modDir, string packDir)
        {
            string meta = Path.Combine(modDir, "meta.ini");
            if (!File.Exists(meta)) File.WriteAllText(meta, "[General]\r\ngameName=Starfield\r\nmodid=0\r\nversion=\r\nnewestVersion=\r\ncategory=0\r\ninstallationFile=\r\n");
        }

        public override string SavedStatus(Pack pack)
        {
            string mod = pack.ModName;
            return !IsModKnown(mod) ? $"Saved. Close Pack Maker, press F5 in MO2, and enable “{mod}”."
                : !IsModEnabled(mod) ? $"Saved. Enable “{mod}” in MO2."
                : "Saved. Restart Starfield to see the changes.";
        }

        // ---- Finding the instance that started us ----

        /// <summary>The instance of the MO2 that started this app, or null when MO2 didn't start it.</summary>
        public static Mo2? FromParent()
        {
            foreach (var (pid, name) in Parents())
            {
                if (!name.Equals("ModOrganizer.exe", StringComparison.OrdinalIgnoreCase)) continue;
                return FromProcess(pid);
            }
            return null;
        }

        internal static Mo2? FromProcess(uint pid)
        {
            string? exe = ExePath(pid);
            if (exe == null) return null;
            string registry = Registry.GetValue(@"HKEY_CURRENT_USER\Software\Mod Organizer Team\Mod Organizer", "CurrentInstance", "") as string ?? "";
            var (instance, profile) = ReadArguments(CommandLine(pid));
            return Open(InstanceFolder(Path.GetDirectoryName(exe)!, instance ?? registry), profile);
        }

        /// <summary>MO2 can be told which instance and profile to use on its command line.</summary>
        public static (string? Instance, string? Profile) ReadArguments(string commandLine)
        {
            string? Option(string pattern)
            {
                var m = Regex.Match(commandLine, $@"(?:^|\s)(?:{pattern})[\s=]+(?:""([^""]*)""|(\S+))");
                return m.Success ? m.Groups[1].Value + m.Groups[2].Value : null;
            }
            var shortcut = Regex.Match(commandLine, @"moshortcut://([^:""]*):");
            return (Option("-i|--instance") ?? (shortcut.Success ? shortcut.Groups[1].Value : null), Option("-p|--profile"));
        }

        static string InstanceFolder(string exeDir, string name)
        {
            // portable.txt locks MO2 to the copy beside the exe.
            if (name.Length == 0 || File.Exists(Path.Combine(exeDir, "portable.txt"))) return exeDir;
            return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ModOrganizer", name);
        }
    }

    /// <summary>Reads the INI files MO2 writes through Qt. Read only: MO2 owns them.</summary>
    public sealed class IniFile
    {
        readonly Dictionary<string, string> values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        /// <summary>Empty when the value isn't there.</summary>
        public string this[string section, string key] => values.TryGetValue(section + "/" + key, out var v) ? v : "";

        public static IniFile Read(string path)
        {
            var ini = new IniFile();
            if (!File.Exists(path)) return ini;
            string section = "General";
            foreach (var raw in File.ReadAllLines(path, Encoding.UTF8))
            {
                string line = raw.Trim();
                int eq = line.IndexOf('=');
                if (line.StartsWith("[") && line.EndsWith("]")) section = line.Substring(1, line.Length - 2);
                else if (eq > 0 && line[0] != ';') ini.values[section + "/" + line.Substring(0, eq).Trim()] = Decode(line.Substring(eq + 1).Trim());
            }
            return ini;
        }

        static string Decode(string v)
        {
            if (v.Length >= 2 && v[0] == '"' && v[v.Length - 1] == '"') v = v.Substring(1, v.Length - 2);
            bool bytes = v.StartsWith("@ByteArray(") && v.EndsWith(")");
            if (bytes) v = v.Substring(11, v.Length - 12);
            bool escapedBytes = false;
            v = Regex.Replace(v, @"\\(x[0-9A-Fa-f]{1,4}|.)", m =>
            {
                string e = m.Groups[1].Value;
                if (e.Length > 1) { escapedBytes = true; return ((char)Convert.ToInt32(e.Substring(1), 16)).ToString(); }
                return e == "n" ? "\n" : e == "r" ? "\r" : e == "t" ? "\t" : e;
            });
            // A byte array holds UTF-8, one escape per byte.
            return bytes && escapedBytes && v.All(c => c < 256) ? Encoding.UTF8.GetString(v.Select(c => (byte)c).ToArray()) : v;
        }
    }
}
