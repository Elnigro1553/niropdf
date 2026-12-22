using System.Runtime.InteropServices;

namespace LectorPdf.Core.Pdf;

/// <summary>
/// Enlaces P/Invoke directos a pdfium.dll (nativo, sin dependencias externas).
/// Todas las llamadas deben sincronizarse mediante <see cref="PdfEngine.SyncRoot"/>.
/// </summary>
internal static class PdfiumNative
{
    private const string DllName = "pdfium";

    public const int BitmapFormatBgra = 4;        // FPDFBitmap_BGRA (coincide con PixelFormats.Bgra32 en WPF)
    public const int RenderFlagAnnotations = 0x01; // FPDF_ANNOT
    public const int RenderFlagLcdText = 0x02;     // FPDF_LCD_TEXT
    public const uint ActionTypeGoTo = 1;          // PDFACTION_GOTO
    public const uint ActionTypeUri = 3;           // PDFACTION_URI
    public const uint SearchFlagMatchCase = 0x01;  // FPDF_MATCHCASE

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDF_InitLibrary();

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDF_DestroyLibrary();

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDF_LoadDocument(
        [MarshalAs(UnmanagedType.LPUTF8Str)] string filePath,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? password);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDF_CloseDocument(IntPtr document);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern uint FPDF_GetLastError();

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDF_GetPageCount(IntPtr document);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDF_GetPageSizeByIndex(
        IntPtr document,
        int pageIndex,
        out double width,
        out double height);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDF_LoadPage(IntPtr document, int pageIndex);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDF_ClosePage(IntPtr page);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFBitmap_CreateEx(
        int width,
        int height,
        int format,
        IntPtr firstScan,
        int stride);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDFBitmap_FillRect(
        IntPtr bitmap,
        int left,
        int top,
        int width,
        int height,
        uint color);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDF_RenderPageBitmap(
        IntPtr bitmap,
        IntPtr page,
        int startX,
        int startY,
        int sizeX,
        int sizeY,
        int rotate,
        int flags);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDFBitmap_Destroy(IntPtr bitmap);

    // --- Índice / Marcadores (Bookmarks / Outline) ---

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFBookmark_GetFirstChild(IntPtr document, IntPtr bookmark);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFBookmark_GetNextSibling(IntPtr document, IntPtr bookmark);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern uint FPDFBookmark_GetTitle(IntPtr bookmark, byte[]? buffer, uint buflen);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFBookmark_GetDest(IntPtr document, IntPtr bookmark);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFBookmark_GetAction(IntPtr bookmark);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern uint FPDFAction_GetType(IntPtr action);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFAction_GetDest(IntPtr document, IntPtr action);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFDest_GetDestPageIndex(IntPtr document, IntPtr dest);

    // --- Enlaces clicables (FPDFLink / URI) ---

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFLink_GetLinkAtPoint(IntPtr page, double x, double y);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFLink_GetDest(IntPtr document, IntPtr link);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFLink_GetAction(IntPtr link);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern uint FPDFAction_GetURIPath(
        IntPtr document,
        IntPtr action,
        byte[]? buffer,
        uint buflen);

    // --- Texto y búsqueda (FPDFText) ---

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDF_DeviceToPage(
        IntPtr page,
        int startX,
        int startY,
        int sizeX,
        int sizeY,
        int rotate,
        int deviceX,
        int deviceY,
        out double pageX,
        out double pageY);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDF_PageToDevice(
        IntPtr page,
        int startX,
        int startY,
        int sizeX,
        int sizeY,
        int rotate,
        double pageX,
        double pageY,
        out int deviceX,
        out int deviceY);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFText_LoadPage(IntPtr page);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDFText_ClosePage(IntPtr textPage);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_CountChars(IntPtr textPage);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern uint FPDFText_GetUnicode(IntPtr textPage, int index);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_GetText(
        IntPtr textPage,
        int startIndex,
        int count,
        [Out] ushort[] result);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_GetCharIndexAtPos(
        IntPtr textPage,
        double x,
        double y,
        double xTolerance,
        double yTolerance);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern IntPtr FPDFText_FindStart(
        IntPtr textPage,
        [MarshalAs(UnmanagedType.LPWStr)] string findWhat,
        uint flags,
        int startIndex);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_FindNext(IntPtr searchHandle);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_GetSchResultIndex(IntPtr searchHandle);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_GetSchCount(IntPtr searchHandle);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern void FPDFText_FindClose(IntPtr searchHandle);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_CountRects(IntPtr textPage, int startIndex, int count);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    public static extern int FPDFText_GetRect(
        IntPtr textPage,
        int rectIndex,
        out double left,
        out double top,
        out double right,
        out double bottom);

    public static string DescribeLastError(uint errorCode) => errorCode switch
    {
        0 => "Sin error.",
        1 => "Error desconocido al abrir el archivo PDF.",
        2 => "No se encontró el archivo o no se pudo leer.",
        3 => "El archivo no es un PDF válido o está dañado.",
        4 => "El PDF está protegido con contraseña.",
        5 => "Esquema de seguridad no compatible.",
        6 => "No se encontró la página solicitada.",
        _ => $"Error de PDFium (código {errorCode})."
    };
}
