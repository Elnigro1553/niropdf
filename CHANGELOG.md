# Historial de cambios

Todos los cambios relevantes de **NiroPDF Native C** (basado en la referencia de diseño de `Elnigro1553/niropdf`).

## [2.1.0] — 2026-12-23

### Lectura y estudio
- **Filtro instantáneo en el Índice:** caja de búsqueda tolerante a tildes (respetando `ñ`) sobre el árbol de marcadores con debounce de 140 ms, conservación de ancestros y auto-expansión (hasta 250 nodos).
- **Pestaña `Resultados` en el panel lateral:** lista virtualizada *owner-draw* accesible desde el botón `≡` de la búsqueda flotante, con número de página, `#N` y fragmento de contexto real (`SearchSnippet`) resaltado; libera la memoria al cerrar la búsqueda manteniendo `SearchMatch` en 20 bytes.
- **Vista Doble Página / Libro (`VIEW_TWO_PAGE`):** ciclo de 3 modos con `Ctrl+M` (**Individual** por defecto → **Libro** → **Continuo**), navegación de dos en dos y soporte de selección, enlaces y búsqueda en ambas páginas.
- **Recorte automático de márgenes blancos (`Ctrl+Shift+C`):** usa `fz_new_bbox_device` de forma no destructiva con margen de seguridad de 10 pt, caché de 2 páginas y alineación exacta de selección, enlaces y resaltados. Persistido en `settings.json` (`AutoCrop`).

### Productividad, impresión e idiomas
- **Impresión nativa (`Ctrl+P`):** módulo `src/print_pdf.c` con renderizado por bandas de 256 px limitado a 300 DPI para evitar picos de RAM en impresoras de alta resolución.
- **Interfaz bilingüe ES / EN (`Ctrl+Shift+L` o botón en Inicio):** autodetección del idioma de Windows, persistencia en `settings.json`, fechas relativas localizadas y reemplazo de los últimos textos fijos en español.
- **Instancia única (`WM_COPYDATA`):** abrir un PDF adicional lo envía como nueva pestaña a la ventana ya abierta.
- **PDFs protegidos con contraseña:** soporte completo con diálogo modal adaptable al tema activo (`pdf_engine_open_ex` + `ui_prompt_password`).

### Arquitectura, calidad y versionado
- **Refactor modular:** separación de `src/main.c` en `src/home_ui.c`, `src/search_overlay.c`, `src/print_pdf.c`, `src/i18n.c` y `src/bench.c`.
- **Versionado unificado (`src/version.h`):** recurso Windows `VS_VERSION_INFO` embebido en `src/app.rc`, manifiesto (`2.1.0.0`), instalador Inno Setup (`2.1.0`), `updater.c` y salidas de `--selftest` / `--bench`.
- **Suite `--selftest` + AddressSanitizer (`scripts/run_tests.ps1`):** **26/26** comprobaciones en verde tanto en ASAN como en Release (JSON corrupto, 4,096 páginas, PDFs vacíos/truncados, búsqueda con tildes/ñ, snippets, doble página, auto-crop y cifrado AES-128).
- **Seguridad y compilación:** detección automática de Visual Studio vía `vswhere.exe`, endurecimiento MSVC (`/GS`, `/guard:cf`, `/DYNAMICBASE`, `/NXCOMPAT`, `/HIGHENTROPYVA`, `/CETCOMPAT`), flujo `.github/workflows/build.yml`, licencia `LICENSE` (GNU AGPL-3.0) y `THIRD_PARTY_NOTICES.md`.
- **Limpieza:** eliminados identificadores obsoletos de la antigua barra de búsqueda en `src/main.c`.

## [2.0.0] — 2026-12-22

### Reescritura nativa en C puro (C17) + MuPDF 1.28.7 *stripped*
- Binario único portable (~4.52 MB) con CRT estático (`/MT`, `/LTCG`) y únicamente **7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`).
- Heap privado destruible (`HeapCreate`/`HeapDestroy`) para MuPDF, `fz_store` limitado a **512 KB**, doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` y `EmptyWorkingSet`.
- Renderizado atómico sin barrido mediante `fz_display_list` temporal por página + bandas de 64 px + doble buffer de viewport auto-liberado tras 1.2 s.
- Paridad completa con NiroPDF v1.0.3: pestañas múltiples hibernables + restauración (`open_tabs.json`), pantalla de Inicio con progreso y sesiones (`history.json`, `sessions.json`), apéndices flotantes (`Ctrl+Shift+A`), panel lateral (Índice + Miniaturas LRU-16), búsqueda flotante viva (debounce 260 ms), temas Claro/Sepia/Oscuro con filtros **SSE2**, tooltips nativos y asociación `.pdf` en `HKCU`.
- Instalador Inno Setup (`installer/NiroPdfNative.iss`) y script de empaquetado portable (`scripts/package_portable.ps1`).
