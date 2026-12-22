using System.Net.Http;
using System.Reflection;
using System.Text.Json;

namespace LectorPdf.Core.Viewer;

public sealed record UpdateCheckResult(
    bool IsUpdateAvailable,
    string CurrentVersion,
    string LatestVersion,
    string ReleaseUrl,
    string? InstallerDownloadUrl);

/// <summary>
/// Comprueba actualizaciones bajo demanda contra la última Release de GitHub (0 consumo cuando no se usa).
/// </summary>
public static class UpdateChecker
{
    private const string LatestReleaseApiUrl = "https://api.github.com/repos/Elnigro1553/niropdf/releases/latest";

    public static Version GetCurrentVersion()
    {
        Version? v = Assembly.GetExecutingAssembly().GetName().Version;
        return v is not null ? new Version(v.Major, v.Minor, Math.Max(0, v.Build)) : new Version(1, 0, 0);
    }

    public static async Task<UpdateCheckResult> CheckLatestAsync(CancellationToken cancellationToken = default)
    {
        Version current = GetCurrentVersion();

        using var http = new HttpClient { Timeout = TimeSpan.FromSeconds(8) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd($"NiroPDF/{current}");
        http.DefaultRequestHeaders.Accept.ParseAdd("application/vnd.github+json");

        using HttpResponseMessage response = await http.GetAsync(LatestReleaseApiUrl, HttpCompletionOption.ResponseHeadersRead, cancellationToken);
        response.EnsureSuccessStatusCode();

        await using var stream = await response.Content.ReadAsStreamAsync(cancellationToken);
        using JsonDocument doc = await JsonDocument.ParseAsync(stream, cancellationToken: cancellationToken);
        JsonElement root = doc.RootElement;

        string tagName = root.TryGetProperty("tag_name", out JsonElement tagEl)
            ? (tagEl.GetString() ?? string.Empty).Trim()
            : string.Empty;

        string htmlUrl = root.TryGetProperty("html_url", out JsonElement urlEl)
            ? (urlEl.GetString() ?? "https://github.com/Elnigro1553/niropdf/releases")
            : "https://github.com/Elnigro1553/niropdf/releases";

        string? installerUrl = null;
        if (root.TryGetProperty("assets", out JsonElement assetsEl) && assetsEl.ValueKind == JsonValueKind.Array)
        {
            foreach (JsonElement asset in assetsEl.EnumerateArray())
            {
                string? name = asset.TryGetProperty("name", out JsonElement nameEl) ? nameEl.GetString() : null;
                if (name is not null && name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) &&
                    asset.TryGetProperty("browser_download_url", out JsonElement dlEl))
                {
                    installerUrl = dlEl.GetString();
                    break;
                }
            }
        }

        string cleanLatest = tagName.TrimStart('v', 'V');
        bool isNewer = Version.TryParse(cleanLatest, out Version? latestParsed) && latestParsed > current;

        return new UpdateCheckResult(
            isNewer,
            current.ToString(3),
            string.IsNullOrWhiteSpace(cleanLatest) ? current.ToString(3) : cleanLatest,
            htmlUrl,
            installerUrl);
    }
}
