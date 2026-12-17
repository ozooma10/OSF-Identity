using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Management;
using System.Runtime.InteropServices;
using System.Text;

namespace PackMaker.Core
{
    public enum ModManagerKind { Mo2, Vortex }

    /// <summary>One folder that a mod manager (or the game) loads files from.</summary>
    public sealed class ModFolder
    {
        public enum Source { Mod, Overwrite, Game }
        public string Name = "";
        public string Path = "";
        public Source Kind;

        IniFile? meta;
        string? nexusId;
        public string NexusId
        {
            get
            {
                if (nexusId != null) return nexusId;
                meta ??= IniFile.Read(System.IO.Path.Combine(Path, "meta.ini"));
                return int.TryParse(meta["General", "modid"], out int id) && id > 0 ? id.ToString(CultureInfo.InvariantCulture) : "";
            }
            set => nexusId = value ?? "";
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

    /// <summary>Common interface for Mod Organizer 2 and Vortex installations.</summary>
    public abstract class ModManager
    {
        public const string PresetRoot = @"SFSE\Plugins\Chargen\Presets";

        public abstract ModManagerKind Kind { get; }
        public string ManagerName => Kind == ModManagerKind.Vortex ? "Vortex" : "MO2";
        public string ProfileName = "";
        public string ModsDir = "";
        public string GameDataDir = "";

        public abstract ModFolder? Provider(string relative);
        public abstract bool IsPluginOn(string plugin);
        public abstract IEnumerable<string> EnabledPlugins { get; }
        public abstract List<PresetFile> Presets();

        public virtual string FilePath(ModFolder folder, string relative) => Path.Combine(folder.Path, relative);

        /// <summary>Slider IDs that the active face slider file defines, and the mod it comes from.</summary>
        public ModFolder? SliderProvider(char sex, ICollection<uint> ids)
        {
            string file = @"meshes\actors\human\characterassets\" + (sex == 'F' ? @"female\humanracefacialboneregionsfemale.txt" : "humanracefacialboneregionsmale.txt");
            var folder = Provider(file);
            if (folder == null) return null;
            string fullPath = FilePath(folder, file);
            string key = fullPath + "|" + sex;
            if (!sliderFiles.TryGetValue(key, out var known))
            {
                known = new HashSet<uint>();
                try
                {
                    if (File.Exists(fullPath))
                        foreach (var region in JsonNode.Parse(File.ReadAllText(fullPath, Encoding.UTF8))["Regions"]?.Items ?? new List<JsonNode>())
                            foreach (var slider in region["SlidersA"]?.Items ?? new List<JsonNode>())
                                if (slider["ID"] is JsonNode n && n.TryInteger(out long id)) known.Add(unchecked((uint)id));
                }
                catch (Exception e) when (e is FormatException || e is IOException || e is UnauthorizedAccessException) { }
                sliderFiles[key] = known;
            }
            return ids.All(known.Contains) ? folder : null;
        }
        readonly Dictionary<string, HashSet<uint>> sliderFiles = new Dictionary<string, HashSet<uint>>(StringComparer.OrdinalIgnoreCase);

        /// <summary>Packs owned by the author that Pack Maker may edit.</summary>
        public abstract IEnumerable<(string ModDir, string PackDir)> OwnPackDirectories();

        /// <summary>All active pack folders visible to the game, for overlap warnings.</summary>
        public abstract IEnumerable<string> ActivePackDirectories();

        /// <summary>Whether creating a new pack with this name would conflict with an existing mod or pack.</summary>
        public abstract bool HasPackNameConflict(string name);

        /// <summary>Returns (ModDir, PackDir) for a brand-new pack, or throws IOException on conflict.</summary>
        public abstract (string ModDir, string PackDir) PrepareNewPackPaths(string name);

        /// <summary>Optional metadata written after saving a pack.</summary>
        public virtual void AfterSavePack(string modDir, string packDir) { }

        /// <summary>Footer status shown after saving a pack.</summary>
        public abstract string SavedStatus(Pack pack);

        public string SaveButtonText => Kind == ModManagerKind.Vortex ? "Save to Starfield" : "Save to MO2";

        public virtual string WindowTitle => ProfileName.Length > 0
            ? $"Identity Pack Maker: {ProfileName} profile"
            : $"Identity Pack Maker: {ManagerName}";

        // ---- Auto-detection ----

        /// <summary>Detects MO2 or Vortex from the parent process or installation layout.</summary>
        public static ModManager? AutoDetect()
        {
            string exeDir = AppDomain.CurrentDomain.BaseDirectory;
            foreach (var (pid, name) in Parents())
            {
                if (name.Equals("ModOrganizer.exe", StringComparison.OrdinalIgnoreCase))
                    return Mo2.FromProcess(pid);
                if (name.Equals("Vortex.exe", StringComparison.OrdinalIgnoreCase))
                {
                    var v = Vortex.AutoDetect(requireDeployed: false);
                    if (v != null) return v;
                    if (Vortex.FindGameDirFromExecutable(exeDir) is string parentGame)
                        return Vortex.Open(parentGame);
                    return null;
                }
            }

            // Running directly: if the exe is inside a Starfield folder with Vortex deployment, open it.
            if (Vortex.FindGameDirFromExecutable(exeDir) is string exeGame && Vortex.HasDeployment(exeGame))
                return Vortex.Open(exeGame);

            // If not sitting inside an MO2 instance, auto-open a deployed Vortex Starfield setup.
            if (!IsInsideMo2Folder(exeDir))
                return Vortex.AutoDetect(requireDeployed: true);

            return null;
        }

        internal static bool IsInsideMo2Folder(string startDir)
        {
            try
            {
                var dir = new DirectoryInfo(startDir);
                for (int i = 0; i < 6 && dir != null; i++, dir = dir.Parent)
                    if (File.Exists(Path.Combine(dir.FullName, "ModOrganizer.ini"))) return true;
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { }
            return false;
        }

        // ---- Parent process inspection ----

        internal static IEnumerable<(uint Pid, string Name)> Parents()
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

        internal static string? ExePath(uint pid)
        {
            IntPtr handle = OpenProcess(0x1000, false, pid);
            if (handle == IntPtr.Zero) return null;
            var path = new StringBuilder(32768);
            int length = path.Capacity;
            bool ok = QueryFullProcessImageNameW(handle, 0, path, ref length);
            CloseHandle(handle);
            return ok ? path.ToString() : null;
        }

        internal static string CommandLine(uint pid)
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
}
