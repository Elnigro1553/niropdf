# NiroPDF C Native (Nivel 4 — Hito 2)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad de visor con **NiroPDF v1.0.3**, con **vista individual por defecto** y **vista vertical continua deslizante** opcional (`Ctrl+M`).

## Características implementadas (Hito 2)
- **Binario único portable** (`build/niropdf.exe`, **4.19 MB**), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase`.
- **Dos modos de vista** (persistidos en `%LocalAppData%\LectorPdf\settings.json`):
  - **Individual (por defecto):** exactamente como NiroPDF v1.0.3 (`PageDown`/`Right`/`Space` y rueda al borde inferior/superior).
  - **Continuo deslizante vertical:** virtualizado (12 bytes/página = **49.99 KB** para 4,266 páginas), búsqueda binaria `O(log N)` y placeholders durante `SB_THUMBTRACK`.
- **Renderizado por bandas horizontales de 128 px** sobre un único `DIBSection` BGRA32 reutilizable (cero copia intermedia) + `fz_store` limitado a **2 MB** + fallback a fuentes del sistema Windows.
- **Temas Claro / Sepia / Oscuro** (paleta idéntica a `ThemeManager.cs` de NiroPDF v1.0.3 + filtros SSE2 + barra de título oscura DWM).
- **Pestañas múltiples** (`Inicio` fija + hibernación total de pestañas inactivas = 0 RAM + cierre con `×`, clic central o `Ctrl+W`).
- **Pantalla de Inicio** con `Abrir PDF`, `Continuar` y **documentos recientes** compatibles con `%LocalAppData%\LectorPdf\history.json`.
- **Panel lateral colapsable y redimensionable (`F12` / `Ctrl+B`):**
  - **Índice** (`SysTreeView32` cargado solo al abrir el panel).
  - **Miniaturas** virtualizadas owner-draw con caché LRU de máximo 16 `HBITMAP` (se liberan al cerrar el panel o cambiar a Índice).
- **Selección y copiado de texto (`Ctrl+C`), doble clic palabra, enlaces clicables internos/externos, historial de saltos (`Alt+←/→` y `XBUTTON1/2`), rotación (`Ctrl+L`/`R`), zoom (`Ctrl+0/1/2/+/-`), pantalla completa (`F11`) y menú contextual.**
- **Búsqueda con proceso *worker* efímero (`Ctrl+F`, `F3`/`Shift+F3`, `Aa`):** tolerante a tildes (`á/é/í/ó/ú/ü`) respetando `ñ`; recicla el documento cada 512 páginas, vacía `fz_store` cada 64 y hace `ExitProcess(0)` al terminar.

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`, ref.) | **NiroPDF C Native Hito 2 (medido)** |
| :--- | :---: | :---: |
| **Tamaño de `niropdf.exe`** | ~8 MB (+ .NET 10) | **4.19 MB** (standalone) |
| **Páginas / tamaño PDF** | 4,266 (40.06 MB) | **4,266 (40.06 MB)** |
| **Tiempo de apertura** | — | **60.65 ms** |
| **Carga de Índice (2,570 nodos)** | — | **29.22 ms** |
| **Render Individual p.1 (Claro)** | — | **3.01 ms** |
| **Render Individual p.2501 (Claro / Sepia / Oscuro)** | — | **14.95 ms / 15.82 ms / 14.84 ms** |
| **Render Continuo p.2501 (Claro)** | — | **13.80 ms** |
| **RAM arranque** | — | **6.08 MB WS** / **1.43 MB Private** |
| **RAM tras abrir + Índice** | ~150 MB | **21.01 MB WS** / **16.45 MB Private** |
| **RAM tras render p.1** | ~150 MB | **22.34 MB WS** / **17.07 MB Private** |
| **RAM reposo (trimmed, incl. DC 3 MB)** | ~150 MB | **23.97 MB WS** / **18.86 MB Private** |
| **Coincidencias `"jesus"`** | — | **2,360** |
| **Tiempo al 1.er resultado** | — | **1,711.52 ms** |
| **Tiempo total de escaneo (4,266 págs)** | — | **6,587.63 ms** |
| **Pico RAM UI durante búsqueda** | ~260 MB | **24.10 MB WS** / **19.02 MB Private** *(+0.13 MB)* |
| **Pico RAM Worker efímero** | — | **26.79 MB WS** / **21.52 MB Private** |
| **RAM UI tras finalizar búsqueda** | ~260 MB (no baja) | **24.09 MB WS** / **18.94 MB Private** |
| **Array de 2,360 matches** | Objetos en heap | **46.09 KB** (`2,360 × 20 bytes`) |
| **Array viewport 4,266 págs** | — | **49.99 KB** (`4,266 × 12 bytes`) |

## Compilación
```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_app.ps1
```

## Licencia
Este proyecto enlaza **MuPDF 1.28.7** bajo licencia **AGPLv3**.
