namespace LectorPdf.Core.Pdf;

/// <summary>
/// Entrada jerárquica del índice (marcadores / outline) de un documento PDF.
/// </summary>
public sealed class PdfBookmarkItem
{
    public string Title { get; init; } = string.Empty;
    public int? PageIndex { get; init; }
    public List<PdfBookmarkItem> Children { get; } = [];
}
