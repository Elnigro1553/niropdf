using System.IO;
using System.Text.Json;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Persiste las sesiones de lectura programadas en %LocalAppData%\LectorPdf\sessions.json.
/// </summary>
public static class ReadingSessionStore
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private static string StorePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "LectorPdf",
        "sessions.json");

    public static string TodayKey => DateTime.Today.ToString("yyyy-MM-dd");

    public static List<ReadingSessionPlan> Load()
    {
        try
        {
            if (!File.Exists(StorePath))
                return [];

            string json = File.ReadAllText(StorePath);
            List<ReadingSessionPlan>? list = JsonSerializer.Deserialize<List<ReadingSessionPlan>>(json, JsonOptions);
            if (list is null)
                return [];

            foreach (ReadingSessionPlan s in list)
            {
                s.TargetMinutes = Math.Clamp(s.TargetMinutes, 1, 1440);
                if (string.IsNullOrWhiteSpace(s.Id))
                    s.Id = Guid.NewGuid().ToString("N");
            }

            return list;
        }
        catch
        {
            return [];
        }
    }

    public static void Save(IEnumerable<ReadingSessionPlan> sessions)
    {
        try
        {
            string? dir = Path.GetDirectoryName(StorePath);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            File.WriteAllText(StorePath, JsonSerializer.Serialize(sessions, JsonOptions));
        }
        catch
        {
            // No interrumpir la lectura si el disco no permite escribir temporalmente
        }
    }
}
