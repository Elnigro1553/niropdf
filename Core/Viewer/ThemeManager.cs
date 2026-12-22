using System.Windows;
using System.Windows.Media;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Aplica paletas de colores nativas (Claro, Sepia, Oscuro) actualizando los DynamicResource de la app.
/// </summary>
public static class ThemeManager
{
    public static ReadingTheme CurrentTheme { get; private set; } = ReadingTheme.Light;

    public static void ApplyTheme(ReadingTheme theme)
    {
        CurrentTheme = theme;
        ResourceDictionary res = Application.Current.Resources;

        switch (theme)
        {
            case ReadingTheme.Sepia:
                SetBrush(res, "ViewportBgBrush", "#E5D9BE");
                SetBrush(res, "SurfaceBgBrush", "#F2E8D0");
                SetBrush(res, "SidebarBgBrush", "#EFE4CA");
                SetBrush(res, "CardBgBrush", "#F9F3E3");
                SetBrush(res, "InputBgBrush", "#FCF8EE");
                SetBrush(res, "BorderLineBrush", "#CFC09E");
                SetBrush(res, "TextPrimaryBrush", "#33291E");
                SetBrush(res, "TextSecondaryBrush", "#6B5B45");
                SetBrush(res, "ButtonHoverBrush", "#E4D7B8");
                SetBrush(res, "ButtonPressedBrush", "#D8C8A4");
                SetBrush(res, "ButtonActiveBgBrush", "#DFCFA9");
                SetBrush(res, "ButtonActiveBorderBrush", "#B39B6D");
                SetBrush(res, "ButtonActiveFgBrush", "#2B2114");
                SetBrush(res, "PageBorderBrush", "#C7B793");
                break;

            case ReadingTheme.Dark:
                SetBrush(res, "ViewportBgBrush", "#181A1F");
                SetBrush(res, "SurfaceBgBrush", "#22252C");
                SetBrush(res, "SidebarBgBrush", "#1F2228");
                SetBrush(res, "CardBgBrush", "#272B33");
                SetBrush(res, "InputBgBrush", "#2D313B");
                SetBrush(res, "BorderLineBrush", "#383D4A");
                SetBrush(res, "TextPrimaryBrush", "#E4E7EE");
                SetBrush(res, "TextSecondaryBrush", "#9BA3B4");
                SetBrush(res, "ButtonHoverBrush", "#313642");
                SetBrush(res, "ButtonPressedBrush", "#3B4150");
                SetBrush(res, "ButtonActiveBgBrush", "#2E4368");
                SetBrush(res, "ButtonActiveBorderBrush", "#4C70AC");
                SetBrush(res, "ButtonActiveFgBrush", "#E6F0FF");
                SetBrush(res, "PageBorderBrush", "#343946");
                break;

            default: // Light
                SetBrush(res, "ViewportBgBrush", "#E6E8EC");
                SetBrush(res, "SurfaceBgBrush", "#F7F8FA");
                SetBrush(res, "SidebarBgBrush", "#F4F5F8");
                SetBrush(res, "CardBgBrush", "#FFFFFF");
                SetBrush(res, "InputBgBrush", "#FFFFFF");
                SetBrush(res, "BorderLineBrush", "#D9DCE2");
                SetBrush(res, "TextPrimaryBrush", "#222730");
                SetBrush(res, "TextSecondaryBrush", "#555B66");
                SetBrush(res, "ButtonHoverBrush", "#E6E8EC");
                SetBrush(res, "ButtonPressedBrush", "#D8DCE4");
                SetBrush(res, "ButtonActiveBgBrush", "#DDE5F4");
                SetBrush(res, "ButtonActiveBorderBrush", "#9BB4E2");
                SetBrush(res, "ButtonActiveFgBrush", "#183A73");
                SetBrush(res, "PageBorderBrush", "#C8CDD6");
                break;
        }
    }

    public static string GetThemeButtonLabel(ReadingTheme theme) => theme switch
    {
        ReadingTheme.Sepia => "📜 Sepia",
        ReadingTheme.Dark => "🌙 Oscuro",
        _ => "☀ Claro"
    };

    public static ReadingTheme GetNextTheme(ReadingTheme theme) => theme switch
    {
        ReadingTheme.Light => ReadingTheme.Sepia,
        ReadingTheme.Sepia => ReadingTheme.Dark,
        _ => ReadingTheme.Light
    };

    private static void SetBrush(ResourceDictionary res, string key, string hex)
    {
        var brush = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));
        brush.Freeze();
        res[key] = brush;
    }
}
