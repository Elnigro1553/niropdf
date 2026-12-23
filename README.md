# NiroPDF C Native (Nivel 4 — Hito 2.1)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad de visor con **NiroPDF v1.0.3**, con **vista individual por defecto** y **vista vertical continua deslizante** opcional (`Ctrl+M`).

## Características implementadas (Hito 2.1)
- **Binario único portable** (`build/niropdf.exe`, **4.45 MB** con icono `perrito.ico` embebido), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`, `/utf-8`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase`.
- **Heap privado destruible (`HeapCreate`/`HeapDestroy`)** para MuPDF + doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` + `HeapCompact`.
- **Renderizado por bandas de 64 px** sobre un único `DIBSection` BGRA32 reutilizable + `fz_store` de **1 MB** (UI) / **512 KB** (worker).
- **Dos modos de vista** (`%LocalAppData%\LectorPdf\settings.json`): **Individual** (defecto) y **Continuo** (`Ctrl+M`).
- **Interfaz Win32 pulida** (UTF-8 limpio, sin esquinas blancas en botones redondeados, cajas de texto planas de 1 px, barra de título DWM adaptable a Claro/Sepia/Oscuro, icono `perrito.ico`).
- **Pestañas múltiples** (hibernación total con `HeapDestroy` al cambiar/cerrar pestaña), pantalla de **Inicio** con recientes (`history.json`), panel lateral **Índice + Miniaturas** (`F12`/`Ctrl+B`, LRU 16 `HBITMAP`), selección/copiado (`Ctrl+C`), enlaces, historial (`Alt+←/→`), rotación (`Ctrl+L`/`R`), pantalla completa (`F11`) y búsqueda con *worker* efímero (`Ctrl+F`).

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, 22,602 objetos xref, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`) | Hito 2 (sin `pdf_clear_xref`) | **Hito 2.1 (`HeapDestroy` + `pdf_clear_xref` + bandas 64px)** |
| :--- | :---: | :---: | :---: |
| **MuPDF heap `Live` tras abrir + Índice** | — | — | **1.48 MB** *(Peak 8.56 MB)* |
| **RAM tras abrir + 2,570 marcadores** | ~150 MB | 21.01 MB WS / 16.45 MB Priv | **13.57 MB WS / 8.71 MB Priv** |
| **RAM reposo (incl. DC offscreen 3 MB)** | ~150 MB | 23.97 MB WS / 18.86 MB Priv | **13.96 MB WS / 8.37 MB Priv** *(~5.4 MB reales sin DC)* |
| **RAM UI durante búsqueda** | ~260 MB | 24.10 MB WS / 19.02 MB Priv | **14.16 MB WS / 8.60 MB Priv** |
| **Worker Peak (proceso efímero)** | — | 26.79 MB WS / 21.52 MB Priv | **21.23 MB WS / 16.16 MB Priv** |
| **Pico combinado (UI + Worker)** | ~260 MB | ~50.9 MB WS / ~40.5 MB Priv | **35.39 MB WS / 24.76 MB Priv** |
| **RAM UI tras buscar `"jesus"`** | ~260 MB (no baja) | 24.09 MB WS / 18.94 MB Priv | **14.16 MB WS / 8.52 MB Priv** |
| **Tiempo 1.er resultado / Total (2,360 matches)** | — | 1,711 ms / 6,588 ms | **3,597 ms / 16,815 ms** *(trade-off por reciclar cada 128 págs)* |

## Compilación
```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_app.ps1
```

## Licencia
Enlaza **MuPDF 1.28.7** bajo licencia **AGPLv3**.
