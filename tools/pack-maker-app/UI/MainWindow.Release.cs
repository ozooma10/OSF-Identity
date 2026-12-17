using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows;
using PackMaker.Core;

namespace PackMaker.UI
{
    /// <summary>The "Release" dialog.</summary>
    public partial class MainWindow
    {
        string releasePath = "";
        string releaseText = "";

        static string ReleaseFolder => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "Identity Packs");

        void Release_Click(object sender, RoutedEventArgs e)
        {
            var pack = Open!.Pack;
            ReleaseTitle.Text = $"Release “{pack.Name}”";
            VersionBox.Text = pack.Version.Length > 0 ? pack.Version : "1.0";
            // Presets that came from a Nexus mod are probably someone else's, unless this pack already says otherwise.
            var mods = pack.Entries.Select(x => Pack.SourceMod(x, session.Presets)).OfType<ModFolder>().ToList();
            bool theirs = mods.Count > 0 && (pack.Linked || (pack.Version.Length == 0 && mods.Any(m => m.NexusId.Length > 0)));
            Theirs.Visibility = mods.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
            Theirs.IsChecked = theirs;
            Mine.IsChecked = !theirs;
            RefreshRelease();
            ShowDialog(ReleaseDialog, VersionBox);
        }

        void ReleaseForm_Changed(object sender, RoutedEventArgs e) => RefreshRelease();

        void RefreshRelease()
        {
            if (Open == null || CreateButton == null || ReleaseProblem == null) return;
            var pack = Open.Pack;
            bool before = pack.Linked;
            pack.Linked = Theirs.IsChecked == true;
            ReleaseNeeds.ItemsSource = session.Needs.ForPack(pack, session.Presets).Select(n => new Need
            {
                Name = n.Need.Name,
                For = Sentence(n.Need.For) + (n.People.Count == pack.Entries.Count ? "" : n.People.Count <= 3 ? $" for {string.Join(", ", n.People)}" : $" for {n.People.Count} NPCs"),
            }).ToList();
            string? problem = FindReleaseProblem(pack);
            pack.Linked = before;
            var own = pack.Entries.Where(x => Pack.SourceMod(x, session.Presets) == null).Select(x => x.Person.Name).ToList();
            IncludedText.Text = own.Count == 0 ? "" : own.Count <= 3 ? $"Still copied (not from a mod): {string.Join(", ", own)}." : $"Still copied (not from a mod): {own.Count} presets.";
            IncludedText.Visibility = own.Count > 0 && Theirs.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;

            ReleaseProblem.Text = problem ?? "";
            ReleaseProblemCard.Visibility = problem == null ? Visibility.Collapsed : Visibility.Visible;
            CreateButton.IsEnabled = problem == null;
        }

        internal static string Sentence(string s) => s.Length == 0 ? s : char.ToUpperInvariant(s[0]) + s.Substring(1);

        string? FindReleaseProblem(Pack pack)
        {
            string? version = Core.Release.VersionProblem(VersionBox.Text.Trim());
            if (version != null) return version;
            var broken = pack.Entries.Where(e => e.Preset == null).Select(e => e.Person.Name).ToList();
            if (broken.Count > 0) return $"Remove or replace these unusable presets: {string.Join(", ", broken)}.";
            if (!pack.Linked) return null;
            var changed = pack.Entries.Where(e => Pack.SourceMod(e, session.Presets) != null && !Pack.CanLink(e, session.Presets)).Select(e => e.Person.Name).ToList();
            return changed.Count == 0 ? null : $"These presets no longer match the original mod, so they can't be referenced: {string.Join(", ", changed)}. Remove them, or copy them if you have permission.";
        }

        void Create_Click(object sender, RoutedEventArgs e)
        {
            var view = Open!;
            view.Pack.Version = VersionBox.Text.Trim();
            view.Pack.Linked = Theirs.IsChecked == true;
            if (!view.Save()) { ShowReleaseError(view.Problem!); return; }
            var release = new Release(view.Pack, session.Needs, session.Presets);
            try { releasePath = release.Write(ReleaseFolder); }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { ShowReleaseError(error.Message); return; }
            releaseText = release.NexusText();
            ReadyFile.Text = Path.GetFileName(releasePath);
            ReadyFolder.Text = ReleaseFolder;
            CopyButton.Content = "Copy Nexus description";
            RefreshPack();
            ShowDialog(ReadyDialog, ShowFolderButton);
        }

        void ShowReleaseError(string message)
        {
            ReleaseProblem.Text = message;
            ReleaseProblemCard.Visibility = Visibility.Visible;
        }

        void ShowFolder_Click(object sender, RoutedEventArgs e) => Process.Start("explorer.exe", $"/select,\"{releasePath}\"");

        void Copy_Click(object sender, RoutedEventArgs e)
        {
            // Another program can hold the clipboard for a moment; WPF reports that as a COM error.
            try { Clipboard.SetDataObject(releaseText, true); CopyButton.Content = "Copied"; }
            catch (COMException) { CopyButton.Content = "Couldn't copy. Try again"; }
        }
    }
}
