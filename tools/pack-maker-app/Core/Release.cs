using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Xml.Linq;

namespace PackMaker.Core
{
    /// <summary>Builds the ZIP an author uploads: the pack, a README, and an installer that lets players pick people.</summary>
    public sealed class Release
    {
        readonly Pack pack;
        readonly NeedFinder finder;
        readonly List<PresetFile> presets;
        readonly List<(Need Need, List<string> People)> needs;
        readonly List<(PackEntry Entry, string Path, byte[] Bytes)> files;
        string PackPath => $@"{Pack.Root}\{pack.Name}";

        public Release(Pack pack, NeedFinder finder, List<PresetFile> presets)
        {
            this.pack = pack;
            this.finder = finder;
            this.presets = presets;
            needs = finder.ForPack(pack, presets);
            files = pack.Files(presets).OrderBy(f => GroupOf(f.Entry.Person)).ThenBy(f => f.Entry.Person.Name, StringComparer.OrdinalIgnoreCase).ToList();
        }

        public string FileName => $"{pack.Name}{(pack.Version.Length > 0 ? " " + pack.Version : "")}.zip";

        public static string? VersionProblem(string version) =>
            version.Length == 0 || version.Length > 20 || version.Any(c => !(char.IsLetterOrDigit(c) && c < 128) && c != '.' && c != '-') || version.EndsWith(".")
                ? "Give it a version, such as 1.0." : null;

        /// <returns>The path of the ZIP.</returns>
        public string Write(string folder)
        {
            Directory.CreateDirectory(folder);
            string path = Path.Combine(folder, FileName), temp = path + ".tmp";
            try
            {
                using (var zip = new ZipArchive(File.Create(temp), ZipArchiveMode.Create))
                {
                    void Put(string name, byte[] bytes)
                    {
                        using (var s = zip.CreateEntry(name.Replace('\\', '/'), CompressionLevel.Optimal).Open()) s.Write(bytes, 0, bytes.Length);
                    }
                    Put("fomod/info.xml", Xml(Info()));
                    Put("fomod/ModuleConfig.xml", Xml(Installer()));
                    Put($@"{PackPath}\README.txt", Encoding.UTF8.GetBytes(Readme().Replace("\n", "\r\n")));
                    foreach (var f in files) Put($@"{PackPath}\{f.Path}", f.Bytes);
                }
                if (File.Exists(path)) File.Replace(temp, path, null);
                else File.Move(temp, path);
            }
            catch
            {
                try { if (File.Exists(temp)) File.Delete(temp); } catch { }
                throw;
            }
            return path;
        }

        // ---- Text ----

        string NeedFor(List<string> people) =>
            people.Count == pack.Entries.Count ? "" : people.Count <= 3 ? $" (only for {string.Join(", ", people)})" : $" (for {people.Count} of the {pack.Entries.Count} people)";

        string Heading => pack.Name + (pack.Version.Length > 0 ? " " + pack.Version : "");
        IEnumerable<string> Names => files.Select(f => f.Entry.Person.Name);

        public string Readme()
        {
            var t = new StringBuilder($"{Heading}\nAn appearance pack for OSF Identity\n\nYou need\n- OSF Identity\n");
            foreach (var (need, people) in needs) t.Append($"- {need.Name}: {need.For}{NeedFor(people)}{(need.Url != null ? $"\n  {need.Url}" : "")}\n");
            t.Append("\nInstall\nInstall the ZIP with Mod Organizer 2 or Vortex and choose who to change.\nThen fully restart Starfield.\n\nWho it changes\n");
            foreach (var name in Names) t.Append($"- {name}\n");
            t.Append("\nUninstall\nDisable or remove this mod, then fully restart Starfield.\n");
            return t.ToString();
        }

        /// <summary>Nexus description, in the site's BBCode.</summary>
        public string NexusText()
        {
            var t = new StringBuilder($"[size=5][b]{pack.Name}[/b][/size]\n\nNew looks for {Names.Count()} {(Names.Count() == 1 ? "person" : "people")} in Starfield, applied by OSF Identity.\n\n[size=4][b]Requirements[/b][/size]\n[list]\n[*]OSF Identity\n");
            foreach (var (need, people) in needs) t.Append($"[*]{(need.Url != null ? $"[url={need.Url}]{need.Name}[/url]" : need.Name)}: {need.For}{NeedFor(people)}\n");
            t.Append("[/list]\n\n[size=4][b]Who it changes[/b][/size]\n[list]\n");
            foreach (var name in Names) t.Append($"[*]{name}\n");
            t.Append("[/list]\n\n[size=4][b]Installation[/b][/size]\nInstall it with Mod Organizer 2 or Vortex and choose who to change. Then fully restart Starfield.\n");
            return t.ToString();
        }

        // ---- Installer (FOMOD 5.0, which MO2 and Vortex both run) ----

        static int GroupOf(Person p) => p.Group == "companion" || p.Group == "constellation" ? 0 : p.Group == "crew" ? 1 : p.Group == "named" ? 2 : 3;
        static readonly string[] GroupNames = { "Companions", "Crew", "Other people", "People from other mods" };

        XElement Info() => new XElement("fomod",
            new XElement("Name", pack.Name),
            new XElement("Version", pack.Version),
            new XElement("Description", $"New looks for {files.Count} {(files.Count == 1 ? "person" : "people")}. Needs OSF Identity."));

        XElement Installer()
        {
            XNamespace xsi = "http://www.w3.org/2001/XMLSchema-instance";
            XElement FileAt(string path) => new XElement("file", new XAttribute("source", path), new XAttribute("destination", path), new XAttribute("priority", 0));
            var twins = new HashSet<string>(Names.GroupBy(n => n).Where(g => g.Count() > 1).Select(g => g.Key));
            XElement Option(Person p, PackEntry e, string path) => new XElement("plugin",
                new XAttribute("name", twins.Contains(p.Name) ? $"{p.Name} ({p.Place}, {p.FormId:X8})" : p.Name),
                new XElement("description", Describe(e)),
                new XElement("files", FileAt($@"{PackPath}\{path}")),
                new XElement("typeDescriptor", new XElement("type", new XAttribute("name", "Recommended"))));
            var groups = files.GroupBy(f => GroupOf(f.Entry.Person)).Select(g => new XElement("group",
                new XAttribute("name", GroupNames[g.Key]),
                new XAttribute("type", "SelectAny"),
                new XElement("plugins", new XAttribute("order", "Explicit"), g.Select(f => Option(f.Entry.Person, f.Entry, f.Path)))));

            return new XElement("config",
                new XAttribute(XNamespace.Xmlns + "xsi", xsi),
                new XAttribute(xsi + "noNamespaceSchemaLocation", "http://qconsulting.ca/fo3/ModConfig5.0.xsd"),
                new XElement("moduleName", pack.Name),
                new XElement("requiredInstallFiles", FileAt($@"{PackPath}\README.txt")),
                new XElement("installSteps", new XAttribute("order", "Explicit"),
                    new XElement("installStep", new XAttribute("name", "Choose who to change"),
                        new XElement("optionalFileGroups", new XAttribute("order", "Explicit"), groups))));
        }

        string Describe(PackEntry e)
        {
            var mine = finder.For(e).Select(n => n.Name).ToList();
            if (pack.Linked && Pack.CanLink(e, presets) && Pack.SourceMod(e, presets) is ModFolder source && !mine.Contains(source.Name))
                mine.Add(source.Name);
            return $"Changes how {e.Person.Name} looks." + (mine.Count > 0 ? $"\nAlso needs: {string.Join(", ", mine)}." : "");
        }

        static byte[] Xml(XElement root) => new UTF8Encoding(false).GetBytes("<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n" + root);
    }
}
