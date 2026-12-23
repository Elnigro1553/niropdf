# NiroPDF C Native (Nivel 4 — Hito 5: DisplayList + Doble Buffer Atómico + Bloque B & C)

Lector de PDF nativo en **C puro (C17)** + **Win32 GDI** + **MuPDF 1.28.7 *stripped*** (solo PDF, sin fuentes Noto/CJK embebidas, sin JavaScript, sin OCR ni formatos secundarios). Paridad completa con **NiroPDF v1.0.3**, con **vista individual por defecto**, **vista vertical continua deslizante** opcional (`Ctrl+M`), renderizado **atómico sin barrido** (`fz_display_list` + doble buffer auto-liberado), **tooltips nativos**, **restauración de pestañas**, **asociación `.pdf` integrada** y consumo mínimo en un solo `.exe` portable de **4.52 MB**.

## Novedades del Hito 5
- **Cero barrido / parpadeo arriba-abajo al cambiar tema o bajar rápido:**
  - Cada página visible se compila **una sola vez** a una `fz_display_list` temporal (evitando re-parsear el PDF 12 veces por frame al pintar bandas de 64 px) → **×3.5–4.5 más rápido**.
  - **Doble buffer atómico de viewport** (ventana principal y `AppendixWindow`): todo el frame se pinta fuera de pantalla y se vuelca con **1 solo `BitBlt`**. En la ventana principal se **auto-libera tras 1.2 s de inactividad** (`0 KB` extra en reposo).
- **Bloque B (más eficiencia de RAM):** `fz_store` reducido a **512 KB**, purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` cada **12 páginas** en búsqueda y `EmptyWorkingSet` al recortar memoria / cada 128 páginas escaneadas.
- **Bloque C (pulido diario):**
  - **Tooltips nativos con atajos** en toda la toolbar, navegación de páginas y búsqueda flotante.
  - **Restauración automática de pestañas abiertas** (`%LocalAppData%\LectorPdf\open_tabs.json`): solo la pestaña activa se carga en RAM (las demás quedan hibernadas a 0 MB).
  - **Botón `Asociar .pdf`** en la pantalla de Inicio (registro en `HKCU` sin requerir administrador ni instalador) + opción de abrir *Aplicaciones predeterminadas* de Windows.

## Características completas
- **Binario único portable** (`build/niropdf.exe`, **4.52 MB** con icono `perrito.ico` y manifest ComCtl32 v6 PerMonitorV2 embebidos), CRT estático (`/MT`, `/LTCG`, `/OPT:REF`, `/OPT:ICF`, `/utf-8`).
- **Solo 7 DLLs nativas de Windows** (`KERNEL32`, `USER32`, `GDI32`, `COMDLG32`, `COMCTL32`, `SHELL32`, `ADVAPI32`) — cero `.NET`, cero `VCRUNTIME`, cero `ucrtbase` (WinHTTP y UxTheme se cargan dinámicamente solo cuando se necesitan).
- **Heap privado destruible (`HeapCreate`/`HeapDestroy`)** para MuPDF + doble purga `pdf_clear_xref` + `fz_empty_store` + `fz_purge_glyph_cache` + `HeapCompact` + `EmptyWorkingSet`.
- **Renderizado por bandas de 64 px** sobre un único `DIBSection` BGRA32 reutilizable + `fz_display_list` + `fz_store` de **512 KB**.
- **Barra de búsqueda flotante moderna (`Ctrl+F`, `F3`/`Shift+F3`, `Aa`):** tarjeta redondeada flotante top-right con lupa vectorial, placeholder, botones pill con hover real, **búsqueda viva con debounce (260 ms)** e in-process tolerante a tildes (`á/é/í/ó/ú/ü`) respetando `ñ`.
- **Chrome moderno fiel a NiroPDF v1.0.3:** toolbar con separadores y nombre de archivo a la derecha, barra inferior con línea de progreso (2 px), píldora de página (`◄ [pág] / total ►`), dimensiones en **mm**, **% leído**, zoom, rotación, RAM y cronómetro de sesión; `DarkMode_Explorer` para scrollbars/TreeView y barra de título DWM adaptable.
- **Pantalla de Inicio con scroll y progreso de lectura completo:** bienvenida (`v2.0.0 Native C`, **`Asociar .pdf`**, **`↻ Buscar actualizaciones`**, **`Continuar:`**), **Documentos recientes** (`history.json` con barra de progreso, píldora `Pág. X / Y · %`, fecha relativa, `✕` individual y **`Limpiar historial`**) y **Sesiones de lectura** (`sessions.json` con estado, PDF vinculado, tiempo hoy + acumulado y barra de progreso).
- **Dos modos de vista** (`settings.json`): **Individual** (defecto) y **Continuo** (`Ctrl+M`).
- **Pestañas múltiples** (hibernación total con `HeapDestroy` + restauración de sesión `open_tabs.json`), **Apéndices en ventana flotante** (`Ctrl+Shift+A`, doble buffer, `Fijar`), **Panel lateral** (`F12`/`Ctrl+B`, Índice + Miniaturas LRU-16), **Temas Claro / Sepia / Oscuro** (filtros **SSE2**), selección/copiado (`Ctrl+C`), enlaces clicables, historial de saltos (`Alt+←/→`), rotación (`Ctrl+L`/`R`), pantalla completa (`F11`).
- **Empaquetado:** instalador Inno Setup (`installer/NiroPdfNative.iss`), ZIP portable (`scripts/package_portable.ps1`) y compilación automática en GitHub Actions (`.github/workflows/build.yml`).
- **Calidad y seguridad:** arquitectura modular (`main.c`, `home_ui.c`, `search_overlay.c`, `print_pdf.c`, `i18n.c`, `bench.c`, `ui_chrome.c`), **impresión nativa (`Ctrl+P`)**, **interfaz bilingüe ES / EN (`Ctrl+Shift+L` o botón en Inicio)**, instancia única (`WM_COPYDATA`), soporte de **PDFs protegidos con contraseña**, suite `--selftest` verificada con **AddressSanitizer** (`scripts/run_tests.ps1`), autodetección de Visual Studio vía `vswhere.exe`, mitigaciones MSVC (`/GS`, `/guard:cf`, `/DYNAMICBASE`, `/NXCOMPAT`, `/HIGHENTROPYVA`, `/CETCOMPAT`) y licencia **AGPL-3.0** (`LICENSE`, `THIRD_PARTY_NOTICES.md`).

> **Nota sobre Windows SmartScreen:** Al no contar con certificado comercial de firma de código, Windows puede mostrar un aviso de *editor desconocido* al ejecutar el `.exe` descargado. Puedes hacer clic derecho en el archivo → *Propiedades* → **Desbloquear**, o pulsar *Más información → Ejecutar de todas formas*.

## Benchmark real — `83800_spa_merged.pdf` (4,266 páginas, 40.06 MB, 22,602 objetos xref, búsqueda `"jesus"`)

| Métrica | NiroPDF WPF (`v1.0.3`) | Hito 4 | **Hito 5 (`DisplayList` + `EmptyWorkingSet`)** |
| :--- | :---: | :---: | :---: |
| **Tamaño del `.exe`** | ~8 MB (+ .NET 10) | 4.51 MB | **4.52 MB** (standalone) |
| **Render p.1 (Claro)** | — | 9.94 ms | **2.86 ms** *(×3.5)* |
| **Render p.2501 (Claro / Sepia / Oscuro)** | — | 52.3 / 40.9 / 36.1 ms | **11.6 / 11.5 / 10.3 ms** *(×3.5–4.5)* |
| **Continuo p.2501 (Claro)** | — | 31.33 ms | **12.38 ms** *(×2.5)* |
| **MuPDF heap `Live` / `Peak`** | — | 1.48 MB / 8.56 MB | **1.48 MB / 8.56 MB** |
| **RAM reposo (incl. DC offscreen 3 MB)** | ~150 MB | 14.06 MB WS / 8.39 MB Priv | **0.07 MB WS\* / 9.10 MB Priv** |
| **Tiempo al 1.er resultado / Total (`jesus`)** | — | 2,536 ms / 9,874 ms | **1,888 ms / 7,573 ms** |
| **PICO TOTAL buscando `"jesus"`** | **~260 MB** | 19.96 MB WS / 14.38 MB Priv | **8.03 MB WS\* / 13.01 MB Priv** |
| **RAM TOTAL tras finalizar búsqueda** | **~260 MB (no baja)** | 17.59 MB WS / 11.90 MB Priv | **0.07 MB WS\* / 12.86 MB Priv** |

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
