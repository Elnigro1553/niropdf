using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using LectorPdf.Core.Viewer;

namespace LectorPdf.Core.Pdf;

/// <summary>
/// Representa un documento PDF abierto y expone operaciones de consulta, índice y renderizado.
/// </summary>
public sealed class PdfDocumentSession : IDisposable
{
    private const int MaxBookmarkDepth = 32;

    private IntPtr _documentHandle;
    private bool _disposed;

    public string FilePath { get; }
    public string FileName => Path.GetFileName(FilePath);
    public int PageCount { get; }

    private PdfDocumentSession(string filePath, IntPtr documentHandle, int pageCount)
    {
        FilePath = filePath;
        _documentHandle = documentHandle;
        PageCount = pageCount;
    }

    public static PdfDocumentSession Open(string filePath, string? password = null)
    {
        if (string.IsNullOrWhiteSpace(filePath) || !File.Exists(filePath))
            throw new FileNotFoundException("No se encontró el archivo PDF.", filePath);

        PdfEngine.Initialize();

        lock (PdfEngine.SyncRoot)
        {
            IntPtr doc = PdfiumNative.FPDF_LoadDocument(filePath, password);
            if (doc == IntPtr.Zero)
            {
                uint err = PdfiumNative.FPDF_GetLastError();
                throw new InvalidOperationException(PdfiumNative.DescribeLastError(err));
            }

            int pageCount = PdfiumNative.FPDF_GetPageCount(doc);
            if (pageCount <= 0)
            {
                PdfiumNative.FPDF_CloseDocument(doc);
                throw new InvalidOperationException("El documento PDF no contiene páginas.");
            }

            return new PdfDocumentSession(filePath, doc, pageCount);
        }
    }

    /// <summary>
    /// Devuelve el tamaño de una página en puntos PDF (1 punto = 1/72 pulgada).
    /// </summary>
    public (double WidthPoints, double HeightPoints) GetPageSize(int pageIndex)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            int ok = PdfiumNative.FPDF_GetPageSizeByIndex(_documentHandle, pageIndex, out double w, out double h);
            if (ok == 0)
                throw new InvalidOperationException($"No se pudo leer el tamaño de la página {pageIndex + 1}.");

            return (w, h);
        }
    }

    /// <summary>
    /// Extrae el árbol de marcadores (índice/outline) del PDF.
    /// </summary>
    public IReadOnlyList<PdfBookmarkItem> GetBookmarks()
    {
        ThrowIfDisposed();

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            var visited = new HashSet<IntPtr>();
            return ReadBookmarkLevel(IntPtr.Zero, visited, 0);
        }
    }

    private List<PdfBookmarkItem> ReadBookmarkLevel(IntPtr parentBookmark, HashSet<IntPtr> visited, int depth)
    {
        var items = new List<PdfBookmarkItem>();
        if (depth >= MaxBookmarkDepth)
            return items;

        IntPtr current = PdfiumNative.FPDFBookmark_GetFirstChild(_documentHandle, parentBookmark);
        while (current != IntPtr.Zero && visited.Add(current))
        {
            string title = ReadBookmarkTitle(current);
            int? pageIndex = ResolveBookmarkPageIndex(current);

            var node = new PdfBookmarkItem
            {
                Title = string.IsNullOrWhiteSpace(title) ? "(Sin título)" : title,
                PageIndex = pageIndex
            };

            node.Children.AddRange(ReadBookmarkLevel(current, visited, depth + 1));
            items.Add(node);

            current = PdfiumNative.FPDFBookmark_GetNextSibling(_documentHandle, current);
        }

        return items;
    }

    private static string ReadBookmarkTitle(IntPtr bookmark)
    {
        uint byteLen = PdfiumNative.FPDFBookmark_GetTitle(bookmark, null, 0);
        if (byteLen <= 2)
            return string.Empty;

        byte[] buffer = new byte[byteLen];
        PdfiumNative.FPDFBookmark_GetTitle(bookmark, buffer, byteLen);
        return Encoding.Unicode.GetString(buffer, 0, (int)byteLen - 2).Trim();
    }

    private int? ResolveBookmarkPageIndex(IntPtr bookmark)
    {
        IntPtr dest = PdfiumNative.FPDFBookmark_GetDest(_documentHandle, bookmark);
        if (dest == IntPtr.Zero)
        {
            IntPtr action = PdfiumNative.FPDFBookmark_GetAction(bookmark);
            if (action != IntPtr.Zero && PdfiumNative.FPDFAction_GetType(action) == PdfiumNative.ActionTypeGoTo)
            {
                dest = PdfiumNative.FPDFAction_GetDest(_documentHandle, action);
            }
        }

        if (dest == IntPtr.Zero)
            return null;

        int pageIndex = PdfiumNative.FPDFDest_GetDestPageIndex(_documentHandle, dest);
        return pageIndex >= 0 && pageIndex < PageCount ? pageIndex : null;
    }

    /// <summary>
    /// Renderiza la página indicada a un <see cref="BitmapSource"/> congelado (apto para cualquier hilo).
    /// </summary>
    public BitmapSource RenderPage(
        int pageIndex,
        double zoom = 1.0,
        double dpiScale = 1.0,
        int rotationSteps = 0,
        ReadingTheme theme = ReadingTheme.Light)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        int normalizedRotation = ((rotationSteps % 4) + 4) % 4;
        var (widthPts, heightPts) = GetPageSize(pageIndex);

        double dipScale = (96.0 / 72.0) * Math.Clamp(zoom, 0.1, 8.0);
        double pixelScale = dipScale * Math.Max(1.0, dpiScale);

        bool swapAxes = normalizedRotation is 1 or 3;
        int pixelWidth = Math.Max(1, (int)Math.Round((swapAxes ? heightPts : widthPts) * pixelScale));
        int pixelHeight = Math.Max(1, (int)Math.Round((swapAxes ? widthPts : heightPts) * pixelScale));

        return RenderBitmapInternal(
            pageIndex,
            pixelWidth,
            pixelHeight,
            normalizedRotation,
            96.0 * Math.Max(1.0, dpiScale),
            PdfiumNative.RenderFlagAnnotations | PdfiumNative.RenderFlagLcdText,
            theme);
    }

    /// <summary>
    /// Renderiza una miniatura ligera de la página (congelada, segura para hilos en segundo plano).
    /// </summary>
    public BitmapSource RenderThumbnail(int pageIndex, int maxPixelWidth = 150, int maxPixelHeight = 220)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        var (widthPts, heightPts) = GetPageSize(pageIndex);
        if (widthPts <= 0 || heightPts <= 0)
            throw new InvalidOperationException("Dimensiones de página inválidas.");

        double scale = Math.Min(maxPixelWidth / widthPts, maxPixelHeight / heightPts);
        int pixelWidth = Math.Max(1, (int)Math.Round(widthPts * scale));
        int pixelHeight = Math.Max(1, (int)Math.Round(heightPts * scale));

        return RenderBitmapInternal(
            pageIndex,
            pixelWidth,
            pixelHeight,
            rotation: 0,
            dpi: 96.0,
            flags: PdfiumNative.RenderFlagAnnotations);
    }

    /// <summary>
    /// Busca todas las coincidencias de <paramref name="query"/> a lo largo del documento,
    /// ignorando tildes en vocales (á/é/í/ó/ú/ü) y tolerando saltos de línea entre palabras.
    /// Seguro para ejecutarse en segundo plano con cancelación.
    /// </summary>
    public List<PdfSearchMatch> SearchText(string query, bool matchCase = false, CancellationToken cancellationToken = default)
    {
        ThrowIfDisposed();

        var results = new List<PdfSearchMatch>();
        string normalizedQuery = NormalizeSearchQuery(query, matchCase);
        if (normalizedQuery.Length == 0)
            return results;

        for (int pageIndex = 0; pageIndex < PageCount; pageIndex++)
        {
            if (cancellationToken.IsCancellationRequested)
                break;

            ushort[]? rawChars = null;
            int charCount = 0;

            lock (PdfEngine.SyncRoot)
            {
                if (_disposed)
                    break;

                IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
                if (page == IntPtr.Zero)
                    continue;

                IntPtr textPage = IntPtr.Zero;
                try
                {
                    textPage = PdfiumNative.FPDFText_LoadPage(page);
                    if (textPage == IntPtr.Zero)
                        continue;

                    charCount = PdfiumNative.FPDFText_CountChars(textPage);
                    if (charCount <= 0)
                        continue;

                    // Reservamos margen extra porque FPDFText_GetText escribe UTF-16LE (ushort) + terminador NUL
                    ushort[] buffer = new ushort[charCount + 2];
                    int written = PdfiumNative.FPDFText_GetText(textPage, 0, charCount, buffer);

                    // Si la longitud coincide 1:1 con CountChars, usamos el buffer directo (1 sola llamada nativa).
                    // En PDFs poco comunes con caracteres sin UCS-2, caemos a GetUnicode para mantener índices exactos.
                    if (written - 1 == charCount)
                    {
                        rawChars = buffer;
                    }
                    else
                    {
                        rawChars = new ushort[charCount];
                        for (int i = 0; i < charCount; i++)
                        {
                            uint uni = PdfiumNative.FPDFText_GetUnicode(textPage, i);
                            rawChars[i] = uni <= 0xFFFF ? (ushort)uni : (ushort)0;
                        }
                    }
                }
                finally
                {
                    if (textPage != IntPtr.Zero)
                        PdfiumNative.FPDFText_ClosePage(textPage);
                    PdfiumNative.FPDF_ClosePage(page);
                }
            }

            if (rawChars is null || charCount <= 0)
                continue;

            var sb = new StringBuilder(charCount);
            var indexMap = new List<int>(charCount);
            bool lastWasSpace = false;

            for (int i = 0; i < charCount; i++)
            {
                char c = (char)rawChars[i];
                if (c == '\0' || c == '\u00AD') // ignorar nulos y guiones suaves
                    continue;

                if (char.IsWhiteSpace(c))
                {
                    if (!lastWasSpace && sb.Length > 0)
                    {
                        sb.Append(' ');
                        indexMap.Add(i);
                        lastWasSpace = true;
                    }
                    continue;
                }

                lastWasSpace = false;
                char folded = FoldVowelAccent(c);
                sb.Append(matchCase ? folded : char.ToLowerInvariant(folded));
                indexMap.Add(i);
            }

            string normalizedPage = sb.ToString();
            int searchPos = 0;
            while (searchPos <= normalizedPage.Length - normalizedQuery.Length)
            {
                if (cancellationToken.IsCancellationRequested)
                    break;

                int foundPos = normalizedPage.IndexOf(normalizedQuery, searchPos, StringComparison.Ordinal);
                if (foundPos < 0)
                    break;

                int origStart = indexMap[foundPos];
                int origEnd = indexMap[foundPos + normalizedQuery.Length - 1];
                int origCount = origEnd - origStart + 1;

                if (origStart >= 0 && origCount > 0)
                {
                    results.Add(new PdfSearchMatch(pageIndex, origStart, origCount));
                }

                searchPos = foundPos + normalizedQuery.Length;
            }
        }

        return results;
    }

    private static string NormalizeSearchQuery(string query, bool matchCase)
    {
        if (string.IsNullOrWhiteSpace(query))
            return string.Empty;

        var sb = new StringBuilder(query.Length);
        bool lastWasSpace = false;

        foreach (char c in query.Trim())
        {
            if (char.IsWhiteSpace(c))
            {
                if (!lastWasSpace)
                {
                    sb.Append(' ');
                    lastWasSpace = true;
                }
                continue;
            }

            lastWasSpace = false;
            char folded = FoldVowelAccent(c);
            sb.Append(matchCase ? folded : char.ToLowerInvariant(folded));
        }

        return sb.ToString();
    }

    private static char FoldVowelAccent(char c) => c switch
    {
        'á' or 'à' or 'ä' or 'â' or 'ã' => 'a',
        'Á' or 'À' or 'Ä' or 'Â' or 'Ã' => 'A',
        'é' or 'è' or 'ë' or 'ê' => 'e',
        'É' or 'È' or 'Ë' or 'Ê' => 'E',
        'í' or 'ì' or 'ï' or 'î' => 'i',
        'Í' or 'Ì' or 'Ï' or 'Î' => 'I',
        'ó' or 'ò' or 'ö' or 'ô' or 'õ' => 'o',
        'Ó' or 'Ò' or 'Ö' or 'Ô' or 'Õ' => 'O',
        'ú' or 'ù' or 'ü' or 'û' => 'u',
        'Ú' or 'Ù' or 'Ü' or 'Û' => 'U',
        _ => c
    };

    /// <summary>
    /// Calcula los rectángulos de resaltado en DIPs de WPF para las coincidencias de una página,
    /// respetando el zoom, DPI y rotación actuales.
    /// </summary>
    public List<(PdfSearchMatch Match, Rect DipRect)> GetHighlightRects(
        int pageIndex,
        IReadOnlyList<PdfSearchMatch> pageMatches,
        double zoom,
        double dpiScale,
        int rotationSteps)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        var rects = new List<(PdfSearchMatch Match, Rect DipRect)>();
        if (pageMatches.Count == 0)
            return rects;

        int normalizedRotation = ((rotationSteps % 4) + 4) % 4;
        var (widthPts, heightPts) = GetPageSize(pageIndex);

        double safeDpi = Math.Max(1.0, dpiScale);
        double dipScale = (96.0 / 72.0) * Math.Clamp(zoom, 0.1, 8.0);
        double pixelScale = dipScale * safeDpi;

        bool swapAxes = normalizedRotation is 1 or 3;
        int pixelWidth = Math.Max(1, (int)Math.Round((swapAxes ? heightPts : widthPts) * pixelScale));
        int pixelHeight = Math.Max(1, (int)Math.Round((swapAxes ? widthPts : heightPts) * pixelScale));

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();

            IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
            if (page == IntPtr.Zero)
                return rects;

            IntPtr textPage = IntPtr.Zero;
            try
            {
                textPage = PdfiumNative.FPDFText_LoadPage(page);
                if (textPage == IntPtr.Zero)
                    return rects;

                foreach (PdfSearchMatch match in pageMatches)
                {
                    int rectCount = PdfiumNative.FPDFText_CountRects(textPage, match.CharIndex, match.CharCount);
                    for (int r = 0; r < rectCount; r++)
                    {
                        if (PdfiumNative.FPDFText_GetRect(textPage, r, out double left, out double top, out double right, out double bottom) == 0)
                            continue;

                        if (PdfiumNative.FPDF_PageToDevice(page, 0, 0, pixelWidth, pixelHeight, normalizedRotation, left, top, out int dx1, out int dy1) == 0)
                            continue;
                        if (PdfiumNative.FPDF_PageToDevice(page, 0, 0, pixelWidth, pixelHeight, normalizedRotation, right, bottom, out int dx2, out int dy2) == 0)
                            continue;

                        double x = Math.Min(dx1, dx2) / safeDpi;
                        double y = Math.Min(dy1, dy2) / safeDpi;
                        double w = Math.Max(2.0, Math.Abs(dx2 - dx1) / safeDpi);
                        double h = Math.Max(2.0, Math.Abs(dy2 - dy1) / safeDpi);

                        rects.Add((match, new Rect(x, y, w, h)));
                    }
                }
            }
            finally
            {
                if (textPage != IntPtr.Zero)
                    PdfiumNative.FPDFText_ClosePage(textPage);
                PdfiumNative.FPDF_ClosePage(page);
            }
        }

        return rects;
    }

    // --- Selección de texto y enlaces clicables ---

    /// <summary>
    /// Detecta si existe un enlace (página interna o URL externa) en el punto dado (en DIPs de la imagen).
    /// </summary>
    public PdfLinkTarget? HitTestLink(int pageIndex, Point dipPoint, double zoom, double dpiScale, int rotationSteps)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        if (!TryComputePixelGeometry(pageIndex, zoom, dpiScale, rotationSteps, out int pixelW, out int pixelH, out int normRot, out double safeDpi))
            return null;

        int devX = (int)Math.Round(dipPoint.X * safeDpi);
        int devY = (int)Math.Round(dipPoint.Y * safeDpi);

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
            if (page == IntPtr.Zero)
                return null;

            try
            {
                if (PdfiumNative.FPDF_DeviceToPage(page, 0, 0, pixelW, pixelH, normRot, devX, devY, out double pageX, out double pageY) == 0)
                    return null;

                IntPtr link = PdfiumNative.FPDFLink_GetLinkAtPoint(page, pageX, pageY);
                if (link == IntPtr.Zero)
                    return null;

                IntPtr dest = PdfiumNative.FPDFLink_GetDest(_documentHandle, link);
                if (dest != IntPtr.Zero)
                {
                    int targetPage = PdfiumNative.FPDFDest_GetDestPageIndex(_documentHandle, dest);
                    if (targetPage >= 0 && targetPage < PageCount)
                        return new PdfLinkTarget(targetPage, null);
                }

                IntPtr action = PdfiumNative.FPDFLink_GetAction(link);
                if (action == IntPtr.Zero)
                    return null;

                uint actionType = PdfiumNative.FPDFAction_GetType(action);
                if (actionType == PdfiumNative.ActionTypeGoTo)
                {
                    IntPtr actionDest = PdfiumNative.FPDFAction_GetDest(_documentHandle, action);
                    if (actionDest != IntPtr.Zero)
                    {
                        int targetPage = PdfiumNative.FPDFDest_GetDestPageIndex(_documentHandle, actionDest);
                        if (targetPage >= 0 && targetPage < PageCount)
                            return new PdfLinkTarget(targetPage, null);
                    }
                }
                else if (actionType == PdfiumNative.ActionTypeUri)
                {
                    uint len = PdfiumNative.FPDFAction_GetURIPath(_documentHandle, action, null, 0);
                    if (len > 1)
                    {
                        byte[] buf = new byte[len];
                        PdfiumNative.FPDFAction_GetURIPath(_documentHandle, action, buf, len);
                        string uri = Encoding.UTF8.GetString(buf, 0, (int)len - 1).Trim();
                        if (!string.IsNullOrWhiteSpace(uri))
                            return new PdfLinkTarget(null, uri);
                    }
                }

                return null;
            }
            finally
            {
                PdfiumNative.FPDF_ClosePage(page);
            }
        }
    }

    /// <summary>
    /// Devuelve el índice de carácter más cercano al punto dado (en DIPs), o -1 si no hay texto cerca.
    /// </summary>
    public int HitTestCharIndex(int pageIndex, Point dipPoint, double zoom, double dpiScale, int rotationSteps, double tolerancePts = 10.0)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        if (!TryComputePixelGeometry(pageIndex, zoom, dpiScale, rotationSteps, out int pixelW, out int pixelH, out int normRot, out double safeDpi))
            return -1;

        int devX = (int)Math.Round(dipPoint.X * safeDpi);
        int devY = (int)Math.Round(dipPoint.Y * safeDpi);

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
            if (page == IntPtr.Zero)
                return -1;

            IntPtr textPage = IntPtr.Zero;
            try
            {
                if (PdfiumNative.FPDF_DeviceToPage(page, 0, 0, pixelW, pixelH, normRot, devX, devY, out double pageX, out double pageY) == 0)
                    return -1;

                textPage = PdfiumNative.FPDFText_LoadPage(page);
                if (textPage == IntPtr.Zero)
                    return -1;

                int idx = PdfiumNative.FPDFText_GetCharIndexAtPos(textPage, pageX, pageY, tolerancePts, tolerancePts);
                return idx >= 0 ? idx : -1;
            }
            finally
            {
                if (textPage != IntPtr.Zero)
                    PdfiumNative.FPDFText_ClosePage(textPage);
                PdfiumNative.FPDF_ClosePage(page);
            }
        }
    }

    /// <summary>
    /// Expande un índice de carácter a los límites de la palabra completa (para doble clic).
    /// </summary>
    public (int StartIndex, int Count) GetWordBoundsAt(int pageIndex, int charIndex)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
            if (page == IntPtr.Zero)
                return (charIndex, 1);

            IntPtr textPage = IntPtr.Zero;
            try
            {
                textPage = PdfiumNative.FPDFText_LoadPage(page);
                if (textPage == IntPtr.Zero)
                    return (charIndex, 1);

                int total = PdfiumNative.FPDFText_CountChars(textPage);
                if (charIndex < 0 || charIndex >= total)
                    return (0, 0);

                static bool IsWordChar(uint u) => u <= 0xFFFF && (char.IsLetterOrDigit((char)u) || (char)u == '_');

                if (!IsWordChar(PdfiumNative.FPDFText_GetUnicode(textPage, charIndex)))
                    return (charIndex, 1);

                int start = charIndex;
                while (start > 0 && IsWordChar(PdfiumNative.FPDFText_GetUnicode(textPage, start - 1)))
                    start--;

                int end = charIndex;
                while (end + 1 < total && IsWordChar(PdfiumNative.FPDFText_GetUnicode(textPage, end + 1)))
                    end++;

                return (start, end - start + 1);
            }
            finally
            {
                if (textPage != IntPtr.Zero)
                    PdfiumNative.FPDFText_ClosePage(textPage);
                PdfiumNative.FPDF_ClosePage(page);
            }
        }
    }

    /// <summary>
    /// Devuelve los rectángulos de selección (en DIPs) para un rango de caracteres.
    /// </summary>
    public List<Rect> GetTextRangeRects(int pageIndex, int startCharIndex, int charCount, double zoom, double dpiScale, int rotationSteps)
    {
        if (startCharIndex < 0 || charCount <= 0)
            return [];

        var match = new PdfSearchMatch(pageIndex, startCharIndex, charCount);
        return GetHighlightRects(pageIndex, [match], zoom, dpiScale, rotationSteps)
            .Select(r => r.DipRect)
            .ToList();
    }

    /// <summary>
    /// Extrae el texto Unicode de un rango de caracteres en la página indicada.
    /// </summary>
    public string GetTextRange(int pageIndex, int startCharIndex, int charCount)
    {
        ThrowIfDisposed();
        ValidatePageIndex(pageIndex);

        if (startCharIndex < 0 || charCount <= 0)
            return string.Empty;

        lock (PdfEngine.SyncRoot)
        {
            ThrowIfDisposed();
            IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
            if (page == IntPtr.Zero)
                return string.Empty;

            IntPtr textPage = IntPtr.Zero;
            try
            {
                textPage = PdfiumNative.FPDFText_LoadPage(page);
                if (textPage == IntPtr.Zero)
                    return string.Empty;

                ushort[] buffer = new ushort[charCount + 2];
                int written = PdfiumNative.FPDFText_GetText(textPage, startCharIndex, charCount, buffer);
                if (written <= 1)
                    return string.Empty;

                int actualLen = Math.Min(written - 1, buffer.Length);
                var sb = new StringBuilder(actualLen);
                for (int i = 0; i < actualLen; i++)
                {
                    char c = (char)buffer[i];
                    if (c != '\0')
                        sb.Append(c);
                }

                return sb.ToString();
            }
            finally
            {
                if (textPage != IntPtr.Zero)
                    PdfiumNative.FPDFText_ClosePage(textPage);
                PdfiumNative.FPDF_ClosePage(page);
            }
        }
    }

    private bool TryComputePixelGeometry(
        int pageIndex,
        double zoom,
        double dpiScale,
        int rotationSteps,
        out int pixelWidth,
        out int pixelHeight,
        out int normalizedRotation,
        out double safeDpi)
    {
        normalizedRotation = ((rotationSteps % 4) + 4) % 4;
        var (widthPts, heightPts) = GetPageSize(pageIndex);

        safeDpi = Math.Max(1.0, dpiScale);
        double dipScale = (96.0 / 72.0) * Math.Clamp(zoom, 0.1, 8.0);
        double pixelScale = dipScale * safeDpi;

        bool swapAxes = normalizedRotation is 1 or 3;
        pixelWidth = Math.Max(1, (int)Math.Round((swapAxes ? heightPts : widthPts) * pixelScale));
        pixelHeight = Math.Max(1, (int)Math.Round((swapAxes ? widthPts : heightPts) * pixelScale));
        return pixelWidth > 0 && pixelHeight > 0;
    }

    private unsafe BitmapSource RenderBitmapInternal(
        int pageIndex,
        int pixelWidth,
        int pixelHeight,
        int rotation,
        double dpi,
        int flags,
        ReadingTheme theme = ReadingTheme.Light)
    {
        int stride = pixelWidth * 4;
        int byteLength = stride * pixelHeight;

        // Reservamos memoria nativa directa (0 bytes en el Large Object Heap de .NET, liberada al instante)
        IntPtr nativeBuffer = Marshal.AllocHGlobal(byteLength);

        try
        {
            lock (PdfEngine.SyncRoot)
            {
                ThrowIfDisposed();

                IntPtr page = PdfiumNative.FPDF_LoadPage(_documentHandle, pageIndex);
                if (page == IntPtr.Zero)
                    throw new InvalidOperationException($"No se pudo cargar la página {pageIndex + 1}.");

                IntPtr fpdfBitmap = IntPtr.Zero;
                try
                {
                    fpdfBitmap = PdfiumNative.FPDFBitmap_CreateEx(
                        pixelWidth,
                        pixelHeight,
                        PdfiumNative.BitmapFormatBgra,
                        nativeBuffer,
                        stride);

                    if (fpdfBitmap == IntPtr.Zero)
                        throw new InvalidOperationException("No se pudo crear el buffer de renderizado.");

                    PdfiumNative.FPDFBitmap_FillRect(fpdfBitmap, 0, 0, pixelWidth, pixelHeight, 0xFFFFFFFF);
                    PdfiumNative.FPDF_RenderPageBitmap(fpdfBitmap, page, 0, 0, pixelWidth, pixelHeight, rotation, flags);
                }
                finally
                {
                    if (fpdfBitmap != IntPtr.Zero)
                        PdfiumNative.FPDFBitmap_Destroy(fpdfBitmap);

                    PdfiumNative.FPDF_ClosePage(page);
                }
            }

            if (theme != ReadingTheme.Light)
            {
                ApplyPageColorFilter((byte*)nativeBuffer, byteLength, theme);
            }

            var bitmapSource = BitmapSource.Create(
                pixelWidth,
                pixelHeight,
                dpi,
                dpi,
                PixelFormats.Bgra32,
                null,
                nativeBuffer,
                byteLength,
                stride);

            bitmapSource.Freeze();
            return bitmapSource;
        }
        finally
        {
            Marshal.FreeHGlobal(nativeBuffer);
        }
    }

    private static unsafe void ApplyPageColorFilter(byte* bgraPixels, int byteLength, ReadingTheme theme)
    {
        if (theme == ReadingTheme.Sepia)
        {
            // Papel cálido tipo libro (BGRA32)
            for (int i = 0; i < byteLength; i += 4)
            {
                bgraPixels[i] = (byte)((bgraPixels[i] * 210) >> 8);         // B
                bgraPixels[i + 1] = (byte)((bgraPixels[i + 1] * 238) >> 8); // G
                bgraPixels[i + 2] = (byte)((bgraPixels[i + 2] * 250) >> 8); // R
            }
        }
        else if (theme == ReadingTheme.Dark)
        {
            // Inversión nocturna suave: blanco -> gris oscuro (#202228), negro -> gris claro (#E4E7EE)
            for (int i = 0; i < byteLength; i += 4)
            {
                bgraPixels[i] = (byte)(36 + (((255 - bgraPixels[i]) * 202) >> 8));         // B
                bgraPixels[i + 1] = (byte)(31 + (((255 - bgraPixels[i + 1]) * 200) >> 8)); // G
                bgraPixels[i + 2] = (byte)(28 + (((255 - bgraPixels[i + 2]) * 200) >> 8)); // R
            }
        }
    }

    private void ValidatePageIndex(int pageIndex)
    {
        if (pageIndex < 0 || pageIndex >= PageCount)
            throw new ArgumentOutOfRangeException(nameof(pageIndex), $"La página debe estar entre 1 y {PageCount}.");
    }

    private void ThrowIfDisposed()
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
    }

    public void Dispose()
    {
        if (_disposed)
            return;

        lock (PdfEngine.SyncRoot)
        {
            if (_documentHandle != IntPtr.Zero)
            {
                PdfiumNative.FPDF_CloseDocument(_documentHandle);
                _documentHandle = IntPtr.Zero;
            }

            _disposed = true;
        }
    }
}
