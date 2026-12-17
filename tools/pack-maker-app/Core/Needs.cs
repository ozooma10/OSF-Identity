using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace PackMaker.Core
{
    /// <summary>Something players must install for a look to work.</summary>
    public sealed class Need
    {
        public string Name { get; set; } = "";
        public string? Url;
        /// <summary>What it's for, such as "hair and head parts".</summary>
        public string For { get; set; } = "";
        /// <summary>Why the look won't work in the author's own game right now, or null.</summary>
        public string? Problem;
    }

    /// <summary>Works out which mods a look depends on from the author's own mod list.</summary>
    public sealed class NeedFinder
    {
        readonly Mo2 mo2;
        readonly Catalog catalog;
        /// <summary>Head part editor ID to the mod plugin that adds it. Filled by the plugin scan.</summary>
        public readonly Dictionary<string, string> HeadPartPlugins = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        public NeedFinder(Mo2 mo2, Catalog catalog)
        {
            this.mo2 = mo2;
            this.catalog = catalog;
        }

        public List<Need> For(PackEntry entry)
        {
            var needs = new List<Need>();
            AddPlugin(needs, entry.Person.Plugin, "the person themself");
            var p = entry.Preset;
            if (p == null) return needs;

            foreach (var plugin in p.Plugins) AddPlugin(needs, plugin, "hair and head parts");
            foreach (var id in p.HeadPartIds)
                if (HeadPartPlugins.TryGetValue(id, out var plugin)) AddPlugin(needs, plugin, "hair and head parts");
            foreach (var texture in p.Textures.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                string? owner = catalog.TextureOwner(texture);
                if (owner != null) AddPlugin(needs, owner, "face textures");
                else Add(needs, mo2.Provider(texture.Replace('/', '\\')), "A face texture mod", "face textures");
            }
            var sliders = catalog.ExtraSliders(p);
            if (sliders.Count > 0) Add(needs, mo2.SliderProvider(p.Sex, sliders), "A face slider mod", "face sliders");
            return needs;
        }

        void AddPlugin(List<Need> needs, string plugin, string use)
        {
            if (plugin.Equals("Starfield.esm", StringComparison.OrdinalIgnoreCase)) return;
            if (catalog.Official.TryGetValue(plugin, out var label)) { Add(needs, null, label, use); return; }
            var folder = mo2.Provider(plugin);
            string? problem = folder == null ? $"{plugin} isn't in your mod list" : !mo2.IsPluginOn(plugin) ? $"{plugin} is turned off in MO2" : null;
            Add(needs, folder?.Kind == ModFolder.Source.Mod ? folder : null, plugin, use, problem);
        }

        static void Add(List<Need> needs, ModFolder? folder, string fallback, string use, string? problem = null)
        {
            string name = folder?.Kind == ModFolder.Source.Mod ? folder.Name : fallback;
            var same = needs.FirstOrDefault(n => n.Name == name);
            if (same == null) needs.Add(new Need { Name = name, Url = folder?.Url, For = use, Problem = problem });
            else
            {
                if (!same.For.Contains(use)) same.For += ", " + use;
                same.Problem ??= problem;
            }
        }

        /// <summary>What the whole pack needs, with who needs it when that isn't everyone.</summary>
        public List<(Need Need, List<string> People)> ForPack(Pack pack, List<PresetFile> presets)
        {
            var all = new List<(Need Need, List<string> People)>();
            foreach (var entry in pack.Entries)
            {
                var needs = For(entry);
                if (pack.Linked && Pack.LinkProblem(entry, presets) == null)
                    Add(needs, presets.First(p => p.Relative.Equals(entry.Source, StringComparison.OrdinalIgnoreCase)).Folder, "", "the original presets");
                foreach (var need in needs)
                {
                    int at = all.FindIndex(n => n.Need.Name == need.Name);
                    if (at < 0) { all.Add((need, new List<string> { entry.Person.Name })); continue; }
                    all[at].People.Add(entry.Person.Name);
                    foreach (var use in need.For.Split(new[] { ", " }, StringSplitOptions.None))
                        if (!all[at].Need.For.Contains(use)) all[at].Need.For += ", " + use;
                }
            }
            return all.OrderByDescending(n => n.People.Count).ThenBy(n => n.Need.Name, StringComparer.OrdinalIgnoreCase).ToList();
        }
    }
}
