using System;
using System.IO;
using System.Windows;
using PackMaker.Core;
using PackMaker.UI;

namespace PackMaker
{
    public partial class App : Application
    {
        protected override void OnStartup(StartupEventArgs e)
        {
            base.OnStartup(e);
            DispatcherUnhandledException += (_, error) =>
            {
                MessageBox.Show($"Something went wrong, but your unsaved changes are still here.\n\n{error.Exception.Message}", "Identity Pack Maker", MessageBoxButton.OK, MessageBoxImage.Error);
                error.Handled = true;
            };

            Mo2? mo2 = null;
            string? problem = null;
            try
            {
                // "--mo2 <folder>" opens an instance without starting from MO2.
                int at = Array.IndexOf(e.Args, "--mo2");
                mo2 = at >= 0 && at + 1 < e.Args.Length ? Mo2.Open(e.Args[at + 1]) : Mo2.FromParent();
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { problem = error.Message; }
            new MainWindow(mo2, problem).Show();
        }
    }
}
