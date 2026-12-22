using System.IO;
using System.Text.Json.Serialization;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Sesión de lectura/estudio programada con nombre, archivo PDF opcional y meta de tiempo.
/// </summary>
public sealed class ReadingSessionPlan
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");
    public string Name { get; set; } = string.Empty;
    public string? FilePath { get; set; }
    public int TargetMinutes { get; set; } = 30;
    public string LastActiveDateKey { get; set; } = string.Empty; // yyyy-MM-dd
    public int TodaySeconds { get; set; }
    public int TotalSeconds { get; set; }

    [JsonIgnore]
    public string FileNameLabel => string.IsNullOrWhiteSpace(FilePath)
        ? "Cualquier PDF"
        : Path.GetFileName(FilePath);

    [JsonIgnore]
    public double TodayProgressPercent
    {
        get
        {
            int seconds = GetEffectiveTodaySeconds();
            double targetSec = Math.Max(1, TargetMinutes) * 60.0;
            return Math.Clamp(seconds * 100.0 / targetSec, 0.0, 100.0);
        }
    }

    [JsonIgnore]
    public bool IsCompletedToday => GetEffectiveTodaySeconds() >= Math.Max(1, TargetMinutes) * 60;

    [JsonIgnore]
    public string TodayProgressText
    {
        get
        {
            int sec = GetEffectiveTodaySeconds();
            return $"{FormatDuration(sec)} / {FormatTarget(TargetMinutes)}";
        }
    }

    [JsonIgnore]
    public string TotalTimeLabel => TotalSeconds >= 60
        ? $"Acumulado: {FormatDuration(TotalSeconds)}"
        : "Sin tiempo acumulado aún";

    public int GetEffectiveTodaySeconds()
    {
        return string.Equals(LastActiveDateKey, ReadingSessionStore.TodayKey, StringComparison.Ordinal)
            ? TodaySeconds
            : 0;
    }

    public void AddSecond()
    {
        string today = ReadingSessionStore.TodayKey;
        if (!string.Equals(LastActiveDateKey, today, StringComparison.Ordinal))
        {
            LastActiveDateKey = today;
            TodaySeconds = 0;
        }

        TodaySeconds++;
        TotalSeconds++;
    }

    public void ResetToday()
    {
        LastActiveDateKey = ReadingSessionStore.TodayKey;
        TodaySeconds = 0;
    }

    public static string FormatDuration(int totalSeconds)
    {
        TimeSpan ts = TimeSpan.FromSeconds(Math.Max(0, totalSeconds));
        return ts.TotalHours >= 1
            ? $"{(int)ts.TotalHours}:{ts.Minutes:00}:{ts.Seconds:00}"
            : $"{ts.Minutes:00}:{ts.Seconds:00}";
    }

    public static string FormatTarget(int targetMinutes)
    {
        if (targetMinutes < 60)
            return $"{targetMinutes} min";

        int h = targetMinutes / 60;
        int m = targetMinutes % 60;
        return m == 0 ? $"{h} h" : $"{h} h {m} min";
    }
}
