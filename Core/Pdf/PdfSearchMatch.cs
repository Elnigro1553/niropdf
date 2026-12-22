namespace LectorPdf.Core.Pdf;

/// <summary>
/// Representa una coincidencia de búsqueda de texto en una página específica.
/// </summary>
public sealed record PdfSearchMatch(int PageIndex, int CharIndex, int CharCount);
