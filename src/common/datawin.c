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
    uint32_t count = bk_u32(b, c->offset);
    if (count > (c->size - 4u) / 4u)
        return -2;
    dw->strg_offsets_off = c->offset + 4;
    dw->strg_count = count;
    return 0;
}

/* GEN8 payload byte 1 selects the CODE layout. The original synthetic
   fixture now sets its intended version explicitly. */
static int dw_parse_code(DwFile *dw) {
    const DwChunk *c = dw_chunk(dw, "CODE");
    if (!c || c->size < 4)
        return -1;
    const DwChunk *g = dw_chunk(dw, "GEN8");
    const uint32_t version = g && g->size >= 2 ? bk_u8(&dw->file, g->offset + 1) : 0;
    if (version != 14 && version != 15 && version != 16)
        return -1;
    uint32_t count = bk_u32(&dw->file, c->offset);
    if (count > (c->size - 4u) / 4u)
        return -2;
    dw->code_count = count;
    dw->code_list_off = c->offset + 4;
    dw->code_version = (int)version;
    return 0;
}

static int dw_parse_vari_func(DwFile *dw) {
    if (dw->code_version != 15 && dw->code_version != 16)
        return 0;
    const DwChunk *v = dw_chunk(dw, "VARI");
    if (v && v->size) {
        if (v->size < 12 || (v->size - 12u) % 20u)
            return -4;
        dw->vari_list_off = v->offset + 12u;
        dw->vari_count = (v->size - 12u) / 20u;
    }
    const DwChunk *f = dw_chunk(dw, "FUNC");
    if (f && f->size) {
        if (f->size < 4)
            return -5;
        const uint32_t count = bk_u32(&dw->file, f->offset);
        if (count > (f->size - 4u) / 12u)
            return -5;
        dw->func_content_off = f->offset + 4u;
        dw->func_count = count;
        /* CodeLocals: counted list of variable-length records after the
           function records. Each record: LocalsCount, code entry name,
           then LocalsCount Index/Name pairs (8 bytes each). */
        uint32_t p = f->offset + 4u + 12u * count;
        uint32_t end = f->offset + f->size;
        if (p == end) {
            dw->codelocals_count = 0;
        } else {
            if (end - p < 4u) return -5;
            uint32_t n = bk_u32(&dw->file, p);
            dw->codelocals_count = n;
            dw->codelocals_off = p;
            p += 4u;
            for (uint32_t i = 0; i < n; i++) {
                if (end - p < 8u) return -5;
                uint32_t locals = bk_u32(&dw->file, p);
                if (locals > (end - p - 8u) / 8u) return -5;
                p += 8u + 8u * locals;
            }
            if (p != end) return -5;
        }
    }
    const DwChunk *rm = dw_chunk(dw, "ROOM");
    if (rm && rm->size) {
        if (rm->size < 4 || bk_u32(&dw->file, rm->offset) > (rm->size - 4u) / 4u)
            return -7;
        dw->room_list_off = rm->offset + 4u;
        dw->room_count = bk_u32(&dw->file, rm->offset);
    }
    /* GEN8 room order: the documented NumberCount + Numbers tail (the old
       PaddingNumbers field is the room order list). */
    const DwChunk *g8 = dw_chunk(dw, "GEN8");
    if (g8 && g8->size >= 132u) {
        uint32_t n = bk_u32(&dw->file, g8->offset + 128u);
        if (n <= (g8->size - 132u) / 4u) {
            dw->room_order_off = g8->offset + 132u;
            dw->room_order_count = n;
        }
    }
    const DwChunk *oj = dw_chunk(dw, "OBJT");
    if (oj && oj->size) {
        if (oj->size < 4 || bk_u32(&dw->file, oj->offset) > (oj->size - 4u) / 4u)
            return -6;
        dw->objt_list_off = oj->offset + 4u;
        dw->objt_count = bk_u32(&dw->file, oj->offset);
    }
    return 0;
}

int dw_objt_def(const DwFile *dw, uint32_t index, DwObjDef *out) {
    if (index >= dw->objt_count)
        return -1;
    const Buf *b = &dw->file;
    uint32_t rec = bk_u32(b, dw->objt_list_off + index * 4u);
    /* 44-byte prefix + 36-byte physics + events section at offset 80 */
    if (!bk_in(b, rec, 80 + 56) || rec < dw->objt_list_off + dw->objt_count * 4u)
        return -2;
    out->name = bk_u32(b, rec);
    out->sprite_index = bk_i32(b, rec + 4);
    out->visible = bk_u32(b, rec + 8);
    out->solid = bk_u32(b, rec + 12);
    out->depth = bk_i32(b, rec + 16);
    out->persistent = bk_u32(b, rec + 20);
    out->parent_id = bk_i32(b, rec + 24);
    out->texture_mask_id = bk_i32(b, rec + 28);
    out->events_off = rec + 80;

    return 0;
}

int dw_room_def(const DwFile *dw, uint32_t index, DwRoomDef *out) {
    if (index >= dw->room_count)
        return -1;
    const Buf *b = &dw->file;
    uint32_t rec = bk_u32(b, dw->room_list_off + index * 4u);
    const DwChunk *rm = dw_chunk(dw, "ROOM");
    if (!rm || rec < dw->room_list_off + dw->room_count * 4u ||
        rec > rm->offset + rm->size || rm->offset + rm->size - rec < 84)
        return -2;
    out->name = bk_u32(b, rec);
    out->caption = bk_u32(b, rec + 4);
    out->width = bk_u32(b, rec + 8);
    out->height = bk_u32(b, rec + 12);
    out->speed = bk_u32(b, rec + 16);
    out->persistent = bk_u32(b, rec + 20);
    out->creation_code_id = bk_i32(b, rec + 32);
    out->obj_list_off = bk_u32(b, rec + 48);
    return 0;
}

int dw_startup_room(const DwFile *dw) {
    if (!dw->room_order_count)
        return -1;
    uint32_t idx = bk_u32(&dw->file, dw->room_order_off);
    return idx < dw->room_count ? (int)idx : -1;
}

int dw_next_room(const DwFile *dw, int32_t current) {
    int next = -1, seen = 0;
    for (uint32_t i = 0; i < dw->room_order_count; ++i) {
        uint32_t idx = bk_u32(&dw->file, dw->room_order_off + i * 4u);
        if (idx != (uint32_t)current) continue;
        if (seen++ || i + 1 >= dw->room_order_count) return -1;
        uint32_t following = bk_u32(&dw->file, dw->room_order_off + (i + 1) * 4u);
        if (following >= dw->room_count || following == idx) return -1;
        next = (int)following;
    }
    return next;
}

uint32_t dw_room_instance_count(const DwFile *dw, const DwRoomDef *room) {
    const Buf *b = &dw->file;
    const DwChunk *rm = dw_chunk(dw, "ROOM");
    if (!rm || room->obj_list_off < rm->offset ||
        room->obj_list_off > rm->offset + rm->size ||
        rm->offset + rm->size - room->obj_list_off < 4u)
        return 0;
    uint32_t n = bk_u32(b, room->obj_list_off);
    if (n > (rm->offset + rm->size - room->obj_list_off - 4u) / 4u)
        return 0;
    return n;
}

int dw_room_instance(const DwFile *dw, const DwRoomDef *room, uint32_t index,
                     DwInstance *out) {
    const Buf *b = &dw->file;
    if (index >= dw_room_instance_count(dw, room))
        return -1;
    uint32_t rec = bk_u32(b, room->obj_list_off + 4 + 4 * index);
    const DwChunk *rm = dw_chunk(dw, "ROOM");
    if (!rm || rec < rm->offset || rec > rm->offset + rm->size ||
        rm->offset + rm->size - rec < 40u) /* v16: 36 bytes + one word */
        return -2;
    out->x = bk_i32(b, rec);
    out->y = bk_i32(b, rec + 4);
    out->object_id = bk_i32(b, rec + 8);
    out->instance_id = bk_u32(b, rec + 12);
    out->creation_code_id = bk_i32(b, rec + 16);
    return 0;
}

static int event_code_at(const DwFile *dw, uint32_t event) {
    const Buf *b = &dw->file;
    if (!bk_in(b, event, 12) || !bk_u32(b, event + 4))
        return -1;
    uint32_t action = bk_u32(b, event + 8);
    if (!bk_in(b, action, 56))
        return -1;
    int32_t code_id = bk_i32(b, action + 32);
    if (code_id < 0 || code_id >= (int32_t)dw->code_count)
        return -1;
    return code_id;
}

int dw_objt_event_code(const DwFile *dw, const DwObjDef *obj,
                       uint32_t event_type) {
    const Buf *b = &dw->file;
    if (event_type >= 13 || !bk_in(b, obj->events_off, 4 + 4 * event_type + 4))
        return -1;
    if (bk_u32(b, obj->events_off) != 13u)
        return -1; /* unexpected events layout */
    uint32_t list = bk_u32(b, obj->events_off + 4 + 4 * event_type);
    if (!bk_in(b, list, 8) || !bk_u32(b, list))
        return -1;
    return event_code_at(dw, bk_u32(b, list + 4));
}

int dw_objt_event_single_action(const DwFile *dw, const DwObjDef *obj,
                                uint32_t type, uint32_t subtype, int *code) {
    const Buf *b = &dw->file;
    const DwChunk *oj = dw_chunk(dw, "OBJT");
    *code = -1;
    if (!oj || type >= 13 || !bk_in(b, obj->events_off, 56) ||
        bk_u32(b, obj->events_off) != 13u) return -1;
    uint32_t end = oj->offset + oj->size;
    uint32_t list = bk_u32(b, obj->events_off + 4 + 4 * type);
    if (list < oj->offset || list > end || end - list < 4) return -1;
    uint32_t count = bk_u32(b, list);
    if (count > (end - list - 4) / 4) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t e = bk_u32(b, list + 4 + 4 * i);
        if (e < oj->offset || e > end || end - e < 8) return -1;
        if (bk_u32(b, e) != subtype) continue;
        if (*code >= 0 || bk_u32(b, e + 4) != 1 || end - e < 12) return -1;
        uint32_t action = bk_u32(b, e + 8);
        if (action < oj->offset || action > end || end - action < 56) return -1;
        *code = event_code_at(dw, e);
        if (*code < 0) return -1;
    }
    return 0;
}

int dw_objt_event_code_subtype(const DwFile *dw, const DwObjDef *obj,
                               uint32_t event_type, uint32_t subtype) {
    const Buf *b = &dw->file;
    if (event_type >= 13 || !bk_in(b, obj->events_off, 4 + 4 * event_type + 4))
        return -1;
    if (bk_u32(b, obj->events_off) != 13u)
        return -1;
    uint32_t list = bk_u32(b, obj->events_off + 4 + 4 * event_type);
    if (!bk_in(b, list, 4))
        return -1;
    uint32_t n = bk_u32(b, list);
    const DwChunk *oj = dw_chunk(dw, "OBJT");
    if (!oj || n > (oj->offset + oj->size - list - 4u) / 4u)
        return -1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t event = bk_u32(b, list + 4 + 4 * i);
        if (bk_in(b, event, 4) && bk_u32(b, event) == subtype)
            return event_code_at(dw, event);
    }
    return -1;
}

int dw_scpt_count(const DwFile *dw, uint32_t *count) {
    const DwChunk *c = NULL;
    *count = 0;
    for (int i = 0; i < dw->nchunks; ++i) {
        if (memcmp(dw->chunks[i].name, "SCPT", 4)) continue;
        if (c) return -1;
        c = &dw->chunks[i];
    }
    if (!c) return 0;
    if (c->size < 4) return -1;
    *count = bk_u32(&dw->file, c->offset);
    return *count <= (c->size - 4u) / 4u ? 0 : -1;
}

int dw_scpt_def(const DwFile *dw, uint32_t count, uint32_t index,
                 const char **name, int32_t *code) {
    *name = NULL;
    *code = -1;
    const DwChunk *sc = dw_chunk(dw, "SCPT"), *st = dw_chunk(dw, "STRG");
    const Buf *b = &dw->file;
    if (!sc || !st || sc->size < 4 || count > (sc->size - 4u) / 4u ||
        index >= count) return -1;
    uint32_t first = sc->offset + 4u + 4u * count;
    uint32_t end = sc->offset + sc->size;
    uint32_t rec = bk_u32(b, sc->offset + 4u + 4u * index);
    if (!rec) return 0;
    if (rec < first || rec > end || end - rec < 8u) return -1;
    uint32_t ptr = bk_u32(b, rec);
    if (st->size < 4 || dw->strg_count > (st->size - 4u) / 4u) return -1;
    uint32_t strings = st->offset + 4u + 4u * dw->strg_count;
    uint32_t str_end = st->offset + st->size;
    if (ptr < 4u || ptr - 4u < strings || ptr >= str_end) return -1;
    uint32_t len = bk_u32(b, ptr - 4u);
    if (!len || len >= str_end - ptr || b->data[ptr + len] ||
        memchr(b->data + ptr, 0, len)) return -1;
    int32_t target = bk_i32(b, rec + 4u);
    DwCodeEntry entry;
    if (target < -1 || (target >= 0 && dw_code_entry(dw, (uint32_t)target, &entry)))
        return -1;
    *name = (const char *)b->data + ptr;
    *code = target;
    return 0;
}

int dw_codelocals_def(const DwFile *dw, uint32_t index, DwCodeLocals *out) {
    if (index >= dw->codelocals_count || !dw->codelocals_off)
        return -1;
    const Buf *b = &dw->file;
    uint32_t p = dw->codelocals_off + 4u;
    for (uint32_t i = 0; i <= index; i++) {
        uint32_t locals = bk_u32(b, p);
        if (i == index) {
            out->locals_count = locals;
            out->name = bk_u32(b, p + 4);
            out->locals_off = p + 8;
            return 0;
        }
        p += 8u + 8u * locals;
    }
    return -1;
}

int dw_open(DwFile *dw, const void *data, size_t size) {
    dw->file.data = (const uint8_t *)data;
    dw->file.size = size;
    dw->nchunks = 0;
    dw->has_gen8 = 0;
    dw->strg_count = 0;
    dw->code_count = 0;
    dw->code_version = 0;
    dw->vari_count = 0;
    dw->func_count = 0;
    int rc = dw_parse_form(dw);
    if (rc)
        return rc;
    dw_parse_gen8(dw);
    dw_parse_strg(dw);
    dw_parse_code(dw);
    return dw_parse_vari_func(dw);
}

const char *dw_str(const DwFile *dw, uint32_t str_ptr) {
    if (str_ptr == 0 || !bk_in(&dw->file, str_ptr, 1))
        return 0;
    return (const char *)dw->file.data + str_ptr;
}

/* Instruction operands contain an index. Metadata fields still use absolute
   character addresses and must not be decoded as indexes. */
uint32_t dw_str_index(const DwFile *dw, uint32_t index) {
    if (index >= dw->strg_count)
        return 0;
    const DwChunk *c = dw_chunk(dw, "STRG");
    const Buf *b = &dw->file;
    const uint32_t end = c->offset + c->size;
    const uint32_t records = dw->strg_offsets_off + 4u * dw->strg_count;
    const uint32_t record = bk_u32(b, dw->strg_offsets_off + 4u * index);
    if (record < records || record > end || end - record < 5u)
        return 0;
    const uint32_t length = bk_u32(b, record);
    const uint32_t chars = record + 4u;
    if (length >= end - chars || b->data[chars + length] != 0)
        return 0;
    return chars;
}

uint32_t dw_str_len(const DwFile *dw, uint32_t str_ptr) {
    if (str_ptr < 4 || !bk_in(&dw->file, str_ptr - 4, 4))
        return 0;
    return bk_u32(&dw->file, str_ptr - 4);
}

int dw_code_entry(const DwFile *dw, uint32_t index, DwCodeEntry *out) {
    if (index >= dw->code_count)
        return -1;
    const DwChunk *c = dw_chunk(dw, "CODE");
    const Buf *b = &dw->file;
    const uint32_t end = c->offset + c->size;
    const uint32_t records = dw->code_list_off + dw->code_count * 4u;
    const uint32_t e = bk_u32(b, dw->code_list_off + index * 4u);
    const uint32_t record_size = dw->code_version == 14 ? 8u : 20u;
    if (e < records || e > end || record_size > end - e)
        return -2;

    int64_t start = (int64_t)e + 8;
    out->locals_count = 0;
    out->arguments_count = 0;
    if (dw->code_version != 14) {
        uint32_t relative = bk_u32(b, e + 12);
        int64_t delta = relative <= INT32_MAX ? relative : (int64_t)relative - INT64_C(4294967296);
        start = (int64_t)e + 12 + delta;
        out->locals_count = bk_u16(b, e + 8);
        out->arguments_count = bk_u16(b, e + 10) & 0x7FFFu;
    }
    uint32_t length = bk_u32(b, e + 4);
    if (start < records || start > end || length > end - (uint32_t)start)
        return -3;
    out->name = bk_u32(b, e);
    out->length = length;
    out->code_offset = (uint32_t)start;
    out->entry_offset = e;
    return 0;
}

int dw_vari_def(const DwFile *dw, uint32_t index, DwRefDef *out) {
    if (index >= dw->vari_count)
        return -1;
    const Buf *b = &dw->file;
    uint32_t e = dw->vari_list_off + index * 20u;
    if (!bk_in(b, e, 20))
        return -2;
    out->name = bk_u32(b, e);
    out->instance_type = bk_i32(b, e + 4);
    out->var_id = bk_i32(b, e + 8);
    out->occurrences = bk_u32(b, e + 12);
    out->first_address = bk_u32(b, e + 16);
    return 0;
}

int dw_func_def(const DwFile *dw, uint32_t index, DwRefDef *out) {
    const Buf *b = &dw->file;
    if (index >= dw->func_count)
        return -1;
    uint32_t e = dw->func_content_off + index * 12u;
    uint32_t name = bk_u32(b, e);
    if (!dw_str(dw, name))
        return -1;
    out->name = name;
    out->instance_type = 0;
    out->var_id = 0;
    out->occurrences = bk_u32(b, e + 4);
    out->first_address = bk_u32(b, e + 8);
    return 0;
}

/* SPRT sprites (documented GMS 1.x record): counted pointer table, then
   per-sprite name/width/height at +0/+4/+8, origin at +48/+52, texture
   count at +56 and an absolute TPAG pointer list at +60. */
uint32_t dw_sprite_count(const DwFile *dw) {
    const DwChunk *c = dw_chunk(dw, "SPRT");
    if (!c || c->size < 4)
        return 0;
    const Buf *b = &dw->file;
    uint32_t n = bk_u32(b, c->offset);
    if (n > (c->size - 4u) / 4u)
        return 0;
    return n;
}

int dw_sprite_def(const DwFile *dw, uint32_t index, DwSpriteDef *out) {
    if (index >= dw_sprite_count(dw))
        return -1;
    const DwChunk *c = dw_chunk(dw, "SPRT");
    const Buf *b = &dw->file;
    uint32_t rec = bk_u32(b, c->offset + 4 + 4 * index);
    if (!bk_in(b, rec, 64))
        return -1;
    out->name = bk_u32(b, rec);
    if (!dw_str(dw, out->name))
        return -1;
    out->width = bk_i32(b, rec + 4);
    out->height = bk_i32(b, rec + 8);
    out->origin_x = bk_i32(b, rec + 48);
    out->origin_y = bk_i32(b, rec + 52);
    out->texture_count = bk_i32(b, rec + 56);
    if (out->texture_count < 0
        || !bk_in(b, rec + 60, 4u * (uint32_t)out->texture_count))
        return -1;
    return 0;
}

int dw_sprite_tpag(const DwFile *dw, uint32_t sprite, uint32_t subimg,
                   DwTpagEntry *out) {
    DwSpriteDef def;
    if (dw_sprite_def(dw, sprite, &def))
        return -1;
    if (subimg >= (uint32_t)def.texture_count)
        return -1;
    const DwChunk *c = dw_chunk(dw, "SPRT");
    const Buf *b = &dw->file;
    uint32_t rec = bk_u32(b, c->offset + 4 + 4 * sprite);
    uint32_t tpag = bk_u32(b, rec + 60 + 4 * subimg);
    if (!bk_in(b, tpag, 22))
        return -1;
    out->x = bk_u16(b, tpag);
    out->y = bk_u16(b, tpag + 2);
    out->width = bk_u16(b, tpag + 4);
    out->height = bk_u16(b, tpag + 6);
    out->render_x = bk_u16(b, tpag + 8);
    out->render_y = bk_u16(b, tpag + 10);
    out->bound_x = bk_u16(b, tpag + 12);
    out->bound_y = bk_u16(b, tpag + 14);
    out->bound_w = bk_u16(b, tpag + 16);
    out->bound_h = bk_u16(b, tpag + 18);
    out->sheet_id = bk_u16(b, tpag + 20);
    return 0;
}

int dw_txtr_entry(const DwFile *dw, uint32_t index, DwTxtrEntry *out) {
    const DwChunk *c = dw_chunk(dw, "TXTR");
    if (!c || c->size < 4)
        return -1;
    const Buf *b = &dw->file;
    uint32_t n = bk_u32(b, c->offset);
    if (index >= n || n > (c->size - 4u) / 4u)
        return -1;
    uint32_t rec = bk_u32(b, c->offset + 4 + 4 * index);
    if (!bk_in(b, rec, 8))
        return -1;
    out->scaled = bk_u32(b, rec);
    out->png_off = bk_u32(b, rec + 4);
    /* the documented payload starts with the PNG signature */
    static const uint8_t sig[4] = {137, 80, 78, 71};
    if (!bk_in(b, out->png_off, 8)
        || memcmp(b->data + out->png_off, sig, 4))
        return -1;
    return 0;
}
