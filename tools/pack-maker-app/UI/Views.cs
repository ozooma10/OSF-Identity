using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Linq;
using PackMaker.Core;

namespace PackMaker.UI
{
    public abstract class View : INotifyPropertyChanged
    {
        public event PropertyChangedEventHandler? PropertyChanged;
        protected void Changed() => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(null));
    }

    /// <summary>Everything read from MO2, shared by the views.</summary>
    public sealed class Session
    {
        public readonly Mo2 Mo2;
        public readonly Catalog Catalog = new Catalog();
        public readonly NeedFinder Needs;
        public List<PresetFile> Presets;
        public readonly Dictionary<string, List<string>> OtherPacks;

        public Session(Mo2 mo2)
        {
            Mo2 = mo2;
            Needs = new NeedFinder(mo2, Catalog);
            foreach (var plugin in mo2.EnabledPlugins.Where(p => !Catalog.Official.ContainsKey(p)))
            {
                var folder = mo2.Provider(plugin);
                if (folder == null) continue;
                try
                {
                    var scan = PluginScanner.Scan(Path.Combine(folder.Path, plugin));
                    Catalog.People.AddRange(scan.People);
                    foreach (var id in scan.HeadPartIds) Needs.HeadPartPlugins[id] = plugin;
                }
                // A plugin that can't be read only loses its NPCs from the list.
                catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is InvalidDataException) { }
            }
            Presets = mo2.Presets();
            OtherPacks = Pack.ActivePackPeople(mo2);
        }

        public PresetFile? FindPreset(string relative) =>
            relative.Length == 0 ? null : Presets.FirstOrDefault(p => p.Relative.Equals(relative, StringComparison.OrdinalIgnoreCase));
    }

    /// <summary>A card beside the list: something to know or fix about one look.</summary>
    public sealed class Note
    {
        public string Title { get; set; } = "";
        public string Text { get; set; } = "";
        public bool IsProblem { get; set; }
        public string? ActionLabel { get; set; }
        public Action? Action;
        public bool HasAction => Action != null;
    }

    public sealed class EntryView : View
    {
        public readonly PackEntry Entry;
        readonly Session session;
        readonly Action changed;
        Preset? beforeRemoval;
        PackEntry? newer;

        public EntryView(PackEntry entry, Session session, Action changed, Func<string>? ownerName = null)
        {
            Entry = entry;
            this.session = session;
            this.changed = changed;
            if (ownerName != null) OwnerName = ownerName;
            Refresh();
        }

        public string Name => Entry.Person.Name;
        public string Place => Entry.Person.Place;
        public string PresetName => Entry.PresetName;
        public string From { get; private set; } = "";
        public string NeedsText { get; private set; } = "";
        public string NeedsList { get; private set; } = "";
        public bool HasNeeds => NeedsList.Length > 0;
        public List<Note> Notes { get; private set; } = new List<Note>();
        public bool HasProblem => Notes.Any(n => n.IsProblem);
        public override string ToString() => Name;

        public void Refresh()
        {
            var source = session.FindPreset(Entry.Source);
            newer = Newer(source);
            From = source != null ? $"From {source.Folder}" : Entry.Source.Length > 0 ? "Original not in your mod list" : "";
            var needs = session.Needs.For(Entry);
            NeedsText = Entry.Error != null ? "" : needs.Count == 0 ? "None" : string.Join(", ", needs.Select(n => n.Name));
            NeedsList = string.Join("\n", needs.Select(n => n.Name));
            Notes = MakeNotes(needs).ToList();
            Changed();
        }

        /// <returns>Whether the preset file has changed since the last look.</returns>
        public bool CheckSource()
        {
            if (Newer(session.FindPreset(Entry.Source))?.SourceHash == newer?.SourceHash) return false;
            Refresh();
            return true;
        }

        IEnumerable<Note> MakeNotes(List<Need> needs)
        {
            if (Entry.Error != null) yield return new Note { IsProblem = true, Title = "Can't use this preset", Text = Entry.Error };

            if (newer != null)
                yield return new Note
                {
                    IsProblem = true,
                    Title = "Preset file changed",
                    Text = "This pack still has the old version.",
                    ActionLabel = "Update",
                    Action = () =>
                    {
                        Entry.Preset = newer!.Preset;
                        Entry.SourceHash = newer.SourceHash;
                        Entry.Error = null;
                        beforeRemoval = null;
                        Update();
                    },
                };

            foreach (var need in needs.Where(n => n.Problem != null))
                yield return new Note { IsProblem = true, Title = "Missing requirement", Text = $"{need.Problem}. Needed for {need.For}." };

            var preset = Entry.Preset;
            if (preset == null) yield break;

            var extra = session.Catalog.ExtraSliders(preset);
            if (extra.Count > 0)
            {
                bool unused = extra.All(id => Math.Abs(preset.Sliders[id]) < 1e-6);
                string mod = needs.First(n => n.For.Contains("face sliders")).Name;
                if (mod == "A face slider mod") mod = "a face slider mod";
                yield return new Note
                {
                    IsProblem = unused,
                    Title = unused ? "Unused modded sliders" : "Modded sliders",
                    Text = unused
                        ? "These make players install a face slider mod. Removing them won't change the face."
                        : $"Requires {mod}. Removing the sliders changes the face.",
                    ActionLabel = "Remove sliders",
                    Action = () =>
                    {
                        beforeRemoval = preset;
                        Entry.Preset = preset.WithoutSliders(extra);
                        Update();
                    },
                };
            }
            else if (beforeRemoval != null)
                yield return new Note
                {
                    Title = "Sliders removed",
                    Text = "No face slider mod needed.",
                    ActionLabel = "Undo",
                    Action = () =>
                    {
                        Entry.Preset = beforeRemoval;
                        beforeRemoval = null;
                        Update();
                    },
                };

            if (session.OtherPacks.TryGetValue(Entry.Person.Key, out var packs))
            {
                var others = packs.Where(p => !p.Equals(OwnerName(), StringComparison.OrdinalIgnoreCase)).ToList();
                if (others.Count > 0)
                    yield return new Note { Title = "Also in another pack", Text = $"{string.Join(", ", others)}. Choose which to use in the in-game Identity menu." };
            }
            if (!preset.HasBody) yield return new Note { Title = "No body shape", Text = "The NPC will get the default body." };
            if (preset.Repairs.Count > 0) yield return new Note { Title = "Preset repaired", Text = $"{MainWindow.Sentence(string.Join(", ", preset.Repairs))}. The look is unchanged." };
        }

        public Func<string> OwnerName = () => "";

        /// <summary>The preset as it is on disk now, if that isn't what was added.</summary>
        PackEntry? Newer(PresetFile? source)
        {
            if (source == null || Entry.SourceHash.Length == 0) return null;
            try
            {
                var bytes = File.ReadAllBytes(source.Path);
                return Preset.Hash(bytes) == Entry.SourceHash ? null : PackEntry.FromBytes(Entry.Person, source.Relative, bytes, source.Relative);
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is PresetException) { return null; }
        }

        void Update()
        {
            Refresh();
            changed();
        }
    }

    public sealed class PackView : View
    {
        public readonly Pack Pack;
        public readonly ObservableCollection<EntryView> Entries = new ObservableCollection<EntryView>();
        readonly Session session;

        public PackView(Pack pack, Session session, bool dirty)
        {
            Pack = pack;
            this.session = session;
            IsDirty = dirty;
            foreach (var e in pack.Entries) Entries.Add(Wrap(e));
        }

        /// <summary>Raised when the pack needs saving again.</summary>
        public event Action? Edited;
        public bool IsDirty { get; private set; }
        /// <summary>Shown instead of the usual status, such as why saving failed.</summary>
        public string? Problem;

        public string Name
        {
            get => Pack.Name;
            set { Pack.Name = value; Edit(); }
        }
        public string Title => Pack.Name.Trim().Length > 0 ? Pack.Name : "Unnamed pack";
        public string Summary => (Entries.Count == 0 ? "Empty" : Entries.Count == 1 ? "1 NPC" : $"{Entries.Count} NPCs") + (IsDirty ? ", unsaved" : "");
        public string? NameProblem => Person.PackNameProblem(Pack.Name);
        public bool HasNameProblem => NameProblem != null;
        public override string ToString() => Title;

        EntryView Wrap(PackEntry e) => new EntryView(e, session, Edit, () => Pack.Name);

        void Edit()
        {
            IsDirty = true;
            Problem = null;
            Changed();
            Edited?.Invoke();
        }

        public EntryView Add(PackEntry entry)
        {
            var old = Entries.FirstOrDefault(e => e.Entry.Person.Key == entry.Person.Key);
            int at = old == null ? Entries.Count : Entries.IndexOf(old);
            if (old != null) { Pack.Entries.RemoveAt(at); Entries.RemoveAt(at); }
            var view = Wrap(entry);
            Pack.Entries.Insert(at, entry);
            Entries.Insert(at, view);
            Edit();
            return view;
        }

        public void Remove(EntryView view)
        {
            Pack.Entries.Remove(view.Entry);
            Entries.Remove(view);
            Edit();
        }

        /// <returns>False, with <see cref="Problem"/> set, when it couldn't be saved.</returns>
        public bool Save()
        {
            try
            {
                Pack.Save(session.Mo2);
                IsDirty = false;
                Problem = null;
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { Problem = e.Message; }
            Changed();
            return Problem == null;
        }

        public string Status()
        {
            if (Problem != null) return Problem;
            if (IsDirty) return Entries.Count == 0 && !Pack.IsSaved ? "" : "Unsaved changes.";
            string mod = Pack.ModName;
            return !session.Mo2.IsModKnown(mod) ? $"Saved. Close Pack Maker, press F5 in MO2, and enable “{mod}”."
                : !session.Mo2.IsModEnabled(mod) ? $"Saved. Enable “{mod}” in MO2."
                : "Saved. Restart Starfield to see the changes.";
        }
    }

    /// <summary>A preset that can be added to the pack.</summary>
    public sealed class AddRow : View
    {
        readonly Action<AddRow> changed;
        readonly Func<Person, bool> inPack;
        bool ticked;
        Person? person;

        public readonly string Source;
        public readonly string FileName;
        public readonly byte[] Bytes;
        public readonly Preset? Preset;

        public AddRow(string fileName, byte[] bytes, string source, string from, Action<AddRow> changed, Func<Person, bool> inPack)
        {
            FileName = fileName;
            Bytes = bytes;
            Source = source;
            From = from;
            this.changed = changed;
            this.inPack = inPack;
            try { Preset = Preset.Load(fileName, bytes); }
            catch (PresetException e) { From = $"Can't be used. {e.Message}"; }
        }

        public string Name => Path.GetFileNameWithoutExtension(FileName);
        public string From { get; }
        public bool IsUsable => Preset != null;
        public string PersonText => person?.Name ?? "Choose an NPC";
        public bool Replaces => person != null && inPack(person);

        public bool IsTicked
        {
            get => ticked;
            set { ticked = value; Changed(); changed(this); }
        }

        public Person? Person
        {
            get => person;
            set { person = value; Changed(); changed(this); }
        }

        /// <summary>Sets both without telling anyone, for the first guess.</summary>
        public void Suggest(Person? guess, bool tick)
        {
            person = guess;
            ticked = tick;
            Changed();
        }
    }
}
