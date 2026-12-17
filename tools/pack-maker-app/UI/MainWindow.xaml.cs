using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using Microsoft.Win32;
using PackMaker.Core;

namespace PackMaker.UI
{
    /// <summary>The pack list, the open pack and saving. The dialogs are in the other MainWindow files.</summary>
    public partial class MainWindow : Window
    {
        readonly ObservableCollection<PackView> packs = new ObservableCollection<PackView>();
        Session session = null!;
        string? detectedVortexPath;
        bool closing;

        PackView? Open => PackList.SelectedItem as PackView;

        public MainWindow(ModManager? manager, string? problem)
        {
            InitializeComponent();
            PackList.ItemsSource = packs;
            SourceInitialized += (_, __) =>
            {
                int dark = 1;
                DwmSetWindowAttribute(new WindowInteropHelper(this).Handle, 20, ref dark, sizeof(int));
            };
            Loaded += async (_, __) =>
            {
                if (manager != null) await Start(manager);
                else ShowNoManager(problem);
            };
        }

        /// <summary>The author may be back from saving a preset in game.</summary>
        protected override void OnActivated(EventArgs e)
        {
            base.OnActivated(e);
            if (Open != null && !IsDialogOpen && Open.Entries.ToList().Count(x => x.CheckSource()) > 0) RefreshPack();
        }

        [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

        void ShowNoManager(string? problem)
        {
            var vortex = Vortex.ProbeDefault();
            detectedVortexPath = vortex?.Path;
            if (vortex != null)
            {
                OpenDetectedVortexButton.Content = $"Open {vortex.Value.Label}";
                OpenDetectedVortexButton.Visibility = Visibility.Visible;
            }
            else
            {
                OpenDetectedVortexButton.Visibility = Visibility.Collapsed;
            }
            NoManagerProblem.Text = problem ?? "";
            NoManagerProblem.Visibility = problem == null ? Visibility.Collapsed : Visibility.Visible;
            NoManager.Visibility = Visibility.Visible;
        }

        async Task Start(ModManager manager)
        {
            NoManager.Visibility = Visibility.Collapsed;
            NewPackButton.IsEnabled = false;
            Title = manager.WindowTitle;
            SaveButton.Content = CloseSaveButton.Content = manager.SaveButtonText;
            Cursor = Cursors.Wait;
            List<PackView> found;
            try
            {
                (session, found) = await Task.Run(() =>
                {
                    var s = new Session(manager);
                    return (s, Pack.FindOwn(manager, s.Catalog).Select(p => new PackView(p, s, false)).ToList());
                });
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
            {
                ShowNoManager(e.Message);
                return;
            }
            finally { Cursor = null; }

            packs.Clear();
            foreach (var pack in found) Show(pack);
            NewPackButton.IsEnabled = true;
            if (packs.Count > 0) PackList.SelectedIndex = 0;
            else Welcome.Visibility = Visibility.Visible;
        }

        async void OpenDetectedVortex_Click(object sender, RoutedEventArgs e)
        {
            if (detectedVortexPath == null) return;
            try { await Start(Vortex.Open(detectedVortexPath)); }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { ShowNoManager(error.Message); }
        }

        async void OpenMo2_Click(object sender, RoutedEventArgs e)
        {
            var dialog = new OpenFileDialog { Title = "Choose your MO2 instance", Filter = "MO2 instance|ModOrganizer.ini" };
            if (dialog.ShowDialog(this) != true) return;
            try { await Start(Mo2.Open(Path.GetDirectoryName(dialog.FileName)!)); }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { ShowNoManager(error.Message); }
        }

        async void OpenVortex_Click(object sender, RoutedEventArgs e)
        {
            var dialog = new OpenFileDialog
            {
                Title = "Choose Starfield or a Vortex deployment",
                Filter = "Starfield or Vortex|Starfield.exe;vortex.deployment*.json;__vortex_staging_folder|All files|*.*",
            };
            if (dialog.ShowDialog(this) != true) return;
            try { await Start(Vortex.Open(dialog.FileName)); }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { ShowNoManager(error.Message); }
        }

        // ---- Packs ----

        void Show(PackView pack)
        {
            pack.Edited += () => { if (pack == Open) RefreshPack(); };
            packs.Add(pack);
        }

        void NewPack_Click(object sender, RoutedEventArgs e)
        {
            string name = "My pack";
            for (int i = 2; packs.Any(p => p.Name.Equals(name, StringComparison.OrdinalIgnoreCase)) || session.Manager.HasPackNameConflict(name); i++) name = $"My pack {i}";
            var pack = new PackView(new Pack { Name = name }, session, true);
            Show(pack);
            PackList.SelectedItem = pack;
            PackList.ScrollIntoView(pack);
            PackName.Focus();
            PackName.SelectAll();
        }

        void PackList_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            var pack = Open;
            Welcome.Visibility = pack == null ? Visibility.Visible : Visibility.Collapsed;
            PackArea.Visibility = pack == null ? Visibility.Collapsed : Visibility.Visible;
            PackArea.DataContext = pack;
            EntryList.ItemsSource = pack?.Entries;
            if (pack == null) return;
            EntryList.SelectedIndex = 0;
            RefreshPack();
        }

        void RefreshPack()
        {
            var pack = Open;
            if (pack == null) return;
            bool empty = pack.Entries.Count == 0;
            EmptyPack.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
            People.Visibility = AddButton.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
            ReleaseButton.IsEnabled = !empty && !pack.HasNameProblem;
            SaveButton.IsEnabled = pack.IsDirty && !pack.HasNameProblem && (!empty || pack.Pack.IsSaved);
            Status.Text = pack.Status();
            Status.Foreground = (Brush)FindResource(pack.Problem != null ? "Warn" : "Muted");
            Detail.DataContext = null;
            Detail.DataContext = EntryList.SelectedItem;
        }

        void Save_Click(object sender, RoutedEventArgs e)
        {
            PackArea.Focus();
            Open?.Save();
            RefreshPack();
        }

        // ---- People in the pack ----

        void EntryList_SelectionChanged(object sender, SelectionChangedEventArgs e)
        {
            Detail.DataContext = EntryList.SelectedItem;
            Detail.ScrollToTop();
        }

        void EntryList_KeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.Delete) RemoveSelected();
        }

        void Remove_Click(object sender, RoutedEventArgs e) => RemoveSelected();

        void RemoveSelected()
        {
            if (Open == null || !(EntryList.SelectedItem is EntryView entry)) return;
            int at = EntryList.SelectedIndex;
            Open.Remove(entry);
            EntryList.SelectedIndex = Math.Min(at, Open.Entries.Count - 1);
            RefreshPack();
        }

        void Note_Click(object sender, RoutedEventArgs e) => ((Note)((FrameworkElement)sender).DataContext).Action?.Invoke();

        // ---- Dialogs, keys and closing ----

        IEnumerable<FrameworkElement> Dialogs => new FrameworkElement[] { AddDialog, ReleaseDialog, ReadyDialog, CloseDialog };
        bool IsDialogOpen => Dialogs.Any(d => d.IsVisible);

        void ShowDialog(FrameworkElement? dialog, UIElement? focus = null)
        {
            foreach (var d in Dialogs) d.Visibility = d == dialog ? Visibility.Visible : Visibility.Collapsed;
            Shade.Visibility = dialog == null ? Visibility.Collapsed : Visibility.Visible;
            Main.IsEnabled = dialog == null;
            PeoplePopup.IsOpen = false;
            if (dialog == null) { RefreshPack(); EntryList.Focus(); return; }
            dialog.UpdateLayout();
            if (focus != null) focus.Focus();
            else dialog.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));
        }

        void Cancel_Click(object sender, RoutedEventArgs e) => ShowDialog(null);

        protected override void OnPreviewKeyDown(KeyEventArgs e)
        {
            base.OnPreviewKeyDown(e);
            if (e.Key == Key.Escape && IsDialogOpen && !PeoplePopup.IsOpen) { ShowDialog(null); e.Handled = true; }
            if (e.Key == Key.S && Keyboard.Modifiers == ModifierKeys.Control && !IsDialogOpen && SaveButton.IsVisible && SaveButton.IsEnabled) { Save_Click(this, e); e.Handled = true; }
        }

        IEnumerable<PackView> Unsaved => packs.Where(p => p.IsDirty && (p.Entries.Count > 0 || p.Pack.IsSaved));

        protected override void OnClosing(CancelEventArgs e)
        {
            base.OnClosing(e);
            if (closing || !Unsaved.Any()) return;
            e.Cancel = true;
            CloseText.Text = $"Unsaved: {string.Join(", ", Unsaved.Select(p => p.Title))}";
            ShowDialog(CloseDialog);
        }

        void CloseWithoutSaving_Click(object sender, RoutedEventArgs e)
        {
            closing = true;
            Close();
        }

        void SaveAndClose_Click(object sender, RoutedEventArgs e)
        {
            var failed = Unsaved.ToList().FirstOrDefault(p => !p.Save());
            if (failed == null) { closing = true; Close(); return; }
            PackList.SelectedItem = failed;
            ShowDialog(null);
        }
    }
}
