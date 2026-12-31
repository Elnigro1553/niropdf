# Historial de cambios

Todos los cambios relevantes de **NiroPDF Native C** (basado en la referencia de diseño de `Elnigro1553/niropdf`).

## [4.1.8] — 2026-12-27 (`main` y `exp/v4` en `nonnezzz/niropdf`)

### Corregido
- **Miniaturas del panel lateral en Modo Oscuro inteligente (`engine_interact.c`, `fallback_client.c/.h`, `fallback_worker.c`):**
  - En páginas nativas, `pdf_engine_render_thumbnail` ahora comprueba `eng_is_dark_page_slice` antes de invertir, evitando que las portadas oscuras se muestren en blanco en la miniatura.
  - En páginas *fallback* (`JPXDecode`/`DeviceCMYK`/`/BM /Multiply`), `fallback_client_render_thumb_ex` envía `smart_dark` en el bit 8 de `req.c`; `FB_CMD_RENDER_THUMB` aplica `SmartDarkDev` con `ctm` en `fz_run_display_list` y etiquetado diferido `sdd_apply_tags` tras `fz_close_device`, además de comprobar `is_dark_page_bgra`.
- **Estado preciso y limpieza interna en Configuración (`settings_ui.c/.h`, `app_internal.h`, `app_window.c`, `app_chrome.c`, `app_commands.c`, `i18n.c/.h`):**
  - Nuevo indicador `update_checked_once` en `AppState`: muestra **`Sin comprobar` / `Not checked`** en lugar de `Al día` cuando aún no se ha ejecutado ninguna comprobación de actualizaciones.
  - Extraído `rebuild_viewport_after_crop` en `app_commands.c` para compartirlo entre `app_toggle_auto_crop` y `app_apply_settings`, eliminando el doble toggle y la doble escritura de `settings.json`.
- **Benchmark de memoria tras búsqueda (`bench_cli.c`):** mide y reporta explícitamente `After Search (list live)` antes de llamar a `search_client_clear(sc)` y medir `TOTAL After Search` con la barra cerrada.

### Mejorado
- **Auto-actualización (`updater.c/.h`, `app_window.c`, `i18n.c/.h`):**
  - Limpieza automática al arrancar de carpetas temporales huérfanas `%TEMP%\niro_update_*` (excluyendo el PID actual y procesos vivos).
  - Si `tar.exe` excede el tiempo de espera (30 s), se termina explícitamente con `TerminateProcess`.
  - Nuevo indicador `is_repair` cuando faltan o están desfasados los binarios acompañantes de la misma versión, mostrando un diálogo de reparación dedicado en ES/EN.
  - Extracción de notas de la versión (`body` del JSON de GitHub, truncadas a ~300 caracteres con `…` y limpieza UTF-8 segura) añadidas al diálogo de confirmación de actualización. Todos los enlaces permanecen apuntando a `Elnigro1553/niropdf`.
- **Pruebas de regresión (`selftest_fuzz.c`):** 3 nuevas comprobaciones (limpieza de `%TEMP%\niro_update_*` huérfanos, miniatura de portada oscura y miniatura *fallback* con foto `64×64` bajo `/BM /Multiply`). **74/74 `[PASS]`** verificados en ASAN y Release (`niropdf.exe` **1.59 MB**, 7 DLLs).
- Versionado unificado **`4.1.8` / `4.1.8.0`** en `src/version.h`, `src/app.manifest`, `installer/NiroPdfNative.iss`, `app.rc`, `fallback.rc`, `niro_sig.rc`, `README.md` y `CHANGELOG.md`.

## [4.1.0] — 2026-12-27 (`main` y `exp/v4` en `nonnezzz/niropdf`)

### Añadido
- **Ventana centralizada de Configuración (`Ctrl+,`, botón `Configuración` en Inicio y menú contextual):** `src/ui/settings_ui.h` / `src/ui/settings_ui.c` adaptable a los 3 temas (Claro / Sepia / Oscuro). Reúne **Tema**, **Vista predeterminada**, **Idioma** (`Automático` / `Español` / `English`), **Recorte automático**, **Modo Oscuro inteligente**, **Comprobar actualizaciones al iniciar**, estado de versión actual y botón **Buscar actualizaciones**.
- **Chequeo automático silencioso de actualizaciones al iniciar:** campo `AutoCheckUpdates` (activado por defecto) en `settings.json` (`storage_core.c`) + helper unificado `app_save_settings` en `app_commands.c`. No muestra popups si estás al día o sin conexión; si hay versión nueva, la refleja al lado de la versión en Inicio.
- **Pantalla de Inicio simplificada (`home_ui.c` / `i18n.c`):** título limpio **`Niro`** y subtítulo con la versión pura (**`v4.1.0`** o **`v4.1.0 (vX.Y.Z disponible)`** tras chequeo automático), eliminando textos técnicos y `"Native C"` de los avisos de actualización.
- **Pruebas de regresión de Modo Oscuro inteligente (`selftest_fuzz.c`):** valida que las portadas oscuras se mantengan oscuras y que fotos de `64×64` dentro de páginas *fallback* con `/BM /Multiply` conserven su color original (**78/78 `[PASS]`** en ASAN y Release).

### Corregido
- **Modo Oscuro inteligente en portadas oscuras (`engine_cache.c` / `engine_paint.c` / `fallback_worker.c`):** `eng_is_dark_page_slice` / `is_dark_page_bgra` muestrean una cuadrícula `16×16` (0 bytes extra de RAM); si ≥ 75% de la página ya es oscura y ≤ 10% es blanca, se evita invertirla a blanco (corrige la portada p.1 de `83800_spa_merged.pdf`).
- **Modo Oscuro inteligente en `niro_fallback.exe` (`SmartDarkDev`, `fallback_worker.c` / `fallback_client.c`):** transmite `smart_dark` por el bit 17 de `req.b` (sin alterar el tamaño del protocolo IPC) y envuelve `fz_draw_device` con `fz_new_derived_passthrough_device` para registrar rectángulos de imágenes `>= 64×64` (`n >= 3`) — incluidas las 102 imágenes **`JPXDecode` (`ftypjp2`) / `DeviceCMYK`** de `83800_spa_merged.pdf` — y marcarlas `alpha = 254` **de forma diferida tras `fz_close_device`** (evitando que grupos `/BM /Multiply` borren el marcador), respetando además máscaras `SMask`.
- Versionado unificado **`4.1.0` / `4.1.0.0`** en `src/version.h`, `src/app.manifest`, `installer/NiroPdfNative.iss`, `app.rc`, `fallback.rc`, `niro_sig.rc`, `README.md` y `CHANGELOG.md`.

## [4.0.0] — 2026-12-27 (`main` y `exp/v4` en `nonnezzz/niropdf`)

### Hito 1 — Versionado `4.0.0`, auto-updater SHA-256 y correcciones
- Versionado unificado **`4.0.0` / `4.0.0.0`** en `src/version.h`, `src/app.manifest`, `src/plugins/sig/niro_sig.rc` e `installer/NiroPdfNative.iss` (`CloseApplications=yes`, `RestartApplications=yes`).
- **Auto-actualización real (`src/app/updater.c`):** consulta `Elnigro1553/niropdf/releases/latest`, descarga instalador o ZIP portable + `SHA256SUMS.txt` vía `winhttp.dll` dinámico con allowlist estricta de redirecciones HTTPS (`api.github.com`, `github.com`, `objects.githubusercontent.com`, `release-assets.githubusercontent.com`), verifica SHA-256 vía `bcrypt.dll` dinámico, extrae con `tar.exe` y aplica upgrade silencioso o swap portable `apply_update.cmd`. CI genera y publica `SHA256SUMS.txt` en cada tag `v*`.
- Corrección de `/ImageMask false`, offset de scrollbar en `Resultados` (`RESULT_HDR_H_LOGICAL`), reutilización de `scratch`/`tmp` en `pdf_doc.c`, **`Ctrl+G`** compatible con `/PageLabels` (`ii`, `A-4`), toggle `IDM_SMART_DARK` (`SmartDarkMode` en `settings.json`), selector visual de 4 colores en diálogo de notas y filtro en vivo tolerante a tildes en la pestaña `Notas`.

### Hito 2 — Motor `NiroRender v2.5`
- Decodificadores nativos **`LZWDecode`** (`EarlyChange` 1/0, tope 64 MB) y **`CCITTFaxDecode` Grupo 4 (`K=-1`, ITU-T T.6)** (`src/core/pdf/pdf_ccitt.c`).
- Soporte nativo de **`/ImageMask true`** (esténcil de 1 bit en color de relleno respetando `/Decode`) e imágenes **`1/2/4-bit`** (Flate/LZW/CCITT).
- Remates cuadrados (`J=2`), uniones *miter*/*bevel* (`j=0`/`j=2` con límite `M`), tope ampliado de glifos gigantes (`base_px` 1024, bail > 2048), operadores `SC`/`SCN` de trazo y clipping de `Form` XObjects al `/BBox`.

### Hito 3 — Estudio y firmas v2
- **Multi-firma anidada (`pdf_doc.c` + `engine_interact.c`):** recorrido recursivo de `/Kids` (profundidad ≤ 4, hasta 16 firmas), detección de `/Sig` incluso sin `/SigFlags 1`, longitud exacta ASN.1 DER (`0x30` SEQUENCE) y resumen con firmante, estado, `Reason`, `Location` y fecha `M`.
- **Prueba real PKCS#7/CMS en `--selftest`:** genera un certificado autofirmado temporal (vía `crypt32.dll` dinámico y contenedor efímero destruido con `CRYPT_DELETEKEYSET`), firma el PDF en `/Kids` anidado, verifica `NIRO_SIG_UNTRUSTED (1)` y confirma `NIRO_SIG_INVALID (3)` tras modificar 1 byte en `/MediaBox`.
- **Búsqueda en todas las pestañas abiertas (`Ctrl+Shift+F`)**, **vista previa del texto destino** en enlaces internos al pasar el cursor, y **exportación/importación JSON de notas** reutilizando el parser consciente de cadenas de `storage_study.c`.

### Hito 4 — Blindaje, pixel-diff, desacoplamiento UI y fuzzing 112+
- Comando **`--compare-fallback <pdf> <pag>`** (`bench_cli.c`) con verificación automática de MAE y % píxeles con delta > 24 en `--selftest` (p.1 de `83800_spa_merged.pdf`: `MAE = 0.098/255`, `diff>24 = 0.13%`).
- División limpia de `src/ui/app/app_window.c` (de 1,372 → 757 líneas) extrayendo ratón/rueda/teclado a **`src/ui/app/app_input.c`**.
- **Corpus determinista de fuzzing ampliado a 112 PDFs** (36 ataques manuales incluyendo LZW, CCITT G4, ImageMask, ciclos `/Sig /Kids`, Form BBox invertido, `SC`/`SCN`, glifo gigante + 76 mutaciones deterministas) y fuzzing del auto-updater (`JSON`/`hosts`/`SHA-256`).
- **76/76 `[PASS]`** en ASAN y Release; `niropdf.exe` **1.57 MB** (7 DLLs), `niro_fallback.exe` **4.23 MB** (2 DLLs), `niro_sig.dll` **104.5 KB** (2 DLLs).

### Blindaje final del auto-updater (`v4.0.0`)
- **Swap atómico y recuperación ante apagón (`src/app/updater.c`):** `FlushFileBuffers` en `pkg.zip` y `apply_update.cmd`, staging `*.new` con verificación de tamaño (`%%~zA`), respaldo `*.bak`, reintentos de `move /Y` (5×1 s), `:rollback` automático, `chcp 65001` y limpieza/restauración en arranque (`updater_recover_leftovers_in_dir`).
- **`niropdf.exe` como *commit point* final** en `apply_update.cmd` e `installer/NiroPdfNative.iss` (`niro_sig.dll` → `niro_fallback.exe` → `niropdf.exe`), más chequeo dinámico de `VS_VERSION_INFO` vía `version.dll` (`updater_is_install_complete_in_dir`) para detectar y reparar instalaciones mixtas o incompletas.
- **Descarga en *streaming* a disco** (64 KB por bloque + SHA-256 incremental con `bcrypt.dll`), progreso `%` en la barra de estado, cancelación con `Esc`, bloqueo `applying_update` y verificación previa de permisos de escritura en modo portable. Todos los enlaces apuntan a `Elnigro1553/niropdf`.
- Metadatos `VS_VERSION_INFO` de `niro_sig.rc` alineados con `app.rc` y `fallback.rc` (`NiroPDF` / `NiroPDF Native C` / `4.0.0`).

### Fase 4.1 — Desacoplamiento modular y lexer compartido
- División limpia de los 7 archivos monolíticos en módulos pequeños por dominio (`core/pdf/`, `core/render/`, `core/engine/`, `ui/sidebar/`, `ui/app/`, `app/storage/`, `app/tests/`).
- Lexer zero-copy compartido `src/core/pdf/pdf_cs_lexer.h` entre `niro_search.c` y `render_interp.c`; helper unificado `build_snippet_generic` en `search_ipc.c`.

### Fase 4.2 — Motor `NiroRender v2`
- **Paths y scanlines dinámicos** sobre `ft_heap` (sin topes de 4096 vértices / 512 subpaths / 256 cruces; liberados al terminar la página → 0 MB extra en reposo).
- **Máscara real de recorte (`W` / `W*`)** no rectangular bajo demanda (1 byte/px, *fast path* rectangular sin reserva de memoria).
- **Estilo de trazos** (`d` guiones, `J`/`j`/`M`), espacios de color **`Indexed` / `ICCBased` / `Separation`**, **imágenes inline (`BI`/`ID`/`EI`)**, herencia real de `/Resources` (`nr_merge_res`) en `Form` XObjects y `/AP /N`.
- **Modo Oscuro inteligente:** protege fotos a color (`DCTDecode` / RGB ≥ 64×64 px) para no invertirlas a negativo (0 bytes extra en RAM).

### Fase 4.3 — Plataforma de estudio v4
- **Pestaña `Notas`** en el panel lateral (`sidebar_notes.c`): lista virtualizada con 4 colores (`yellow`/`green`/`blue`/`pink`), edición, borrado individual, salto con clic y **Exportar a Markdown (`.md`)** (0 bytes cuando `note_count == 0`).
- **Tooltip al pasar el cursor** sobre resaltados de estudio en la página.
- **Búsqueda v2:** modo **Palabra completa (`W`)** en la barra flotante y resumen de coincidencias/páginas en `Resultados`.
- **Etiquetas reales `/PageLabels`** (romano, decimal con prefijo, alfabético) en barra de estado y título.
- **Captura de región (`Ctrl+Shift+S`):** arrastra un rectángulo para copiarlo como bitmap (`CF_DIB`) al portapapeles.

### Fase 4.4 — Plugin opcional `niro_sig.dll`, `/XFA`, IPC v2, Fuzzing y Gates CI
- **Plugin aislado `niro_sig.dll`** (Crypt32 nativo, cargado dinámicamente con `LoadLibraryW` **solo** cuando el PDF tiene `/Sig` + `/ByteRange`; `niropdf.exe` conserva exactamente **7 DLLs estáticas**).
- **Detección `/XFA`** en el catálogo con aviso no intrusivo de vista estática (0 bytes extra).
- **IPC endurecido v2:** *timeout* RPC de **10 s** con terminación del Job Object si el worker se cuelga, validación estricta de dimensiones y **ACG (`ProcessDynamicCodePolicy`)** en `niro_fallback.exe`.
- **Corpus determinista de fuzzing** (`src/app/tests/selftest_fuzz.c`): 54 PDFs malformados/mutados bajo **ASAN + Release**.
- **Presupuestos automáticos en CI (`scripts/check_gates.ps1`):** valida tamaño ≤ 1.65 MB, exactamente 7 DLLs en `niropdf.exe`, 2 DLLs en `niro_fallback.exe`, presencia de `niro_sig.dll` y techos de RAM.

## [3.0.0] — 2026-12-27 (rama local `exp/nirocore-level5`)

### Estructuración, metadatos y empaquetado
- **Reorganización de `src/` por dominio:** `src/core/` (motor `NiroCore`, render, búsqueda, índice Bloom y geometría), `src/fallback/` (IPC y worker aislado MuPDF), `src/ui/` (interfaz Win32, vistas, pestañas, impresión e i18n) y `src/app/` (búsqueda multi-hilo, almacenamiento JSON, updater y `--selftest`/`--bench`), conservando `common.h`, `version.h`, `app.rc` y `app.manifest` en `src/`.
- **Versionado unificado `3.0.0` / `3.0.0.0`:** actualizado en `src/version.h`, `src/app.manifest`, `src/app.rc`, `installer/NiroPdfNative.iss` y nuevo recurso `src/fallback/fallback.rc` (`VS_VERSION_INFO` embebido en `niro_fallback.exe`).
- **Avisos e empaquetado:** `THIRD_PARTY_NOTICES.md` separado entre componentes de `niropdf.exe` (`FreeType slim`, `zlib`, `libjpeg`) y `niro_fallback.exe` (`MuPDF 1.28.7`, `jbig2dec`, `OpenJPEG`, `URW Base14`); `LICENSE` y `THIRD_PARTY_NOTICES.md` incluidos tanto en el ZIP portable (`scripts/package_portable.ps1`) como en `installer/NiroPdfNative.iss`.
- **Scripts de compilación:** `scripts/build_app.ps1` y `scripts/run_tests.ps1` actualizados con búsqueda recursiva, rutas `/I` por subcarpeta y verificación `dumpbin` de dependencias y endurecimiento en ambos ejecutables.
- **Suite `--selftest`:** **44/44** comprobaciones en ASAN y Release (incluyendo `notes.json`, anotaciones `/AP /N`, antialiasing vectorial 4x, guiones de salto de línea, `Shading` Tipo 2/3 nativo, `ca=0.5` + `/SMask` 8-bit nativo, delegación de `/BM /Multiply` al sandbox, stream Flate corrupto, Unicode multilingüe y píxeles amarillos en orden circular).
- **Refinamientos de estudio, navegación, renderizado y CI:**
  - `src/app/storage.c` + `src/core/pdf_engine.c` + `src/ui/main.c`: resaltados y notas de estudio persistidos en `notes.json` (`Ctrl+H`, borrado por página desde el menú contextual, **0 bytes** cuando el libro no tiene notas), salto rápido a página (`Ctrl+G`) y **Mostrar en el Explorador**.
  - `src/core/niro_render.c`: **antialiasing vectorial 4x vertical** en *tiles* de pila de 256 px y renderizado nativo de anotaciones visibles **`/Annots /AP /N`** (PDF 1.7 §12.5.5).
  - `.github/workflows/build.yml`: espera explícita (`Start-Process -Wait`) en el paso de *smoke benchmark* para binarios `/SUBSYSTEM:WINDOWS`.
- **Búsqueda y render nativo ampliados:**
  - `src/core/niro_search.c`: detección de saltos de línea y espacios invariante a rotación de texto (corrige texto rotado 90° en mapas p.2092 / p.4225) y unión automática de palabras con guion de fin de línea (`"Je-\nsús"` → `"jesus"`). `NIRO_IDX_VERSION` subido a **`3u`** para invalidar cachés antiguos. En `83800_spa_merged.pdf`, `"jesus"` pasa de **2,352** a **2,368 palabras** (2,388 rectángulos, superando las 2,354 de MuPDF) en **233.73 ms** tibio (1.er hit **24.30 ms**) y `"melquisedec"` a **88 hits** en **19.31 ms**.
  - `src/core/niro_render.c`: soporte nativo de alfa constante `ExtGState` (`ca`/`CA`), `/SMask` de imagen en escala de grises de 8 bits (Flate/DCT/sin compresión) y degradados `Shading` Tipo 2 (axial) y Tipo 3 (radial) con funciones Tipo 2/3 (exponencial y *stitching*), con **0.00 MB** de RAM extra en reposo (**2.71 MB Priv** reposo, **2.88 MB Priv** post-búsqueda, pico **8.71 MB Priv**).

### Motor híbrido zero-copy `NiroCore` (0 bytes de MuPDF en `niropdf.exe`)
- **`niro_core.c`:** lectura zero-copy vía `mmap`, tabla XRef compacta de 8 B/objeto (clásica + `/Type /XRef` + predictores PNG/TIFF + `/Prev`), caché LRU de 2 ranuras para `/ObjStm`, `/Pages`, `/Outlines` y `/Annots`.
- **`niro_font.c` + `niro_render.c`:** rasterizador 2D por bandas en C17 + `FreeType slim` + `libjpeg` + `zlib` (`build/libnirocore_deps.lib`, 1.99 MB). Separa `enc_uni_map` (`/Encoding`, usado para renderizado fiel según PDF 1.7 §9.10.2) de `uni_map` (`/ToUnicode`, usado para búsqueda y copia), corrigiendo fuentes Type1C/CFF de InDesign con `/ToUnicode` en minúsculas. Incluye *auto-crop* por bounding box de tinta sin rasterizar.
- **Worker aislado `niro_fallback.exe` (`fallback_client.c` + `fallback_worker.c`):** proceso separado con MuPDF *stripped* lanzado bajo demanda dentro de **Win32 Job Object** (`KILL_ON_JOB_CLOSE`, `ACTIVE_PROCESS=1`, `UILIMIT_ALL`) + **Low Mandatory Integrity (`S-1-16-4096`)**, con IPC por memoria compartida y *handles* heredados. `hStdError` aislado a `NUL` + callbacks silenciosos de MuPDF (corrige páginas 4209–4266 en blanco por aviso en `stderr`), reutilización de `remote_shm` (cero fuga de *handles*), autorrecuperación RPC y apagado automático tras 10 s de inactividad.
- **Búsqueda multi-hilo + índice de trigramas (`niro_search.c` + `niro_index.c` + `search_ipc.c`):** hasta 2 hilos en un heap privado destruible (`HeapCreate`/`HeapDestroy`) sin bloqueos sobre `mmap`, `inflateReset` reutilizable, `EmptyWorkingSet` periódico cada 512 páginas, resaltado en amarillo (`#FFD800` / `#FFF033`) en cualquier orden circular y filtro Bloom v2 de **256 B/pág.** en `%LocalAppData%\LectorPdf\idx\<fnv64>.nidx` (0 KB en reposo; `"melquisedec"` en **20.27 ms**).
- **Optimización extrema de RAM:** eliminado el doble buffer duplicado de pantalla completa (`app->vp_bmp` + `eng->band_bmp`), `band_dib` ajustado solo al rectángulo visible de la página, `/Differences` disperso, heap privado destruible para FreeType + `NiroRender` (liberado tras 500 ms de inactividad y tras búsqueda), `niro_core_trim_caches`, y `xref` ajustada al tamaño exacto (`176.0 KB` / 22,602 entradas).
- **Índice virtualizado (`sidebar.c`):** `NiroSidebarOutline` *owner-draw* (16 B/fila) en lugar de `SysTreeView32`, con caché negativa de miniaturas fallidas (evita bucles de reintento).
- **Resultados medidos (`83800_spa_merged.pdf`, 4,266 págs.):** `niropdf.exe` **1.38 MB** (7 DLLs nativas, CFG `C160`), apertura **18.80 ms**, índice **6.00 ms**, búsqueda `"jesus"` **719.65 ms frío / 291.11 ms tibio** (1.er hit **24.31 ms**, 2,352 coincidencias), rara `"melquisedec"` **20.27 ms**, RAM reposo **2.87 MB Priv**, pico búsqueda **6.91 MB WS / 9.78 MB Priv**, RAM post-búsqueda **2.90 MB Priv**, **0.00 MB** de MuPDF en libros normales.
- **Pruebas y verificación visual:** **35/35** `--selftest` en ASAN y Release (`low_integrity=1 job_sandbox=1`), empaquetado portable (`NiroPdf-Native-win-x64.zip`) y verificación visual `--dump-bmp` en páginas 1, 2027, 2501, 4209 y 4250.

## [2.1.1] — 2026-12-26

### Seguridad y robustez (incluye mejoras integradas de `Elnigro1553/niropdf`)
- **Validación estricta de enlaces externos y URLs de release:** allowlist `http`/`https`/`mailto` con diálogo de confirmación y truncado seguro (`preview[464]`) para URLs muy largas; `niro_is_safe_release_url` ahora exige límite de separador (`\0`, `/` o `?`) tras `.../releases`.
- **Mitigaciones de proceso en tiempo de arranque:** `ProcessImageLoadPolicy` (`NoRemoteImages`, `NoLowMandatoryLabelImages`, `PreferSystem32Images`) y `ProcessStrictHandleCheckPolicy`.
- **Almacenamiento JSON y updater endurecidos:** parser consciente de comillas, escapes y profundidad (`{}`/`[]` dentro de cadenas), escáner exterior `json_find_char_outside_strings`, escrituras atómicas (`*.tmp` + `FlushFileBuffers` + `MoveFileExW`), decodificación de escapes `\uXXXX` en `updater.c` y mensajes localizados ES/EN.
- **Fallback de fuentes por script Unicode:** mapeo bajo demanda a fuentes integradas de Windows (árabe, hebreo, tailandés, índicos, etíope y símbolos).
- **Instalador y CI:** reemplazo limpio de la versión anterior C# (mismo `AppId`, limpieza de DLLs antiguas y ProgID) y eliminación del trigger inexistente `native-c-level4` en `.github/workflows/build.yml`.
- **Pruebas:** **30/30** comprobaciones `--selftest` en ASAN y Release (allowlist de URIs, límite de prefijo de releases, rutas con `{}`/`[]` y llaves `{` sueltas dentro de cadenas).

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
