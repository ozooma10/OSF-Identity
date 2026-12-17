using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

namespace PackMaker.Core
{
    /// <summary>A Vortex-managed Starfield installation, seen through its deployment manifest and LevelDB state.</summary>
    public sealed class Vortex : ModManager
    {
        public override ModManagerKind Kind => ModManagerKind.Vortex;

        public string GameDir = "";
        public bool HasDeploymentManifest => deployedFiles.Count > 0;
        public IEnumerable<ModFolder> Mods => modsBySource.Values;

        readonly ModFolder gameFolder = new ModFolder { Kind = ModFolder.Source.Game };
        readonly Dictionary<string, ModFolder> modsBySource = new Dictionary<string, ModFolder>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, ModFolder> deployedFiles = new Dictionary<string, ModFolder>(StringComparer.OrdinalIgnoreCase);
        readonly HashSet<string> deployedPackDirs = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly List<ModFolder> stagedFallbackMods = new List<ModFolder>();
        readonly HashSet<string> enabledPlugins = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly ConcurrentDictionary<string, ModFolder?> providers = new ConcurrentDictionary<string, ModFolder?>(StringComparer.OrdinalIgnoreCase);

        public override string WindowTitle => ProfileName.Length > 0
            ? $"Identity Pack Maker: Vortex ({ProfileName})"
            : "Identity Pack Maker: Vortex";

        // ---- Discovery ----

        public static string DefaultVortexDataDir =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Vortex");

        static string DefaultLocalStarfieldDir =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Starfield");

        /// <summary>Finds Starfield's game folder if this exe lives under &lt;Starfield&gt;\Tools\OSF Identity Pack Maker\.</summary>
        public static string? FindGameDirFromExecutable(string exeDir)
        {
            try
            {
                var dir = new DirectoryInfo(exeDir);
                for (int i = 0; i < 4 && dir != null; i++, dir = dir.Parent)
                    if (File.Exists(Path.Combine(dir.FullName, "Starfield.exe"))) return dir.FullName;
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { }
            return null;
        }

        public static bool HasDeployment(string gameDir)
        {
            string dataDir = Path.Combine(gameDir, "Data");
            return ManifestFiles(dataDir).Any() || File.Exists(Path.Combine(gameDir, "vortex.deployment.json"));
        }

        /// <summary>Checks whether a Vortex Starfield installation is present on this PC.</summary>
        public static (string Path, string Label, bool Deployed)? ProbeDefault()
        {
            string vortexDir = DefaultVortexDataDir;
            var state = VortexState.TryRead(vortexDir);
            string? gameDir = state?.GamePath;
            if (string.IsNullOrEmpty(gameDir) || !Directory.Exists(gameDir)) return null;
            string dataDir = Path.Combine(gameDir!, "Data");
            if (!Directory.Exists(dataDir)) return null;
            bool deployed = HasDeployment(gameDir!);
            string label = !string.IsNullOrEmpty(state?.ProfileName) ? $"Vortex ({state!.ProfileName})" : "Vortex";
            return (vortexDir, label, deployed);
        }

        /// <summary>Auto-detects the default Vortex Starfield installation, or returns null when absent.</summary>
        public static Vortex? AutoDetect(bool requireDeployed)
        {
            var probe = ProbeDefault();
            if (probe == null) return null;
            if (requireDeployed && !probe.Value.Deployed) return null;
            try { return Open(probe.Value.Path); }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { return null; }
        }

        // ---- Opening ----

        /// <summary>Opens a Vortex Starfield setup from a Vortex folder, staging folder, Starfield folder, Data folder, or manifest/exe file.</summary>
        /// <exception cref="IOException">The path isn't a usable Vortex Starfield setup.</exception>
        public static Vortex Open(string path, string? vortexDataDir = null, string? localAppDataDir = null)
        {
            if (string.IsNullOrWhiteSpace(path)) throw new IOException("Choose a Vortex or Starfield folder.");
            string full = Path.GetFullPath(path);
            if (File.Exists(full)) full = Path.GetDirectoryName(full)!;
            if (!Directory.Exists(full)) throw new DirectoryNotFoundException($"Folder not found: {full}");

            bool explicitVortexData = !string.IsNullOrWhiteSpace(vortexDataDir);
            string? resolvedVortexDir = explicitVortexData ? Path.GetFullPath(vortexDataDir!) : null;
            string? gameDir = null;
            string? gameDataDir = null;
            string? stagingPath = null;

            // 1. Opened a Vortex user-data directory (contains state.v2 or starfield\mods\__vortex_staging_folder).
            if (Directory.Exists(Path.Combine(full, "state.v2"))
                || File.Exists(Path.Combine(full, "starfield", "mods", "__vortex_staging_folder"))
                || Directory.Exists(Path.Combine(full, "starfield", "profiles")))
            {
                resolvedVortexDir ??= full;
                explicitVortexData = true;
            }
            // 2. Opened a Vortex Starfield staging directory (contains __vortex_staging_folder).
            else if (File.Exists(Path.Combine(full, "__vortex_staging_folder")))
            {
                ValidateStagingTag(Path.Combine(full, "__vortex_staging_folder"));
                stagingPath = full;
                string? grandParent = Directory.GetParent(full)?.Parent?.FullName;
                if (resolvedVortexDir == null && grandParent != null && Directory.Exists(Path.Combine(grandParent, "state.v2")))
                {
                    resolvedVortexDir = grandParent;
                    explicitVortexData = true;
                }
            }
            // 3. Opened Starfield's Data directory directly.
            else if (ManifestFiles(full).Any()
                || (Path.GetFileName(full).Equals("Data", StringComparison.OrdinalIgnoreCase)
                    && File.Exists(Path.Combine(Directory.GetParent(full)?.FullName ?? "", "Starfield.exe"))))
            {
                gameDataDir = full;
                gameDir = Directory.GetParent(full)?.FullName ?? full;
            }
            // 4. Opened Starfield's root game directory.
            else if (File.Exists(Path.Combine(full, "Starfield.exe"))
                || File.Exists(Path.Combine(full, "vortex.deployment.json"))
                || Directory.Exists(Path.Combine(full, "Data")))
            {
                gameDir = full;
                gameDataDir = Path.Combine(full, "Data");
            }
            else
            {
                throw new IOException("That folder doesn't look like a Vortex or Starfield folder. Pick Starfield.exe, a vortex.deployment.json file, or your Vortex folder.");
            }

            // Read Vortex LevelDB state if we have an explicit Vortex folder, or consult default %APPDATA%\Vortex to enrich a matching game/staging path.
            VortexState? state = null;
            if (resolvedVortexDir != null)
            {
                state = VortexState.TryRead(resolvedVortexDir);
            }
            else
            {
                var globalState = VortexState.TryRead(DefaultVortexDataDir);
                if (globalState != null && MatchesInstall(globalState, gameDir, stagingPath))
                {
                    state = globalState;
                    resolvedVortexDir = DefaultVortexDataDir;
                }
            }

            if (gameDir == null && state?.GamePath != null)
            {
                gameDir = state.GamePath;
                gameDataDir = Path.Combine(gameDir, "Data");
            }
            if (stagingPath == null && state?.StagingPath != null && Directory.Exists(state.StagingPath))
                stagingPath = state.StagingPath;

            // If we only had a staging folder and no state, look for a manifest JSON inside staging as a last resort.
            if (gameDataDir == null && stagingPath != null)
            {
                foreach (var mf in ManifestFiles(stagingPath))
                {
                    var parsed = TryParseManifest(mf);
                    if (parsed?.TargetPath is string tp && Directory.Exists(tp))
                    {
                        gameDataDir = tp;
                        gameDir = Path.GetFileName(tp).Equals("Data", StringComparison.OrdinalIgnoreCase)
                            ? Directory.GetParent(tp)?.FullName ?? tp : tp;
                        break;
                    }
                }
            }

            if (gameDataDir == null || !Directory.Exists(gameDataDir))
                throw new IOException("Couldn't find Starfield's Data folder for Vortex. Make sure Starfield is managed in Vortex, or open Starfield.exe directly.");

            gameDir ??= Directory.GetParent(gameDataDir)?.FullName ?? gameDataDir;

            var vortex = new Vortex
            {
                GameDir = Path.GetFullPath(gameDir),
                GameDataDir = Path.GetFullPath(gameDataDir),
                ModsDir = stagingPath != null ? Path.GetFullPath(stagingPath) : "",
                ProfileName = state?.ProfileName ?? "",
            };
            vortex.gameFolder.Path = vortex.GameDataDir;

            // Load deployment manifests (Data folder manifests + Data\ entries from game root manifest).
            var manifests = new List<(ManifestData Data, bool StripDataPrefix)>();
            foreach (var mf in ManifestFiles(vortex.GameDataDir))
            {
                var parsed = ParseManifestStrict(mf);
                if (parsed != null) manifests.Add((parsed, false));
            }
            string rootManifest = Path.Combine(vortex.GameDir, "vortex.deployment.json");
            if (File.Exists(rootManifest))
            {
                var parsed = ParseManifestStrict(rootManifest);
                if (parsed != null) manifests.Add((parsed, true));
            }

            foreach (var (mf, _) in manifests)
            {
                if (vortex.ModsDir.Length == 0 && mf.StagingPath.Length > 0)
                    vortex.ModsDir = Path.GetFullPath(mf.StagingPath);
            }

            // If global Vortex state wasn't matched before, match now that manifest gave us stagingPath.
            if (state == null && !explicitVortexData && vortex.ModsDir.Length > 0)
            {
                var globalState = VortexState.TryRead(DefaultVortexDataDir);
                if (globalState != null && MatchesInstall(globalState, vortex.GameDir, vortex.ModsDir))
                {
                    state = globalState;
                    resolvedVortexDir = DefaultVortexDataDir;
                    if (vortex.ProfileName.Length == 0) vortex.ProfileName = state.ProfileName;
                }
            }

            // Populate deployed file ownership map.
            string packPrefix = Pack.Root + "\\";
            foreach (var (mf, stripData) in manifests)
            {
                foreach (var (rawRel, source) in mf.Files)
                {
                    if (source.Length == 0) continue;
                    string rel = rawRel.Replace('/', '\\').TrimStart('\\');
                    if (stripData)
                    {
                        if (!rel.StartsWith(@"Data\", StringComparison.OrdinalIgnoreCase)) continue;
                        rel = rel.Substring(5);
                    }
                    if (rel.Length == 0) continue;

                    var mod = vortex.GetOrCreateMod(source, state);
                    vortex.deployedFiles[rel] = mod;

                    if (rel.StartsWith(packPrefix, StringComparison.OrdinalIgnoreCase))
                    {
                        string after = rel.Substring(packPrefix.Length);
                        int slash = after.IndexOf('\\');
                        if (slash > 0) vortex.deployedPackDirs.Add(after.Substring(0, slash));
                    }
                }
            }

            // Fallback when Vortex is currently purged (no deployment manifest files): use enabled staged Data mods.
            if (!vortex.HasDeploymentManifest && vortex.ModsDir.Length > 0 && Directory.Exists(vortex.ModsDir))
            {
                if (state != null && state.ModsByInstallPath.Count > 0)
                {
                    foreach (var meta in state.ModsByInstallPath.Values
                        .Where(m => m.Installed && m.Enabled && IsDataModType(m.Type))
                        .OrderBy(m => m.DisplayName, StringComparer.OrdinalIgnoreCase))
                    {
                        string modDir = Path.Combine(vortex.ModsDir, meta.InstallPath);
                        if (!Directory.Exists(modDir)) continue;
                        vortex.stagedFallbackMods.Add(vortex.GetOrCreateMod(meta.InstallPath, state));
                    }
                }
                else
                {
                    foreach (var dir in Directory.EnumerateDirectories(vortex.ModsDir).OrderBy(d => d, StringComparer.OrdinalIgnoreCase))
                    {
                        if (!LooksLikeDataMod(dir)) continue;
                        vortex.stagedFallbackMods.Add(vortex.GetOrCreateMod(Path.GetFileName(dir), null));
                    }
                }
            }

            // Read enabled plugins from plugins.txt.
            bool isDefaultVortex = resolvedVortexDir != null
                && Path.GetFullPath(resolvedVortexDir).TrimEnd('\\')
                    .Equals(Path.GetFullPath(DefaultVortexDataDir).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
            string? isolatedVortexDir = explicitVortexData && !isDefaultVortex ? resolvedVortexDir : null;
            string? pluginsPath = ResolvePluginsTxt(localAppDataDir, isolatedVortexDir, resolvedVortexDir, state?.ActiveProfileId);
            if (pluginsPath != null && File.Exists(pluginsPath))
            {
                foreach (var line in File.ReadAllLines(pluginsPath, Encoding.UTF8))
                {
                    string trimmed = line.Trim();
                    if (trimmed.Length > 1 && trimmed[0] == '*')
                        vortex.enabledPlugins.Add(trimmed.Substring(1).Trim());
                }
            }

            return vortex;
        }

        ModFolder GetOrCreateMod(string source, VortexState? state)
        {
            if (modsBySource.TryGetValue(source, out var existing)) return existing;
            string name, nexusId;
            if (state != null && state.ModsByInstallPath.TryGetValue(source, out var meta))
            {
                name = meta.DisplayName.Length > 0 ? meta.DisplayName : source;
                nexusId = meta.NexusId;
            }
            else
            {
                (name, nexusId) = VortexState.ParseNexusFolderName(source);
            }
            var folder = new ModFolder
            {
                Kind = ModFolder.Source.Mod,
                Name = name,
                Path = ModsDir.Length > 0 ? Path.Combine(ModsDir, source) : GameDataDir,
                NexusId = nexusId,
            };
            modsBySource[source] = folder;
            return folder;
        }

        static bool MatchesInstall(VortexState state, string? gameDir, string? stagingPath)
        {
            bool Same(string? a, string? b) =>
                !string.IsNullOrEmpty(a) && !string.IsNullOrEmpty(b)
                && Path.GetFullPath(a!).TrimEnd('\\').Equals(Path.GetFullPath(b!).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
            return Same(state.GamePath, gameDir) || Same(state.StagingPath, stagingPath);
        }

        static bool IsDataModType(string type) =>
            type.Length == 0 || type.Equals("starfield-data-folder", StringComparison.OrdinalIgnoreCase);

        static bool LooksLikeDataMod(string dir) =>
            Directory.Exists(Path.Combine(dir, "SFSE"))
            || Directory.Exists(Path.Combine(dir, "meshes"))
            || Directory.Exists(Path.Combine(dir, "textures"))
            || Directory.Exists(Path.Combine(dir, "Interface"))
            || Directory.EnumerateFiles(dir, "*.es?").Any();

        static string? ResolvePluginsTxt(string? explicitLocalAppData, string? isolatedVortexDir, string? anyVortexDir, string? profileId)
        {
            if (!string.IsNullOrWhiteSpace(explicitLocalAppData))
            {
                string direct = Path.Combine(explicitLocalAppData!, "plugins.txt");
                if (File.Exists(direct)) return direct;
                string nested = Path.Combine(explicitLocalAppData!, "Starfield", "plugins.txt");
                if (File.Exists(nested)) return nested;
            }
            string? ProfilePlugins(string? vDir) =>
                vDir != null && !string.IsNullOrEmpty(profileId)
                    ? Path.Combine(vDir, "starfield", "profiles", profileId!, "plugins.txt") : null;

            // In an isolated Vortex folder (e.g., tests), read only its profile plugins.txt.
            if (isolatedVortexDir != null)
            {
                string? iso = ProfilePlugins(isolatedVortexDir);
                return iso != null && File.Exists(iso) ? iso : null;
            }

            // For normal Starfield installs, %LOCALAPPDATA%\Starfield\plugins.txt is what the game loads.
            string live = Path.Combine(DefaultLocalStarfieldDir, "plugins.txt");
            if (File.Exists(live)) return live;

            if (ProfilePlugins(anyVortexDir) is string prof && File.Exists(prof)) return prof;
            return null;
        }

        static void ValidateStagingTag(string tagPath)
        {
            try
            {
                var node = JsonNode.Parse(File.ReadAllText(tagPath, Encoding.UTF8));
                string game = node["game"]?.Text ?? "";
                if (game.Length > 0 && !game.Equals("starfield", StringComparison.OrdinalIgnoreCase))
                    throw new IOException($"This Vortex staging folder is for {game}, not Starfield.");
            }
            catch (FormatException) { }
        }

        static IEnumerable<string> ManifestFiles(string dir)
        {
            if (!Directory.Exists(dir)) yield break;
            // Prioritize starfield-data-folder manifest, then generic manifest, then any other deployment JSONs.
            var files = Directory.EnumerateFiles(dir, "vortex.deployment*.json")
                .OrderBy(f => Path.GetFileName(f).Equals("vortex.deployment.starfield-data-folder.json", StringComparison.OrdinalIgnoreCase) ? 0
                    : Path.GetFileName(f).Equals("vortex.deployment.json", StringComparison.OrdinalIgnoreCase) ? 1 : 2)
                .ThenBy(f => f, StringComparer.OrdinalIgnoreCase);
            foreach (var f in files) yield return f;
        }

        sealed class ManifestData
        {
            public string GameId = "";
            public string StagingPath = "";
            public string TargetPath = "";
            public List<(string RelPath, string Source)> Files = new List<(string, string)>();
        }

        static ManifestData? TryParseManifest(string path)
        {
            try { return ParseManifestStrict(path); }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { return null; }
        }

        static ManifestData? ParseManifestStrict(string path)
        {
            JsonNode root;
            try { root = JsonNode.Parse(File.ReadAllText(path, Encoding.UTF8)); }
            catch (FormatException) { return null; }

            string gameId = root["gameId"]?.Text ?? "";
            if (gameId.Length > 0 && !gameId.Equals("starfield", StringComparison.OrdinalIgnoreCase))
                throw new IOException($"This Vortex deployment is for {gameId}, not Starfield.");

            var manifest = new ManifestData
            {
                GameId = gameId,
                StagingPath = root["stagingPath"]?.Text ?? "",
                TargetPath = root["targetPath"]?.Text ?? "",
            };
            foreach (var item in root["files"]?.Items ?? new List<JsonNode>())
            {
                string rel = item["relPath"]?.Text ?? "";
                string src = item["source"]?.Text ?? "";
                if (rel.Length > 0 && src.Length > 0) manifest.Files.Add((rel, src));
            }
            return manifest;
        }

        // ---- ModManager implementation ----

        public override string FilePath(ModFolder folder, string relative)
        {
            string norm = relative.Replace('/', '\\').TrimStart('\\');
            if (HasDeploymentManifest)
            {
                string deployed = Path.Combine(GameDataDir, norm);
                if (File.Exists(deployed)) return deployed;
            }
            string inFolder = Path.Combine(folder.Path, norm);
            if (File.Exists(inFolder)) return inFolder;
            return Path.Combine(GameDataDir, norm);
        }

        public override ModFolder? Provider(string relative)
        {
            string norm = relative.Replace('/', '\\').TrimStart('\\');
            return providers.GetOrAdd(norm, r =>
            {
                if (deployedFiles.TryGetValue(r, out var mod))
                {
                    if (File.Exists(Path.Combine(GameDataDir, r)) || File.Exists(Path.Combine(mod.Path, r)))
                        return mod;
                }
                if (!HasDeploymentManifest)
                {
                    foreach (var m in stagedFallbackMods)
                        if (File.Exists(Path.Combine(m.Path, r))) return m;
                }
                if (File.Exists(Path.Combine(GameDataDir, r))) return gameFolder;
                return null;
            });
        }

        public override bool IsPluginOn(string plugin) => enabledPlugins.Contains(plugin);

        public override IEnumerable<string> EnabledPlugins => enabledPlugins;

        public override List<PresetFile> Presets()
        {
            var found = new Dictionary<string, PresetFile>(StringComparer.OrdinalIgnoreCase);

            string dataRoot = Path.Combine(GameDataDir, PresetRoot);
            if (Directory.Exists(dataRoot))
            {
                foreach (var path in Directory.EnumerateFiles(dataRoot, "*", SearchOption.AllDirectories).Where(Preset.IsPresetName))
                {
                    string relative = path.Substring(dataRoot.Length).TrimStart('\\').Replace('\\', '/');
                    string dataRel = Path.Combine(PresetRoot, relative.Replace('/', '\\'));
                    var owner = deployedFiles.TryGetValue(dataRel, out var mod) ? mod : gameFolder;
                    found[relative] = new PresetFile { Relative = relative, Path = path, Folder = owner, Saved = File.GetLastWriteTime(path) };
                }
            }

            if (!HasDeploymentManifest)
            {
                foreach (var mod in stagedFallbackMods)
                {
                    string root = Path.Combine(mod.Path, PresetRoot);
                    if (!Directory.Exists(root)) continue;
                    foreach (var path in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories).Where(Preset.IsPresetName))
                    {
                        string relative = path.Substring(root.Length).TrimStart('\\').Replace('\\', '/');
                        if (!found.ContainsKey(relative))
                            found[relative] = new PresetFile { Relative = relative, Path = path, Folder = mod, Saved = File.GetLastWriteTime(path) };
                    }
                }
            }

            return found.Values.OrderByDescending(p => p.Saved).ThenBy(p => p.Relative, StringComparer.OrdinalIgnoreCase).ToList();
        }

        public override IEnumerable<(string ModDir, string PackDir)> OwnPackDirectories()
        {
            string packsRoot = Path.Combine(GameDataDir, Pack.Root);
            if (!Directory.Exists(packsRoot)) yield break;
            foreach (var dir in Directory.EnumerateDirectories(packsRoot))
            {
                string name = Path.GetFileName(dir);
                if (!deployedPackDirs.Contains(name)) yield return (GameDataDir, dir);
            }
        }

        public override IEnumerable<string> ActivePackDirectories()
        {
            string packsRoot = Path.Combine(GameDataDir, Pack.Root);
            if (Directory.Exists(packsRoot))
                foreach (var dir in Directory.EnumerateDirectories(packsRoot)) yield return dir;

            if (!HasDeploymentManifest)
            {
                foreach (var mod in stagedFallbackMods)
                {
                    string root = Path.Combine(mod.Path, Pack.Root);
                    if (!Directory.Exists(root)) continue;
                    foreach (var dir in Directory.EnumerateDirectories(root)) yield return dir;
                }
            }
        }

        public override bool HasPackNameConflict(string name) =>
            deployedPackDirs.Contains(name) || Directory.Exists(Path.Combine(GameDataDir, Pack.Root, name));

        public override (string ModDir, string PackDir) PrepareNewPackPaths(string name)
        {
            if (deployedPackDirs.Contains(name))
                throw new IOException($"“{name}” is managed by Vortex. Pick another name.");
            string packDir = Path.Combine(GameDataDir, Pack.Root, name);
            if (Directory.Exists(packDir))
                throw new IOException($"Starfield already has a pack called “{name}”. Pick another name.");
            return (GameDataDir, packDir);
        }

        public override string SavedStatus(Pack pack) =>
            "Saved to Starfield Data. Restart Starfield to see the changes.";
    }
}
