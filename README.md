# NiroPDF

Lector de PDF nativo, rápido y ligero para Windows, inspirado en la simplicidad de SumatraPDF. Construido con **C# / .NET 10 (WPF)** y el motor nativo **PDFium**, sin WebView ni Chromium (~8 MB en total).

## Características principales

- **Pestañas múltiples** estilo SumatraPDF con pestaña fija de **Inicio**, cambio rápido (`Ctrl+Tab` / `Ctrl+Shift+Tab`) y cierre con `Ctrl+W` o clic central.
- **Apéndices en ventana flotante**: marca dónde empieza uno o varios apéndices (`Ctrl+Shift+A` o clic derecho) y ábrelos en cualquier momento desde el menú contextual en una ventana independiente (con opción de fijar encima `📌`) sin perder la página que estás leyendo.
- **Sesiones de lectura programadas con cronómetro**: crea sesiones por actividad (ej. *Estudiar programación*, *Investigación*), vincula opcionalmente un PDF y controla tu tiempo objetivo desde la barra inferior.
- **Búsqueda de texto tolerante a tildes (`Ctrl+F`)**: ignora tildes en vocales (`á/é/í/ó/ú/ü`), respeta la `ñ`, tolera saltos de línea y resalta coincidencias con precisión incluso con zoom o rotación.
- **Panel lateral colapsable (`F12` / `Ctrl+B`)**: árbol de **Índice (marcadores del PDF)** y **Miniaturas** generadas de forma asíncrona.
- **Selección y copiado de texto (`Ctrl+C`)** + **enlaces clicables** (internos y externos) + **historial de saltos (`Alt+←` / `Alt+→`)**.
- **Modos de lectura (`Ctrl+T`)**: **Claro**, **Sepia** (papel cálido) y **Oscuro** (inversión nocturna suave para interfaz y páginas) + **Pantalla completa (`F11`)**.
- **Historial de documentos recientes**: retoma automáticamente la última página, zoom y rotación de tus PDFs.

## Descarga (Windows x64)

Ve a la sección [**Releases**](https://github.com/Elnigro1553/niropdf/releases) y elige el formato que prefieras:
- **Instalador (`NiroPdf-Setup-1.0.2.exe`)**: instala NiroPDF en Windows con acceso directo en Menú Inicio/Escritorio, opción de *"Abrir con..."* para `.pdf` (con icono personalizado) y desinstalador oficial.
- **Versión portátil (`NiroPdf-win-x64.zip`)**: descomprime y ejecuta **`NiroPdf.exe`** sin instalar nada.

> **Requisito**: [.NET 10 Desktop Runtime (x64)](https://dotnet.microsoft.com/download/dotnet/10.0) instalado en Windows.
>
> **Nota sobre Windows SmartScreen / Smart App Control**: Al ser un proyecto de código abierto sin certificado comercial de firma de código, Windows puede mostrar una advertencia de *editor desconocido* al descargarlo desde Internet.
> - En **SmartScreen**: haz clic derecho en `NiroPdf-win-x64.zip` → *Propiedades* → marcar **Desbloquear** antes de descomprimir (o pulsa *Más información → Ejecutar de todas formas*).
> - Si tienes **Smart App Control** activado en modo estricto en Windows 11, puedes compilarlo localmente en un paso (ver sección siguiente) para ejecutarlo sin restricciones.

## Atajos de teclado

| Atajo | Acción |
| :--- | :--- |
| `Ctrl+O` / Arrastrar PDF(s) | Abrir PDF en pestaña nueva |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Cambiar entre pestañas |
| `Ctrl+W` / Clic central | Cerrar pestaña actual |
| `←` `→` / `RePág` `AvPág` / Rueda | Navegar páginas |
| `Alt+←` / `Alt+→` (o botones laterales del ratón) | Volver / avanzar en el historial de saltos |
| `Ctrl+Rueda` / `Ctrl++` / `Ctrl+-` / `Ctrl+0` / `Ctrl+1` / `Ctrl+2` | Zoom y ajuste a página/ancho |
| `Ctrl+L` / `Ctrl+R` | Rotar 90° izquierda / derecha |
| `F12` / `Ctrl+B` | Mostrar u ocultar panel lateral |
| `Ctrl+F` / `F3` / `Shift+F3` | Buscar texto (ignora tildes) |
| `Ctrl+C` | Copiar texto seleccionado |
| `Ctrl+Shift+A` / Clic derecho | Marcar o abrir apéndice en ventana flotante |
| `Ctrl+T` | Cambiar tema (Claro / Sepia / Oscuro) |
| `F11` / `Esc` | Pantalla completa / salir |

## Compilar desde el código fuente

Requiere **.NET 10 SDK** en Windows:

```powershell
dotnet build -c Release
dotnet publish -c Release -r win-x64 --self-contained false -o publish
```
