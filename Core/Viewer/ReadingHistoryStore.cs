using System.IO;
using System.Text.Json;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Persiste el historial de PDFs recientes y su progreso de lectura en %LocalAppData%\LectorPdf\history.json.
/// </summary>
public static class ReadingHistoryStore
{
    private const int MaxStoredEntries = 30;

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private static string StorePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "LectorPdf",
        "history.json");

    public static List<ReadingHistoryEntry> LoadRecent(int maxCount = 12)
    {
        return LoadAll()
            .Where(e => !string.IsNullOrWhiteSpace(e.FilePath) && File.Exists(e.FilePath))
            .OrderByDescending(e => e.LastOpenedUtc)
            .Take(maxCount)
            .ToList();
    }

    public static ReadingHistoryEntry? GetEntry(string filePath)
    {
        string key = NormalizeKey(filePath);
        return LoadAll().FirstOrDefault(e =>
            string.Equals(NormalizeKey(e.FilePath), key, StringComparison.OrdinalIgnoreCase));
    }

    public static void Upsert(ReadingHistoryEntry entry)
    {
        List<ReadingHistoryEntry> list = LoadAll();
        string key = NormalizeKey(entry.FilePath);

        list.RemoveAll(e => string.Equals(NormalizeKey(e.FilePath), key, StringComparison.OrdinalIgnoreCase));
        list.Insert(0, entry);

        if (list.Count > MaxStoredEntries)
            list = list.Take(MaxStoredEntries).ToList();

        SaveAll(list);
    }

    public static void Remove(string filePath)
    {
        List<ReadingHistoryEntry> list = LoadAll();
        string key = NormalizeKey(filePath);

        int removed = list.RemoveAll(e =>
            string.Equals(NormalizeKey(e.FilePath), key, StringComparison.OrdinalIgnoreCase));

        if (removed > 0)
            SaveAll(list);
    }

    public static void ClearAll()
    {
        SaveAll([]);
    }

    private static List<ReadingHistoryEntry> LoadAll()
    {
        try
        {
            if (!File.Exists(StorePath))
                return [];

            string json = File.ReadAllText(StorePath);
            return JsonSerializer.Deserialize<List<ReadingHistoryEntry>>(json, JsonOptions) ?? [];
        }
        catch
        {
            return [];
        }
    }

    private static void SaveAll(List<ReadingHistoryEntry> list)
    {
        try
        {
            string? dir = Path.GetDirectoryName(StorePath);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            string json = JsonSerializer.Serialize(list, JsonOptions);
            File.WriteAllText(StorePath, json);
        }
        catch
        {
            // No interrumpir la lectura si el disco no permite escribir temporalmente
        }
    }

    private static string NormalizeKey(string filePath)
    {
        try
        {
            return Path.GetFullPath(filePath);
        }
        catch
        {
            return filePath;
        }
    }
}
