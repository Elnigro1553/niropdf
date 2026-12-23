# NiroPDF C Native (Nivel 4 — Hito 3 completo)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad completa con **NiroPDF v1.0.3**, con **vista individual por defecto** y **vista vertical continua deslizante** opcional (`Ctrl+M`), en un solo `.exe` portable de **4.49 MB**.

## Características completas
- **Binario único portable** (`build/niropdf.exe`, **4.49 MB** con icono `perrito.ico` embebido), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`, `/utf-8`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase`.
- **Heap privado destruible (`HeapCreate`/`HeapDestroy`)** para MuPDF + doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` + `HeapCompact`.
- **Renderizado por bandas de 64 px** sobre un único `DIBSection` BGRA32 reutilizable + `fz_store` de **1 MB**.
- **Búsqueda in-process con prioridad UI (Opción A, `Ctrl+F`, `F3`/`Shift+F3`, `Aa`):**
  - Comparte el mismo `PdfEngineState` (sin proceso extra ni segunda copia del `xref`).
  - Tolerante a tildes (`á/é/í/ó/ú/ü`) respetando `ñ`.
  - Purga `pdf_clear_xref`/`fz_empty_store`/`fz_purge_glyph_cache` cada 32 páginas y cede inmediatamente si la UI pinta o navega.
- **Dos modos de vista** (`%LocalAppData%\LectorPdf\settings.json`): **Individual** (defecto) y **Continuo** (`Ctrl+M`).
- **Pestañas múltiples** (hibernación total con `HeapDestroy`), pantalla de **Inicio** con **documentos recientes** (`history.json`) y **sesiones de lectura** (`sessions.json`).
- **Apéndices en ventana flotante (`Ctrl+Shift+A` / clic derecho):** comparte el mismo `PdfEngineState` (0 MB extra de documento), botón **`Fijar`** encima (`Topmost`), selector desplegable, zoom, persistencia en `appendices.json`.
- **Sesiones de lectura programadas con cronómetro:** barra de progreso diaria en Inicio, botón **`Sesiones`** y cronómetro interactivo en la barra de estado inferior (`⏸`/`▶` y `■`).
- **Panel lateral colapsable y redimensionable (`F12` / `Ctrl+B`):** **Índice** (`SysTreeView32`) + **Miniaturas** virtualizadas owner-draw (caché LRU de 16 `HBITMAP`).
- **Temas Claro / Sepia / Oscuro** (filtros **SSE2** + barra de título DWM adaptable), selección/copiado (`Ctrl+C`), enlaces clicables, historial de saltos (`Alt+←/→`), rotación (`Ctrl+L`/`R`), pantalla completa (`F11`).
- **Empaquetado:** instalador Inno Setup (`installer/NiroPdfNative.iss`) y ZIP portable (`scripts/package_portable.ps1`).

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, 22,602 objetos xref, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`) | Hito 2 (Worker) | Hito 2.1 (Worker + `HeapDestroy`) | **Hito 3 (Opción A In-Process)** |
| :--- | :---: | :---: | :---: | :---: |
| **Tamaño del `.exe`** | ~8 MB (+ .NET 10) | 4.19 MB | 4.45 MB | **4.49 MB** (standalone) |
| **MuPDF heap `Live` tras abrir / tras buscar** | — | — | 1.48 MB | **1.48 MB / 1.48 MB** *(pico 8.56 MB)* |
| **RAM reposo (incl. DC offscreen 3 MB)** | ~150 MB | 23.97 MB WS / 18.86 MB Priv | 13.96 MB WS / 8.37 MB Priv | **14.04 MB WS / 8.41 MB Priv** |
| **Tiempo al 1.er resultado (`jesus`)** | — | 1,711 ms | 3,597 ms | **1,700.75 ms** |
| **Tiempo total (2,360 matches / 4,266 págs)** | — | 6,588 ms | 16,815 ms | **6,859.17 ms** |
| **PICO TOTAL buscando `"jesus"`** | **~260 MB** | **~50.9 MB WS / ~40.5 MB Priv** | **35.39 MB WS / 24.76 MB Priv** | **18.47 MB WS / 13.29 MB Priv** |
| **RAM TOTAL tras finalizar búsqueda** | **~260 MB (no baja)** | 24.09 MB WS / 18.94 MB Priv | 14.16 MB WS / 8.52 MB Priv | **18.72 MB WS / 12.97 MB Priv** |
| **Array de 2,360 matches** | Objetos en heap | 46.09 KB | 46.09 KB | **46.09 KB** (`2,360 × 20 bytes`) |
| **Array viewport 4,266 págs** | — | 49.99 KB | 49.99 KB | **49.99 KB** (`4,266 × 12 bytes`) |

## Compilación y empaquetado
```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_app.ps1
powershell -ExecutionPolicy Bypass -File scripts/package_portable.ps1
```

## Licencia
Enlaza **MuPDF 1.28.7** bajo licencia **AGPLv3**.
