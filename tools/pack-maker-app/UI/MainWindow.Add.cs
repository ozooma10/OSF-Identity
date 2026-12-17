using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using Microsoft.Win32;
using PackMaker.Core;

namespace PackMaker.UI
{
    /// <summary>The "Add looks" dialog and the people list it opens.</summary>
    public partial class MainWindow
    {
        List<AddRow> rows = new List<AddRow>();
        AddRow? picking;
        bool settling;

        async void Add_Click(object sender, RoutedEventArgs e) => await ShowAdd(new string[0]);

        protected override void OnDragOver(DragEventArgs e)
        {
            base.OnDragOver(e);
            bool ok = Open != null && e.Data.GetDataPresent(DataFormats.FileDrop) && (!IsDialogOpen || AddDialog.IsVisible);
            e.Effects = ok ? DragDropEffects.Copy : DragDropEffects.None;
            e.Handled = true;
        }

        protected override async void OnDrop(DragEventArgs e)
        {
            base.OnDrop(e);
            if (Open == null || !(e.Data.GetData(DataFormats.FileDrop) is string[] files) || (IsDialogOpen && !AddDialog.IsVisible)) return;
            if (AddDialog.IsVisible) AddFiles(files);
            else await ShowAdd(files);
        }

        async Task ShowAdd(string[] files)
        {
            var pack = Open;
            if (pack == null) return;
            // Look again each time, in case the author just saved a preset in game.
            var used = new HashSet<string>(pack.Entries.Select(x => x.Entry.Source), StringComparer.OrdinalIgnoreCase);
            AddButton.IsEnabled = false;
            (session.Presets, rows) = await Task.Run(() =>
            {
                var presets = session.Mo2.Presets();
                return (presets, presets.Where(p => !used.Contains(p.Relative)).Select(ReadPreset).OfType<AddRow>().OrderBy(r => !r.IsUsable).ToList());
            });
            AddButton.IsEnabled = true;

            // Tick the newest preset for each person who isn't in the pack yet.
            var taken = new HashSet<string>(pack.Entries.Select(x => x.Entry.Person.Key));
            foreach (var row in rows.Where(r => r.Preset != null))
            {
                var guess = session.Catalog.Guess(row.FileName, row.Preset!);
                row.Suggest(guess, guess != null && taken.Add(guess.Key));
            }
            AddSearch.Text = "";
            AddFiles(files);
            ShowDialog(AddDialog, AddConfirm);
        }

        AddRow? ReadPreset(PresetFile p)
        {
            try { return new AddRow(p.Relative, File.ReadAllBytes(p.Path), p.Relative, p.Folder.ToString(), RowChanged, InPack); }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { return null; }
        }

        bool InPack(Person person) => Dispatcher.CheckAccess() && Open != null && Open.Entries.Any(e => e.Entry.Person.Key == person.Key);

        void OpenFile_Click(object sender, RoutedEventArgs e)
        {
            var dialog = new OpenFileDialog { Title = "Open presets", Filter = "Presets (*.json, *.npc)|*.json;*.npc", Multiselect = true };
            if (dialog.ShowDialog(this) == true) AddFiles(dialog.FileNames);
        }

        void AddFiles(IEnumerable<string> files)
        {
            foreach (var path in files.Where(f => File.Exists(f) && Preset.IsPresetName(f)))
            {
                // A file from a presets folder is the same preset as the one in the list.
                int at = path.IndexOf(Mo2.PresetRoot + "\\", StringComparison.OrdinalIgnoreCase);
                string relative = at < 0 ? "" : path.Substring(at + Mo2.PresetRoot.Length + 1).Replace('\\', '/');
                var row = session.FindPreset(relative) == null ? null : rows.FirstOrDefault(r => r.Source.Equals(relative, StringComparison.OrdinalIgnoreCase));
                if (row == null)
                {
                    try { row = new AddRow(Path.GetFileName(path), File.ReadAllBytes(path), "", Path.GetDirectoryName(path)!, RowChanged, InPack); }
                    catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { continue; }
                    if (row.Preset != null) row.Suggest(session.Catalog.Guess(row.FileName, row.Preset), false);
                }
                rows.Remove(row);
                rows.Insert(0, row);
                if (row.Preset != null) row.IsTicked = true;
            }
            ShowRows();
            if (rows.Count > 0) AddList.ScrollIntoView(rows[0]);
        }

        void AddSearch_TextChanged(object sender, TextChangedEventArgs e) => ShowRows();

        void ShowRows()
        {
            string search = AddSearch.Text.Trim();
            AddList.ItemsSource = rows.Where(r => search.Length == 0 || r.Name.IndexOf(search, StringComparison.OrdinalIgnoreCase) >= 0
                || r.From.IndexOf(search, StringComparison.OrdinalIgnoreCase) >= 0 || (r.Person != null && r.PersonText.IndexOf(search, StringComparison.OrdinalIgnoreCase) >= 0)).ToList();
            AddTools.Visibility = rows.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
            AddHint.Text = rows.Count > 0 ? "CharGenMenu presets from your mod list, newest first."
                : Open!.Entries.Count > 0 ? "Every preset in your mod list is already in this pack."
                : "There are no CharGenMenu presets in your mod list. Save one in the game first, or open a file.";
            CountRows();
        }

        void RowChanged(AddRow row)
        {
            if (settling) return;
            settling = true;
            // Each person gets one look, so the last choice wins.
            if (row.IsTicked && row.Person != null)
                foreach (var other in rows.Where(r => r != row && r.IsTicked && r.Person?.Key == row.Person.Key)) other.IsTicked = false;
            settling = false;
            CountRows();
        }

        void CountRows()
        {
            var ticked = rows.Where(r => r.IsTicked).ToList();
            int waiting = ticked.Count(r => r.Person == null);
            AddConfirm.IsEnabled = ticked.Count > 0 && waiting == 0;
            AddConfirm.Content = waiting > 0 ? (waiting == 1 ? "Choose 1 person" : $"Choose {waiting} people") : ticked.Count == 0 ? "Add" : ticked.Count == 1 ? "Add 1 person" : $"Add {ticked.Count} people";
            TickAll.IsChecked = ticked.Count > 0 && rows.Where(r => r.Person != null).All(r => r.IsTicked || ticked.Any(t => t.Person?.Key == r.Person!.Key));
        }

        void TickAll_Click(object sender, RoutedEventArgs e)
        {
            bool tick = TickAll.IsChecked == true;
            var people = new HashSet<string>();
            settling = true;
            foreach (var row in rows.Where(r => r.IsUsable)) row.IsTicked = tick && row.Person != null && people.Add(row.Person.Key);
            settling = false;
            CountRows();
        }

        void AddConfirm_Click(object sender, RoutedEventArgs e)
        {
            EntryView? first = null;
            foreach (var row in rows.Where(r => r.IsTicked && r.Person != null).ToList())
            {
                var added = Open!.Add(PackEntry.FromBytes(row.Person!, row.FileName, row.Bytes, row.Source));
                first ??= added;
            }
            EntryList.SelectedItem = first;
            if (first != null) EntryList.ScrollIntoView(first);
            ShowDialog(null);
        }

        // ---- People list ----

        void PickPerson_Click(object sender, RoutedEventArgs e)
        {
            var button = (Button)sender;
            picking = (AddRow)button.DataContext;
            PeoplePopup.PlacementTarget = button;
            PeopleSearch.Text = "";
            ShowPeople();
            PeoplePopup.IsOpen = true;
            Dispatcher.BeginInvoke(new Action(() => PeopleSearch.Focus()), System.Windows.Threading.DispatcherPriority.Input);
        }

        void PeopleSearch_TextChanged(object sender, TextChangedEventArgs e) => ShowPeople();

        void ShowPeople()
        {
            if (picking?.Preset == null) return;
            var words = PeopleSearch.Text.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
            int Rank(Person p) => p.Group == "companion" ? 0 : p.Group == "constellation" ? 1 : p.Group == "crew" ? 2 : 3;
            var people = session.Catalog.People
                .Where(p => p.Fits(picking.Preset) && words.All(w => p.Name.IndexOf(w, StringComparison.OrdinalIgnoreCase) >= 0 || p.Place.IndexOf(w, StringComparison.OrdinalIgnoreCase) >= 0 || p.EditorId.IndexOf(w, StringComparison.OrdinalIgnoreCase) >= 0))
                .OrderBy(Rank).ThenBy(p => p.Name, StringComparer.OrdinalIgnoreCase).ToList();
            if (people.Count == 0 && Person.FromText(PeopleSearch.Text) is Person typed)
            {
                var known = session.Catalog.Find(typed.Plugin, typed.FormId);
                if (known.Fits(picking.Preset)) people.Add(known);
            }
            PeopleList.ItemsSource = people;
            PeopleList.SelectedItem = people.FirstOrDefault(p => p == picking.Person) ?? (words.Length > 0 ? people.FirstOrDefault() : null);
            if (PeopleList.SelectedItem != null) PeopleList.ScrollIntoView(PeopleList.SelectedItem);
            else if (people.Count > 0) PeopleList.ScrollIntoView(people[0]);
            NoPeople.Visibility = people.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        }

        void PeopleSearch_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            int step = e.Key == Key.Down ? 1 : e.Key == Key.Up ? -1 : 0;
            if (step != 0 && PeopleList.Items.Count > 0)
            {
                PeopleList.SelectedIndex = Math.Max(0, Math.Min(PeopleList.Items.Count - 1, PeopleList.SelectedIndex + step));
                PeopleList.ScrollIntoView(PeopleList.SelectedItem);
                e.Handled = true;
            }
            PickerKey(e);
        }

        void PeopleList_PreviewKeyDown(object sender, KeyEventArgs e) => PickerKey(e);

        void PickerKey(KeyEventArgs e)
        {
            if (e.Key == Key.Enter) { Pick(PeopleList.SelectedItem as Person); e.Handled = true; }
            if (e.Key == Key.Escape) { PeoplePopup.IsOpen = false; e.Handled = true; }
        }

        void PeopleList_MouseUp(object sender, MouseButtonEventArgs e)
        {
            if (ItemsControl.ContainerFromElement(PeopleList, (DependencyObject)e.OriginalSource) is ListBoxItem item) Pick(item.DataContext as Person);
        }

        void Pick(Person? person)
        {
            if (picking == null || person == null) return;
            PeoplePopup.IsOpen = false;
            settling = true;
            picking.Person = person;
            settling = false;
            picking.IsTicked = true;
            (PeoplePopup.PlacementTarget as Button)?.Focus();
        }
    }
}
