using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Management;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace PackMaker.Core
{
    /// <summary>One folder that MO2 (or the game) loads files from.</summary>
    public sealed class ModFolder
    {
        public enum Source { Mod, Overwrite, Game }
        public string Name = "";
        public string Path = "";
        public Source Kind;

        IniFile? meta;
        public string NexusId
        {
            get
            {
                meta ??= IniFile.Read(System.IO.Path.Combine(Path, "meta.ini"));
                return int.TryParse(meta["General", "modid"], out int id) && id > 0 ? id.ToString(CultureInfo.InvariantCulture) : "";
            }
        }
        public string? Url => NexusId.Length > 0 ? $"https://www.nexusmods.com/starfield/mods/{NexusId}" : null;
        public override string ToString() => Kind == Source.Overwrite ? "MO2 Overwrite" : Kind == Source.Game ? "Game folder" : Name;
    }

    /// <summary>A preset CharGenMenu would list in game.</summary>
    public sealed class PresetFile
    {
        /// <summary>Path under Chargen/Presets, with forward slashes.</summary>
        public string Relative = "";
        public string Path = "";
        public ModFolder Folder = new ModFolder();
        public DateTime Saved;
        public string Name => System.IO.Path.GetFileNameWithoutExtension(Relative);
    }

    /// <summary>The MO2 instance this app was started from, seen the way the game sees it.</summary>
    public sealed class Mo2
    {
        public const string PresetRoot = @"SFSE\Plugins\Chargen\Presets";

        public string InstanceDir = "";
        public string ModsDir = "";
        public string ProfileName = "";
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
            if (gamePath.Length > 0) mo2.Folders.Add(new ModFolder { Kind = ModFolder.Source.Game, Path = Path.Combine(gamePath, "Data") });

            string plugins = Path.Combine(profileDir, "plugins.txt");
            if (File.Exists(plugins))
                foreach (var line in File.ReadAllLines(plugins, Encoding.UTF8).Where(l => l.StartsWith("*"))) mo2.enabledPlugins.Add(line.Substring(1).Trim());
            return mo2;
        }

        static string Full(string value, string fallback, string relativeTo) =>
            Path.GetFullPath(Path.Combine(relativeTo, value.Length > 0 ? value : fallback));

        // ---- Looking things up ----

        /// <summary>The folder that provides a file under Data, or null.</summary>
        public ModFolder? Provider(string relative) =>
            providers.GetOrAdd(relative, r => Folders.FirstOrDefault(f => File.Exists(Path.Combine(f.Path, r))));
        readonly ConcurrentDictionary<string, ModFolder?> providers = new ConcurrentDictionary<string, ModFolder?>(StringComparer.OrdinalIgnoreCase);

        public bool IsPluginOn(string plugin) => enabledPlugins.Contains(plugin);

        public IEnumerable<string> EnabledPlugins => enabledPlugins;

        public List<PresetFile> Presets()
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

        /// <summary>Slider IDs that the active face slider file defines, and the mod it comes from.</summary>
        public ModFolder? SliderProvider(char sex, ICollection<uint> ids)
        {
            string file = @"meshes\actors\human\characterassets\" + (sex == 'F' ? @"female\humanracefacialboneregionsfemale.txt" : "humanracefacialboneregionsmale.txt");
            var folder = Provider(file);
            if (folder == null) return null;
            string key = folder.Path + sex;
            if (!sliderFiles.TryGetValue(key, out var known))
            {
                known = new HashSet<uint>();
                try
                {
                    foreach (var region in JsonNode.Parse(File.ReadAllText(Path.Combine(folder.Path, file), Encoding.UTF8))["Regions"]?.Items ?? new List<JsonNode>())
                        foreach (var slider in region["SlidersA"]?.Items ?? new List<JsonNode>())
                            if (slider["ID"] is JsonNode n && n.TryInteger(out long id)) known.Add(unchecked((uint)id));
                }
                catch (FormatException) { }
                sliderFiles[key] = known;
            }
            return ids.All(known.Contains) ? folder : null;
        }
        readonly Dictionary<string, HashSet<uint>> sliderFiles = new Dictionary<string, HashSet<uint>>();

        // ---- Finding the instance that started us ----

        /// <summary>The instance of the MO2 that started this app, or null when MO2 didn't start it.</summary>
        public static Mo2? FromParent()
        {
            foreach (var (pid, name) in Parents())
            {
                if (!name.Equals("ModOrganizer.exe", StringComparison.OrdinalIgnoreCase)) continue;
                string? exe = ExePath(pid);
                if (exe == null) return null;
                string registry = Registry.GetValue(@"HKEY_CURRENT_USER\Software\Mod Organizer Team\Mod Organizer", "CurrentInstance", "") as string ?? "";
                var (instance, profile) = ReadArguments(CommandLine(pid));
                return Open(InstanceFolder(Path.GetDirectoryName(exe)!, instance ?? registry), profile);
            }
            return null;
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

        static IEnumerable<(uint Pid, string Name)> Parents()
        {
            var all = new Dictionary<uint, (uint Parent, string Name)>();
            IntPtr snapshot = CreateToolhelp32Snapshot(2, 0);
            if (snapshot == IntPtr.Zero || snapshot == new IntPtr(-1)) yield break;
            var entry = new ProcessEntry { Size = (uint)Marshal.SizeOf(typeof(ProcessEntry)) };
            try
            {
                for (bool more = Process32FirstW(snapshot, ref entry); more; more = Process32NextW(snapshot, ref entry)) all[entry.Id] = (entry.ParentId, entry.Exe);
            }
            finally { CloseHandle(snapshot); }

            uint pid = (uint)Process.GetCurrentProcess().Id;
            for (int i = 0; i < 8 && all.TryGetValue(pid, out var me) && all.TryGetValue(me.Parent, out var parent); i++)
            {
                pid = me.Parent;
                yield return (pid, parent.Name);
            }
        }

        static string? ExePath(uint pid)
        {
            IntPtr handle = OpenProcess(0x1000, false, pid);
            if (handle == IntPtr.Zero) return null;
            var path = new StringBuilder(32768);
            int length = path.Capacity;
            bool ok = QueryFullProcessImageNameW(handle, 0, path, ref length);
            CloseHandle(handle);
            return ok ? path.ToString() : null;
        }

        static string CommandLine(uint pid)
        {
            try
            {
                using (var search = new ManagementObjectSearcher($"SELECT CommandLine FROM Win32_Process WHERE ProcessId = {pid}"))
                    return search.Get().Cast<ManagementBaseObject>().Select(o => o["CommandLine"] as string).FirstOrDefault() ?? "";
            }
            catch (Exception e) when (e is ManagementException || e is COMException || e is UnauthorizedAccessException) { return ""; }
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        struct ProcessEntry
        {
            public uint Size, Usage, Id;
            public IntPtr Heap;
            public uint Module, Threads, ParentId;
            public int Priority;
            public uint Flags;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Exe;
        }

        [DllImport("kernel32.dll")] static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint pid);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool Process32FirstW(IntPtr snapshot, ref ProcessEntry entry);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool Process32NextW(IntPtr snapshot, ref ProcessEntry entry);
        [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool QueryFullProcessImageNameW(IntPtr process, uint flags, StringBuilder path, ref int length);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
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
