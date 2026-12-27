# Avisos de terceros

Este proyecto utiliza una arquitectura híbrida de dos ejecutables que separan estrictamente las dependencias de lectura rápida (`niropdf.exe`) del motor de respaldo aislado (`niro_fallback.exe`).

## 1. Enlazados en `niropdf.exe` (`libnirocore_deps.lib` — 0 bytes de MuPDF)

| Componente | Uso | Licencia |
| :--- | :--- | :--- |
| **FreeType** | Rasterización de fuentes (perfil *slim*) | FreeType License (FTL) / GPL-2.0 |
| **zlib** | Descompresión Flate / Deflate | zlib License |
| **libjpeg** (IJG) | Decodificación de imágenes JPEG | IJG License |

## 2. Enlazados exclusivamente en el worker aislado `niro_fallback.exe` (sandbox bajo demanda)

| Componente | Uso | Licencia |
| :--- | :--- | :--- |
| **MuPDF 1.28.7** (Artifex Software, Inc.) | Parseo y renderizado de respaldo para PDFs cifrados, dañados o páginas complejas (`source/fitz`, `source/pdf`) | **GNU AGPL-3.0** (ver [LICENSE](LICENSE)) |
| **jbig2dec** (Artifex Software, Inc.) | Decodificación de imágenes JBIG2 | **GNU AGPL-3.0** |
| **OpenJPEG** | Decodificación de imágenes JPEG 2000 | BSD-2-Clause |
| **URW Base14 Fonts** (`.cff.c`) | 15 fuentes estándar PDF de respaldo | **GNU AGPL-3.0** |

## Referencia de diseño y licencia del paquete

- El flujo de lectura, estructura de pestañas, apéndices en ventana flotante, sesiones de lectura, formato de archivos JSON en `%LocalAppData%\LectorPdf\` y los recursos gráficos (`assets/perrito.ico`, `assets/perrolibro.ico`) siguen la referencia del proyecto padre **`Elnigro1553/niropdf`**.
- El ejecutable `niropdf.exe` no enlaza MuPDF ni `jbig2dec`; el paquete completo que incluye `niro_fallback.exe` se distribuye bajo los términos de **GNU Affero General Public License v3.0 (AGPL-3.0)** (ver [LICENSE](LICENSE)).
