namespace LectorPdf.Core.Pdf;

/// <summary>
/// Gestiona el ciclo de vida global del motor nativo PDFium y su sincronización.
/// </summary>
public static class PdfEngine
{
    private static bool _initialized;

    /// <summary>
    /// PDFium no es thread-safe; todas las llamadas nativas deben usar este candado.
    /// </summary>
    internal static object SyncRoot { get; } = new();

    public static void Initialize()
    {
        lock (SyncRoot)
        {
            if (_initialized)
                return;

            PdfiumNative.FPDF_InitLibrary();
            _initialized = true;
        }
    }

    public static void Shutdown()
    {
        lock (SyncRoot)
        {
            if (!_initialized)
                return;

            PdfiumNative.FPDF_DestroyLibrary();
            _initialized = false;
        }
    }
}
