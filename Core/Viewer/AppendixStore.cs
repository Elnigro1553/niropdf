using System.IO;
using System.Text.Json;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Persiste los apéndices marcados por documento en %LocalAppData%\LectorPdf\appendices.json.
/// </summary>
public static class AppendixStore
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private static string StorePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "LectorPdf",
        "appendices.json");

    public static List<AppendixEntry> LoadForDocument(string filePath)
    {
        Dictionary<string, List<AppendixEntry>> all = LoadAll();
        string key = NormalizeKey(filePath);
        return all.TryGetValue(key, out List<AppendixEntry>? list)
            ? list.OrderBy(a => a.StartPageIndex).ToList()
            : [];
    }

    public static void SaveForDocument(string filePath, IEnumerable<AppendixEntry> entries)
    {
        Dictionary<string, List<AppendixEntry>> all = LoadAll();
        string key = NormalizeKey(filePath);
        List<AppendixEntry> sorted = entries.OrderBy(a => a.StartPageIndex).ToList();

        if (sorted.Count == 0)
            all.Remove(key);
        else
            all[key] = sorted;

        string? dir = Path.GetDirectoryName(StorePath);
        if (!string.IsNullOrEmpty(dir))
            Directory.CreateDirectory(dir);

        string json = JsonSerializer.Serialize(all, JsonOptions);
        File.WriteAllText(StorePath, json);
    }

    private static Dictionary<string, List<AppendixEntry>> LoadAll()
    {
        try
        {
            if (!File.Exists(StorePath))
                return new Dictionary<string, List<AppendixEntry>>(StringComparer.OrdinalIgnoreCase);

            string json = File.ReadAllText(StorePath);
            var data = JsonSerializer.Deserialize<Dictionary<string, List<AppendixEntry>>>(json, JsonOptions);
            return data is not null
                ? new Dictionary<string, List<AppendixEntry>>(data, StringComparer.OrdinalIgnoreCase)
                : new Dictionary<string, List<AppendixEntry>>(StringComparer.OrdinalIgnoreCase);
        }
        catch
        {
            return new Dictionary<string, List<AppendixEntry>>(StringComparer.OrdinalIgnoreCase);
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
