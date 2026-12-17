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

            ModManager? manager = null;
            string? problem = null;
            try
            {
                // "--mo2 <folder>" or "--vortex <folder>" opens a specific mod manager directly.
                int mo2At = Array.IndexOf(e.Args, "--mo2");
                int vortexAt = Array.IndexOf(e.Args, "--vortex");
                if (mo2At >= 0 && mo2At + 1 < e.Args.Length) manager = Mo2.Open(e.Args[mo2At + 1]);
                else if (vortexAt >= 0 && vortexAt + 1 < e.Args.Length) manager = Vortex.Open(e.Args[vortexAt + 1]);
                else manager = ModManager.AutoDetect();
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException) { problem = error.Message; }
            new MainWindow(manager, problem).Show();
        }
    }
}
