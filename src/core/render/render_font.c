#include "render_internal.h"

static void *nr_ft_alloc(FT_Memory memory, long size) {
    HANDLE h = (HANDLE)memory->user;
    if (size <= 0) return NULL;
    return HeapAlloc(h, 0, (SIZE_T)size);
}

static void nr_ft_free(FT_Memory memory, void *block) {
    if (!block) return;
    HANDLE h = (HANDLE)memory->user;
    HeapFree(h, 0, block);
}

static void *nr_ft_realloc(FT_Memory memory, long cur_size, long new_size, void *block) {
    (void)cur_size;
    HANDLE h = (HANDLE)memory->user;
    if (!block) return (new_size > 0) ? HeapAlloc(h, 0, (SIZE_T)new_size) : NULL;
    if (new_size <= 0) { HeapFree(h, 0, block); return NULL; }
    return HeapReAlloc(h, 0, block, (SIZE_T)new_size);
}

bool nr_ensure_ft_ready(NiroRenderState *rs) {
    if (!rs) return false;
    if (rs->ft_heap && rs->ft_lib) return true;
    if (!rs->ft_heap) {
        rs->ft_heap = HeapCreate(HEAP_NO_SERIALIZE, 0, 0);
        if (!rs->ft_heap) return false;
    }
    rs->ft_mem.user    = rs->ft_heap;
    rs->ft_mem.alloc   = nr_ft_alloc;
    rs->ft_mem.free    = nr_ft_free;
    rs->ft_mem.realloc = nr_ft_realloc;
    if (!rs->ft_lib) {
        if (FT_New_Library(&rs->ft_mem, &rs->ft_lib) != 0) {
            HeapDestroy(rs->ft_heap);
            rs->ft_heap = NULL;
            return false;
        }
        FT_Add_Default_Modules(rs->ft_lib);
    }
    rs->ic = niro_inflate_ctx_create(rs->ft_heap);
    niro_font_cache_init_heap(&rs->font_cache, rs->ft_heap);
    niro_buf_init_heap(&rs->content_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->tmp_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->res_buf, rs->ft_heap);
    niro_buf_init_heap(&rs->str_buf, rs->ft_heap);
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        niro_buf_init_heap(&rs->faces[i].font_bytes, rs->ft_heap);
    }
    return true;
}

NiroRenderState *niro_render_create(void) {
    NiroRenderState *rs = (NiroRenderState *)calloc(1, sizeof(NiroRenderState));
    return rs;
}

void niro_render_trim(NiroRenderState *rs) {
    if (!rs) return;
    if (rs->ft_lib) {
        for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
            if (rs->faces[i].face) { FT_Done_Face(rs->faces[i].face); rs->faces[i].face = NULL; }
        }
        FT_Done_Library(rs->ft_lib);
        rs->ft_lib = NULL;
    }
    rs->ic = NULL;
    if (rs->ft_heap) {
        HeapDestroy(rs->ft_heap);
        rs->ft_heap = NULL;
    }
    memset(rs->faces, 0, sizeof(rs->faces));
    memset(&rs->font_cache, 0, sizeof(rs->font_cache));
    memset(&rs->content_buf, 0, sizeof(rs->content_buf));
    memset(&rs->tmp_buf, 0, sizeof(rs->tmp_buf));
    memset(&rs->res_buf, 0, sizeof(rs->res_buf));
    memset(&rs->str_buf, 0, sizeof(rs->str_buf));
    rs->face_tick = 0;
}

void niro_render_clear_cache(NiroRenderState *rs) {
    niro_render_trim(rs);
}

void niro_render_destroy(NiroRenderState *rs) {
    if (!rs) return;
    niro_render_trim(rs);
    free(rs);
}

static FT_Face load_win_fallback_face(FT_Library lib, const NiroFontInfo *fi) {
    wchar_t win_dir[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 32) return NULL;
    const wchar_t *fn = L"arial.ttf";
    if (fi && fi->is_mono) {
        fn = (fi->is_bold && fi->is_italic) ? L"courbi.ttf" : (fi->is_bold ? L"courbd.ttf" : (fi->is_italic ? L"couri.ttf" : L"cour.ttf"));
    } else if (fi && fi->is_serif) {
        fn = (fi->is_bold && fi->is_italic) ? L"timesbi.ttf" : (fi->is_bold ? L"timesbd.ttf" : (fi->is_italic ? L"timesi.ttf" : L"times.ttf"));
    } else if (fi) {
        fn = (fi->is_bold && fi->is_italic) ? L"arialbi.ttf" : (fi->is_bold ? L"arialbd.ttf" : (fi->is_italic ? L"ariali.ttf" : L"arial.ttf"));
    }
    wchar_t full_w[MAX_PATH];
    swprintf(full_w, MAX_PATH, L"%s\\Fonts\\%s", win_dir, fn);
    char *u8 = niro_wide_to_utf8(full_w);
    if (!u8) return NULL;
    FT_Face face = NULL;
    if (FT_New_Face(lib, u8, 0, &face) != 0) face = NULL;
    free(u8);
    return face;
}

NrFaceSlot *nr_get_ft_face(NiroRenderState *rs, const NiroCoreDoc *doc, const NiroFontInfo *fi) {
    if (!rs || !doc || !fi) return NULL;
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        if (rs->faces[i].doc == doc && rs->faces[i].font_obj == fi->obj_num && rs->faces[i].face) {
            rs->faces[i].last_use = ++rs->face_tick;
            return &rs->faces[i];
        }
    }
    int victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (int i = 0; i < NR_FACE_CACHE_SLOTS; i++) {
        if (!rs->faces[i].face) { victim = i; break; }
        if (rs->faces[i].last_use < oldest) { oldest = rs->faces[i].last_use; victim = i; }
    }
    NrFaceSlot *slot = &rs->faces[victim];
    if (slot->face) { FT_Done_Face(slot->face); slot->face = NULL; }
    niro_buf_reset(&slot->font_bytes);
    slot->doc = doc;
    slot->font_obj = fi->obj_num;
    slot->is_fallback = false;
    slot->is_type0 = fi->is_type0;
    slot->has_charmap_uni = false;

    if (fi->font_file_obj > 0) {
        NiroBuf fobj = {0};
        niro_buf_init_heap(&fobj, rs->ft_heap);
        NiroSpan body = {0}, dict = {0}, raw = {0};
        if (niro_core_get_obj(doc, fi->font_file_obj, &fobj, &body) &&
            niro_core_read_stream(doc, body, &dict, &raw, NULL) &&
            niro_core_decompress_stream_z(doc, dict, raw, &slot->font_bytes, rs->ic) &&
            slot->font_bytes.len > 16) {
            if (FT_New_Memory_Face(rs->ft_lib, slot->font_bytes.data, (FT_Long)slot->font_bytes.len, 0, &slot->face) != 0) {
                slot->face = NULL;
            }
        }
        niro_buf_free(&fobj);
    }
    if (!slot->face) {
        slot->face = load_win_fallback_face(rs->ft_lib, fi);
        slot->is_fallback = true;
    }
    if (!slot->face) {
        slot->font_obj = 0;
        slot->doc = NULL;
        return NULL;
    }
    if (FT_Select_Charmap(slot->face, FT_ENCODING_UNICODE) == 0) {
        slot->has_charmap_uni = true;
    }
    slot->last_use = ++rs->face_tick;
    return slot;
}

FT_UInt nr_resolve_glyph_index(NrFaceSlot *slot, const NiroFontInfo *fi, uint32_t code, uint32_t uni) {
    FT_Face face = slot->face;
    if (!face) return 0;
    /* 1. For embedded non-fallback Type1/CFF with /Differences, try glyph name first */
    if (!slot->is_fallback) {
        const char *dn = niro_font_get_diff_name(fi, code);
        if (dn && dn[0]) {
            FT_UInt g = FT_Get_Name_Index(face, dn);
            if (g != 0) return g;
        }
    }
    /* 2. Try Unicode charmap via ToUnicode / Encoding */
    if (slot->has_charmap_uni && uni > 0) {
        FT_UInt g = FT_Get_Char_Index(face, uni);
        if (g != 0) return g;
    }
    /* 3. For embedded Identity-H / Type0, CID often equals GID */
    if (!slot->is_fallback && fi->is_type0 && code > 0 && code < (uint32_t)face->num_glyphs) {
        return (FT_UInt)code;
    }
    /* 4. For embedded Adobe-Standard/WinAnsi font with Adobe/Custom charmap */
    if (!slot->is_fallback && code < 256) {
        if (FT_Select_Charmap(face, FT_ENCODING_ADOBE_CUSTOM) == 0 ||
            FT_Select_Charmap(face, FT_ENCODING_ADOBE_STANDARD) == 0 ||
            FT_Select_Charmap(face, FT_ENCODING_MS_SYMBOL) == 0) {
            FT_UInt g = FT_Get_Char_Index(face, code);
            if (slot->has_charmap_uni) FT_Select_Charmap(face, FT_ENCODING_UNICODE);
            if (g != 0) return g;
        }
        /* Direct ASCII fallback when glyph name matches */
        if (uni >= 32 && uni < 127) {
            char s[2] = { (char)uni, 0 };
            FT_UInt g = FT_Get_Name_Index(face, s);
            if (g != 0) return g;
        }
    }
    return 0;
}

