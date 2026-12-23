#include "i18n.h"

static AppLanguage g_lang_setting = LANG_AUTO;

void i18n_set_language(AppLanguage lang) {
    if (lang != LANG_AUTO && lang != LANG_ES && lang != LANG_EN)
        lang = LANG_AUTO;
    g_lang_setting = lang;
}

AppLanguage i18n_get_setting(void) {
    return g_lang_setting;
}

AppLanguage i18n_effective_language(void) {
    if (g_lang_setting == LANG_ES || g_lang_setting == LANG_EN)
        return g_lang_setting;
    return (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH) ? LANG_ES : LANG_EN;
}

bool i18n_is_en(void) {
    return i18n_effective_language() == LANG_EN;
}

static const wchar_t *const g_str_es[STR_COUNT] = {
    [STR_HOME_TAB]                 = L"Inicio",
    [STR_TB_PANEL]                 = L"☰ Panel",
    [STR_TB_OPEN]                  = L"Abrir",
    [STR_TB_FIT_WIDTH]             = L"Ancho",
    [STR_TB_FIT_PAGE]              = L"Página",
    [STR_TB_SINGLE]                = L"Individual",
    [STR_TB_TWO_PAGE]              = L"Libro",
    [STR_TB_CONTINUOUS]            = L"Continuo",
    [STR_TB_SEARCH]                = L"Buscar",
    [STR_TB_THEME_LIGHT]           = L"Claro",
    [STR_TB_THEME_SEPIA]           = L"Sepia",
    [STR_TB_THEME_DARK]            = L"Oscuro",
    [STR_TB_EXIT_FS]               = L"Salir",
    [STR_TB_PRINT]                 = L"Imprimir",

    [STR_TIP_PANEL]                = L"Panel lateral: índice y miniaturas (F12 / Ctrl+B)",
    [STR_TIP_OPEN]                 = L"Abrir archivo PDF (Ctrl+O)",
    [STR_TIP_ZOOM_OUT]             = L"Alejar zoom (Ctrl+-)",
    [STR_TIP_ZOOM_RESET]           = L"Restablecer zoom 100% (Ctrl+1)",
    [STR_TIP_ZOOM_IN]              = L"Acercar zoom (Ctrl++)",
    [STR_TIP_FIT_WIDTH]            = L"Ajustar al ancho (Ctrl+2)",
    [STR_TIP_FIT_PAGE]             = L"Ajustar página completa (Ctrl+0)",
    [STR_TIP_ROT_LEFT]             = L"Rotar izquierda (Ctrl+L)",
    [STR_TIP_ROT_RIGHT]            = L"Rotar derecha (Ctrl+R)",
    [STR_TIP_VIEW_MODE]            = L"Cambiar vista: Individual / Libro / Continuo (Ctrl+M)",
    [STR_TIP_SEARCH]               = L"Buscar en el documento (Ctrl+F)",
    [STR_TIP_THEME]                = L"Cambiar tema: Claro / Sepia / Oscuro (Ctrl+T)",
    [STR_TIP_FULLSCREEN]           = L"Pantalla completa (F11)",
    [STR_TIP_PREV_PAGE]            = L"Página anterior",
    [STR_TIP_EDIT_PAGE]            = L"Ir a página (pulsa Enter)",
    [STR_TIP_NEXT_PAGE]            = L"Página siguiente",
    [STR_TIP_PREV_MATCH]           = L"Coincidencia anterior (Shift+F3)",
    [STR_TIP_NEXT_MATCH]           = L"Siguiente coincidencia (F3)",
    [STR_TIP_MATCH_CASE]           = L"Distinguir mayúsculas y minúsculas",
    [STR_TIP_CLOSE_SEARCH]         = L"Cerrar búsqueda (Esc)",
    [STR_TIP_SEARCH_RESULTS]       = L"Ver todos los resultados en el panel lateral",

    [STR_STATUS_READY]             = L"Listo — Pulsa Ctrl+O o arrastra un PDF",
    [STR_STATUS_SEARCHING]         = L"Buscando...",
    [STR_STATUS_SESSIONS]          = L"⏱ Sesiones",
    [STR_STATUS_COPIED]            = L"Texto copiado (%zu caracteres)",
    [STR_STATUS_LINK_INT]          = L"Enlace interno → Página %d",
    [STR_STATUS_LINK_EXT]          = L"Enlace externo → %s",
    [STR_STATUS_PRINTED]           = L"Trabajo de impresión enviado.",
    [STR_STATUS_PRINT_FAIL]        = L"No se pudo imprimir el documento.",
    [STR_STATUS_CROP_TAG]          = L"Recorte",
    [STR_STATUS_AP_SAVED]          = L"Apéndice guardado: %s (Pág. %d)",

    [STR_SEARCH_PLACEHOLDER]       = L"Buscar en el documento...",

    [STR_HOME_SUBTITLE]            = L"Lector nativo C puro + MuPDF stripped  ·  v%s Native C",
    [STR_HOME_ASSOC_PDF]           = L"Asociar .pdf",
    [STR_HOME_CHECK_UPDATE]        = L"↻ Buscar actualizaciones",
    [STR_HOME_CHECKING]            = L"Comprobando...",
    [STR_HOME_OPEN_BTN]            = L"Abrir PDF (Ctrl+O)",
    [STR_HOME_CONTINUE_FMT]        = L"Continuar: %s  (Pág. %d / %d · %d%%)",
    [STR_HOME_SESSIONS_TITLE]      = L"Sesiones de lectura",
    [STR_HOME_NEW_SESSION]         = L"+ Nueva sesión",
    [STR_HOME_NO_SESSIONS]         = L"Sin sesiones aún — crea un plan diario con + Nueva sesión.",
    [STR_HOME_SESS_RUNNING]        = L"● En curso",
    [STR_HOME_SESS_PAUSED]         = L"⏸ Pausada",
    [STR_HOME_SESS_DONE]           = L"✓ Completada",
    [STR_HOME_SESS_ANY_PDF]        = L"Cualquier PDF",
    [STR_HOME_SESS_PROG_FMT]       = L"%s  ·  Hoy: %s / %s  ·  Acumulado: %s",
    [STR_HOME_SESS_PROG_EMPTY_FMT] = L"%s  ·  Hoy: %s / %s  ·  Sin tiempo acumulado aún",
    [STR_HOME_BTN_START]           = L"▶ Iniciar",
    [STR_HOME_BTN_PAUSE]           = L"⏸ Pausa",
    [STR_HOME_RECENT_TITLE]        = L"Documentos recientes",
    [STR_HOME_CLEAR_HISTORY]       = L"Limpiar historial",
    [STR_HOME_NO_RECENT]           = L"Aún no has abierto ningún documento.",
    [STR_HOME_PAGE_PILL_FMT]       = L"Pág. %d / %d · %d%%",
    [STR_HOME_LANG_BTN]            = L"ES / EN",

    [STR_CTX_COPY]                 = L"Copiar texto seleccionado\tCtrl+C",
    [STR_CTX_PRINT]                = L"Imprimir...\tCtrl+P",
    [STR_CTX_AP_MARK_FMT]          = L"Marcar página %d como inicio de apéndice...\tCtrl+Shift+A",
    [STR_CTX_AP_OPEN_ONE_FMT]      = L"Abrir apéndice: %s (Pág. %d)",
    [STR_CTX_AP_DEL_ONE]           = L"Eliminar apéndice",
    [STR_CTX_AP_OPEN_MENU]         = L"Abrir apéndice (ventana flotante)",
    [STR_CTX_AP_DEL_MENU]          = L"Eliminar apéndice",
    [STR_CTX_MODE_SINGLE]          = L"Vista Individual (NiroPDF)\tCtrl+M",
    [STR_CTX_MODE_TWO_PAGE]        = L"Vista Doble Página (Libro)\tCtrl+M",
    [STR_CTX_MODE_CONT]            = L"Vista Continua Deslizante\tCtrl+M",
    [STR_CTX_AUTO_CROP]            = L"Recortar márgenes blancos\tCtrl+Shift+C",
    [STR_CTX_FIT_WIDTH]            = L"Ajustar al ancho\tCtrl+2",
    [STR_CTX_FIT_PAGE]             = L"Ajustar página\tCtrl+0",
    [STR_CTX_ROT_LEFT]             = L"Rotar izquierda\tCtrl+L",
    [STR_CTX_ROT_RIGHT]            = L"Rotar derecha\tCtrl+R",

    [STR_SB_BOOKMARKS]             = L"Índice",
    [STR_SB_THUMBNAILS]            = L"Miniaturas",
    [STR_SB_RESULTS]               = L"Resultados",
    [STR_SB_FILTER_PLACEHOLDER]    = L"Filtrar índice...",
    [STR_SB_NO_FILTER_MATCH]       = L"Sin coincidencias en el índice.",
    [STR_SB_NO_RESULTS]            = L"Sin resultados de búsqueda.\nPulsa Ctrl+F para buscar.",
    [STR_SB_PAGE_FMT]              = L"Pág. %d",
    [STR_SB_EMPTY_BOOKMARKS]       = L"Este documento no contiene índice.",

    [STR_AP_PIN]                   = L"Fijar",
    [STR_AP_PINNED]                = L"Fijado",
    [STR_AP_WIN_TITLE_FMT]         = L"%s — Apéndice",
    [STR_AP_PROMPT_TITLE]          = L"Marcar apéndice",
    [STR_AP_PROMPT_LABEL_FMT]      = L"Nombre del apéndice (inicia en pág. %d):",

    [STR_DLG_SAVE]                 = L"Guardar",
    [STR_DLG_CANCEL]               = L"Cancelar",
    [STR_DLG_BROWSE]               = L"Examinar...",
    [STR_DLG_REMOVE]               = L"Quitar",
    [STR_DLG_OPEN]                 = L"Abrir",
    [STR_SD_TITLE_NEW]             = L"Nueva sesión de lectura",
    [STR_SD_TITLE_EDIT]            = L"Editar sesión de lectura",
    [STR_SD_NAME_LABEL]            = L"Nombre de la sesión:",
    [STR_SD_PDF_LABEL]             = L"PDF vinculado (opcional):",
    [STR_SD_TARGET_LABEL]          = L"Meta diaria (minutos, 1–1440):",
    [STR_SD_NAME_REQUIRED]         = L"Escribe un nombre para la sesión.",

    [STR_MSG_CLEAR_HIST_CONFIRM]   = L"¿Seguro que deseas limpiar todo el historial de documentos recientes?",
    [STR_MSG_FILE_MISSING]         = L"El archivo ya no existe.",
    [STR_MSG_DEFAULT_APPS_Q]       = L"%s\n\n¿Deseas abrir la configuración de Aplicaciones predeterminadas de Windows para fijar NiroPDF como lector por defecto?",
    [STR_MSG_UPDATE_AVAIL_FMT]     = L"Hay una nueva versión disponible: %s\n(Actual: v%s Native C)\n\n¿Deseas abrir la página de descargas?",
    [STR_MSG_UPDATE_LATEST_FMT]    = L"Ya tienes la última versión disponible (v%s Native C).",
    [STR_MSG_UPDATE_ERR]           = L"No se pudo comprobar actualizaciones.",
};

static const wchar_t *const g_str_en[STR_COUNT] = {
    [STR_HOME_TAB]                 = L"Home",
    [STR_TB_PANEL]                 = L"☰ Panel",
    [STR_TB_OPEN]                  = L"Open",
    [STR_TB_FIT_WIDTH]             = L"Width",
    [STR_TB_FIT_PAGE]              = L"Page",
    [STR_TB_SINGLE]                = L"Single",
    [STR_TB_TWO_PAGE]              = L"Book",
    [STR_TB_CONTINUOUS]            = L"Scroll",
    [STR_TB_SEARCH]                = L"Search",
    [STR_TB_THEME_LIGHT]           = L"Light",
    [STR_TB_THEME_SEPIA]           = L"Sepia",
    [STR_TB_THEME_DARK]            = L"Dark",
    [STR_TB_EXIT_FS]               = L"Exit",
    [STR_TB_PRINT]                 = L"Print",

    [STR_TIP_PANEL]                = L"Side panel: bookmarks & thumbnails (F12 / Ctrl+B)",
    [STR_TIP_OPEN]                 = L"Open PDF file (Ctrl+O)",
    [STR_TIP_ZOOM_OUT]             = L"Zoom out (Ctrl+-)",
    [STR_TIP_ZOOM_RESET]           = L"Reset zoom to 100% (Ctrl+1)",
    [STR_TIP_ZOOM_IN]              = L"Zoom in (Ctrl++)",
    [STR_TIP_FIT_WIDTH]            = L"Fit width (Ctrl+2)",
    [STR_TIP_FIT_PAGE]             = L"Fit whole page (Ctrl+0)",
    [STR_TIP_ROT_LEFT]             = L"Rotate left (Ctrl+L)",
    [STR_TIP_ROT_RIGHT]            = L"Rotate right (Ctrl+R)",
    [STR_TIP_VIEW_MODE]            = L"Switch view: Single / Book / Continuous (Ctrl+M)",
    [STR_TIP_SEARCH]               = L"Search in document (Ctrl+F)",
    [STR_TIP_THEME]                = L"Switch theme: Light / Sepia / Dark (Ctrl+T)",
    [STR_TIP_FULLSCREEN]           = L"Fullscreen (F11)",
    [STR_TIP_PREV_PAGE]            = L"Previous page",
    [STR_TIP_EDIT_PAGE]            = L"Go to page (press Enter)",
    [STR_TIP_NEXT_PAGE]            = L"Next page",
    [STR_TIP_PREV_MATCH]           = L"Previous match (Shift+F3)",
    [STR_TIP_NEXT_MATCH]           = L"Next match (F3)",
    [STR_TIP_MATCH_CASE]           = L"Match case",
    [STR_TIP_CLOSE_SEARCH]         = L"Close search (Esc)",
    [STR_TIP_SEARCH_RESULTS]       = L"Show all results in side panel",

    [STR_STATUS_READY]             = L"Ready — Press Ctrl+O or drop a PDF",
    [STR_STATUS_SEARCHING]         = L"Searching...",
    [STR_STATUS_SESSIONS]          = L"⏱ Sessions",
    [STR_STATUS_COPIED]            = L"Copied text (%zu chars)",
    [STR_STATUS_LINK_INT]          = L"Internal link → Page %d",
    [STR_STATUS_LINK_EXT]          = L"External link → %s",
    [STR_STATUS_PRINTED]           = L"Print job sent.",
    [STR_STATUS_PRINT_FAIL]        = L"Could not print document.",
    [STR_STATUS_CROP_TAG]          = L"Crop",
    [STR_STATUS_AP_SAVED]          = L"Appendix saved: %s (p. %d)",

    [STR_SEARCH_PLACEHOLDER]       = L"Search in document...",

    [STR_HOME_SUBTITLE]            = L"Pure C native reader + stripped MuPDF  ·  v%s Native C",
    [STR_HOME_ASSOC_PDF]           = L"Associate .pdf",
    [STR_HOME_CHECK_UPDATE]        = L"↻ Check updates",
    [STR_HOME_CHECKING]            = L"Checking...",
    [STR_HOME_OPEN_BTN]            = L"Open PDF (Ctrl+O)",
    [STR_HOME_CONTINUE_FMT]        = L"Continue: %s  (p. %d / %d · %d%%)",
    [STR_HOME_SESSIONS_TITLE]      = L"Reading sessions",
    [STR_HOME_NEW_SESSION]         = L"+ New session",
    [STR_HOME_NO_SESSIONS]         = L"No sessions yet — create a daily plan with + New session.",
    [STR_HOME_SESS_RUNNING]        = L"● Running",
    [STR_HOME_SESS_PAUSED]         = L"⏸ Paused",
    [STR_HOME_SESS_DONE]           = L"✓ Completed",
    [STR_HOME_SESS_ANY_PDF]        = L"Any PDF",
    [STR_HOME_SESS_PROG_FMT]       = L"%s  ·  Today: %s / %s  ·  Total: %s",
    [STR_HOME_SESS_PROG_EMPTY_FMT] = L"%s  ·  Today: %s / %s  ·  No total time yet",
    [STR_HOME_BTN_START]           = L"▶ Start",
    [STR_HOME_BTN_PAUSE]           = L"⏸ Pause",
    [STR_HOME_RECENT_TITLE]        = L"Recent documents",
    [STR_HOME_CLEAR_HISTORY]       = L"Clear history",
    [STR_HOME_NO_RECENT]           = L"You haven't opened any document yet.",
    [STR_HOME_PAGE_PILL_FMT]       = L"p. %d / %d · %d%%",
    [STR_HOME_LANG_BTN]            = L"EN / ES",

    [STR_CTX_COPY]                 = L"Copy selected text\tCtrl+C",
    [STR_CTX_PRINT]                = L"Print...\tCtrl+P",
    [STR_CTX_AP_MARK_FMT]          = L"Mark page %d as appendix start...\tCtrl+Shift+A",
    [STR_CTX_AP_OPEN_ONE_FMT]      = L"Open appendix: %s (p. %d)",
    [STR_CTX_AP_DEL_ONE]           = L"Remove appendix",
    [STR_CTX_AP_OPEN_MENU]         = L"Open appendix (floating window)",
    [STR_CTX_AP_DEL_MENU]          = L"Remove appendix",
    [STR_CTX_MODE_SINGLE]          = L"Single Page view\tCtrl+M",
    [STR_CTX_MODE_TWO_PAGE]        = L"Two-Page Book view\tCtrl+M",
    [STR_CTX_MODE_CONT]            = L"Continuous Scroll view\tCtrl+M",
    [STR_CTX_AUTO_CROP]            = L"Auto-crop white margins\tCtrl+Shift+C",
    [STR_CTX_FIT_WIDTH]            = L"Fit width\tCtrl+2",
    [STR_CTX_FIT_PAGE]             = L"Fit page\tCtrl+0",
    [STR_CTX_ROT_LEFT]             = L"Rotate left\tCtrl+L",
    [STR_CTX_ROT_RIGHT]            = L"Rotate right\tCtrl+R",

    [STR_SB_BOOKMARKS]             = L"Bookmarks",
    [STR_SB_THUMBNAILS]            = L"Thumbnails",
    [STR_SB_RESULTS]               = L"Results",
    [STR_SB_FILTER_PLACEHOLDER]    = L"Filter bookmarks...",
    [STR_SB_NO_FILTER_MATCH]       = L"No matching bookmarks.",
    [STR_SB_NO_RESULTS]            = L"No search results.\nPress Ctrl+F to search.",
    [STR_SB_PAGE_FMT]              = L"p. %d",
    [STR_SB_EMPTY_BOOKMARKS]       = L"This document has no bookmarks.",

    [STR_AP_PIN]                   = L"Pin",
    [STR_AP_PINNED]                = L"Pinned",
    [STR_AP_WIN_TITLE_FMT]         = L"%s — Appendix",
    [STR_AP_PROMPT_TITLE]          = L"Mark appendix",
    [STR_AP_PROMPT_LABEL_FMT]      = L"Appendix name (starts on p. %d):",

    [STR_DLG_SAVE]                 = L"Save",
    [STR_DLG_CANCEL]               = L"Cancel",
    [STR_DLG_BROWSE]               = L"Browse...",
    [STR_DLG_REMOVE]               = L"Clear",
    [STR_DLG_OPEN]                 = L"Open",
    [STR_SD_TITLE_NEW]             = L"New reading session",
    [STR_SD_TITLE_EDIT]            = L"Edit reading session",
    [STR_SD_NAME_LABEL]            = L"Session name:",
    [STR_SD_PDF_LABEL]             = L"Linked PDF (optional):",
    [STR_SD_TARGET_LABEL]          = L"Daily goal (minutes, 1–1440):",
    [STR_SD_NAME_REQUIRED]         = L"Please enter a session name.",

    [STR_MSG_CLEAR_HIST_CONFIRM]   = L"Clear all recent documents from history?",
    [STR_MSG_FILE_MISSING]         = L"This file no longer exists.",
    [STR_MSG_DEFAULT_APPS_Q]       = L"%s\n\nOpen Windows Default Apps settings to set NiroPDF as your default PDF reader?",
    [STR_MSG_UPDATE_AVAIL_FMT]     = L"A new version is available: %s\n(Current: v%s Native C)\n\nOpen the downloads page?",
    [STR_MSG_UPDATE_LATEST_FMT]    = L"You already have the latest version (v%s Native C).",
    [STR_MSG_UPDATE_ERR]           = L"Could not check for updates.",
};

const wchar_t *i18n_tr(StrId id) {
    if (id < 0 || id >= STR_COUNT) return L"";
    return i18n_is_en() ? g_str_en[id] : g_str_es[id];
}

const wchar_t *i18n_theme_name(ReadingTheme theme) {
    if (theme == THEME_SEPIA) return i18n_tr(STR_TB_THEME_SEPIA);
    if (theme == THEME_DARK)  return i18n_tr(STR_TB_THEME_DARK);
    return i18n_tr(STR_TB_THEME_LIGHT);
}
