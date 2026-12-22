namespace LectorPdf.Core.Pdf;

/// <summary>
/// Destino de un enlace clicable dentro de una página PDF (página interna o URL externa).
/// </summary>
public sealed record PdfLinkTarget(int? PageIndex, string? Uri);
