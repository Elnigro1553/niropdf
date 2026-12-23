# NiroPDF C Native (Nivel 4 — Hito 4: Modernización Visual + Paridad 100% v1.0.3)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad completa con **NiroPDF v1.0.3**, con **vista individual por defecto**, **vista vertical continua deslizante** opcional (`Ctrl+M`), barra de búsqueda flotante moderna y pantalla de Inicio con progreso de lectura completo, en un solo `.exe` portable de **4.51 MB**.

## Características completas
- **Binario único portable** (`build/niropdf.exe`, **4.51 MB** con icono `perrito.ico` y manifest ComCtl32 v6 PerMonitorV2 embebidos), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`, `/utf-8`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase` (WinHTTP y UxTheme se cargan dinámicamente solo cuando se necesitan).
- **Heap privado destruible (`HeapCreate`/`HeapDestroy`)** para MuPDF + doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` + `HeapCompact`.
- **Renderizado por bandas de 64 px** sobre un único `DIBSection` BGRA32 reutilizable + `fz_store` de **1 MB**.
- **Barra de búsqueda flotante moderna (`Ctrl+F`, `F3`/`Shift+F3`, `Aa`):**
  - Tarjeta redondeada flotante en la esquina superior derecha del viewport con icono lupa vectorial, placeholder, botones pill con hover real y **búsqueda viva con debounce (260 ms)**.
  - Comparte el mismo `PdfEngineState` in-process (sin proceso extra ni segunda copia del `xref`), tolerante a tildes (`á/é/í/ó/ú/ü`) respetando `ñ`.
  - Purga `pdf_clear_xref`/`fz_empty_store`/`fz_purge_glyph_cache` cada 32 páginas y cede inmediatamente si la UI pinta o navega.
- **Chrome moderno fiel a NiroPDF v1.0.3:**
  - Toolbar superior con separadores sutiles, hover real en todos los botones y nombre del archivo alineado a la derecha.
  - Barra de estado inferior con **línea de progreso de lectura (2 px)**, píldora de página (`◄ [pág] / total ►`), dimensiones físicas en **mm**, **% leído**, zoom, rotación, RAM y cronómetro de sesión.
  - Scrollbars y `TreeView` con tema oscuro nativo (`DarkMode_Explorer`) y barra de título DWM adaptable en Claro / Sepia / Oscuro.
  - Diálogos de **Apéndices** y **Sesiones** completamente estilizados con inputs planos redondeados y botones con hover.
- **Pantalla de Inicio con scroll y progreso de lectura completo:**
  - Tarjeta de bienvenida con `v2.0.0 Native C`, botón **`↻ Buscar actualizaciones`** (GitHub bajo demanda con WinHTTP dinámico) y botón **`Continuar: <archivo> (Pág. X / Y · %)`**.
  - **Documentos recientes** (`history.json`) con **barra de progreso visual**, píldora `Pág. X / Y · %`, **fecha relativa** (`Hoy, HH:mm`, `Ayer, HH:mm`, `d mmm yyyy`), borrado individual (`✕`) y **`Limpiar historial`**.
  - **Sesiones de lectura** (`sessions.json`) con badge de estado (`● En curso` / `⏸ Pausada` / `✓ Completada`), PDF vinculado, tiempo de hoy + acumulado, barra de progreso y cronómetro interactivo en la barra inferior.
- **Dos modos de vista** (`%LocalAppData%\LectorPdf\settings.json`): **Individual** (defecto) y **Continuo** (`Ctrl+M`).
- **Pestañas múltiples** (hibernación total con `HeapDestroy`), hover en pestañas y botón `×`.
- **Apéndices en ventana flotante (`Ctrl+Shift+A` / clic derecho):** acceso directo cuando hay 1 apéndice, submenú cuando hay varios, `Enter`/`Esc` en cuadro de página, zoom porcentual (`Ancho (120%)`) y botón **`Fijar`** (`Topmost`).
- **Panel lateral colapsable y redimensionable (`F12` / `Ctrl+B`):** **Índice** (`SysTreeView32` con mensaje `"Este documento no contiene índice."` cuando está vacío) + **Miniaturas** virtualizadas owner-draw (caché LRU de 16 `HBITMAP`).
- **Temas Claro / Sepia / Oscuro** (filtros **SSE2**), selección/copiado (`Ctrl+C`), enlaces clicables, historial de saltos (`Alt+←/→`), rotación (`Ctrl+L`/`R`), pantalla completa (`F11`).
- **Empaquetado:** instalador Inno Setup (`installer/NiroPdfNative.iss`) y ZIP portable (`scripts/package_portable.ps1`).

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, 22,602 objetos xref, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`) | Hito 2 (Worker) | Hito 3 (Opción A In-Process) | **Hito 4 (UI Moderna + Paridad 100%)** |
| :--- | :---: | :---: | :---: | :---: |
| **Tamaño del `.exe`** | ~8 MB (+ .NET 10) | 4.19 MB | 4.49 MB | **4.51 MB** (standalone) |
| **MuPDF heap `Live` tras abrir / tras buscar** | — | — | 1.48 MB / 1.48 MB | **1.48 MB / 1.48 MB** *(pico 8.56 MB)* |
| **RAM reposo (incl. DC offscreen 3 MB)** | ~150 MB | 23.97 MB WS / 18.86 MB Priv | 14.04 MB WS / 8.41 MB Priv | **14.06 MB WS / 8.39 MB Priv** |
| **Tiempo al 1.er resultado (`jesus`)** | — | 1,711 ms | 1,700.75 ms | **2,535.82 ms** |
| **Tiempo total (2,360 matches / 4,266 págs)** | — | 6,588 ms | 6,859.17 ms | **9,873.53 ms** |
| **PICO TOTAL buscando `"jesus"`** | **~260 MB** | **~50.9 MB WS / ~40.5 MB Priv** | **18.47 MB WS / 13.29 MB Priv** | **19.96 MB WS / 14.38 MB Priv** |
| **RAM TOTAL tras finalizar búsqueda** | **~260 MB (no baja)** | 24.09 MB WS / 18.94 MB Priv | 18.72 MB WS / 12.97 MB Priv | **17.59 MB WS / 11.90 MB Priv** |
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
