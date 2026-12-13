#include "datawin.h"

static int dw_parse_form(DwFile *dw) {
    const Buf *b = &dw->file;
    if (b->size < 8 || bk_u32(b, 0) != 0x4D524F46u /* "FORM" */)
        return -1;
    uint32_t form_size = bk_u32(b, 4);
    if (form_size > UINT32_MAX - 8u || (size_t)form_size != b->size - 8u)
        return -2;

    uint32_t end = form_size + 8u;
    uint32_t off = 8;
    dw->nchunks = 0;
    while (off < end) {
        if (end - off < 8u || dw->nchunks == DW_MAX_CHUNKS)
            return -3;
        DwChunk *c = &dw->chunks[dw->nchunks];
        memcpy(c->name, b->data + off, 4);
        c->name[4] = 0;
        c->size = bk_u32(b, off + 4u);
        c->offset = off + 8u;
        if (c->size > end - c->offset)
            return -3;
        dw->nchunks++;
        off = c->offset + c->size;
    }
    return 0;
}

const DwChunk *dw_chunk(const DwFile *dw, const char name[4]) {
    for (int i = 0; i < dw->nchunks; i++)
        if (memcmp(dw->chunks[i].name, name, 4) == 0)
            return &dw->chunks[i];
    return 0;
}

static int dw_parse_gen8(DwFile *dw) {
    const DwChunk *c = dw_chunk(dw, "GEN8");
    if (!c || c->size < 104)
        return -1;
    const Buf *b = &dw->file;
    uint32_t o = c->offset;
    dw->has_gen8 = 1;
    dw->gen8_filename = bk_u32(b, o + 4);
    dw->gen8_config = bk_u32(b, o + 8);
    dw->gen8_game_id = bk_u32(b, o + 20);
    dw->gen8_name = bk_u32(b, o + 40);
    dw->gen8_major = bk_u32(b, o + 44);
    dw->gen8_minor = bk_u32(b, o + 48);
    dw->gen8_release = bk_u32(b, o + 52);
    dw->gen8_build = bk_u32(b, o + 56);
    dw->gen8_window_w = bk_u32(b, o + 60);
    dw->gen8_window_h = bk_u32(b, o + 64);
    dw->gen8_display_name = bk_u32(b, o + 100);
    return 0;
}

static int dw_parse_strg(DwFile *dw) {
    const DwChunk *c = dw_chunk(dw, "STRG");
    if (!c || c->size < 4)
        return -1;
    const Buf *b = &dw->file;
    dw->strg_count = bk_u32(b, c->offset);
    dw->strg_offsets_off = c->offset + 4;
    if (!bk_in(b, dw->strg_offsets_off, dw->strg_count * 4u))
        return -2;
    return 0;
}

/* Detect CODE entry layout: v15 entries are 20 bytes with a plausible absolute
   code offset in the last field; v14 entries are variable-length with inline
   code. We probe the first entry's v15 interpretation. */
static int dw_parse_code(DwFile *dw) {
    const DwChunk *c = dw_chunk(dw, "CODE");
    if (!c || c->size < 4)
        return -1;
    const Buf *b = &dw->file;
    dw->code_count = bk_u32(b, c->offset);
    dw->code_list_off = c->offset + 4;
    if (!bk_in(b, dw->code_list_off, dw->code_count * 4u))
        return -2;
    dw->code_version = 14;
    if (dw->code_count > 0) {
        uint32_t e = bk_u32(b, dw->code_list_off);
        if (bk_in(b, e, 20)) {
            uint32_t code_off = bk_u32(b, e + 16);
            uint32_t rel = bk_u32(b, e + 12);
            uint32_t len = bk_u32(b, e + 4);
            uint32_t via_rel = e + 12 + rel;
            if (len > 0 && len <= c->size &&
                (bk_in(b, code_off, len) || bk_in(b, via_rel, len)))
                dw->code_version = 15;
        }
    }
    return 0;
}

static int dw_parse_vari_func(DwFile *dw) {
    const Buf *b = &dw->file;
    const DwChunk *v = dw_chunk(dw, "VARI");
    if (v && v->size >= 4) {
        dw->vari_count = bk_u32(b, v->offset);
        dw->vari_list_off = v->offset + 4;
        if (!bk_in(b, dw->vari_list_off, dw->vari_count * 4u))
            return -1;
    }
    const DwChunk *f = dw_chunk(dw, "FUNC");
    if (f && f->size >= 12) {
        dw->func_content_off = f->offset;
        dw->func_content_size = f->size;
        dw->func_count = f->size / 12; /* best case; dw_func_def bounds-checks */
    }
    return 0;
}

int dw_open(DwFile *dw, const void *data, size_t size) {
    dw->file.data = (const uint8_t *)data;
    dw->file.size = size;
    dw->nchunks = 0;
    dw->has_gen8 = 0;
    dw->strg_count = 0;
    dw->code_count = 0;
    dw->vari_count = 0;
    dw->func_count = 0;
    int rc = dw_parse_form(dw);
    if (rc)
        return rc;
    dw_parse_gen8(dw);
    dw_parse_strg(dw);
    dw_parse_code(dw);
    dw_parse_vari_func(dw);
    return 0;
}

const char *dw_str(const DwFile *dw, uint32_t str_ptr) {
    if (str_ptr == 0 || !bk_in(&dw->file, str_ptr, 1))
        return 0;
    return (const char *)dw->file.data + str_ptr;
}

uint32_t dw_str_len(const DwFile *dw, uint32_t str_ptr) {
    if (str_ptr < 4 || !bk_in(&dw->file, str_ptr - 4, 4))
        return 0;
    return bk_u32(&dw->file, str_ptr - 4);
}

int dw_code_entry(const DwFile *dw, uint32_t index, DwCodeEntry *out) {
    if (index >= dw->code_count)
        return -1;
    const Buf *b = &dw->file;
    uint32_t e = bk_u32(b, dw->code_list_off + index * 4);
    if (dw->code_version == 15) {
        if (!bk_in(b, e, 20))
            return -2;
        out->name = bk_u32(b, e);
        out->length = bk_u32(b, e + 4);
        out->locals_count = bk_u16(b, e + 8);
        out->arguments_count = bk_u16(b, e + 10);
        uint32_t rel = bk_u32(b, e + 12);
        out->code_offset = bk_u32(b, e + 16);
        if (!bk_in(b, out->code_offset, out->length))
            out->code_offset = e + 12 + rel; /* twin: relative addressing */
        out->entry_offset = e;
        if (!bk_in(b, out->code_offset, out->length))
            return -3;
        return 0;
    }
    /* v14: u32 name, u32 length, inline bytecode */
    if (!bk_in(b, e, 8))
        return -2;
    out->name = bk_u32(b, e);
    out->length = bk_u32(b, e + 4);
    out->locals_count = 0;
    out->arguments_count = 0;
    out->code_offset = e + 8;
    out->entry_offset = e;
    if (!bk_in(b, out->code_offset, out->length))
        return -3;
    return 0;
}

int dw_vari_def(const DwFile *dw, uint32_t index, DwRefDef *out) {
    if (index >= dw->vari_count)
        return -1;
    const Buf *b = &dw->file;
    uint32_t e = bk_u32(b, dw->vari_list_off + index * 4);
    if (!bk_in(b, e, 20))
        return -2;
    out->name = bk_u32(b, e);
    out->occurrences = bk_u32(b, e + 12);
    out->first_address = bk_u32(b, e + 16);
    return 0;
}

int dw_func_def(const DwFile *dw, uint32_t index, DwRefDef *out) {
    const Buf *b = &dw->file;
    uint32_t e = dw->func_content_off + index * 12;
    if (!dw->func_content_size || !bk_in(b, e, 12) ||
        e + 12 > dw->func_content_off + dw->func_content_size)
        return -1;
    uint32_t name = bk_u32(b, e);
    if (!dw_str(dw, name))
        return -1;
    out->name = name;
    out->occurrences = bk_u32(b, e + 4);
    out->first_address = bk_u32(b, e + 8);
    return 0;
}
