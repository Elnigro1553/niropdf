#ifndef NIRO_STORAGE_INTERNAL_H
#define NIRO_STORAGE_INTERNAL_H

#include "storage.h"
#include "i18n.h"

bool st_get_store_dir(wchar_t *out_dir, size_t cap);
char *st_read_file_utf8(const wchar_t *path_w, size_t *out_len);
bool st_write_file_utf8(const wchar_t *path_w, const char *data, size_t len);
const char *st_skip_ws(const char *p);
const char *st_json_find_char_outside_strings(const char *p, const char *end, char target);
const char *st_json_find_matching(const char *open, const char *end, char open_ch, char close_ch);
bool st_json_find_key_in_object(const char *obj_start, const char *obj_end, const char *key, const char **out_val);
bool st_json_parse_string(const char *p, char *out, size_t cap);
void st_json_append_escaped(char *dst, size_t cap, size_t *pos, const char *s);

#endif /* NIRO_STORAGE_INTERNAL_H */