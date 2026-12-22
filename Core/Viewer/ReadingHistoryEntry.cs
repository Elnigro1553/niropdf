using System.IO;
using System.Text.Json.Serialization;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Guarda el último estado de lectura de un documento PDF (página, zoom, rotación y fecha).
/// </summary>
public sealed class ReadingHistoryEntry
{
    public string FilePath { get; set; } = string.Empty;
    public int LastPageIndex { get; set; }
    public int PageCount { get; set; }
    public ZoomMode ZoomMode { get; set; } = ZoomMode.FitWidth;
    public double Zoom { get; set; } = 1.0;
    public int RotationSteps { get; set; }
    public DateTime LastOpenedUtc { get; set; } = DateTime.UtcNow;

    [JsonIgnore]
    public string FileName => Path.GetFileName(FilePath);

    [JsonIgnore]
    public string DirectoryName => Path.GetDirectoryName(FilePath) ?? string.Empty;

    [JsonIgnore]
    public string ProgressLabel => PageCount > 0
        ? $"Pág. {Math.Clamp(LastPageIndex + 1, 1, PageCount)} / {PageCount}"
        : string.Empty;

    [JsonIgnore]
    public double ProgressPercent => PageCount > 0
        ? Math.Clamp((LastPageIndex + 1) * 100.0 / PageCount, 0.0, 100.0)
        : 0.0;

    [JsonIgnore]
    public string LastOpenedLabel
    {
        get
        {
            DateTime local = LastOpenedUtc.ToLocalTime();
            DateTime today = DateTime.Today;

            if (local.Date == today)
                return $"Hoy, {local:HH:mm}";
            if (local.Date == today.AddDays(-1))
                return $"Ayer, {local:HH:mm}";
            return local.ToString("dd MMM yyyy");
        }
    }
}
