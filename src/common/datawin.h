/* data.win container parsing: FORM, chunk directory, GEN8, STRG, CODE,
   VARI and FUNC. Clean-room implementation from docs/format.md. */
#ifndef DATAWIN_H
#define DATAWIN_H

#include "bytes.h"

#define DW_MAX_CHUNKS 64

typedef struct {
    char name[5];
    uint32_t offset; /* absolute offset of chunk content */
    uint32_t size;   /* content size */
} DwChunk;

typedef struct {
    uint32_t name;        /* absolute offset -> STRG chars */
    uint32_t length;      /* bytecode length in bytes */
    uint16_t locals_count;
    uint16_t arguments_count;
    uint32_t code_offset; /* absolute offset of bytecode */
    uint32_t entry_offset;/* absolute offset of this entry */
} DwCodeEntry;

typedef struct {
    uint32_t name;
    int32_t instance_type; /* VARI only; 0 for FUNC */
    int32_t var_id;        /* VARI only; 0 for FUNC */
    uint32_t occurrences;
    uint32_t first_address;
} DwRefDef;

typedef struct {
    Buf file;

    int nchunks;
    DwChunk chunks[DW_MAX_CHUNKS];

    /* GEN8 */
    int has_gen8;
    uint32_t gen8_game_id;
    uint32_t gen8_major, gen8_minor, gen8_release, gen8_build;
    uint32_t gen8_window_w, gen8_window_h;
    uint32_t gen8_name;         /* string ptrs (absolute offsets to chars) */
    uint32_t gen8_display_name;
    uint32_t gen8_filename;
    uint32_t gen8_config;

    /* STRG */
    uint32_t strg_count;
    uint32_t strg_offsets_off;  /* absolute offset of the offsets array */

    /* CODE */
    int code_version;           /* 14, 15, or 16 from GEN8; 0 if unsupported or unavailable */
    uint32_t code_count;
    uint32_t code_list_off;     /* absolute offset of pointer array */

    /* VARI / FUNC */
    uint32_t vari_count, vari_list_off;
    uint32_t func_count;        /* declared FUNC records; does not include locals */
    uint32_t func_content_off;
    uint32_t codelocals_count;  /* documented debugger metadata after FUNC */
    uint32_t codelocals_off;    /* absolute offset of the CodeLocals count */

    /* OBJT */
    uint32_t objt_count;
    uint32_t objt_list_off;

    /* ROOM and GEN8 room order */
    uint32_t room_count;
    uint32_t room_list_off;
    uint32_t room_order_off;   /* absolute offset of the GEN8 Numbers list */
    uint32_t room_order_count;
} DwFile;

int dw_open(DwFile *dw, const void *data, size_t size);
const DwChunk *dw_chunk(const DwFile *dw, const char name[4]);

/* String table. A string pointer is the absolute offset of the first char;
   the u32 length sits 4 bytes before it. Returns NULL when out of range. */
const char *dw_str(const DwFile *dw, uint32_t str_ptr);
/* Resolve a STRG index to a character offset; 0 means invalid. */
uint32_t dw_str_index(const DwFile *dw, uint32_t index);
uint32_t dw_str_len(const DwFile *dw, uint32_t str_ptr);

/* CODE entries (v14 through v16). count comes from dw.code_count. */
int dw_code_entry(const DwFile *dw, uint32_t index, DwCodeEntry *out);

/* Legacy SCPT: pointer-list of resource name and signed CODE index. A
   zero record pointer or CODE index -1 has no executable target. */
int dw_scpt_count(const DwFile *dw, uint32_t *count);
int dw_scpt_def(const DwFile *dw, uint32_t count, uint32_t index,
                 const char **name, int32_t *code);

/* OBJT object record: documented fixed prefix plus the verified events
   section at offset 80 (docs/format.md). */
typedef struct {
    uint32_t name;         /* absolute offset -> STRG chars */
    int32_t sprite_index;
    int32_t depth;
    int32_t parent_id;
    int32_t texture_mask_id;
    uint32_t visible, solid, persistent;
    uint32_t events_off;   /* absolute offset of the 13-list events section */
} DwObjDef;

/* CodeLocals record bounds: locals_count Index/Name pairs follow the
   record's code-entry name. Parsed for container completeness; execution
   resolves locals through VARI chains instead (see docs/format.md). */
typedef struct {
    uint32_t name;          /* code entry name (string ptr) */
    uint32_t locals_count;
    uint32_t locals_off;    /* absolute offset of the Index/Name pairs */
} DwCodeLocals;

/* VARI definitions. */
int dw_vari_def(const DwFile *dw, uint32_t index, DwRefDef *out);
/* CodeLocals records (counted list after the FUNC function records). */
int dw_codelocals_def(const DwFile *dw, uint32_t index, DwCodeLocals *out);

/* ROOM record fields used by the scene runner. */
typedef struct {
    uint32_t name, caption;
    uint32_t width, height, speed, persistent;
    int32_t creation_code_id;
    uint32_t obj_list_off;   /* absolute offset of the GameObjects list */
} DwRoomDef;

/* One room instance from the GameObjects pointer table. The v16 record is
   the documented 36-byte layout plus one undocumented extra word. */
typedef struct {
    int32_t x, y;
    int32_t object_id;
    uint32_t instance_id;
    int32_t creation_code_id;
} DwInstance;

/* OBJT object records (absolute pointer table). */
int dw_objt_def(const DwFile *dw, uint32_t index, DwObjDef *out);
/* ROOM records (absolute pointer table). */
int dw_room_def(const DwFile *dw, uint32_t index, DwRoomDef *out);
/* Startup room index from the GEN8 room order list, or -1 when absent. */
int dw_startup_room(const DwFile *dw);
/* Successor in GEN8 order, or -1 for absent/ambiguous/invalid order. */
int dw_next_room(const DwFile *dw, int32_t current);
/* Room instance i of a room, read through the GameObjects pointer table. */
int dw_room_instance(const DwFile *dw, const DwRoomDef *room, uint32_t index,
                     DwInstance *out);
uint32_t dw_room_instance_count(const DwFile *dw, const DwRoomDef *room);
/* CODE entry index bound to the first action of the first event of the
   given type (Create 0, Step 3, Draw 8), or -1 when absent or invalid. */
int dw_objt_event_code(const DwFile *dw, const DwObjDef *obj,
                       uint32_t event_type);
/* Same, but for the event with the given documented subtype
   (Step 0/1/2 = normal/begin/end, Draw 0/72/73 = normal/begin/end). */
int dw_objt_event_code_subtype(const DwFile *dw, const DwObjDef *obj,
                               uint32_t event_type, uint32_t subtype);
/* For lifecycle events, require a unique matching event and one valid
   action. Zero with *code == -1 means absent; -1 means unsupported data. */
int dw_objt_event_single_action(const DwFile *dw, const DwObjDef *obj,
                                uint32_t type, uint32_t subtype, int *code);
/* FUNC definitions (counted v15/v16 list). */
int dw_func_def(const DwFile *dw, uint32_t index, DwRefDef *out);

/* SPRT/TPAG/TXTR: the documented GMS 1.x sprite path (docs/format.md).
   Sprite record: name, width, height at +0/+4/+8, origin at +48/+52,
   texture count at +56, then absolute TPAG entry pointers. */
typedef struct {
    uint32_t name;         /* absolute string offset */
    int32_t width, height;
    int32_t origin_x, origin_y;
    int32_t texture_count;
} DwSpriteDef;

/* TPAG texture item: eleven documented u16 fields (22 bytes). */
typedef struct {
    uint16_t x, y, width, height;
    uint16_t render_x, render_y;
    uint16_t bound_x, bound_y, bound_w, bound_h;
    uint16_t sheet_id;     /* TXTR index */
} DwTpagEntry;

typedef struct {
    uint32_t scaled;       /* documented-but-unnamed u32 */
    uint32_t png_off;      /* absolute offset of the PNG data */
} DwTxtrEntry;

uint32_t dw_sprite_count(const DwFile *dw);
int dw_sprite_def(const DwFile *dw, uint32_t index, DwSpriteDef *out);
/* TPAG entry for a sprite sub-image, resolved through the sprite's
   texture pointer list. */
int dw_sprite_tpag(const DwFile *dw, uint32_t sprite, uint32_t subimg,
                   DwTpagEntry *out);
int dw_txtr_entry(const DwFile *dw, uint32_t index, DwTxtrEntry *out);

#endif
