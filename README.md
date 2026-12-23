# NiroPDF C Native (Nivel 4 — Pulido de lectura y estudio)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad completa con **NiroPDF v1.0.3**, con **vista individual por defecto**, **vista doble página (Libro)** y **vista vertical continua** (`Ctrl+M`), **recorte automático de márgenes blancos** (`Ctrl+Shift+C`), **panel lateral con filtro de índice y resultados con contexto**, renderizado **atómico sin barrido** (`fz_display_list` + doble buffer auto-liberado), **tooltips nativos**, **restauración de pestañas**, **impresión nativa** (`Ctrl+P`), interfaz bilingüe **ES / EN** y consumo mínimo en un solo `.exe` portable de **4.71 MB**.

## Novedades de lectura y estudio (Fase 4)
- **Filtro instantáneo en el Índice (`Filtrar índice...`):** caja de búsqueda tolerante a tildes (respetando `ñ`) encima del árbol de marcadores; mantiene coincidencias y ancestros, expande resultados automáticamente y resulta ideal para libros con miles de marcadores (p. ej. 2,570 nodos).
- **Pestaña `Resultados` en el panel lateral (`≡` en búsqueda flotante):** lista virtualizada owner-draw que solo dibuja las filas visibles, muestra número de página + fragmento de contexto real con la coincidencia resaltada y salta directamente al hacer clic (liberando memoria al cerrar la búsqueda).
- **Vista Doble Página / Libro (`Ctrl+M` y menú contextual):** ciclo de 3 modos (**Individual** por defecto → **Libro (2 páginas)** → **Continuo**), avanzando de dos en dos con teclado/rueda/botones y con soporte completo de selección de texto, enlaces y búsqueda.
- **Recorte automático de márgenes blancos (`Ctrl+Shift+C` y menú contextual):** usa `fz_new_bbox_device` de forma no destructiva (caché de 2 páginas, 0 RAM extra) para recortar bordes blancos vacíos y maximizar el tamaño del texto, alineando exactamente selección, enlaces y resaltados.

## Características completas
- **Binario único portable** (`build/niropdf.exe`, **4.71 MB** con icono `perrito.ico` y manifest ComCtl32 v6 PerMonitorV2 embebidos), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`, `/utf-8`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase` (WinHTTP y UxTheme se cargan dinámicamente solo cuando se necesitan).
- **Heap privado destruible (`HeapCreate`/`HeapDestroy`)** para MuPDF + doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` + `HeapCompact` + `EmptyWorkingSet`.
- **Renderizado por bandas de 64 px** sobre un único `DIBSection` BGRA32 reutilizable + `fz_display_list` + `fz_store` de **512 KB**.
- **Barra de búsqueda flotante moderna (`Ctrl+F`, `F3`/`Shift+F3`, `Aa`):** tarjeta redondeada flotante top-right con lupa vectorial, placeholder, botones pill con hover real, **búsqueda viva con debounce (260 ms)** e in-process tolerante a tildes (`á/é/í/ó/ú/ü`) respetando `ñ`.
- **Chrome moderno fiel a NiroPDF v1.0.3:** toolbar con separadores y nombre de archivo a la derecha, barra inferior con línea de progreso (2 px), píldora de página (`◄ [pág] / total ►`), dimensiones en **mm**, **% leído**, zoom, rotación, RAM y cronómetro de sesión; `DarkMode_Explorer` para scrollbars/TreeView y barra de título DWM adaptable.
- **Pantalla de Inicio con scroll y progreso de lectura completo:** bienvenida (`v2.0.0 Native C`, **`Asociar .pdf`**, **`↻ Buscar actualizaciones`**, **`Continuar:`**), **Documentos recientes** (`history.json` con barra de progreso, píldora `Pág. X / Y · %`, fecha relativa, `✕` individual y **`Limpiar historial`**) y **Sesiones de lectura** (`sessions.json` con estado, PDF vinculado, tiempo hoy + acumulado y barra de progreso).
- **Tres modos de vista** (`settings.json`): **Individual** (defecto), **Libro (2 páginas)** y **Continuo** (`Ctrl+M`), más **recorte automático de márgenes blancos** (`Ctrl+Shift+C`).
- **Pestañas múltiples** (hibernación total con `HeapDestroy` + restauración de sesión `open_tabs.json`), **Apéndices en ventana flotante** (`Ctrl+Shift+A`, doble buffer, `Fijar`), **Panel lateral** (`F12`/`Ctrl+B`: Índice filtrable + Miniaturas LRU-16 + Resultados con contexto), **Temas Claro / Sepia / Oscuro** (filtros **SSE2**), selección/copiado (`Ctrl+C`), enlaces clicables, historial de saltos (`Alt+←/→`), rotación (`Ctrl+L`/`R`), pantalla completa (`F11`).
- **Empaquetado:** instalador Inno Setup (`installer/NiroPdfNative.iss`), ZIP portable (`scripts/package_portable.ps1`) y compilación automática en GitHub Actions (`.github/workflows/build.yml`).
- **Calidad y seguridad:** arquitectura modular (`main.c`, `home_ui.c`, `search_overlay.c`, `print_pdf.c`, `i18n.c`, `bench.c`, `ui_chrome.c`), **impresión nativa (`Ctrl+P`)**, **interfaz bilingüe ES / EN (`Ctrl+Shift+L` o botón en Inicio)**, instancia única (`WM_COPYDATA`), soporte de **PDFs protegidos con contraseña**, suite `--selftest` verificada con **AddressSanitizer** (`scripts/run_tests.ps1`), autodetección de Visual Studio vía `vswhere.exe`, mitigaciones MSVC (`/GS`, `/guard:cf`, `/DYNAMICBASE`, `/NXCOMPAT`, `/HIGHENTROPYVA`, `/CETCOMPAT`) y licencia **AGPL-3.0** (`LICENSE`, `THIRD_PARTY_NOTICES.md`).

> **Nota sobre Windows SmartScreen:** Al no contar con certificado comercial de firma de código, Windows puede mostrar un aviso de *editor desconocido* al ejecutar el `.exe` descargado. Puedes hacer clic derecho en el archivo → *Propiedades* → **Desbloquear**, o pulsar *Más información → Ejecutar de todas formas*.

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, 22,602 objetos xref, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`) | Hito 5 | **Fase 4 (Libro + Auto-Crop + Snippets)** |
| :--- | :---: | :---: | :---: |
| **Tamaño del `.exe`** | ~8 MB (+ .NET 10) | 4.52 MB | **4.71 MB** (standalone) |
| **Render p.1 (Claro)** | — | 2.86 ms | **3.00 ms** |
| **Render p.2501 (Claro / Sepia / Oscuro)** | — | 11.6 / 11.5 / 10.3 ms | **11.41 / 11.30 / 11.77 ms** |
| **Continuo p.2501 (Claro)** | — | 12.38 ms | **10.43 ms** |
| **MuPDF heap `Live` / `Peak`** | — | 1.48 MB / 8.56 MB | **1.48 MB / 8.56 MB** |
| **RAM reposo (incl. DC offscreen 3 MB)** | ~150 MB | 0.07 MB WS\* / 9.10 MB Priv | **0.08 MB WS\* / 8.70 MB Priv** |
| **Tiempo al 1.er resultado / Total (`jesus`)** | — | 1,888 ms / 7,573 ms | **2,224 ms / 9,173 ms** |
| **PICO TOTAL buscando `"jesus"` (+2,360 snippets)** | **~260 MB** | 8.03 MB WS\* / 13.01 MB Priv | **8.56 MB WS\* / 14.67 MB Priv** |
| **RAM TOTAL tras finalizar búsqueda** | **~260 MB (no baja)** | 0.07 MB WS\* / 12.86 MB Priv | **0.08 MB WS\* / 13.77 MB Priv** |

*\*Nota: `EmptyWorkingSet` solicita a Windows liberar las páginas frías del Working Set; los **Private Bytes** (`9.10 MB` reposo / `13.01 MB` pico) reflejan la memoria realmente comprometida por el proceso.*

## Compilación y empaquetado
```powershell
powershell -ExecutionPolicy Bypass -File scripts/fetch_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_mupdf.ps1
powershell -ExecutionPolicy Bypass -File scripts/build_app.ps1
powershell -ExecutionPolicy Bypass -File scripts/package_portable.ps1
```

## Licencia
Enlaza **MuPDF 1.28.7** bajo licencia **AGPLv3**.
