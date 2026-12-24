# Avisos de terceros

Este proyecto enlaza estáticamente componentes de software de terceros sujetos a sus respectivas licencias.

## Componentes incluidos en la compilación

| Componente | Uso | Licencia |
| :--- | :--- | :--- |
| **MuPDF 1.28.7** (Artifex Software, Inc.) | Motor de lectura, parseo y renderizado PDF (`source/fitz`, `source/pdf`) | **GNU AGPL-3.0** (ver [LICENSE](LICENSE)) |
| **FreeType** | Rasterización de fuentes (perfil *slim*) | FreeType License (FTL) / GPL-2.0 |
| **zlib** | Descompresión Flate / Deflate | zlib License |
| **libjpeg** (IJG) | Decodificación de imágenes JPEG | IJG License |
| **jbig2dec** (Artifex Software, Inc.) | Decodificación de imágenes JBIG2 | **GNU AGPL-3.0** |
| **OpenJPEG** | Decodificación de imágenes JPEG 2000 | BSD-2-Clause |
| **URW Base14 Fonts** (`.cff.c`) | 15 fuentes estándar PDF de respaldo | **GNU AGPL-3.0** |

## Referencia de diseño

- El flujo de lectura, estructura de pestañas, apéndices en ventana flotante, sesiones de lectura, formato de archivos JSON en `%LocalAppData%\LectorPdf\` y los recursos gráficos (`assets/perrito.ico`, `assets/perrolibro.ico`) siguen la referencia del proyecto padre **`Elnigro1553/niropdf`**.
- Al enlazar **MuPDF 1.28.7** y **jbig2dec** de forma estática, la obra combinada se distribuye bajo los términos de **GNU Affero General Public License v3.0 (AGPL-3.0)**.
