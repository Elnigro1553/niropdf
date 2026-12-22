using System.IO;
using LectorPdf.Core.Pdf;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Mantiene el estado independiente de un documento PDF abierto en una pestaña.
/// Soporta hibernación (libera el handle nativo de PDFium y las miniaturas en pestañas inactivas).
/// </summary>
public sealed class DocumentTabState : IDisposable
{
    public string FilePath { get; }
    public string FileName => Path.GetFileName(FilePath);
    public int PageCount { get; private set; }

    public PdfDocumentSession? Session { get; private set; }

    public int CurrentPageIndex { get; set; }
    public double Zoom { get; set; } = 1.0;
    public ZoomMode ZoomMode { get; set; } = ZoomMode.FitWidth;
    public int RotationSteps { get; set; }
    public double ScrollVerticalOffset { get; set; }
    public double ScrollHorizontalOffset { get; set; }

    public IReadOnlyList<PdfBookmarkItem> Bookmarks { get; set; } = [];
    public List<ThumbnailItem> ThumbnailItems { get; set; } = [];
    public HashSet<int> LoadedThumbnailPages { get; } = [];
    public CancellationTokenSource? ThumbnailCts { get; set; }
    public List<AppendixEntry> Appendices { get; set; } = [];
    public Stack<int> BackHistory { get; } = new();
    public Stack<int> ForwardHistory { get; } = new();

    public DocumentTabState(PdfDocumentSession session)
    {
        Session = session;
        FilePath = session.FilePath;
        PageCount = session.PageCount;
    }

    /// <summary>
    /// Asegura que el documento esté abierto en PDFium (lo reabre si estaba hibernado).
    /// </summary>
    public PdfDocumentSession EnsureOpen()
    {
        if (Session is not null)
            return Session;

        Session = PdfDocumentSession.Open(FilePath);
        PageCount = Session.PageCount;
        CurrentPageIndex = Math.Clamp(CurrentPageIndex, 0, Math.Max(0, PageCount - 1));
        return Session;
    }

    /// <summary>
    /// Libera el handle nativo de PDFium y el caché de miniaturas mientras la pestaña está inactiva.
    /// </summary>
    public void Hibernate()
    {
        ClearThumbnails();
        if (Session is not null)
        {
            Session.Dispose();
            Session = null;
        }
    }

    /// <summary>
    /// Cancela la generación de miniaturas y libera todas las imágenes en caché de esta pestaña.
    /// </summary>
    public void ClearThumbnails()
    {
        CancelThumbnails();
        foreach (int pageIdx in LoadedThumbnailPages)
        {
            if (pageIdx >= 0 && pageIdx < ThumbnailItems.Count)
                ThumbnailItems[pageIdx].Image = null;
        }
        LoadedThumbnailPages.Clear();
    }

    public void CancelThumbnails()
    {
        if (ThumbnailCts is not null)
        {
            ThumbnailCts.Cancel();
            ThumbnailCts.Dispose();
            ThumbnailCts = null;
        }
    }

    public void Dispose()
    {
        Hibernate();
    }
}
