using System.IO;
using System.Text.Json;

namespace LectorPdf.Core.Viewer;

public sealed class AppSettings
{
    public ReadingTheme Theme { get; set; } = ReadingTheme.Light;
}

/// <summary>
/// Persiste preferencias ligeras del lector en %LocalAppData%\LectorPdf\settings.json.
/// </summary>
public static class AppSettingsStore
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private static string StorePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "LectorPdf",
        "settings.json");

    public static AppSettings Load()
    {
        try
        {
            if (!File.Exists(StorePath))
                return new AppSettings();

            string json = File.ReadAllText(StorePath);
            return JsonSerializer.Deserialize<AppSettings>(json, JsonOptions) ?? new AppSettings();
        }
        catch
        {
            return new AppSettings();
        }
    }

    public static void Save(AppSettings settings)
    {
        try
        {
            string? dir = Path.GetDirectoryName(StorePath);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            File.WriteAllText(StorePath, JsonSerializer.Serialize(settings, JsonOptions));
        }
        catch
        {
            // Ignorar si no se puede escribir temporalmente
        }
    }
}
