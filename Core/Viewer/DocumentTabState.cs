using LectorPdf.Core.Pdf;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Mantiene el estado independiente de un documento PDF abierto en una pestaña.
/// </summary>
public sealed class DocumentTabState : IDisposable
{
    public PdfDocumentSession Session { get; }
    public string FilePath => Session.FilePath;
    public string FileName => Session.FileName;

    public int CurrentPageIndex { get; set; }
    public double Zoom { get; set; } = 1.0;
    public ZoomMode ZoomMode { get; set; } = ZoomMode.FitWidth;
    public int RotationSteps { get; set; }
    public double ScrollVerticalOffset { get; set; }
    public double ScrollHorizontalOffset { get; set; }

    public IReadOnlyList<PdfBookmarkItem> Bookmarks { get; set; } = [];
    public List<ThumbnailItem> ThumbnailItems { get; set; } = [];
    public bool ThumbnailsStarted { get; set; }
    public CancellationTokenSource? ThumbnailCts { get; set; }
    public List<AppendixEntry> Appendices { get; set; } = [];
    public Stack<int> BackHistory { get; } = new();
    public Stack<int> ForwardHistory { get; } = new();

    public DocumentTabState(PdfDocumentSession session)
    {
        Session = session;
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
        CancelThumbnails();
        Session.Dispose();
    }
}
