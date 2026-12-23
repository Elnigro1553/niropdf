# NiroPDF C Native (Nivel 4 — Hito 1)

Prototipo nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR, sin formatos secundarios).

## Características implementadas (Hito 1)
- **Binario único portable** (`build/niropdf.exe`, **4.13 MB**), enlace CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`).
- **Solo 6 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase`.
- **Scroll vertical continuo virtualizado** ([src/viewport.c](src/viewport.c)): solo 12 bytes por página (**48 KB** para 4,096 páginas), búsqueda binaria `O(log N)` y placeholders durante `SB_THUMBTRACK`.
- **Renderizado por bandas horizontales de 128 px** ([src/pdf_engine.c](src/pdf_engine.c)) sobre un único `DIBSection` BGRA32 reutilizable (sin copia intermedia) + `fz_store` limitado a **2 MB**.
- **Fallback de fuentes del sistema Windows** (`win_load_system_font` / CJK).
- **Temas Claro / Sepia / Oscuro** con filtros **SSE2** directos en memoria de banda.
- **Proceso *worker* efímero para búsqueda** ([src/search_worker.c](src/search_worker.c) + [src/search_ipc.c](src/search_ipc.c)):
  - Tolerante a tildes en vocales (`á/é/í/ó/ú/ü`), respeta `ñ`.
  - Recicla el documento de MuPDF cada 512 páginas y vacía el `fz_store` cada 64 páginas.
  - Envía structs compactos `SearchMatch` de **20 bytes** por pipe binario (`--search-worker`) y hace `ExitProcess(0)` al terminar, devolviendo el 100% de su RAM a Windows.
- **Barra de estado con RAM en vivo** (`Working Set` y `Private Usage`).

## Benchmark real (4,096 páginas, `biblia_4096.pdf`, búsqueda `"jesus"`)

| Métrica | Resultado medido |
| :--- | :---: |
| Tamaño de `niropdf.exe` | **4.13 MB** (todo incluido) |
| Páginas | **4,096** (16.94 MB en disco) |
| Tiempo de apertura | **35.86 ms** |
| Render p.1 (Claro) | **11.08 ms** |
| Render p.2501 (Claro) | **12.57 ms** |
| Render p.2501 (Oscuro SSE2) | **9.34 ms** |
| RAM arranque | **6.07 MB WS** / **1.41 MB Private** |
| RAM tras abrir 4,096 págs | **11.19 MB WS** / **6.32 MB Private** |
| RAM tras render p.1 | **13.65 MB WS** / **8.67 MB Private** |
| RAM reposo tras render p.2501 | **17.50 MB WS** / **13.32 MB Private** |
| Coincidencias `"jesus"` (con/sin tilde) | **39,733** |
| Tiempo al 1.er resultado | **44.87 ms** |
| Tiempo total de escaneo (4,096 págs) | **3,985.21 ms** |
| Pico RAM UI durante búsqueda | **17.58 MB WS** / **13.40 MB Private** |
| Pico RAM Worker efímero | **15.00 MB WS** / **9.55 MB Private** |
| RAM UI tras finalizar búsqueda | **16.82 MB WS** / **12.95 MB Private** |
| Array de 39,733 matches | **776.04 KB** (`20 bytes × match`) |
| Array viewport 4,096 págs | **48.00 KB** (`12 bytes × página`) |

*(Nota: el benchmark usa un `HBITMAP` offscreen de 1024×768×4 (~3 MB) para medir el render sin ventana visible).*

## Compilación
```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_app.ps1
```

## Licencia
Este prototipo enlaza **MuPDF 1.28.7** bajo licencia **AGPLv3**.
