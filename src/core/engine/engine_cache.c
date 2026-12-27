#include "engine_internal.h"

GeoMat eng_geo_mul(GeoMat m1, GeoMat m2) {
    GeoMat r;
    r.a = m1.a * m2.a + m1.b * m2.c;
    r.b = m1.a * m2.b + m1.b * m2.d;
    r.c = m1.c * m2.a + m1.d * m2.c;
    r.d = m1.c * m2.b + m1.d * m2.d;
    r.e = m1.e * m2.a + m1.f * m2.c + m2.e;
    r.f = m1.e * m2.b + m1.f * m2.d + m2.f;
    return r;
}

GeoMat eng_compute_page_geo_matrix(NiroRectF bounds, int rot_steps, double px_per_pt, float origin_x, float origin_y) {
    int nr = ((rot_steps % 4) + 4) % 4;
    float w = bounds.x1 - bounds.x0;
    float h = bounds.y1 - bounds.y0;
    GeoMat m = { 1, 0, 0, 1, -bounds.x0, -bounds.y0 };
    if (nr == 1)      m = eng_geo_mul(m, (GeoMat){  0,  1, -1,  0, h, 0 });
    else if (nr == 2) m = eng_geo_mul(m, (GeoMat){ -1,  0,  0, -1, w, h });
    else if (nr == 3) m = eng_geo_mul(m, (GeoMat){  0, -1,  1,  0, 0, w });
    m = eng_geo_mul(m, (GeoMat){ (float)px_per_pt, 0, 0, (float)px_per_pt, origin_x, origin_y });
    return m;
}

void eng_geo_pt(GeoMat m, float x, float y, float *ox, float *oy) {
    *ox = x * m.a + y * m.c + m.e;
    *oy = x * m.b + y * m.d + m.f;
}

NiroRectF eng_geo_rect(NiroRectF r, GeoMat m) {
    float x0, y0, x1, y1, x2, y2, x3, y3;
    eng_geo_pt(m, r.x0, r.y0, &x0, &y0);
    eng_geo_pt(m, r.x1, r.y0, &x1, &y1);
    eng_geo_pt(m, r.x0, r.y1, &x2, &y2);
    eng_geo_pt(m, r.x1, r.y1, &x3, &y3);
    NiroRectF o;
    o.x0 = fminf(fminf(x0, x1), fminf(x2, x3));
    o.y0 = fminf(fminf(y0, y1), fminf(y2, y3));
    o.x1 = fmaxf(fmaxf(x0, x1), fmaxf(x2, x3));
    o.y1 = fmaxf(fmaxf(y0, y1), fmaxf(y2, y3));
    return o;
}

void eng_geo_inv_pt(GeoMat m, float sx, float sy, float *ox, float *oy) {
    float det = m.a * m.d - m.b * m.c;
    if (fabsf(det) < 1e-8f) { *ox = 0; *oy = 0; return; }
    float id = 1.0f / det;
    float dx = sx - m.e;
    float dy = sy - m.f;
    *ox = (dx * m.d - dy * m.c) * id;
    *oy = (dy * m.a - dx * m.b) * id;
}

/* --- SSE2 color filters & BGRA32 buffer helpers --- */

void eng_apply_theme_filter_sse2_ex(uint8_t *bgra, int pixel_count, ReadingTheme theme, bool smart_dark) {
    if (theme == THEME_LIGHT || pixel_count <= 0) return;
    int total_bytes = pixel_count * 4;
    if (theme == THEME_SEPIA) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i mult = _mm_setr_epi16(210, 238, 250, 256, 210, 238, 250, 256);
        int i = 0;
        for (; i + 16 <= total_bytes; i += 16) {
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(v, zero), mult), 8);
            __m128i hi = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(v, zero), mult), 8);
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total_bytes; i += 4) {
            bgra[i + 0] = (uint8_t)((bgra[i + 0] * 210) >> 8);
            bgra[i + 1] = (uint8_t)((bgra[i + 1] * 238) >> 8);
            bgra[i + 2] = (uint8_t)((bgra[i + 2] * 250) >> 8);
        }
    } else if (theme == THEME_DARK) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i ff   = _mm_set1_epi16(255);
        const __m128i mult = _mm_setr_epi16(202, 200, 200, 0, 202, 200, 200, 0);
        const __m128i addc = _mm_setr_epi16(36, 31, 28, 255, 36, 31, 28, 255);
        int i = 0;
        for (; i + 16 <= total_bytes; i += 16) {
            if (smart_dark && (bgra[i + 3] == 254 || bgra[i + 7] == 254 || bgra[i + 11] == 254 || bgra[i + 15] == 254)) {
                for (int k = 0; k < 16; k += 4) {
                    if (bgra[i + k + 3] == 254) {
                        bgra[i + k + 3] = 255;
                    } else {
                        bgra[i + k + 0] = (uint8_t)(36 + (((255 - bgra[i + k + 0]) * 202) >> 8));
                        bgra[i + k + 1] = (uint8_t)(31 + (((255 - bgra[i + k + 1]) * 200) >> 8));
                        bgra[i + k + 2] = (uint8_t)(28 + (((255 - bgra[i + k + 2]) * 200) >> 8));
                        bgra[i + k + 3] = 255;
                    }
                }
                continue;
            }
            __m128i v = _mm_loadu_si128((const __m128i *)(bgra + i));
            __m128i lo = _mm_sub_epi16(ff, _mm_unpacklo_epi8(v, zero));
            __m128i hi = _mm_sub_epi16(ff, _mm_unpackhi_epi8(v, zero));
            lo = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(lo, mult), 8));
            hi = _mm_add_epi16(addc, _mm_srli_epi16(_mm_mullo_epi16(hi, mult), 8));
            _mm_storeu_si128((__m128i *)(bgra + i), _mm_packus_epi16(lo, hi));
        }
        for (; i < total_bytes; i += 4) {
            if (smart_dark && bgra[i + 3] == 254) {
                bgra[i + 3] = 255;
            } else {
                bgra[i + 0] = (uint8_t)(36 + (((255 - bgra[i + 0]) * 202) >> 8));
                bgra[i + 1] = (uint8_t)(31 + (((255 - bgra[i + 1]) * 200) >> 8));
                bgra[i + 2] = (uint8_t)(28 + (((255 - bgra[i + 2]) * 200) >> 8));
                bgra[i + 3] = 255;
            }
        }
    }
}

void eng_apply_theme_filter_sse2(uint8_t *bgra, int pixel_count, ReadingTheme theme) {
    eng_apply_theme_filter_sse2_ex(bgra, pixel_count, theme, true);
}

bool eng_is_dark_page_slice(const uint8_t *bgra, int stride_px, int x0, int y0, int x1, int y1) {
    if (!bgra || stride_px <= 0 || x1 - x0 < 64 || y1 - y0 < 64) return false;
    int w = x1 - x0, h = y1 - y0;
    int dark_cnt = 0, white_cnt = 0, total = 0;
    for (int gy = 0; gy < 16; gy++) {
        int y = y0 + (gy * h + h / 2) / 16;
        if (y >= y1) y = y1 - 1;
        const uint8_t *row = bgra + (size_t)y * (size_t)stride_px * 4u;
        for (int gx = 0; gx < 16; gx++) {
            int x = x0 + (gx * w + w / 2) / 16;
            if (x >= x1) x = x1 - 1;
            const uint8_t *p = row + (size_t)x * 4u;
            int mx = p[0] > p[1] ? p[0] : p[1]; if (p[2] > mx) mx = p[2];
            int mn = p[0] < p[1] ? p[0] : p[1]; if (p[2] < mn) mn = p[2];
            if (mx < 90) dark_cnt++;
            else if (mn > 220) white_cnt++;
            total++;
        }
    }
    return (total > 0 && dark_cnt * 4 >= total * 3 && white_cnt * 10 <= total);
}

void eng_fill_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1, uint32_t bgra) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > bw) x1 = bw; if (y1 > bh) y1 = bh;
    if (x0 >= x1 || y0 >= y1) return;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)(bits + (size_t)y * (size_t)bw * 4);
        for (int x = x0; x < x1; x++) row[x] = bgra;
    }
}

void eng_blend_rect_bgra(uint8_t *bits, int bw, int bh, int x0, int y0, int x1, int y1,
                            uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > bw) x1 = bw; if (y1 > bh) y1 = bh;
    if (x0 >= x1 || y0 >= y1) return;
    uint32_t inv = 255u - (uint32_t)alpha;
    uint32_t a = (uint32_t)alpha;
    for (int y = y0; y < y1; y++) {
        uint8_t *p = bits + ((size_t)y * (size_t)bw + (size_t)x0) * 4;
        for (int x = x0; x < x1; x++, p += 4) {
            p[0] = (uint8_t)((p[0] * inv + b * a) >> 8);
            p[1] = (uint8_t)((p[1] * inv + g * a) >> 8);
            p[2] = (uint8_t)((p[2] * inv + r * a) >> 8);
            p[3] = 255;
        }
    }
}

uint32_t eng_colorref_to_bgra(COLORREF c) {
    return 0xFF000000u | ((uint32_t)GetRValue(c) << 16) | ((uint32_t)GetGValue(c) << 8) | (uint32_t)GetBValue(c);
}

void eng_free_band_dib(PdfEngineState *eng) {
    if (eng->band_dc)  { DeleteDC(eng->band_dc); eng->band_dc = NULL; }
    if (eng->band_bmp) { DeleteObject(eng->band_bmp); eng->band_bmp = NULL; }
    eng->band_bits = NULL;
    eng->band_w = 0;
    eng->band_h = 0;
}

bool eng_ensure_band_dib(PdfEngineState *eng, HDC hdc_ref, int w, int h) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (eng->band_bmp && eng->band_w == w && eng->band_h == h) return true;
    eng_free_band_dib(eng);
    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(hdc_ref, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); return false; }
    HDC dc = CreateCompatibleDC(hdc_ref);
    if (!dc) { DeleteObject(bmp); return false; }
    SelectObject(dc, bmp);
    eng->band_bmp = bmp;
    eng->band_dc = dc;
    eng->band_bits = (uint8_t *)bits;
    eng->band_w = w;
    eng->band_h = h;
    return true;
}

void eng_clear_crop_cache_unlocked(PdfEngineState *eng) {
    eng->crop_cache_page[0] = -1;
    eng->crop_cache_page[1] = -1;
    memset(eng->crop_cache_rect, 0, sizeof(eng->crop_cache_rect));
}

void eng_clear_interaction_cache_unlocked(PdfEngineState *eng) {
    free(eng->cache_chars); eng->cache_chars = NULL; eng->cache_char_count = 0;
    free(eng->cache_links); eng->cache_links = NULL; eng->cache_link_count = 0;
    eng->cache_has_text = false;
    eng->cache_has_links = false;
    eng->cache_page_index = -1;
}

bool eng_ensure_fallback_open_unlocked(PdfEngineState *eng) {
    if (eng->fallback_doc_open && fallback_client_is_running(eng->fallback)) {
        eng->fallback_last_use_tick = GetTickCount64();
        return true;
    }
    if (!eng->path_w[0]) return false;
    if (!eng->fallback) eng->fallback = fallback_client_create();
    if (!eng->fallback) return false;
    int32_t pc = 0; float w = 0, h = 0; bool npw = false;
    if (fallback_client_open(eng->fallback, eng->path_w, NULL, &pc, &w, &h, &npw)) {
        eng->fallback_doc_open = true;
        eng->fallback_last_use_tick = GetTickCount64();
        return true;
    }
    eng->fallback_doc_open = false;
    return false;
}

bool eng_get_effective_bounds_unlocked(PdfEngineState *eng, int32_t page_index, NiroRectF *out_bounds) {
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) return false;

    if (eng->auto_crop) {
        if (eng->crop_cache_page[0] == page_index) { *out_bounds = eng->crop_cache_rect[0]; return true; }
        if (eng->crop_cache_page[1] == page_index) { *out_bounds = eng->crop_cache_rect[1]; return true; }
    }

    NiroRectF raw = { 0, 0, 612.0f, 792.0f };
    NiroRectF eff = raw;
    if (eng->core) {
        NiroPageInfo pi;
        if (niro_core_get_page_info(eng->core, page_index, &pi)) {
            float cw = pi.crop_box.x1 - pi.crop_box.x0;
            float ch = pi.crop_box.y1 - pi.crop_box.y0;
            raw = (NiroRectF){ 0.0f, 0.0f, cw, ch };
            eff = raw;
            if (eng->auto_crop) {
                NiroRectF ink = {0};
                if (eng->renderer && niro_render_compute_ink_bbox(eng->renderer, eng->core, page_index, &ink) == NIRO_RENDER_OK) {
                    if (ink.x0 < 0) ink.x0 = 0; if (ink.y0 < 0) ink.y0 = 0;
                    if (ink.x1 > cw) ink.x1 = cw; if (ink.y1 > ch) ink.y1 = ch;
                    if ((ink.x1 - ink.x0) >= 8.0f && (ink.y1 - ink.y0) >= 8.0f) {
                        const float pad = 10.0f;
                        eff.x0 = fmaxf(0.0f, ink.x0 - pad);
                        eff.y0 = fmaxf(0.0f, ink.y0 - pad);
                        eff.x1 = fminf(cw, ink.x1 + pad);
                        eff.y1 = fminf(ch, ink.y1 + pad);
                    }
                } else if (eng_ensure_fallback_open_unlocked(eng)) {
                    fallback_client_get_page_bounds(eng->fallback, page_index, true, &eff.x0, &eff.y0, &eff.x1, &eff.y1);
                }
            }
        }
    } else if (eng->fallback_doc_open) {
        if (!fallback_client_get_page_bounds(eng->fallback, page_index, eng->auto_crop, &eff.x0, &eff.y0, &eff.x1, &eff.y1))
            return false;
    } else {
        return false;
    }

    if (eng->auto_crop) {
        eng->crop_cache_page[1] = eng->crop_cache_page[0];
        eng->crop_cache_rect[1] = eng->crop_cache_rect[0];
        eng->crop_cache_page[0] = page_index;
        eng->crop_cache_rect[0] = eff;
    }
    *out_bounds = eff;
    return true;
}

void eng_ensure_cache_page(PdfEngineState *eng, int32_t page_index, bool need_text, bool need_links) {
    if (!eng->is_open || page_index < 0 || page_index >= eng->page_count) return;
    if (eng->cache_page_index != page_index) {
        eng_clear_interaction_cache_unlocked(eng);
        eng->cache_page_index = page_index;
        eng_get_effective_bounds_unlocked(eng, page_index, &eng->cache_bounds);
    }
    if (need_links && !eng->cache_has_links) {
        if (eng->core) {
            NiroCoreLink tmp[128];
            int32_t cnt = niro_core_load_page_links(eng->core, page_index, tmp, 128);
            if (cnt > 0) {
                eng->cache_links = (NiroCoreLink *)malloc((size_t)cnt * sizeof(NiroCoreLink));
                if (eng->cache_links) {
                    memcpy(eng->cache_links, tmp, (size_t)cnt * sizeof(NiroCoreLink));
                    eng->cache_link_count = cnt;
                }
            }
        } else if (eng_ensure_fallback_open_unlocked(eng)) {
            int32_t cnt = 0;
            FbLinkRec *recs = fallback_client_load_links(eng->fallback, page_index, &cnt);
            if (recs && cnt > 0) {
                eng->cache_links = (NiroCoreLink *)calloc((size_t)cnt, sizeof(NiroCoreLink));
                if (eng->cache_links) {
                    for (int32_t i = 0; i < cnt; i++) {
                        eng->cache_links[i].rect = (NiroRectF){ recs[i].x0, recs[i].y0, recs[i].x1, recs[i].y1 };
                        eng->cache_links[i].is_internal = recs[i].is_internal != 0;
                        eng->cache_links[i].target_page = recs[i].target_page;
                        strncpy_s(eng->cache_links[i].uri, sizeof(eng->cache_links[i].uri), recs[i].uri, _TRUNCATE);
                    }
                    eng->cache_link_count = cnt;
                }
            }
            free(recs);
        }
        eng->cache_has_links = true;
    }
    if (need_text && !eng->cache_has_text) {
        if (eng->core) {
            NiroCharVec vec = {0};
            if (niro_search_extract_page(eng->core, page_index, false, false, &eng->search_scratch, &vec) && vec.len > 0) {
                eng->cache_chars = (CachedChar *)malloc(vec.len * sizeof(CachedChar));
                if (eng->cache_chars) {
                    for (size_t i = 0; i < vec.len; i++) {
                        eng->cache_chars[i].cp = vec.items[i].orig_cp;
                        eng->cache_chars[i].rect = (NiroRectF){ vec.items[i].x0, vec.items[i].y0, vec.items[i].x1, vec.items[i].y1 };
                        eng->cache_chars[i].newline_after = vec.items[i].newline_after;
                    }
                    eng->cache_char_count = (int32_t)vec.len;
                }
            }
            niro_char_vec_free(&vec);
        } else if (eng_ensure_fallback_open_unlocked(eng)) {
            int32_t cnt = 0;
            FbTextChar *fc = fallback_client_extract_text(eng->fallback, page_index, &cnt);
            if (fc && cnt > 0) {
                eng->cache_chars = (CachedChar *)malloc((size_t)cnt * sizeof(CachedChar));
                if (eng->cache_chars) {
                    for (int32_t i = 0; i < cnt; i++) {
                        eng->cache_chars[i].cp = fc[i].cp;
                        eng->cache_chars[i].rect = (NiroRectF){ fc[i].x0, fc[i].y0, fc[i].x1, fc[i].y1 };
                        eng->cache_chars[i].newline_after = fc[i].newline_after;
                    }
                    eng->cache_char_count = cnt;
                }
            }
            free(fc);
        }
        eng->cache_has_text = true;
    }
}

