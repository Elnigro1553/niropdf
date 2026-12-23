$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$benchDir = Join-Path $root "bench"
New-Item -ItemType Directory -Path $benchDir -Force | Out-Null
$outPdf = Join-Path $benchDir "biblia_4096.pdf"

$pageCount = 4096
Write-Host "Generating $pageCount-page Spanish Bible-style PDF at $outPdf..."

$fs = [System.IO.File]::Open($outPdf, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
$enc = [System.Text.Encoding]::GetEncoding(28591) # Windows-1252 / WinAnsiEncoding
$offsets = New-Object 'System.Collections.Generic.List[long]'

function Write-PdfBytes([byte[]]$b) { $fs.Write($b, 0, $b.Length) }
function Write-PdfStr([string]$s) { $b = $enc.GetBytes($s); $fs.Write($b, 0, $b.Length) }
function Mark-Obj() { $offsets.Add($fs.Position) }

Write-PdfStr "%PDF-1.4`n"
$binMarker = [byte[]]@(0x25, 0xE2, 0xE3, 0xCF, 0xD3, 0x0A)
Write-PdfBytes $binMarker

# Obj 1: Catalog
Mark-Obj
Write-PdfStr "1 0 obj`n<< /Type /Catalog /Pages 2 0 R >>`nendobj`n"

# Obj 2: Pages (placeholder kids written after we know page object ids)
$kids = New-Object System.Text.StringBuilder
for ($i = 0; $i -lt $pageCount; $i++) {
    $pageObjId = 4 + ($i * 2)
    [void]$kids.Append("$pageObjId 0 R ")
}
Mark-Obj
Write-PdfStr "2 0 obj`n<< /Type /Pages /Count $pageCount /Kids [ $($kids.ToString())] >>`nendobj`n"

# Obj 3: Standard Helvetica with WinAnsiEncoding (supports Spanish accents & ñ)
Mark-Obj
Write-PdfStr "3 0 obj`n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>`nendobj`n"

# Template paragraphs (~2400 chars per page, mixed Jesús / Jesus across all pages)
$lines = @(
    "1 En el principio era el Verbo, y el Verbo estaba con Dios, y el Verbo era Dios.",
    "2 Este estaba en el principio con Dios. Todas las cosas por medio de el fueron hechas.",
    "3 En el estaba la vida, y la vida era la luz de los hombres en toda la tierra.",
    "4 Y la luz resplandece en las tinieblas, y las tinieblas no prevalecieron contra ella.",
    "5 Vino entonces Jesus a Galilea predicando el evangelio del reino y diciendo palabras de paz.",
    "6 Muchos se reunian junto al mar para escuchar las ensenanzas de Jesús sobre el amor y la fe.",
    "7 Porque de tal manera amo Dios al mundo, que ha dado a su Hijo unigenito para salvacion.",
    "8 Respondiendo Jesús les dijo: Yo soy el camino, la verdad y la vida; nadie viene sino por mi.",
    "9 Bienaventurados los pacificadores, porque ellos seran llamados hijos de Dios en verdad.",
    "10 Subiendo al monte, se sento, y vinieron a el sus discipulos con corazon humilde.",
    "11 Y abriendo su boca les ensenaba sobre la misericordia, la justicia y la esperanza eterna.",
    "12 Vosotros sois la luz del mundo; una ciudad asentada sobre un monte no se puede esconder.",
    "13 Cuando Jesus entro en la ciudad, las multitudes salieron con alegria para saludarlo.",
    "14 Escucharon tambien el relato antiguo sobre la creacion, la sabiduria y la fidelidad.",
    "15 Ningun hombre puede servir a dos senores, sino buscar primero la verdad y la rectitud.",
    "16 Pedid, y se os dara; buscad, y hallareis; llamad, y se os abrira la puerta correcta.",
    "17 Entonces Jesús tomo el pan, dio gracias y lo repartio entre todos los que estaban alli.",
    "18 Y hubo gran calma despues de la tormenta, y todos se maravillaron en silencio.",
    "19 El que escucha estas palabras y las pone en practica sera como el hombre prudente.",
    "20 Permaneced en la paz y en la paciencia, caminando cada dia con firmeza y gratitud.",
    "21 Mirad las aves del cielo, que no siembran ni siegan, y sin embargo son alimentadas.",
    "22 Porque donde este vuestro tesoro, alli estara tambien vuestro corazon cada manana.",
    "23 Y andando por el camino, Jesus conversaba con la gente sencilla de los pueblos cercanos.",
    "24 Los profetas hablaron desde antiguo acerca del tiempo de consuelo y renovacion.",
    "25 Todo arbol bueno da buenos frutos, y el arbol malo no puede dar frutos verdaderos.",
    "26 La sabiduria es mas preciosa que las piedras finas, y todos sus senderos son paz.",
    "27 Guardad vuestro corazon sobre toda cosa guardada, porque de el mana la vida entera.",
    "28 Al caer la tarde regresaron todos comentando las maravillas vistas durante el dia.",
    "29 Confia con todo tu corazon y no te apoyes solamente en tu propia prudencia humana.",
    "30 La palabra de Jesús permanecera para siempre aunque pasen los cielos y la tierra."
)

# Pre-build compressed content stream bytes per page variation
for ($i = 0; $i -lt $pageCount; $i++) {
    $pageObjId = 4 + ($i * 2)
    $contentObjId = $pageObjId + 1

    $sb = New-Object System.Text.StringBuilder 3072
    [void]$sb.Append("BT /F1 9 Tf 48 748 Td 12 TL`n")
    [void]$sb.Append("(Libro Sagrado - Pagina $($i + 1) de $pageCount - Capitulo $(($i % 150) + 1)) Tj T* T*`n")

    $start = $i % $lines.Count
    for ($l = 0; $l -lt 42; $l++) {
        $text = $lines[($start + $l) % $lines.Count]
        # Only include "Jesus/Jesús" on every 3rd page for realistic ~1365-2700 occurrences, or always on varied lines
        if ($l -eq 4 -and ($i % 2 -eq 1)) {
            $text = "5 Caminaban juntos hacia el oriente hablando sobre las obras del maestro."
        }
        [void]$sb.Append("($text) Tj T*`n")
    }
    [void]$sb.Append("ET`n")

    $rawBytes = $enc.GetBytes($sb.ToString())
    $ms = New-Object System.IO.MemoryStream
    # zlib header (78 9C) + deflate + adler32 (simplified: raw uncompressed is fine, but deflate makes file ~5MB realistic)
    # Use ZLibStream available in .NET 10 / or check fallback
    $zStream = $null
    try {
        $zStream = New-Object System.IO.Compression.ZLibStream($ms, [System.IO.Compression.CompressionLevel]::Fastest, $true)
        $zStream.Write($rawBytes, 0, $rawBytes.Length)
        $zStream.Dispose()
        $streamBytes = $ms.ToArray()
        $filter = "/Filter /FlateDecode "
    } catch {
        $streamBytes = $rawBytes
        $filter = ""
    } finally {
        $ms.Dispose()
    }

    Mark-Obj
    Write-PdfStr "$pageObjId 0 obj`n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents $contentObjId 0 R >>`nendobj`n"

    Mark-Obj
    Write-PdfStr "$contentObjId 0 obj`n<< ${filter}/Length $($streamBytes.Length) >>`nstream`n"
    Write-PdfBytes $streamBytes
    Write-PdfStr "`nendstream`nendobj`n"
}

$xrefPos = $fs.Position
$objTotal = $offsets.Count + 1
Write-PdfStr "xref`n0 $objTotal`n"
Write-PdfStr "0000000000 65535 f `n"
foreach ($off in $offsets) {
    Write-PdfStr ("{0:D10} 00000 n `n" -f $off)
}
Write-PdfStr "trailer`n<< /Size $objTotal /Root 1 0 R >>`nstartxref`n$xrefPos`n%%EOF`n"
$fs.Dispose()

$sizeMb = [Math]::Round((Get-Item $outPdf).Length / 1MB, 2)
Write-Host "Generated $outPdf ($sizeMb MB, $pageCount pages)"
