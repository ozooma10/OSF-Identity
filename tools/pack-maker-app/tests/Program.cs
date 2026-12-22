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
            if (args.Length == 2 && args[0] == "--mo2") return Describe(Mo2.Open(args[1]));
            if (args.Length == 2 && args[0] == "--vortex") return Describe(Vortex.Open(args[1]));

            string root = Path.Combine(Path.GetTempPath(), "pack-maker-app-tests-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try
            {
                Json();
                Presets();
                People();
                Instance(root);
                VortexTests(root);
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

        /// <summary>Read-only look at a real MO2 or Vortex installation.</summary>
        static int Describe(ModManager manager)
        {
            Console.OutputEncoding = Encoding.UTF8;
            int modCount = manager is Mo2 m ? m.Mods.Count() : manager is Vortex v ? v.Mods.Count() : 0;
            Console.WriteLine($"{manager.ManagerName} ({manager.ProfileName}): {modCount} mods, data={manager.GameDataDir}");
            var finder = new NeedFinder(manager, Catalog);
            var watch = System.Diagnostics.Stopwatch.StartNew();
            foreach (var plugin in manager.EnabledPlugins.Where(p => !Catalog.Official.ContainsKey(p)))
            {
                var from = manager.Provider(plugin);
                if (from == null) continue;
                var scan = PluginScanner.Scan(manager.FilePath(from, plugin));
                Catalog.People.AddRange(scan.People);
                foreach (var id in scan.HeadPartIds) finder.HeadPartPlugins[id] = plugin;
                if (scan.People.Count + scan.HeadPartIds.Count > 0)
                    Console.WriteLine($"  {plugin} ({from}): {scan.People.Count} people ({string.Join(", ", scan.People.Take(4).Select(p => $"{p.Name} {p.Sex}{(p.IsHuman ? "" : " not human")}"))}), {scan.HeadPartIds.Count} head parts");
            }
            Console.WriteLine($"plugins scanned in {watch.ElapsedMilliseconds} ms");
            foreach (var f in manager.Presets())
            {
                try
                {
                    var e = PackEntry.FromBytes(new Person { Plugin = "Starfield.esm" }, f.Relative, File.ReadAllBytes(f.Path), f.Relative);
                    var sliders = Catalog.ExtraSliders(e.Preset!);
                    Console.WriteLine($"  {f.Relative} from {f.Folder} -> {Catalog.Guess(f.Relative, e.Preset!)?.Name}; needs {string.Join(" + ", finder.For(e).Select(n => $"{n.Name} [{n.For}] {n.Url} {n.Problem}"))}; extra sliders {sliders.Count}, used {sliders.Count(i => e.Preset!.Sliders[i] != 0)}");
                }
                catch (PresetException e) { Console.WriteLine($"  {f.Relative}: {e.Message}"); }
            }
            foreach (var p in Pack.FindOwn(manager, Catalog)) Console.WriteLine($"  pack {p.Name}: {p.Entries.Count} people");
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
            var missingGroup = SampleNpc();
            missingGroup["FacialBoneRegionDataA"]!.Items[0]["SlidersA"]!.Items[0].Set("ID", JsonNode.Number(0));
            Equal("missing_slider_group", Code("a.npc", Bytes(missingGroup)), "zero ID needs a group");
            Equal("duplicate_numeric_id", Code("a.json", J("AdditionalSliders", "{\"0108\":-0.5,\"108\":0.5}")), "aliased slider keys");
            Equal("duplicate_numeric_id", Code("a.json", J("Morphs", "{\"1\":{},\"01\":{}}")), "aliased region keys");
            Equal("ok", Code("a.json", J("Morphs", "{\"01\":{\"Eyes\":2},\"01\":{\"Chin\":0.2}}")), "last region replaces all groups");
            var repeated = Preset.Load("a.json", J("AdditionalSliders", "{\"0108\":-0.5,\"0108\":0.25}"));
            Equal(0.25, repeated.Sliders[108], "last direct slider value wins");
            Equal("invalid_integer", Code("a.json", J("AdditionalSliders", "{\"0\": 0}")), "slider 0");
            Equal("number_out_of_range", Code("a.json", J("Weight", "{\"Heavy\": 2, \"Muscular\": 0, \"Thin\": 0}")), "weight range");
            Equal("number_out_of_range", Code("a.json", J("Weight", "{\"Heavy\": 1e400, \"Muscular\": 0, \"Thin\": 0}")), "overflow float");
            Equal("count_out_of_range", Code("a.json", J("BodyMorphRegionValues", "[1]")), "body shape count");
            Equal("ok", Code("a.json", J("BodyMorphRegionValues", "[-1, -0.25, 0, 0.5, 1]")), "signed json body shape");
            Equal("number_out_of_range", Code("a.json", J("BodyMorphRegionValues", "[-1.01, 0, 0, 0, 0]")), "json body shape below -1");
            Equal("ok", Code("a.npc", With(SampleNpc(), "BodyMorphRegionValuesA", "[-1, -0.25, 0, 0.5, 1]")), "signed npc body shape");
            Equal("number_out_of_range", Code("a.npc", With(SampleNpc(), "BodyMorphRegionValuesA", "[-1.01, 0, 0, 0, 0]")), "npc body shape below -1");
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
                Equal("Companions,NPCs from other mods", string.Join(",", config.Descendants("group").Select(g => (string)g.Attribute("name"))), "installer groups");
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

        // ---- Vortex (LevelDB state, deployment manifest, saving, purged fallback) ----

        static void VortexTests(string root)
        {
            Equal(("Lovely Companions", "12345"), VortexState.ParseNexusFolderName("Lovely Companions-12345-1-0-1700000000"), "Vortex Nexus folder name");
            Equal(("All Females - Vanilla Style", "6864"), VortexState.ParseNexusFolderName("All Females - Vanilla Style-6864-1-2-1701378460"), "Vortex multi-hyphen Nexus folder");
            Equal(("OSF Animation", ""), VortexState.ParseNexusFolderName("OSF Animation"), "Vortex local folder name");

            string vRoot = Path.Combine(root, "vortex-test");
            string gameDir = Path.Combine(vRoot, "Starfield");
            string dataDir = Path.Combine(gameDir, "Data");
            string vortexApp = Path.Combine(vRoot, "VortexData");
            string staging = Path.Combine(vortexApp, "starfield", "mods");
            string localApp = Path.Combine(vRoot, "LocalStarfield");
            const string presetsAt = ModManager.PresetRoot;

            Put(Path.Combine(gameDir, "Starfield.exe"), "exe");
            Directory.CreateDirectory(dataDir);
            Put(Path.Combine(staging, "__vortex_staging_folder"), "{\"instance\":\"inst-1\",\"game\":\"starfield\"}");

            // Build synthetic LevelDB state.v2 (MANIFEST + obsolete SST + Snappy SST + WAL override & tombstone).
            string dbDir = Path.Combine(vortexApp, "state.v2");
            Directory.CreateDirectory(dbDir);
            Put(Path.Combine(dbDir, "CURRENT"), "MANIFEST-000001\n");
            WriteLevelDbManifest(Path.Combine(dbDir, "MANIFEST-000001"), logNumber: 3, addedTables: new ulong[] { 1, 2 }, deletedTables: new ulong[] { 1 });

            // Obsolete table 1 (deleted in MANIFEST — must not be read).
            WriteLevelDbSst(Path.Combine(dbDir, "000001.ldb"), compressSnappy: false, new (string Key, ulong Seq, byte Type, string Val)[]
            {
                ("persistent###profiles###p1###name", 1, 1, "\"Ghost Profile\""),
            });

            // Live Snappy-compressed table 2.
            string Esc(string s) => JsonNode.Of(s).Write();
            WriteLevelDbSst(Path.Combine(dbDir, "000002.ldb"), compressSnappy: true, new (string Key, ulong Seq, byte Type, string Val)[]
            {
                ("persistent###mods###starfield###DeletedMod###installationPath", 10, 1, "\"DeletedMod\""),
                ("persistent###mods###starfield###DeletedMod###state", 11, 1, "\"installed\""),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###attributes###customFileName", 12, 1, "\"Old Hair Name\""),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###attributes###modId", 13, 1, "8364"),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###attributes###source", 14, 1, "\"nexus\""),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###installationPath", 15, 1, "\"HairMod-8364-1-0-1700000000\""),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###state", 16, 1, "\"installed\""),
                ("persistent###mods###starfield###HairMod-8364-1-0-1700000000###type", 17, 1, "\"starfield-data-folder\""),
                ("persistent###mods###starfield###OffMod###installationPath", 18, 1, "\"OffMod\""),
                ("persistent###mods###starfield###OffMod###state", 19, 1, "\"installed\""),
                ("persistent###mods###starfield###OffMod###type", 20, 1, "\"starfield-data-folder\""),
                ("persistent###mods###starfield###PresetMod###attributes###logicalFileName", 21, 1, "\"Lovely Presets.zip\""),
                ("persistent###mods###starfield###PresetMod###attributes###modId", 22, 1, "77"),
                ("persistent###mods###starfield###PresetMod###attributes###source", 23, 1, "\"nexus\""),
                ("persistent###mods###starfield###PresetMod###installationPath", 24, 1, "\"PresetMod\""),
                ("persistent###mods###starfield###PresetMod###state", 25, 1, "\"installed\""),
                ("persistent###mods###starfield###PresetMod###type", 26, 1, "\"starfield-data-folder\""),
                ("persistent###profiles###p1###gameId", 27, 1, "\"starfield\""),
                ("persistent###profiles###p1###modState###HairMod-8364-1-0-1700000000###enabled", 28, 1, "true"),
                ("persistent###profiles###p1###modState###OffMod###enabled", 29, 1, "false"),
                ("persistent###profiles###p1###modState###PresetMod###enabled", 30, 1, "true"),
                ("persistent###profiles###p1###name", 31, 1, "\"Vortex Starfield\""),
                ("settings###gameMode###discovered###starfield###path", 32, 1, Esc(gameDir)),
                ("settings###mods###installPath###starfield", 33, 1, "\"{USERDATA}\\\\{GAME}\\\\mods\""),
                ("settings###profiles###activeProfileId", 34, 1, "\"p1\""),
            });

            // Live WAL 3: renames HairMod display name and deletes DeletedMod installationPath.
            WriteLevelDbWal(Path.Combine(dbDir, "000003.log"), baseSeq: 40, new (byte Type, string Key, string Val)[]
            {
                (1, "persistent###mods###starfield###HairMod-8364-1-0-1700000000###attributes###customFileName", "\"Hair Studio\""),
                (0, "persistent###mods###starfield###DeletedMod###installationPath", ""),
            });

            var state = VortexState.TryRead(vortexApp);
            Check(state != null, "VortexState read synthetic LevelDB");
            Equal(Path.GetFullPath(gameDir), state!.GamePath, "VortexState game path");
            Equal(Path.GetFullPath(staging), state.StagingPath, "VortexState expanded staging path");
            Equal("Vortex Starfield", state.ProfileName, "VortexState profile name");
            Equal("Hair Studio", state.ModsByInstallPath["HairMod-8364-1-0-1700000000"].DisplayName, "VortexState WAL override");
            Equal("8364", state.ModsByInstallPath["HairMod-8364-1-0-1700000000"].NexusId, "VortexState Nexus ID");
            Equal("Lovely Presets", state.ModsByInstallPath["PresetMod"].DisplayName, "VortexState logicalFileName stripped");
            Check(!state.ModsByInstallPath.ContainsKey("DeletedMod") || state.ModsByInstallPath["DeletedMod"].InstallPath == "DeletedMod", "VortexState deletion tombstone");
            Check(state.ModsByInstallPath["PresetMod"].Enabled && !state.ModsByInstallPath["OffMod"].Enabled, "VortexState enabled flags");

            // Prepare staged + deployed files.
            var sarahPreset = Sample();
            sarahPreset.Set("Dependencies", JsonNode.Parse("[\"Starfield.esm\", \"Hair.esm\"]"));
            sarahPreset.Set("HeadParts", JsonNode.Parse("[\"Hair.esm|803\"]"));
            sarahPreset.Set("HeadPartData", JsonNode.Parse("[{\"Color\":{\"a\":1,\"b\":1,\"g\":1,\"r\":1},\"Group\":\"g\",\"Intensity\":1,\"Name\":\"n\",\"Texture\":\"textures/actors/custom/face.dds\",\"Type\":1,\"unk04\":0}]"));
            sarahPreset.Set("AdditionalSliders", JsonNode.Parse("{\"4000000002\": 0.5}"));
            byte[] sarahBytes = Bytes(sarahPreset);
            byte[] barrettBytes = Bytes(Sample("Male"));
            string sliderJson = "{\"Regions\":[{\"SlidersA\":[{\"ID\":4000000002}]}]}";

            // Staged copies (used by purged fallback and FilePath).
            Put(Path.Combine(staging, "PresetMod", presetsAt, "Sarah.json"), sarahBytes);
            Put(Path.Combine(staging, "PresetMod", @"meshes\actors\human\characterassets\female\humanracefacialboneregionsfemale.txt"), sliderJson);
            Put(Path.Combine(staging, "HairMod-8364-1-0-1700000000", "Hair.esm"), Plugin());
            Put(Path.Combine(staging, "HairMod-8364-1-0-1700000000", @"textures\actors\custom\face.dds"), "dds");
            Put(Path.Combine(staging, "QuietMod-555-1-0-1700000000", "Quiet.esm"), "disabled plugin");
            Put(Path.Combine(staging, "OffMod", presetsAt, "OffPreset.json"), Bytes(Sample()));

            Put(Path.Combine(localApp, "plugins.txt"), "# Starfield\n*Hair.esm\n");

            // 1. Test purged / undeployed Vortex fallback (no manifest in Data yet).
            var purged = Vortex.Open(vortexApp, vortexApp, localApp);
            Check(!purged.HasDeploymentManifest, "purged Vortex has no deployment manifest");
            Equal("Vortex Starfield", purged.ProfileName, "purged Vortex profile");
            Equal("Sarah.json", string.Join(",", purged.Presets().Select(p => p.Relative)), "purged Vortex sees enabled staged presets and skips disabled OffMod");
            Equal("Lovely Presets", purged.Presets().Single().Folder.Name, "purged Vortex mod display name");
            Equal("Hair Studio", purged.Provider("Hair.esm")?.Name, "purged Vortex plugin provider");

            // 2. Test deployed Vortex (vortex.deployment.starfield-data-folder.json in Data\).
            Put(Path.Combine(dataDir, presetsAt, "Sarah.json"), sarahBytes);
            Put(Path.Combine(dataDir, presetsAt, "Barrett.json"), barrettBytes); // Author's own loose preset (NOT in manifest).
            Put(Path.Combine(dataDir, @"meshes\actors\human\characterassets\female\humanracefacialboneregionsfemale.txt"), sliderJson);
            Put(Path.Combine(dataDir, "Hair.esm"), Plugin());
            Put(Path.Combine(dataDir, @"textures\actors\custom\face.dds"), "dds");
            Put(Path.Combine(dataDir, "Quiet.esm"), "disabled plugin");
            Put(Path.Combine(dataDir, Pack.Root, @"Their Pack\Starfield.esm\00005983.json"), Bytes(Sample()));

            string manifestJson = "{"
                + "\"version\":1,\"instance\":\"inst-1\",\"gameId\":\"starfield\","
                + $"\"stagingPath\":{Esc(staging)},\"targetPath\":{Esc(dataDir)},"
                + "\"files\":["
                + "{\"relPath\":\"SFSE\\\\Plugins\\\\Chargen\\\\Presets\\\\Sarah.json\",\"source\":\"PresetMod\",\"time\":1},"
                + "{\"relPath\":\"meshes\\\\actors\\\\human\\\\characterassets\\\\female\\\\humanracefacialboneregionsfemale.txt\",\"source\":\"PresetMod\",\"time\":1},"
                + "{\"relPath\":\"Hair.esm\",\"source\":\"HairMod-8364-1-0-1700000000\",\"time\":1},"
                + "{\"relPath\":\"textures\\\\actors\\\\custom\\\\face.dds\",\"source\":\"HairMod-8364-1-0-1700000000\",\"time\":1},"
                + "{\"relPath\":\"Quiet.esm\",\"source\":\"QuietMod-555-1-0-1700000000\",\"time\":1},"
                + "{\"relPath\":\"SFSE\\\\Plugins\\\\OSF\\\\Identity\\\\Packs\\\\Their Pack\\\\Starfield.esm\\\\00005983.json\",\"source\":\"TheirPack-999-1-0-1700000000\",\"time\":1}"
                + "]}";
            string manifestPath = Path.Combine(dataDir, "vortex.deployment.starfield-data-folder.json");
            Put(manifestPath, manifestJson);

            var vortex = Vortex.Open(manifestPath, vortexApp, localApp);
            Check(vortex.HasDeploymentManifest, "deployed Vortex loaded manifest");
            Equal("Vortex", vortex.ManagerName, "Vortex manager name");
            Equal("Save to Starfield", vortex.SaveButtonText, "Vortex save button text");
            Equal("Identity Pack Maker: Vortex (Vortex Starfield)", vortex.WindowTitle, "Vortex window title");

            var presets = vortex.Presets();
            Equal("Lovely Presets", presets.Single(p => p.Relative == "Sarah.json").Folder.Name, "Vortex deployed preset mod name");
            Equal("https://www.nexusmods.com/starfield/mods/77", presets.Single(p => p.Relative == "Sarah.json").Folder.Url, "Vortex deployed preset Nexus URL");
            Equal(ModFolder.Source.Game, presets.Single(p => p.Relative == "Barrett.json").Folder.Kind, "Vortex loose in-game preset is author's own");

            // Check plugin scanning and NeedFinder (including disabled plugin wording and fallback Nexus folder parsing).
            var finder = new NeedFinder(vortex, Catalog);
            var sarahEntry = PackEntry.FromBytes(Catalog.Find("Starfield.esm", 0x5983), "Sarah.json", sarahBytes, "Sarah.json");
            var barrettPerson = Catalog.People.First(p => p.Name == "Barrett");
            var barrettEntry = PackEntry.FromBytes(barrettPerson, "Barrett.json", barrettBytes, "Barrett.json");
            var sarahNeeds = finder.For(sarahEntry);
            Equal("Hair Studio: hair and head parts, face textures,Lovely Presets: face sliders",
                string.Join(",", sarahNeeds.Select(n => $"{n.Name}: {n.For}")), "Vortex needs attribution");
            Equal("https://www.nexusmods.com/starfield/mods/8364", sarahNeeds[0].Url, "Vortex need Nexus URL");

            var quietPreset = Sample();
            quietPreset.Set("Dependencies", JsonNode.Parse("[\"Quiet.esm\"]"));
            quietPreset.Set("HeadParts", JsonNode.Parse("[\"Quiet.esm|1\"]"));
            var quietNeed = finder.For(PackEntry.FromBytes(sarahEntry.Person, "q.json", Bytes(quietPreset))).Single();
            Equal("QuietMod", quietNeed.Name, "fallback Nexus folder display name");
            Equal("https://www.nexusmods.com/starfield/mods/555", quietNeed.Url, "fallback Nexus folder URL");
            Equal("Quiet.esm is turned off in Vortex", quietNeed.Problem, "Vortex disabled plugin message");

            // Vortex-managed packs are excluded from FindOwn, included in ActivePackPeople, and protected from overwrite.
            Equal(0, Pack.FindOwn(vortex, Catalog).Count, "Vortex-managed packs aren't editable");
            Equal("Their Pack", Pack.ActivePackPeople(vortex)[sarahEntry.Person.Key].Single(), "Vortex-managed packs show in conflict list");
            Throws<IOException>(() => new Pack { Name = "Their Pack" }.Save(vortex), "saving over a Vortex-managed pack");

            // Save a brand-new pack directly into Starfield\Data\SFSE\Plugins\OSF\Identity\Packs\.
            var myPack = new Pack { Name = "Vortex Pack", Version = "1.0", Linked = true };
            myPack.Entries.Add(sarahEntry);
            myPack.Entries.Add(barrettEntry);
            myPack.Save(vortex);

            string savedDir = Path.Combine(dataDir, Pack.Root, "Vortex Pack");
            Check(Directory.Exists(savedDir), "Vortex pack saved under Data\\SFSE\\Plugins\\OSF\\Identity\\Packs");
            Check(!File.Exists(Path.Combine(dataDir, "meta.ini")), "Vortex does not write MO2 meta.ini into Data");
            Check(vortex.SavedStatus(myPack).Contains("Restart Starfield"), "Vortex saved status");

            var reloaded = Pack.FindOwn(vortex, Catalog).Single();
            Equal("Vortex Pack", reloaded.Name, "Vortex own pack reloaded");
            Equal("Barrett,Sarah Morgan", string.Join(",", reloaded.Entries.Select(e => e.Person.Name).OrderBy(n => n, StringComparer.Ordinal)), "Vortex pack entries reloaded");

            // Rename own pack cleanly; refuse rename onto Vortex-managed pack.
            reloaded.Name = "Their Pack";
            Throws<IOException>(() => reloaded.Save(vortex), "renaming onto Vortex-managed pack");
            reloaded.Name = "Vortex Pack Two";
            reloaded.Save(vortex);
            Check(!Directory.Exists(savedDir) && Directory.Exists(Path.Combine(dataDir, Pack.Root, "Vortex Pack Two")), "Vortex pack renamed");

            // Release ZIP from Vortex: Sarah (from Vortex mod) links via .ref, Barrett (loose in Data) embeds .json.
            var release = new Release(reloaded, finder, presets);
            string zipPath = release.Write(Path.Combine(vRoot, "out"));
            using (var zip = new ZipArchive(File.OpenRead(zipPath), ZipArchiveMode.Read))
            {
                var names = zip.Entries.Select(e => e.FullName).ToList();
                string at = "SFSE/Plugins/OSF/Identity/Packs/Vortex Pack Two/";
                Check(names.Contains(at + "Starfield.esm/00005983.ref"), "Vortex release links mod preset via .ref");
                Check(names.Contains(at + $"Starfield.esm/{barrettPerson.FormId:X8}.json"), "Vortex release embeds own loose preset");
                Check(release.NexusText().Contains("[url=https://www.nexusmods.com/starfield/mods/77]Lovely Presets[/url]"), "Vortex release Nexus BBCode link");
                Check(release.NexusText().Contains("[url=https://www.nexusmods.com/starfield/mods/8364]Hair Studio[/url]"), "Vortex release Hair Studio link");
            }

            // Open by Starfield.exe works too.
            var viaExe = Vortex.Open(Path.Combine(gameDir, "Starfield.exe"), vortexApp, localApp);
            Check(viaExe.HasDeploymentManifest && viaExe.Presets().Count == 2, "Vortex.Open accepts Starfield.exe");

            // Reject non-Starfield Vortex manifest.
            string skyrimDir = Path.Combine(vRoot, "SkyrimData");
            Put(Path.Combine(skyrimDir, "vortex.deployment.json"), "{\"version\":1,\"gameId\":\"skyrimse\",\"files\":[]}");
            Throws<IOException>(() => Vortex.Open(skyrimDir, "", localApp), "non-Starfield Vortex manifest");
        }

        // ---- Tiny synthetic LevelDB writers for VortexState tests ----

        static void WriteVarint(MemoryStream ms, ulong v)
        {
            while (v >= 0x80) { ms.WriteByte((byte)((v & 0x7f) | 0x80)); v >>= 7; }
            ms.WriteByte((byte)v);
        }

        static void WriteUInt32LE(MemoryStream ms, uint v)
        {
            ms.WriteByte((byte)v); ms.WriteByte((byte)(v >> 8)); ms.WriteByte((byte)(v >> 16)); ms.WriteByte((byte)(v >> 24));
        }

        static void WriteUInt64LE(MemoryStream ms, ulong v) { WriteUInt32LE(ms, (uint)v); WriteUInt32LE(ms, (uint)(v >> 32)); }

        static void WriteSlice(MemoryStream ms, byte[] bytes) { WriteVarint(ms, (ulong)bytes.Length); ms.Write(bytes, 0, bytes.Length); }

        static void WriteWalFile(string path, params byte[][] records)
        {
            using (var ms = new MemoryStream())
            {
                foreach (var rec in records)
                {
                    WriteUInt32LE(ms, 0); // CRC not validated by reader
                    ms.WriteByte((byte)(rec.Length & 0xff));
                    ms.WriteByte((byte)((rec.Length >> 8) & 0xff));
                    ms.WriteByte(1); // Full record
                    ms.Write(rec, 0, rec.Length);
                }
                Put(path, ms.ToArray());
            }
        }

        static void WriteLevelDbManifest(string path, ulong logNumber, ulong[] addedTables, ulong[] deletedTables)
        {
            using (var ms = new MemoryStream())
            {
                WriteVarint(ms, 2); WriteVarint(ms, logNumber);
                foreach (var f in addedTables)
                {
                    WriteVarint(ms, 7); WriteVarint(ms, 0); WriteVarint(ms, f); WriteVarint(ms, 100);
                    WriteSlice(ms, Encoding.UTF8.GetBytes("a")); WriteSlice(ms, Encoding.UTF8.GetBytes("z"));
                }
                foreach (var f in deletedTables)
                {
                    WriteVarint(ms, 6); WriteVarint(ms, 0); WriteVarint(ms, f);
                }
                WriteWalFile(path, ms.ToArray());
            }
        }

        static void WriteLevelDbWal(string path, ulong baseSeq, (byte Type, string Key, string Val)[] ops)
        {
            using (var ms = new MemoryStream())
            {
                WriteUInt64LE(ms, baseSeq);
                WriteUInt32LE(ms, (uint)ops.Length);
                foreach (var (type, key, val) in ops)
                {
                    ms.WriteByte(type);
                    WriteSlice(ms, Encoding.UTF8.GetBytes(key));
                    if (type == 1) WriteSlice(ms, Encoding.UTF8.GetBytes(val));
                }
                WriteWalFile(path, ms.ToArray());
            }
        }

        static byte[] BuildBlock(IEnumerable<(byte[] Key, byte[] Val)> entries)
        {
            using (var ms = new MemoryStream())
            {
                foreach (var (k, v) in entries)
                {
                    WriteVarint(ms, 0); WriteVarint(ms, (ulong)k.Length); WriteVarint(ms, (ulong)v.Length);
                    ms.Write(k, 0, k.Length);
                    ms.Write(v, 0, v.Length);
                }
                WriteUInt32LE(ms, 0); // restart offset 0
                WriteUInt32LE(ms, 1); // 1 restart
                return ms.ToArray();
            }
        }

        static byte[] SnappyCompressLiteralsAndCopy(byte[] raw)
        {
            // Emit valid Snappy stream using literals + back-reference copies when repeating bytes exist.
            using (var ms = new MemoryStream())
            {
                WriteVarint(ms, (ulong)raw.Length);
                int pos = 0;
                while (pos < raw.Length)
                {
                    // Emit a 1-byte copy-2 back-reference when a matching 8-byte run appears earlier, exercising copy decoding.
                    int matchOff = -1;
                    if (pos >= 16 && pos + 8 <= raw.Length)
                    {
                        for (int back = Math.Max(0, pos - 2000); back <= pos - 8; back++)
                        {
                            bool eq = true;
                            for (int j = 0; j < 8; j++) if (raw[back + j] != raw[pos + j]) { eq = false; break; }
                            if (eq) { matchOff = pos - back; break; }
                        }
                    }
                    if (matchOff > 0)
                    {
                        // Copy-2 tag: len = 8 -> ((8 - 1) << 2) | 2
                        ms.WriteByte((byte)(((8 - 1) << 2) | 2));
                        ms.WriteByte((byte)(matchOff & 0xff));
                        ms.WriteByte((byte)((matchOff >> 8) & 0xff));
                        pos += 8;
                        continue;
                    }
                    int litLen = Math.Min(32, raw.Length - pos);
                    ms.WriteByte((byte)((litLen - 1) << 2));
                    ms.Write(raw, pos, litLen);
                    pos += litLen;
                }
                return ms.ToArray();
            }
        }

        static void WriteLevelDbSst(string path, bool compressSnappy, (string Key, ulong Seq, byte Type, string Val)[] entries)
        {
            var encoded = entries.Select(e =>
            {
                var kb = Encoding.UTF8.GetBytes(e.Key);
                var ik = new byte[kb.Length + 8];
                Buffer.BlockCopy(kb, 0, ik, 0, kb.Length);
                ulong tag = (e.Seq << 8) | e.Type;
                for (int i = 0; i < 8; i++) ik[kb.Length + i] = (byte)(tag >> (8 * i));
                return (Key: ik, Val: Encoding.UTF8.GetBytes(e.Val));
            }).ToList();

            byte[] dataRaw = BuildBlock(encoded);
            byte[] dataPayload = compressSnappy ? SnappyCompressLiteralsAndCopy(dataRaw) : dataRaw;

            using (var ms = new MemoryStream())
            {
                ulong dataOff = 0, dataSize = (ulong)dataPayload.Length;
                ms.Write(dataPayload, 0, dataPayload.Length);
                ms.WriteByte((byte)(compressSnappy ? 1 : 0));
                WriteUInt32LE(ms, 0);

                byte[] handle;
                using (var h = new MemoryStream()) { WriteVarint(h, dataOff); WriteVarint(h, dataSize); handle = h.ToArray(); }
                byte[] idxRaw = BuildBlock(new[] { (encoded.Last().Key, handle) });
                ulong idxOff = (ulong)ms.Position, idxSize = (ulong)idxRaw.Length;
                ms.Write(idxRaw, 0, idxRaw.Length);
                ms.WriteByte(0);
                WriteUInt32LE(ms, 0);

                // 48-byte footer: metaindex handle (0,0), index handle, padding, magic.
                var footer = new byte[48];
                using (var fm = new MemoryStream())
                {
                    WriteVarint(fm, 0); WriteVarint(fm, 0);
                    WriteVarint(fm, idxOff); WriteVarint(fm, idxSize);
                    var fb = fm.ToArray();
                    Buffer.BlockCopy(fb, 0, footer, 0, fb.Length);
                }
                ulong magic = 0xdb4775248b80fb57UL;
                for (int i = 0; i < 8; i++) footer[40 + i] = (byte)(magic >> (8 * i));
                ms.Write(footer, 0, 48);
                Put(path, ms.ToArray());
            }
        }
    }
}
