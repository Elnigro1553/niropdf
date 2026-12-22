using System.IO;
using System.Windows;
using LectorPdf.Core.Pdf;
using LectorPdf.Core.Viewer;

namespace LectorPdf;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        PdfEngine.Initialize();
        AppSettings settings = AppSettingsStore.Load();
        ThemeManager.ApplyTheme(settings.Theme);

        string? initialFile = e.Args.Length > 0 && File.Exists(e.Args[0])
            ? e.Args[0]
            : null;

        var mainWindow = new MainWindow(initialFile);
        MainWindow = mainWindow;
        mainWindow.Show();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        PdfEngine.Shutdown();
        base.OnExit(e);
    }
}
