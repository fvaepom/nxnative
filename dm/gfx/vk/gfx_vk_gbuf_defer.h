#pragma once
#include <stdint.h>

// Opaque G-buffer deferred-draw reordering (pure classifier, no Vulkan deps).
//
// On Maxwell, a fragment shader whose SPH output map omits a color attachment
// leaves that attachment untouched even when chmask is non-zero (upstream
// nvn_mtl.m:20791-20798, DM_VK_FS_OUT_MASK=1). In deferred G-buffers such as
// BotW (1280x720, ncol=6, cfmts=37,43,0,37,0,122, dup_omit=0x14), opaque
// depth-writing draws that write emissive slot 5 (out_locs=0x2b) can be
// submitted by the game before closer opaque non-emissive draws (out_locs=0xb,
// chmask[5]=0xf). Wherever a coarse depth pre-pass sits below the foreground
// mesh crest (BotW's 362679b14007e5cc subtracts 1.0 m), the occluded 0x2b draw
// writes emissive into slot 5 before the closer 0xb draw replaces depth, and
// the emissive leaks straight through the foreground geometry.
//
// Deferring opaque depth-writing draws that cover all active slots (e.g. 0x2b)
// until end-of-pass — after all opaque subset draws (e.g. 0xb) — lets normal
// hardware depth testing reject occluded background emissive writes while
// keeping DM_VK_FS_OUT_MASK=1, Maxwell omap semantics, and SPIR-V shaders
// untouched. Relative FIFO order among deferred draws is preserved; any
// hazard (blending, stencil, depth replacement, memory writes, indirect, TF,
// clears, pass end, etc.) flushes the deferred queue first.

enum {
    VK_GD_MAX = 512,
    VK_GD_HINT_CAP = 8,
    VK_GD_ACT_PASS = 0,
    VK_GD_ACT_DEFER = 1,
    VK_GD_ACT_FLUSH_PASS = 2,
};

typedef struct {
    uint32_t ncol;
    uint32_t has_depth;
    uint32_t active_mask;
    uint32_t omit_mask;
    uint32_t hint_omit_mask;
    uint8_t df_dir;        // 0=unset, 1=LESS/LEQUAL (2/4), 2=GREATER/GEQUAL (5/7)
    uint32_t n_deferred;
} vk_gd_pass_t;

typedef struct {
    uint32_t active_mask;  // attached, unhidden slots < ncol with chmask != 0
    uint32_t wm_slots;     // slots < ncol with post-FS_OUT_MASK wmask != 0
    uint8_t enabled;       // DM_VK_GBUF_DEFER (default 1)
    uint8_t dt, dw, df;    // depth test, depth write, NVN depth func (2=LESS,3=EQ,4=LEQ,5=GT,7=GEQ)
    uint8_t st, blend_en, logic_en, dual, raster_discard, depth_repl;
    uint8_t may_write_mem, is_indirect, is_tf, debug_mode;
    uint8_t has_fs_out;    // FS present and declares >=1 output location
    uint8_t partial_wmask; // non-zero if any written slot has wmask != chmask
} vk_gd_draw_t;

typedef struct {
    uint32_t w, h, ncol, dfmt;
    uint32_t cfmt[8];
    uint32_t active_mask;
    uint8_t dup_omit;
    uint32_t omit_mask;
    uint64_t stamp;
} vk_gd_hint_t;

static inline uint32_t vk_gd_popcount(uint32_t x) {
    uint32_t n = 0;
    while (x) { x &= x - 1u; n++; }
    return n;
}

static inline uint8_t vk_gd_depth_dir(uint8_t df) {
    if (df == 2u || df == 4u) return 1u;
    if (df == 5u || df == 7u) return 2u;
    return 0u;
}

static inline int vk_gd_hint_match(const vk_gd_hint_t *h, uint32_t w, uint32_t hgt,
                                   uint32_t ncol, uint32_t dfmt, const uint32_t cfmt[8],
                                   uint8_t dup_omit, uint32_t active_mask) {
    if (!h->active_mask || h->w != w || h->h != hgt || h->ncol != ncol || h->dfmt != dfmt) return 0;
    if (h->dup_omit != dup_omit || h->active_mask != active_mask) return 0;
    for (uint32_t i = 0; i < 8u; i++) {
        uint32_t cf = (i < ncol) ? cfmt[i] : 0u;
        if (h->cfmt[i] != cf) return 0;
    }
    return 1;
}

static inline uint32_t vk_gd_hint_get(const vk_gd_hint_t hints[VK_GD_HINT_CAP],
                                      uint32_t w, uint32_t hgt, uint32_t ncol, uint32_t dfmt,
                                      const uint32_t cfmt[8], uint8_t dup_omit, uint32_t active_mask) {
    for (int i = 0; i < VK_GD_HINT_CAP; i++) {
        if (vk_gd_hint_match(&hints[i], w, hgt, ncol, dfmt, cfmt, dup_omit, active_mask))
            return hints[i].omit_mask;
    }
    return 0u;
}

static inline void vk_gd_hint_put(vk_gd_hint_t hints[VK_GD_HINT_CAP], uint64_t *clock,
                                  uint32_t w, uint32_t hgt, uint32_t ncol, uint32_t dfmt,
                                  const uint32_t cfmt[8], uint8_t dup_omit,
                                  uint32_t active_mask, uint32_t omit_mask) {
    if (!active_mask || !omit_mask) return;
    int slot = 0;
    uint64_t best = UINT64_MAX;
    for (int i = 0; i < VK_GD_HINT_CAP; i++) {
        if (vk_gd_hint_match(&hints[i], w, hgt, ncol, dfmt, cfmt, dup_omit, active_mask)) {
            hints[i].omit_mask |= omit_mask;
            hints[i].stamp = ++(*clock);
            return;
        }
        if (!hints[i].active_mask) { slot = i; best = 0; break; }
        if (hints[i].stamp < best) { best = hints[i].stamp; slot = i; }
    }
    (void)best;
    vk_gd_hint_t *e = &hints[slot];
    e->w = w; e->h = hgt; e->ncol = ncol; e->dfmt = dfmt;
    for (uint32_t i = 0; i < 8u; i++) e->cfmt[i] = (i < ncol) ? cfmt[i] : 0u;
    e->dup_omit = dup_omit;
    e->active_mask = active_mask;
    e->omit_mask = omit_mask;
    e->stamp = ++(*clock);
}

static inline int vk_gd_classify(vk_gd_pass_t *ps, const vk_gd_draw_t *dw) {
    if (!dw->enabled) return ps->n_deferred ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;

    int hazard = dw->st || dw->blend_en || dw->logic_en || dw->dual || dw->raster_discard ||
                 dw->depth_repl || dw->may_write_mem || dw->is_indirect || dw->is_tf ||
                 dw->debug_mode || !dw->has_fs_out || !ps->has_depth || ps->ncol < 4u;

    // Depth-only pre-passes (no color writes, e.g. 362679b14007e5cc): pass through if queue is empty,
    // flush first if a depth writer arrives after deferred draws.
    if (!dw->wm_slots && !dw->blend_en && !dw->may_write_mem && !dw->is_indirect && !dw->is_tf) {
        return (ps->n_deferred && dw->dw) ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;
    }

    // Non-depth-writing EQUAL overlays (e.g. G-buffer detail decals with out=0xb) do not touch
    // omitted emissive slots and must not force an early flush before closer 0xb occluders draw.
    if (!hazard && dw->dt && !dw->dw && dw->df == 3u) {
        uint32_t eff_omit = (ps->omit_mask | ps->hint_omit_mask) & ps->active_mask;
        if (!ps->n_deferred) return VK_GD_ACT_PASS;
        if (dw->active_mask == ps->active_mask && (dw->wm_slots & eff_omit) == 0u) return VK_GD_ACT_PASS;
        return VK_GD_ACT_FLUSH_PASS;
    }

    uint8_t dir = vk_gd_depth_dir(dw->df);
    if (hazard || !dw->dt || !dw->dw || dir == 0u) {
        return ps->n_deferred ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;
    }
    if (ps->n_deferred && dw->active_mask != ps->active_mask) return VK_GD_ACT_FLUSH_PASS;
    if (vk_gd_popcount(dw->active_mask) < 3u) {
        return ps->n_deferred ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;
    }
    if (ps->n_deferred && ps->df_dir && ps->df_dir != dir) return VK_GD_ACT_FLUSH_PASS;

    uint32_t omitted = dw->active_mask & ~dw->wm_slots;
    if (omitted != 0u) {
        // Subset opaque draw (e.g. BotW 0xb omitting slot 5 while chmask[5] != 0).
        // Record the wholly omitted slot(s). If this draw itself writes a slot that an earlier
        // opaque draw omitted, flush so relative order between overlapping subset classes holds.
        uint32_t prev_omit = ps->omit_mask;
        if (ps->n_deferred && (dw->wm_slots & prev_omit) != 0u) return VK_GD_ACT_FLUSH_PASS;
        ps->active_mask = dw->active_mask;
        ps->df_dir = dir;
        ps->omit_mask |= omitted;
        return VK_GD_ACT_PASS;
    }

    // Full active-mask opaque draw (e.g. BotW 0x2b writing emissive slot 5).
    if (dw->partial_wmask) return ps->n_deferred ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;
    uint32_t eff_omit = (ps->omit_mask | ps->hint_omit_mask) & dw->active_mask;
    if (eff_omit == 0u) return ps->n_deferred ? VK_GD_ACT_FLUSH_PASS : VK_GD_ACT_PASS;
    if (ps->n_deferred >= VK_GD_MAX) return VK_GD_ACT_FLUSH_PASS;
    ps->active_mask = dw->active_mask;
    ps->df_dir = dir;
    return VK_GD_ACT_DEFER;
}
