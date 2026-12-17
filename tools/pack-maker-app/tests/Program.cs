using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using System.Xml.Linq;
using PackMaker.Core;

namespace PackMaker.Tests
{
    static class Program
    {
        static int failures, checks;
        static readonly Catalog Catalog = new Catalog();

        static void Check(bool ok, string what, [CallerLineNumber] int line = 0)
        {
            checks++;
            if (ok) return;
            failures++;
            Console.WriteLine($"FAIL line {line}: {what}");
        }

        static void Equal<T>(T expected, T actual, string what, [CallerLineNumber] int line = 0) =>
            Check(EqualityComparer<T>.Default.Equals(expected, actual), $"{what}: expected '{expected}', got '{actual}'", line);

        static void Throws<T>(Action action, string what, [CallerLineNumber] int line = 0) where T : Exception
        {
            try { action(); Check(false, what + " should have failed", line); }
            catch (T) { checks++; }
        }

        static string Code(string name, byte[] bytes)
        {
            try { Preset.Load(name, bytes); return "ok"; }
            catch (PresetException e) { return e.Code; }
        }

        static int Main(string[] args)
        {
            if (args.Length == 2 && args[0] == "--check") return CheckFolder(args[1]);
            if (args.Length == 2 && args[0] == "--mo2") return Describe(args[1]);

            string root = Path.Combine(Path.GetTempPath(), "pack-maker-app-tests-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try
            {
                Json();
                Presets();
                People();
                Instance(root);
            }
            finally { Directory.Delete(root, true); }
            Console.WriteLine(failures == 0 ? $"All {checks} checks passed." : $"{failures} of {checks} checks failed.");
            return failures == 0 ? 0 : 1;
        }

        /// <summary>One line per preset, to compare with the plugin's own parser.</summary>
        static int CheckFolder(string dir)
        {
            foreach (var f in Directory.GetFiles(dir).OrderBy(f => f, StringComparer.Ordinal))
            {
                string result;
                try
                {
                    var p = Preset.Load(f, File.ReadAllBytes(f));
                    result = $"{(p.Repairs.Count > 0 ? "repaired" : "ok")}\t{p.Sex}\t{Catalog.ExtraSliders(p).Count}\t{Catalog.Guess(f, p)?.Name}";
                }
                catch (PresetException e) { result = e.Code; }
                Console.WriteLine($"{Path.GetFileName(f)}\t{result}");
            }
            return 0;
        }

        /// <summary>Read-only look at a real MO2 instance.</summary>
        static int Describe(string dir)
        {
            Console.OutputEncoding = Encoding.UTF8;
            var mo2 = Mo2.Open(dir);
            Console.WriteLine($"{mo2.ProfileName}: {mo2.Mods.Count()} mods on");
            var finder = new NeedFinder(mo2, Catalog);
            var watch = System.Diagnostics.Stopwatch.StartNew();
            foreach (var plugin in mo2.EnabledPlugins.Where(p => !Catalog.Official.ContainsKey(p)))
            {
                var from = mo2.Provider(plugin);
                if (from == null) continue;
                var scan = PluginScanner.Scan(Path.Combine(from.Path, plugin));
                Catalog.People.AddRange(scan.People);
                foreach (var id in scan.HeadPartIds) finder.HeadPartPlugins[id] = plugin;
                if (scan.People.Count + scan.HeadPartIds.Count > 0)
                    Console.WriteLine($"  {plugin} ({from}): {scan.People.Count} people ({string.Join(", ", scan.People.Take(4).Select(p => $"{p.Name} {p.Sex}{(p.IsHuman ? "" : " not human")}"))}), {scan.HeadPartIds.Count} head parts");
            }
            Console.WriteLine($"plugins scanned in {watch.ElapsedMilliseconds} ms");
            foreach (var f in mo2.Presets())
            {
                try
                {
                    var e = PackEntry.FromBytes(new Person { Plugin = "Starfield.esm" }, f.Relative, File.ReadAllBytes(f.Path), f.Relative);
                    var sliders = Catalog.ExtraSliders(e.Preset!);
                    Console.WriteLine($"  {f.Relative} from {f.Folder} -> {Catalog.Guess(f.Relative, e.Preset!)?.Name}; needs {string.Join(" + ", finder.For(e).Select(n => $"{n.Name} [{n.For}] {n.Url} {n.Problem}"))}; extra sliders {sliders.Count}, used {sliders.Count(i => e.Preset!.Sliders[i] != 0)}");
                }
                catch (PresetException e) { Console.WriteLine($"  {f.Relative}: {e.Message}"); }
            }
            foreach (var p in Pack.FindOwn(mo2, Catalog)) Console.WriteLine($"  pack {p.Name}: {p.Entries.Count} people");
            return 0;
        }

        static void Json()
        {
            var doc = JsonNode.Parse("{\"a\": 1.50, \"b\": [true, null, -2e-3], \"c\": \"\\u00e9\\\"\\n\"}");
            Equal("1.50", doc["a"]!.Text, "numbers keep their text");
            Equal("é\"\n", doc["c"]!.Text, "escapes");
            Equal(doc.Write(), JsonNode.Parse(doc.Write()).Write(), "round trip");
            foreach (var bad in new[] { "", "{", "{\"a\":1,}", "[1 2]", "{a:1}", "01", "1.", "\"\t\"", "{} x", "nul", "[", "-", "\"\\x\"", "\"\\" })
                Throws<FormatException>(() => JsonNode.Parse(bad), $"parsing '{bad}'");
            Throws<FormatException>(() => JsonNode.Parse(new string('[', 5000)), "deep nesting");
        }

        // ---- Presets ----

        static JsonNode Sample(string sex = "Female") => JsonNode.Parse(@"{
            ""AdditionalSliders"": {}, ""Dependencies"": [""Starfield.esm""], ""EyeColor"": ""Green"", ""EyebrowColor"": """", ""FacialHairColor"": """",
            ""Gender"": """ + sex + @""", ""HairColor"": ""Blonde"", ""HeadPartData"": [], ""HeadParts"": [""Starfield.esm|1234""], ""JewelryColor"": """",
            ""Morphs"": {""12"": {""Nose"": 0.25}}, ""Name"": ""Someone"", ""Pronoun"": 1, ""Race"": ""Starfield.esm|347D"", ""ShapeBlendData"": {""Round"": 0.5},
            ""SkinTone"": 3, ""Teeth"": """", ""Version"": 2, ""Weight"": {""Heavy"": 0, ""Muscular"": 0.5, ""Thin"": 0.5}, ""unk470"": """",
            ""BodyMorphRegionValues"": [0, 0, 0, 0, 0]}");

        static JsonNode SampleNpc() => JsonNode.Parse(@"{
            ""BodyMorphRegionValuesA"": [], ""BrowHairColor"": """", ""EyeColor"": """", ""FacialHairColor"": """", ""FacialMorphSliderDataA"": [{""Name"": ""Round"", ""Value"": 1}],
            ""FacialBoneRegionDataA"": [{""RegionID"": -5, ""SlidersA"": [{""GroupName"": """", ""ID"": -7, ""Value"": 0.5}]}, {""RegionID"": 6, ""SlidersA"": []}],
            ""HairColor"": """", ""JewelryColor"": """", ""MiscHeadPartsA"": ["""", ""MyHair""], ""MorphWeights"": {""x"": 0, ""y"": 0, ""z"": 1}, ""NPCFormEditorID"": ""Companion_SarahMorgan"",
            ""PostBlendFaceCustomization"": {""LayersA"": [{""Intensity"": 0.3, ""ModulationValue"": {""Value"": """"}, ""Name"": ""Skin"", ""Value"": {""Value"": ""x""}}]},
            ""RaceFormID"": ""HumanRace"", ""Sex"": ""Female"", ""SkinTone"": 2, ""TeethCustomization"": """", ""UniqueHeadPartsA"": []}");

        static byte[] Bytes(JsonNode doc) => new UTF8Encoding(false).GetBytes(doc.Write());

        static byte[] With(JsonNode doc, string key, string json)
        {
            doc.Set(key, JsonNode.Parse(json));
            return Bytes(doc);
        }

        static void Presets()
        {
            var good = Preset.Load("a.json", Bytes(Sample()));
            Check(good.Sex == 'F' && good.IsHuman && good.HasBody && good.Repairs.Count == 0, "a good .json preset");
            Check(good.Bytes.SequenceEqual(Bytes(Sample())), "a good preset isn't rewritten");

            byte[] J(string key, string json) => With(Sample(), key, json);
            string Layer(string intensity, string texture) => "[{\"Color\":{\"a\":1,\"b\":1,\"g\":1,\"r\":1},\"Group\":\"g\",\"Intensity\":" + intensity + ",\"Name\":\"n\",\"Texture\":\"" + texture + "\",\"Type\":1,\"unk04\":0}]";
            Equal("unsupported_version", Code("a.json", J("Version", "1")), "old version");
            Equal("unknown_key", Code("a.json", J("Extra", "1")), "unknown key");
            Equal("unknown_key", Code("a.json", J("", "1")), "empty unknown key");
            Equal("unsupported_value", Code("a.json", J("Gender", "\"female\"")), "sex spelling");
            Equal("invalid_integer", Code("a.json", J("SkinTone", "256")), "skin tone range");
            Equal("invalid_integer", Code("a.json", J("AdditionalSliders", "{\"0\": 0}")), "slider 0");
            Equal("number_out_of_range", Code("a.json", J("Weight", "{\"Heavy\": 2, \"Muscular\": 0, \"Thin\": 0}")), "weight range");
            Equal("number_out_of_range", Code("a.json", J("Weight", "{\"Heavy\": 1e400, \"Muscular\": 0, \"Thin\": 0}")), "overflow float");
            Equal("count_out_of_range", Code("a.json", J("BodyMorphRegionValues", "[1]")), "body shape count");
            Equal("invalid_form_reference", Code("a.json", J("HeadParts", "[\"Starfield.esm|0x12\"]")), "FormID prefix");
            Equal("invalid_texture_path", Code("a.json", J("HeadPartData", Layer("1", "textures/../a.dds"))), "texture path");
            Equal("invalid_json", Code("a.json", Encoding.UTF8.GetBytes("{")), "damaged");
            Equal("invalid_size", Code("a.json", new byte[0]), "empty");
            Equal("invalid_utf8", Code("a.json", new byte[] { (byte)'"', 0xFF, (byte)'"' }), "encoding");
            Equal("invalid_extension", Code("a.txt", Bytes(Sample())), "extension");

            // Mistakes with one right answer are corrected.
            var repaired = Preset.Load("a.json", J("HeadParts", "[\"Hair.esm|801\", \"hair.esm|0801\"]"));
            Check(repaired.Plugins.SequenceEqual(new[] { "Hair.esm" }) && repaired.Repairs.Count == 2, "dependencies and repeated head parts");
            Equal(0, Preset.Load("a.json", repaired.Bytes).Repairs.Count, "corrected preset stays correct");
            var bom = Preset.Load("a.json", new byte[] { 0xEF, 0xBB, 0xBF }.Concat(Bytes(Sample())).ToArray());
            Check(bom.Repairs.Count == 1 && bom.Bytes[0] == '{', "byte-order mark");
            Equal(".npc", Preset.Load("a.json", Bytes(SampleNpc())).Extension, "Creation Kit preset saved as .json");
            Equal(".json", Preset.Load("a.npc", Bytes(Sample())).Extension, "CharGenMenu preset saved as .npc");
            Equal(1, Preset.Load("a.json", J("HeadPartData", Layer("0.3", "textures\\\\a.dds"))).Repairs.Count, "layer strength steps");

            var npc = Preset.Load("a.npc", Bytes(SampleNpc()));
            Check(npc.HeadPartIds.SequenceEqual(new[] { "MyHair" }) && npc.Sliders.Keys.Single() == unchecked((uint)-7) && !npc.HasBody, ".npc preset");
            var noSex = SampleNpc();
            noSex.Members.RemoveAll(m => m.Key == "Sex");
            Equal("missing_key", Code("a.npc", Bytes(noSex)), ".npc missing key");
            Equal("invalid_integer", Code("a.npc", With(SampleNpc(), "SkinTone", "900")), ".npc skin tone");
            Equal(1, Catalog.ExtraSliders(npc).Count, ".npc extra slider");
            var without = npc.WithoutSliders(Catalog.ExtraSliders(npc));
            Check(without.Sliders.Count == 0 && JsonNode.Parse(Encoding.UTF8.GetString(without.Bytes))["FacialBoneRegionDataA"]!.Items.Count == 1, ".npc slider removal keeps other regions");

            var sliders = Preset.Load("a.json", J("AdditionalSliders", "{\"4000000001\": 0, \"4000000002\": 0.5}"));
            Equal(2, Catalog.ExtraSliders(sliders).Count, "extra sliders");
            Equal(4000000002u, sliders.WithoutSliders(new[] { 4000000001u }).Sliders.Keys.Single(), "slider removal");
        }

        static void People()
        {
            string Guess(string file, string sex = "Female", string inner = "x")
            {
                var doc = Sample(sex);
                doc.Set("Name", JsonNode.Of(inner));
                return Catalog.Guess(file, Preset.Load("a.json", Bytes(doc)))?.Name ?? "";
            }
            Equal("Sarah Morgan", Guess("Lovely Sarah.json"), "first name");
            Equal("Sarah Morgan", Guess("sub/00005983.json"), "FormID");
            Equal("Supervisor Lin", Guess("Lovely Lin.json"), "name with a title");
            Equal("", Guess("Lovely Sarah.json", "Male"), "wrong sex");
            Equal("Andreja", Guess("preset1.json", "Female", "Andreja"), "name inside the preset");
            Equal("", Guess("dada.json"), "a word that is also hex");
            Equal(0x801u, Person.FromText(" Mod.esm | 801 ")!.FormId, "person by ID");
            Check(Person.FromText("Mod.txt|801") == null && Person.FromText("Mod.esm|0x801") == null && Person.FromText("Mod.esm|FF000801") == null, "bad IDs");
            Check(Person.PackNameProblem("My Pack 2") == null, "good pack name");
            foreach (var bad in new[] { "", " a", "a.", "a/b", "CON", "Ünique", "nul.x", new string('a', 101) }) Check(Person.PackNameProblem(bad) != null, $"pack name '{bad}'");
        }

        // ---- A whole MO2 instance ----

        static void Put(string path, byte[] bytes)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            File.WriteAllBytes(path, bytes);
        }
        static void Put(string path, string text) => Put(path, new UTF8Encoding(false).GetBytes(text));

        static byte[] Join(params byte[][] parts) => parts.SelectMany(p => p).ToArray();
        static byte[] Z(string s) => Encoding.UTF8.GetBytes(s + "\0");
        static byte[] Ascii(string s) => Encoding.ASCII.GetBytes(s);
        static byte[] Field(string tag, byte[] data) => Join(Ascii(tag), BitConverter.GetBytes((ushort)data.Length), data);

        static byte[] Record(string tag, uint flags, uint id, params byte[][] fields)
        {
            var data = Join(fields);
            return Join(Ascii(tag), BitConverter.GetBytes(data.Length), BitConverter.GetBytes(flags), BitConverter.GetBytes(id), new byte[8], data);
        }

        static byte[] Group(string tag, params byte[][] records)
        {
            var data = Join(records);
            return Join(Ascii("GRUP"), BitConverter.GetBytes(data.Length + 24), Ascii(tag), new byte[12], data);
        }

        static byte[] Deflated(string tag, uint id, params byte[][] fields)
        {
            var output = new MemoryStream();
            using (var z = new DeflateStream(output, CompressionMode.Compress)) { var data = Join(fields); z.Write(data, 0, data.Length); }
            return Record(tag, 0x40000, id, new byte[4], new byte[] { 0x78, 0x9C }, output.ToArray());
        }

        static byte[] Plugin()
        {
            byte[] human = Field("RNAM", BitConverter.GetBytes(0x347Du)), female = Field("ACBS", new byte[] { 1, 0, 0, 0 });
            byte[] longField = Join(Field("XXXX", BitConverter.GetBytes(3)), Ascii("VMAD"), new byte[2], new byte[3]);
            return Join(
                Record("TES4", 0x100, 0, Field("MAST", Z("Starfield.esm"))),
                Group("WEAP", Record("WEAP", 0, 0x01000001, Field("EDID", Z("Gun")))),
                Group("NPC_",
                    Record("NPC_", 0, 0x01000801, Field("EDID", Z("Mod_JaneDoe")), longField, female, human),
                    Deflated("NPC_", 0x01000802, Field("EDID", Z("Mod_Alien")), Field("FULL", Z("Zorp")), Field("ACBS", new byte[4]), Field("RNAM", BitConverter.GetBytes(0x999u))),
                    Record("NPC_", 0, 0x00005983, Field("EDID", Z("Companion_SarahMorgan")), female, human)),
                Group("HDPT", Record("HDPT", 0, 0x01000803, Field("EDID", Z("MyHair")))));
        }

        static void Instance(string root)
        {
            string mods = Path.Combine(root, "mods"), overwrite = Path.Combine(root, "overwrite"), profile = Path.Combine(root, "profiles", "Défault");
            const string presetsAt = Mo2.PresetRoot;
            string game = Path.Combine(root, "game").Replace("\\", "\\\\");
            Put(Path.Combine(root, "ModOrganizer.ini"), $"[General]\ngameName=Starfield\nselected_profile=@ByteArray(D\\xc3\\xa9\\x66\\x61ult)\ngamePath=@ByteArray({game})\n\n[Settings]\nmod_directory=%BASE_DIR%/mods\n");
            Put(Path.Combine(profile, "modlist.txt"), "# comment\r\n+High\r\n-Off\r\n+Hair Mod\r\n+Stuff_separator\r\n+Low\r\n+Missing\r\n*DLC: Shattered Space\r\n");
            Put(Path.Combine(profile, "plugins.txt"), "# comment\r\n*Hair.esm\r\nQuiet.esm\r\n");
            Directory.CreateDirectory(Path.Combine(mods, "Stuff_separator"));

            var sarah = Sample();
            sarah.Set("HeadParts", JsonNode.Parse("[\"Hair.esm|803\"]"));
            sarah.Set("Dependencies", JsonNode.Parse("[\"Starfield.esm\", \"Hair.esm\"]"));
            sarah.Set("AdditionalSliders", JsonNode.Parse("{\"4000000002\": 0.5}"));
            Put(Path.Combine(mods, "High", presetsAt, "Sarah.json"), Bytes(sarah));
            Put(Path.Combine(mods, "Low", presetsAt, "sarah.json"), Bytes(Sample()));
            Put(Path.Combine(mods, "Low", presetsAt, @"sub\Andreja.json"), Bytes(Sample()));
            Put(Path.Combine(mods, "Off", presetsAt, "Off.json"), Bytes(Sample()));
            Put(Path.Combine(overwrite, presetsAt, "Barrett.json"), Bytes(Sample("Male")));
            Put(Path.Combine(root, "game", "Data", presetsAt, "Barrett.json"), Bytes(Sample("Male")));
            Put(Path.Combine(mods, "High", @"meshes\actors\human\characterassets\female\humanracefacialboneregionsfemale.txt"), "\uFEFF{\"Regions\": [{\"SlidersA\": [{\"ID\": 4000000002}]}]}");
            Put(Path.Combine(mods, "High", "meta.ini"), "[General]\nmodid=77\n");
            Put(Path.Combine(mods, "Hair Mod", "Hair.esm"), Plugin());
            Put(Path.Combine(mods, "Hair Mod", "meta.ini"), "[General]\nmodid=8364\n");
            Put(Path.Combine(mods, "Low", "Quiet.esm"), Plugin());

            var mo2 = Mo2.Open(root);
            Equal("Défault", mo2.ProfileName, "profile name");
            Equal("High,Hair Mod,Low", string.Join(",", mo2.Mods.Select(m => m.Name)), "active mods, strongest first");
            Check(mo2.IsModKnown("Off") && !mo2.IsModEnabled("Off"), "disabled mod");
            var presets = mo2.Presets();
            Equal("Barrett.json,Sarah.json,sub/Andreja.json", string.Join(",", presets.Select(p => p.Relative).OrderBy(p => p, StringComparer.Ordinal)), "merged presets");
            Equal("High", presets.Single(p => p.Relative == "Sarah.json").Folder.Name, "the stronger mod wins");
            Equal("MO2 Overwrite", presets.Single(p => p.Relative == "Barrett.json").Folder.ToString(), "Overwrite wins");
            Equal("https://www.nexusmods.com/starfield/mods/77", mo2.Mods.First().Url, "Nexus link");
            Throws<IOException>(() => Mo2.Open(Path.Combine(root, "mods")), "a folder without MO2");
            Throws<IOException>(() => Mo2.Open(root, "Nope"), "a missing profile");
            Equal((null, null), Mo2.ReadArguments("\"C:\\MO2\\ModOrganizer.exe\""), "plain start");
            Equal(("My Game", "Test"), Mo2.ReadArguments("\"C:\\MO2\\ModOrganizer.exe\" -i \"My Game\" -p Test"), "start with options");
            Equal(("Star", null), Mo2.ReadArguments("\"C:\\MO2\\ModOrganizer.exe\" \"moshortcut://Star:SFSE\""), "start from a shortcut");

            var scan = PluginScanner.Scan(Path.Combine(mods, "Hair Mod", "Hair.esm"));
            Equal("Jane Doe/801/F/True,Zorp/802/M/False", string.Join(",", scan.People.Select(p => $"{p.Name}/{p.FormId:X}/{p.Sex}/{p.IsHuman}")), "people from a plugin");
            Equal("MyHair", scan.HeadPartIds.Single(), "head parts from a plugin");

            var finder = new NeedFinder(mo2, Catalog);
            finder.HeadPartPlugins["MyHair"] = "Hair.esm";
            PackEntry Entry(string file, string person)
            {
                var f = presets.Single(p => p.Relative == file);
                return PackEntry.FromBytes(Catalog.People.First(p => p.Name == person), f.Relative, File.ReadAllBytes(f.Path), f.Relative);
            }
            var entry = Entry("Sarah.json", "Sarah Morgan");
            Equal("Hair Mod: hair and head parts,High: face sliders", string.Join(",", finder.For(entry).Select(n => $"{n.Name}: {n.For}{n.Problem}")), "needs");
            var quiet = Sample();
            quiet.Set("HeadParts", JsonNode.Parse("[\"Quiet.esm|1\", \"Gone.esm|1\", \"ShatteredSpace.esm|1\"]"));
            Equal("Low: Quiet.esm is turned off in MO2,Gone.esm: Gone.esm isn't in your mod list,Shattered Space: ",
                string.Join(",", finder.For(PackEntry.FromBytes(entry.Person, "q.json", Bytes(quiet))).Select(n => $"{n.Name}: {n.Problem}")), "needs that don't work here");
            Equal("Hair Mod", finder.For(PackEntry.FromBytes(entry.Person, "q.npc", Bytes(SampleNpc()))).First().Name, "needs of an .npc preset");

            Packs(mo2, presets, entry, Entry);
            ReleaseZip(mo2, finder, presets, Entry);
        }

        static string Tree(string dir) => string.Join(",", Directory.GetFiles(dir, "*", SearchOption.AllDirectories).Select(f => f.Substring(dir.Length + 1)).OrderBy(f => f, StringComparer.Ordinal));

        static void Packs(Mo2 mo2, List<PresetFile> presets, PackEntry sarah, Func<string, string, PackEntry> entry)
        {
            string andrejaId = entry("sub/Andreja.json", "Andreja").Person.FormId.ToString("X8"), barrettId = entry("Barrett.json", "Barrett").Person.FormId.ToString("X8");
            var pack = new Pack { Name = "Test Pack" };
            pack.Entries.Add(sarah);
            pack.Entries.Add(entry("sub/Andreja.json", "Andreja"));
            pack.Save(mo2);
            string dir = Path.Combine(mo2.ModsDir, "Test Pack", Pack.Root, "Test Pack");
            Equal($@"Starfield.esm\00005983.json,Starfield.esm\{andrejaId}.json,pack-maker.json", Tree(dir), "saved files");
            Check(File.ReadAllBytes(Path.Combine(dir, @"Starfield.esm\00005983.json")).SequenceEqual(sarah.Preset!.Bytes), "saved bytes are the preset's bytes");
            Check(File.Exists(Path.Combine(mo2.ModsDir, "Test Pack", "meta.ini")), "meta.ini");
            Throws<IOException>(() => new Pack { Name = "High" }.Save(mo2), "saving over another mod");
            Throws<IOException>(() => new Pack { Name = "a/b" }.Save(mo2), "saving with a bad name");

            var loaded = Pack.FindOwn(mo2, Catalog).Single();
            Equal("Sarah Morgan:Sarah,Andreja:Andreja", string.Join(",", loaded.Entries.Select(e => $"{e.Person.Name}:{e.PresetName}")), "loaded people and presets");
            Check(loaded.Entries.All(e => Pack.CanLink(e, presets)), "loaded entries remember their source");

            // Rename, remove one person, and leave a stray file alone.
            Put(Path.Combine(dir, "notes.txt"), "mine");
            loaded.Name = "test pack two";
            loaded.Entries.RemoveAt(1);
            loaded.Save(mo2);
            string renamed = Path.Combine(mo2.ModsDir, "Test Pack", Pack.Root, "test pack two");
            Equal(@"Starfield.esm\00005983.json,notes.txt,pack-maker.json", Tree(renamed), "after rename and removal");
            Check(!Directory.Exists(dir), "old pack folder is gone");

            // Linked packs save .ref files, and only for untouched presets from installed mods.
            loaded.Entries.Add(entry("sub/Andreja.json", "Andreja"));
            loaded.Entries.Add(entry("Barrett.json", "Barrett"));
            loaded.Linked = true;
            loaded.Save(mo2);
            var expected = new[] { @"Starfield.esm\00005983.ref", $@"Starfield.esm\{andrejaId}.ref", $@"Starfield.esm\{barrettId}.json", "notes.txt", "pack-maker.json" };
            Equal(string.Join(",", expected.OrderBy(f => f, StringComparer.Ordinal)), Tree(renamed), "linked files");
            string andrejaRef = Path.Combine(renamed, $@"Starfield.esm\{andrejaId}.ref");
            Equal("sub/Andreja.json\n", File.ReadAllText(andrejaRef), "link text");
            var relinked = Pack.FindOwn(mo2, Catalog).Single();
            Check(relinked.Linked && relinked.Entries.Single(e => e.Person.Name == "Andreja").Preset != null, "links load through the mod list");
            var changed = entry("Sarah.json", "Sarah Morgan");
            changed.Preset = changed.Preset!.WithoutSliders(new[] { 4000000002u });
            Check(!Pack.CanLink(changed, presets) && Pack.SourceMod(changed, presets) != null, "a changed preset can't be a link");

            // Broken files are kept as they are, and a person with two files keeps one.
            string brokenJson = Path.Combine(renamed, @"Starfield.esm\00000123.json");
            Put(andrejaRef, "Gone.json");
            Put(brokenJson, "{oops");
            Put(Path.Combine(renamed, $@"Starfield.esm\{barrettId.TrimStart('0')}.json"), Bytes(Sample("Male")));
            var broken = Pack.FindOwn(mo2, Catalog).Single();
            Equal(2, broken.Entries.Count(e => e.Error != null), "broken files are reported");
            broken.Save(mo2);
            Equal("Gone.json", File.ReadAllText(andrejaRef), "broken link kept");
            Equal("{oops", File.ReadAllText(brokenJson), "broken preset kept");
            Equal(4, Directory.GetFiles(Path.Combine(renamed, "Starfield.esm")).Length, "one file per person");

            // Someone else's pack isn't listed, but still counts as changing a person.
            Put(Path.Combine(mo2.ModsDir, "High", Pack.Root, @"Their Pack\Starfield.esm\5983.json"), Bytes(Sample()));
            Equal(1, Pack.FindOwn(mo2, Catalog).Count, "downloaded packs aren't yours");
            Equal("Their Pack", Pack.ActivePackPeople(mo2)[sarah.Person.Key].Single(), "other active packs");
        }

        static void ReleaseZip(Mo2 mo2, NeedFinder finder, List<PresetFile> presets, Func<string, string, PackEntry> entry)
        {
            var andreja = entry("sub/Andreja.json", "Andreja");
            var pack = new Pack { Name = "Release & Co", Version = "1.0", Linked = true };
            pack.Entries.Add(entry("Sarah.json", "Sarah Morgan"));
            pack.Entries.Add(andreja);
            pack.Entries.Add(new PackEntry { Person = Person.Unknown("Hair.esm", 0x801), FileName = "Jane.json", Preset = andreja.Preset });
            var release = new Release(pack, finder, presets);
            release.Write(Path.Combine(mo2.InstanceDir, "out"));
            string path = release.Write(Path.Combine(mo2.InstanceDir, "out"));
            Equal("Release & Co 1.0.zip", Path.GetFileName(path), "file name");
            using (var zip = new ZipArchive(File.OpenRead(path), ZipArchiveMode.Read))
            {
                string at = "SFSE/Plugins/OSF/Identity/Packs/Release & Co/";
                var names = zip.Entries.Select(e => e.FullName).ToList();
                Equal(string.Join(",", "fomod/info.xml", "fomod/ModuleConfig.xml", at + "README.txt", at + $"Starfield.esm/{andreja.Person.FormId:X8}.ref", at + "Starfield.esm/00005983.ref", at + "Hair.esm/00000801.json"), string.Join(",", names), "ZIP files");
                string Read(string name) { using (var r = new StreamReader(zip.GetEntry(name)!.Open())) return r.ReadToEnd(); }
                var config = XDocument.Parse(Read("fomod/ModuleConfig.xml"));
                var sources = config.Descendants("file").Select(f => ((string)f.Attribute("source")).Replace('\\', '/')).ToList();
                Check(sources.All(names.Contains) && sources.Count == 4, "the installer's files are in the ZIP");
                Equal("Companions,People from other mods", string.Join(",", config.Descendants("group").Select(g => (string)g.Attribute("name"))), "installer groups");
                string readme = Read(at + "README.txt");
                Check(readme.Contains("- High: face sliders, the original presets (only for Sarah Morgan)\r\n  https://www.nexusmods.com/starfield/mods/77"), "README needs:\n" + readme);
                Check(release.NexusText().Contains("[*][url=https://www.nexusmods.com/starfield/mods/8364]Hair Mod[/url]: "), "Nexus text links");
            }
            Check(Release.VersionProblem("1.0") == null && Release.VersionProblem("") != null && Release.VersionProblem("1/0") != null, "version check");

            // Twin-named NPCs must only list each entry's own required mods in FOMOD option descriptions.
            var twinPack = new Pack { Name = "Twin Test", Version = "1.0" };
            var twinA = new Person { Name = "Guard", Plugin = "Starfield.esm", FormId = 0x1001, Group = "named", Place = "New Atlantis" };
            var twinB = new Person { Name = "Guard", Plugin = "Starfield.esm", FormId = 0x1002, Group = "named", Place = "Neon" };
            twinPack.Entries.Add(new PackEntry { Person = twinA, FileName = "Sarah.json", Preset = entry("Sarah.json", "Sarah Morgan").Preset });
            twinPack.Entries.Add(new PackEntry { Person = twinB, FileName = "Plain.json", Preset = Preset.Load("Plain.json", Bytes(Sample())) });
            var twinZipPath = new Release(twinPack, finder, presets).Write(Path.Combine(mo2.InstanceDir, "out-twin"));
            using (var zip = new ZipArchive(File.OpenRead(twinZipPath), ZipArchiveMode.Read))
            {
                string xml;
                using (var r = new StreamReader(zip.GetEntry("fomod/ModuleConfig.xml")!.Open())) xml = r.ReadToEnd();
                var plugins = XDocument.Parse(xml).Descendants("plugin").ToDictionary(p => (string)p.Attribute("name"), p => (string)p.Element("description")!);
                Check(plugins["Guard (New Atlantis, 00001001)"].Contains("Hair Mod"), "twin A lists its own mod need");
                Check(!plugins["Guard (Neon, 00001002)"].Contains("Hair Mod"), "twin B does not inherit twin A's mod need");
            }
        }
    }
}
