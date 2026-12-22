namespace LectorPdf.Core.Viewer;

/// <summary>
/// Marca de inicio de un apéndice dentro de un documento PDF.
/// </summary>
public sealed class AppendixEntry
{
    public string Name { get; set; } = string.Empty;
    public int StartPageIndex { get; set; }

    public string DisplayLabel => $"{Name} (Pág. {StartPageIndex + 1})";
}
