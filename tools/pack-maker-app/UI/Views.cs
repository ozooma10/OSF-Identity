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

        public EntryView(PackEntry entry, Session session, Action changed)
        {
            Entry = entry;
            this.session = session;
            this.changed = changed;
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
            From = source != null ? $"From {source.Folder}" : Entry.Source.Length > 0 ? "The original isn't in your mod list" : "";
            var needs = session.Needs.For(Entry);
            NeedsText = Entry.Error != null ? "" : needs.Count == 0 ? "Nothing extra" : string.Join(", ", needs.Select(n => n.Name));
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
            if (Entry.Error != null) yield return new Note { IsProblem = true, Title = "Identity can't use this preset", Text = Entry.Error };

            if (newer != null)
                yield return new Note
                {
                    IsProblem = true,
                    Title = "There's a newer version",
                    Text = $"“{PresetName}” changed after it was added here.",
                    ActionLabel = "Use the newer version",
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
                yield return new Note { IsProblem = true, Title = "This won't show in your game", Text = $"{need.Problem}, and this look needs it for {need.For}." };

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
                    Title = unused ? "Players would need a face slider mod" : "This face uses modded sliders",
                    Text = unused
                        ? "The preset lists sliders from a mod but doesn't use them. Removing them won't change the face."
                        : $"Players need {mod} to see this look. You can remove the sliders instead, but the face will change.",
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
                    Text = "Players don't need a face slider mod for this look.",
                    ActionLabel = "Put them back",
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
                    yield return new Note { Title = "Another pack changes them too", Text = $"{string.Join(", ", others)} {(others.Count == 1 ? "is" : "are")} on in MO2. The Identity menu in game lets you choose which look to use." };
            }
            if (!preset.HasBody) yield return new Note { Title = "No body shape", Text = "This preset was saved without one, so they'll get the default body." };
            if (preset.Repairs.Count > 0) yield return new Note { Title = "Fixed for you", Text = $"Identity wouldn't have accepted this file, so Pack Maker {string.Join(", ", preset.Repairs)}. The look is the same." };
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
        public string Summary => (Entries.Count == 0 ? "Nobody yet" : Entries.Count == 1 ? "1 person" : $"{Entries.Count} people") + (IsDirty ? ", not saved" : "");
        public string? NameProblem => Person.PackNameProblem(Pack.Name);
        public bool HasNameProblem => NameProblem != null;
        public override string ToString() => Title;

        EntryView Wrap(PackEntry e)
        {
            var view = new EntryView(e, session, Edit) { OwnerName = () => Pack.Name };
            view.Refresh();
            return view;
        }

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
            if (IsDirty) return Entries.Count == 0 && !Pack.IsSaved ? "" : "Not saved yet.";
            string mod = Pack.ModName;
            return !session.Mo2.IsModKnown(mod) ? $"Saved. To use it, close this window, press F5 in MO2 and tick “{mod}”."
                : !session.Mo2.IsModEnabled(mod) ? $"Saved. To use it, tick “{mod}” in MO2."
                : "Saved. Restart Starfield to see the latest version.";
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
        public string PersonText => person?.Name ?? "Choose a person";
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
