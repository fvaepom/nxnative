// Runtime SPIR-V Int64 -> uvec2 lowering pass for Vulkan GPUs without shaderInt64 (e.g. Maleoon 935).
// Replaces OpTypeInt 64 {0,1} with OpTypeVector %u32 2, lowers 64-bit arithmetic/shifts/comparisons/casts
// to 32-bit operations (OpIAddCarry / OpISubBorrow / OpUMulExtended / branchless shift), and converts
// OpConvertUToPtr / OpConvertPtrToU to OpBitcast (valid in SPV_KHR_physical_storage_buffer with uvec2).
#include "spv_lower_int64.h"
#include <stdlib.h>
#include <string.h>

enum {
    SPV_OP_UNDEF = 1,
    SPV_OP_CAPABILITY = 17,
    SPV_OP_TYPE_BOOL = 20,
    SPV_OP_TYPE_INT = 21,
    SPV_OP_TYPE_VECTOR = 23,
    SPV_OP_TYPE_ARRAY = 28,
    SPV_OP_TYPE_RUNTIME_ARRAY = 29,
    SPV_OP_TYPE_STRUCT = 30,
    SPV_OP_TYPE_POINTER = 32,
    SPV_OP_TYPE_FUNCTION = 33,
    SPV_OP_CONSTANT = 43,
    SPV_OP_CONSTANT_COMPOSITE = 44,
    SPV_OP_CONSTANT_NULL = 46,
    SPV_OP_FUNCTION = 54,
    SPV_OP_FUNCTION_PARAMETER = 55,
    SPV_OP_FUNCTION_CALL = 57,
    SPV_OP_VARIABLE = 59,
    SPV_OP_LOAD = 61,
    SPV_OP_ACCESS_CHAIN = 65,
    SPV_OP_IN_BOUNDS_ACCESS_CHAIN = 66,
    SPV_OP_PTR_ACCESS_CHAIN = 67,
    SPV_OP_COMPOSITE_CONSTRUCT = 80,
    SPV_OP_COMPOSITE_EXTRACT = 81,
    SPV_OP_COPY_OBJECT = 83,
    SPV_OP_UCONVERT = 113,
    SPV_OP_SCONVERT = 114,
    SPV_OP_CONVERT_PTR_TO_U = 117,
    SPV_OP_CONVERT_U_TO_PTR = 120,
    SPV_OP_BITCAST = 124,
    SPV_OP_SNEGATE = 126,
    SPV_OP_IADD = 128,
    SPV_OP_ISUB = 130,
    SPV_OP_IMUL = 132,
    SPV_OP_IADD_CARRY = 149,
    SPV_OP_ISUB_BORROW = 150,
    SPV_OP_UMUL_EXTENDED = 151,
    SPV_OP_ANY = 154,
    SPV_OP_ALL = 155,
    SPV_OP_SELECT = 169,
    SPV_OP_IEQUAL = 170,
    SPV_OP_INOT_EQUAL = 171,
    SPV_OP_UGREATER_THAN = 172,
    SPV_OP_SGREATER_THAN = 173,
    SPV_OP_UGREATER_THAN_EQUAL = 174,
    SPV_OP_SGREATER_THAN_EQUAL = 175,
    SPV_OP_ULESS_THAN = 176,
    SPV_OP_SLESS_THAN = 177,
    SPV_OP_ULESS_THAN_EQUAL = 178,
    SPV_OP_SLESS_THAN_EQUAL = 179,
    SPV_OP_SHIFT_RIGHT_LOGICAL = 194,
    SPV_OP_SHIFT_RIGHT_ARITHMETIC = 195,
    SPV_OP_SHIFT_LEFT_LOGICAL = 196,
    SPV_OP_BITWISE_OR = 197,
    SPV_OP_BITWISE_XOR = 198,
    SPV_OP_BITWISE_AND = 199,
    SPV_OP_NOT = 200,
    SPV_OP_PHI = 245,

    SPV_CAP_INT64 = 11,
};

typedef struct {
    uint32_t *d;
    uint32_t n;
    uint32_t cap;
    int oom;
} spv_buf;

static void sb_reserve(spv_buf *b, uint32_t add) {
    if (b->oom) return;
    if (b->n + add <= b->cap) return;
    uint32_t nc = b->cap ? b->cap * 2 : 1024;
    while (nc < b->n + add) nc *= 2;
    uint32_t *nd = realloc(b->d, (size_t)nc * sizeof(uint32_t));
    if (!nd) { b->oom = 1; return; }
    b->d = nd;
    b->cap = nc;
}

static void sb_push(spv_buf *b, uint32_t v) {
    sb_reserve(b, 1);
    if (!b->oom) b->d[b->n++] = v;
}

static void sb_op2(spv_buf *b, uint32_t op, uint32_t a) {
    sb_reserve(b, 2);
    if (b->oom) return;
    b->d[b->n++] = (2u << 16) | op; b->d[b->n++] = a;
}

static void sb_op3(spv_buf *b, uint32_t op, uint32_t a, uint32_t c) {
    sb_reserve(b, 3);
    if (b->oom) return;
    b->d[b->n++] = (3u << 16) | op; b->d[b->n++] = a; b->d[b->n++] = c;
}

static void sb_op4(spv_buf *b, uint32_t op, uint32_t a, uint32_t c, uint32_t d) {
    sb_reserve(b, 4);
    if (b->oom) return;
    b->d[b->n++] = (4u << 16) | op; b->d[b->n++] = a; b->d[b->n++] = c; b->d[b->n++] = d;
}

static void sb_op5(spv_buf *b, uint32_t op, uint32_t a, uint32_t c, uint32_t d, uint32_t e) {
    sb_reserve(b, 5);
    if (b->oom) return;
    b->d[b->n++] = (5u << 16) | op; b->d[b->n++] = a; b->d[b->n++] = c; b->d[b->n++] = d; b->d[b->n++] = e;
}

static void sb_op6(spv_buf *b, uint32_t op, uint32_t a, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {
    sb_reserve(b, 6);
    if (b->oom) return;
    b->d[b->n++] = (6u << 16) | op; b->d[b->n++] = a; b->d[b->n++] = c; b->d[b->n++] = d; b->d[b->n++] = e; b->d[b->n++] = f;
}

// True for SPIR-V opcodes whose word[1] is Result Type and word[2] is Result ID.
// (Excludes OpType*, OpDecoration*, OpCapability, OpExtension, OpName, OpStore, OpBranch*, OpReturn*, etc.)
static int op_has_result_type(uint32_t op) {
    if (op == SPV_OP_UNDEF || op == SPV_OP_CONSTANT || op == SPV_OP_CONSTANT_COMPOSITE || op == SPV_OP_CONSTANT_NULL) return 1;
    if (op >= 41 && op <= 52) return 1;   // OpConstantTrue/False/Sampler/SpecConstant*
    if (op == SPV_OP_FUNCTION || op == SPV_OP_FUNCTION_PARAMETER || op == SPV_OP_FUNCTION_CALL) return 1;
    if (op == SPV_OP_VARIABLE || op == 60 || op == SPV_OP_LOAD) return 1;   // Variable, ImageTexelPointer, Load
    if (op >= 65 && op <= 68) return 1;   // AccessChain variants, ArrayLength
    if (op >= 77 && op <= 207) {
        if (op == 99 || op == 100 || op == 101 || op == 102) return 0;   // OpImageWrite, etc.
        return 1;
    }
    if (op >= 221 && op <= 245) {   // Atomics, Group, Phi
        if (op == 224 || op == 225 || op == 226) return 0;   // Barriers / AtomicStore
        return 1;
    }
    if (op >= 333 && op <= 360) return 1;   // GroupNonUniform*
    return 0;
}

typedef struct {
    uint32_t u32_ty, i32_ty, bool_ty, v2u32_ty, v2bool_ty, pair_u32_ty;
    uint32_t u64_ty, i64_ty;
    uint32_t c_u32_0, c_u32_31, c_u32_32, c_i32_31;
    uint32_t bound;
} i64_ctx;

static inline uint32_t new_id(i64_ctx *c) { return c->bound++; }
static inline uint32_t remap_ty(const i64_ctx *c, uint32_t t) {
    return (t && (t == c->u64_ty || t == c->i64_ty)) ? c->v2u32_ty : t;
}

static uint32_t as_u32(spv_buf *out, i64_ctx *c, uint32_t val, uint32_t val_ty) {
    if (val_ty == c->u32_ty) return val;
    uint32_t r = new_id(c);
    sb_op4(out, SPV_OP_BITCAST, c->u32_ty, r, val);
    return r;
}

static uint32_t as_i32(spv_buf *out, i64_ctx *c, uint32_t val, uint32_t val_ty) {
    if (val_ty == c->i32_ty) return val;
    uint32_t r = new_id(c);
    sb_op4(out, SPV_OP_BITCAST, c->i32_ty, r, val);
    return r;
}

static void emit_extract_u64(spv_buf *out, i64_ctx *c, uint32_t v, uint32_t *lo, uint32_t *hi) {
    *lo = new_id(c);
    *hi = new_id(c);
    sb_op5(out, SPV_OP_COMPOSITE_EXTRACT, c->u32_ty, *lo, v, 0);
    sb_op5(out, SPV_OP_COMPOSITE_EXTRACT, c->u32_ty, *hi, v, 1);
}

int spv_lower_int64(uint32_t **pw, uint32_t *pnw) {
    uint32_t *w = *pw, nw = *pnw;
    if (!w || nw < 5 || w[0] != 0x07230203u) return 0;

    uint32_t orig_bound = w[3];
    if (orig_bound < 2 || orig_bound > (1u << 22)) return 0;

    i64_ctx c;
    memset(&c, 0, sizeof c);
    c.bound = orig_bound;

    int has_cap_int64 = 0;
    uint32_t first_type_pos = 0;
    for (uint32_t i = 5; i < nw;) {
        uint32_t n = w[i] >> 16, op = w[i] & 0xffffu;
        if (!n || i + n > nw) return 0;
        if (op == SPV_OP_CAPABILITY && n == 2 && w[i + 1] == SPV_CAP_INT64) has_cap_int64 = 1;
        else if (op >= 19 && op <= 39 && !first_type_pos) first_type_pos = i;
        if (op == SPV_OP_TYPE_BOOL && n == 2) c.bool_ty = w[i + 1];
        else if (op == SPV_OP_TYPE_INT && n == 4) {
            if (w[i + 2] == 32 && w[i + 3] == 0) c.u32_ty = w[i + 1];
            else if (w[i + 2] == 32 && w[i + 3] == 1) c.i32_ty = w[i + 1];
            else if (w[i + 2] == 64 && w[i + 3] == 0) c.u64_ty = w[i + 1];
            else if (w[i + 2] == 64 && w[i + 3] == 1) c.i64_ty = w[i + 1];
        }
        i += n;
    }

    if (!has_cap_int64 && !c.u64_ty && !c.i64_ty) return 0;

    // If Int64 capability is declared but no 64-bit int type exists, simply strip the capability in-place.
    if (!c.u64_ty && !c.i64_ty) {
        uint32_t o = 5;
        for (uint32_t i = 5; i < nw;) {
            uint32_t n = w[i] >> 16, op = w[i] & 0xffffu;
            if (!n || i + n > nw) { while (i < nw) w[o++] = w[i++]; break; }
            if (op == SPV_OP_CAPABILITY && n == 2 && w[i + 1] == SPV_CAP_INT64) { i += n; continue; }
            for (uint32_t k = 0; k < n; k++) w[o++] = w[i++];
        }
        *pnw = o;
        return 1;
    }

    // Second scan: locate existing v2u32 / v2bool / pair_u32 types, bail out on vector-of-int64,
    // and record result types for every SSA value.
    uint32_t *res_ty = calloc(orig_bound, sizeof(uint32_t));
    uint8_t *is_64 = calloc(orig_bound, 1);
    if (!res_ty || !is_64) { free(res_ty); free(is_64); return 0; }

    int bail = 0;
    uint32_t old_v2u32_ty = 0, old_v2bool_ty = 0;
    for (uint32_t i = 5; i < nw;) {
        uint32_t n = w[i] >> 16, op = w[i] & 0xffffu;
        if (!n || i + n > nw) { bail = 1; break; }
        if (op == SPV_OP_TYPE_VECTOR && n == 4) {
            if (w[i + 2] == c.u64_ty || w[i + 2] == c.i64_ty) { bail = 1; break; }
            if (c.u32_ty && w[i + 2] == c.u32_ty && w[i + 3] == 2) old_v2u32_ty = w[i + 1];
            if (c.bool_ty && w[i + 2] == c.bool_ty && w[i + 3] == 2) old_v2bool_ty = w[i + 1];
        } else if (n >= 3 && op_has_result_type(op)) {
            uint32_t rty = w[i + 1], rid = w[i + 2];
            if (rid < orig_bound) {
                res_ty[rid] = rty;
                if (rty == c.u64_ty) is_64[rid] = 1;
                else if (rty == c.i64_ty) is_64[rid] = 2;
            }
        }
        i += n;
    }

    if (bail || !first_type_pos) {
        free(res_ty); free(is_64);
        return 0;
    }

    // Reserve helper type/constant IDs so they can be emitted at the start of the types section
    // (before any OpConstant %u64 or OpTypePointer %u64 can reference them).
    int emit_bool = !c.bool_ty;   if (emit_bool) c.bool_ty = new_id(&c);
    int emit_u32  = !c.u32_ty;    if (emit_u32)  c.u32_ty  = new_id(&c);
    int emit_i32  = !c.i32_ty;    if (emit_i32)  c.i32_ty  = new_id(&c);
    c.v2u32_ty  = old_v2u32_ty  ? old_v2u32_ty  : new_id(&c);
    c.v2bool_ty = old_v2bool_ty ? old_v2bool_ty : new_id(&c);
    c.pair_u32_ty = new_id(&c);   // always fresh undecorated {u32, u32} (never alias a Block-decorated SSBO/UBO struct)
    c.c_u32_0  = new_id(&c);
    c.c_u32_31 = new_id(&c);
    c.c_u32_32 = new_id(&c);
    c.c_i32_31 = new_id(&c);

    spv_buf out = {0};
    sb_reserve(&out, nw + 256);
    for (uint32_t k = 0; k < 5; k++) sb_push(&out, w[k]);

    int helpers_emitted = 0;
    for (uint32_t i = 5; i < nw && !out.oom;) {
        uint32_t n = w[i] >> 16, op = w[i] & 0xffffu;
        if (!n || i + n > nw) { out.oom = 1; break; }

        // Emit hoisted helper types and constants at the beginning of the types section.
        if (!helpers_emitted && i == first_type_pos) {
            helpers_emitted = 1;
            sb_op2(&out, SPV_OP_TYPE_BOOL, c.bool_ty);
            sb_op4(&out, SPV_OP_TYPE_INT, c.u32_ty, 32, 0);
            sb_op4(&out, SPV_OP_TYPE_INT, c.i32_ty, 32, 1);
            sb_op4(&out, SPV_OP_TYPE_VECTOR, c.v2u32_ty, c.u32_ty, 2);
            sb_op4(&out, SPV_OP_TYPE_VECTOR, c.v2bool_ty, c.bool_ty, 2);
            sb_op4(&out, SPV_OP_TYPE_STRUCT, c.pair_u32_ty, c.u32_ty, c.u32_ty);
            sb_op4(&out, SPV_OP_CONSTANT, c.u32_ty, c.c_u32_0, 0);
            sb_op4(&out, SPV_OP_CONSTANT, c.u32_ty, c.c_u32_31, 31);
            sb_op4(&out, SPV_OP_CONSTANT, c.u32_ty, c.c_u32_32, 32);
            sb_op4(&out, SPV_OP_CONSTANT, c.i32_ty, c.c_i32_31, 31);
        }

        // Skip OpCapability Int64
        if (op == SPV_OP_CAPABILITY && n == 2 && w[i + 1] == SPV_CAP_INT64) { i += n; continue; }

        // Skip original definitions of types we hoisted or replaced
        if (op == SPV_OP_TYPE_BOOL && n == 2 && w[i + 1] == c.bool_ty) { i += n; continue; }
        if (op == SPV_OP_TYPE_INT && n == 4 && (w[i + 1] == c.u32_ty || w[i + 1] == c.i32_ty || w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) { i += n; continue; }
        if (op == SPV_OP_TYPE_VECTOR && n == 4 && (w[i + 1] == c.v2u32_ty || w[i + 1] == c.v2bool_ty)) { i += n; continue; }

        // Lower OpConstant %u64/%i64 -> two u32 constants + OpConstantComposite %v2u32
        if (op == SPV_OP_CONSTANT && n >= 4 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2];
            uint32_t lo = w[i + 3];
            uint32_t hi = (n >= 5) ? w[i + 4] : 0;
            uint32_t clo = new_id(&c), chi = new_id(&c);
            sb_op4(&out, SPV_OP_CONSTANT, c.u32_ty, clo, lo);
            sb_op4(&out, SPV_OP_CONSTANT, c.u32_ty, chi, hi);
            sb_op5(&out, SPV_OP_CONSTANT_COMPOSITE, c.v2u32_ty, rid, clo, chi);
            i += n; continue;
        }

        // OpConvertUToPtr %ptr %x64 -> OpBitcast %ptr %x64 (valid with v2uint under PhysicalStorageBuffer64)
        if (op == SPV_OP_CONVERT_U_TO_PTR && n == 4 && w[i + 3] < orig_bound && is_64[w[i + 3]]) {
            sb_op4(&out, SPV_OP_BITCAST, remap_ty(&c, w[i + 1]), w[i + 2], w[i + 3]);
            i += n; continue;
        }

        // OpConvertPtrToU %u64 %ptr -> OpBitcast %v2u32 %ptr
        if (op == SPV_OP_CONVERT_PTR_TO_U && n == 4 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            sb_op4(&out, SPV_OP_BITCAST, c.v2u32_ty, w[i + 2], w[i + 3]);
            i += n; continue;
        }

        // OpBitcast involving 64-bit type
        if (op == SPV_OP_BITCAST && n == 4) {
            uint32_t rty = w[i + 1], rid = w[i + 2], src = w[i + 3];
            uint32_t sty = src < orig_bound ? res_ty[src] : 0;
            uint32_t nrty = remap_ty(&c, rty), nsty = remap_ty(&c, sty);
            if (nrty != rty || nsty != sty) {
                if (nrty == nsty) sb_op4(&out, SPV_OP_COPY_OBJECT, nrty, rid, src);
                else sb_op4(&out, SPV_OP_BITCAST, nrty, rid, src);
                i += n; continue;
            }
        }

        // OpUConvert (32 -> 64 or 64 -> 32)
        if (op == SPV_OP_UCONVERT && n == 4) {
            uint32_t rty = w[i + 1], rid = w[i + 2], src = w[i + 3];
            uint32_t sty = src < orig_bound ? res_ty[src] : 0;
            if (rty == c.u64_ty || rty == c.i64_ty) {
                uint32_t lo = as_u32(&out, &c, src, sty);
                sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, c.c_u32_0);
                i += n; continue;
            }
            if (src < orig_bound && is_64[src]) {
                if (rty == c.u32_ty) {
                    sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, rid, src, 0);
                } else {
                    uint32_t lo = new_id(&c);
                    sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, src, 0);
                    sb_op4(&out, SPV_OP_BITCAST, rty, rid, lo);
                }
                i += n; continue;
            }
        }

        // OpSConvert (32 -> 64 or 64 -> 32)
        if (op == SPV_OP_SCONVERT && n == 4) {
            uint32_t rty = w[i + 1], rid = w[i + 2], src = w[i + 3];
            uint32_t sty = src < orig_bound ? res_ty[src] : 0;
            if (rty == c.u64_ty || rty == c.i64_ty) {
                uint32_t si = as_i32(&out, &c, src, sty);
                uint32_t lo = as_u32(&out, &c, src, sty);
                uint32_t hi_i = new_id(&c);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_ARITHMETIC, c.i32_ty, hi_i, si, c.c_i32_31);
                uint32_t hi = as_u32(&out, &c, hi_i, c.i32_ty);
                sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
                i += n; continue;
            }
            if (src < orig_bound && is_64[src]) {
                if (rty == c.u32_ty) {
                    sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, rid, src, 0);
                } else {
                    uint32_t lo = new_id(&c);
                    sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, src, 0);
                    sb_op4(&out, SPV_OP_BITCAST, rty, rid, lo);
                }
                i += n; continue;
            }
        }

        // OpIAdd on 64-bit
        if (op == SPV_OP_IADD && n == 5 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], a = w[i + 3], b = w[i + 4];
            uint32_t a0, a1, b0, b1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            emit_extract_u64(&out, &c, b, &b0, &b1);
            uint32_t pair = new_id(&c), lo = new_id(&c), carry = new_id(&c), hi1 = new_id(&c), hi = new_id(&c);
            sb_op5(&out, SPV_OP_IADD_CARRY, c.pair_u32_ty, pair, a0, b0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, pair, 0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, carry, pair, 1);
            sb_op5(&out, SPV_OP_IADD, c.u32_ty, hi1, a1, b1);
            sb_op5(&out, SPV_OP_IADD, c.u32_ty, hi, hi1, carry);
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
            i += n; continue;
        }

        // OpISub on 64-bit
        if (op == SPV_OP_ISUB && n == 5 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], a = w[i + 3], b = w[i + 4];
            uint32_t a0, a1, b0, b1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            emit_extract_u64(&out, &c, b, &b0, &b1);
            uint32_t pair = new_id(&c), lo = new_id(&c), bor = new_id(&c), hi1 = new_id(&c), hi = new_id(&c);
            sb_op5(&out, SPV_OP_ISUB_BORROW, c.pair_u32_ty, pair, a0, b0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, pair, 0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, bor, pair, 1);
            sb_op5(&out, SPV_OP_ISUB, c.u32_ty, hi1, a1, b1);
            sb_op5(&out, SPV_OP_ISUB, c.u32_ty, hi, hi1, bor);
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
            i += n; continue;
        }

        // OpSNegate on 64-bit (0 - a)
        if (op == SPV_OP_SNEGATE && n == 4 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], a = w[i + 3];
            uint32_t a0, a1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            uint32_t pair = new_id(&c), lo = new_id(&c), bor = new_id(&c), hi1 = new_id(&c), hi = new_id(&c);
            sb_op5(&out, SPV_OP_ISUB_BORROW, c.pair_u32_ty, pair, c.c_u32_0, a0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, pair, 0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, bor, pair, 1);
            sb_op5(&out, SPV_OP_ISUB, c.u32_ty, hi1, c.c_u32_0, a1);
            sb_op5(&out, SPV_OP_ISUB, c.u32_ty, hi, hi1, bor);
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
            i += n; continue;
        }

        // OpIMul on 64-bit
        if (op == SPV_OP_IMUL && n == 5 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], a = w[i + 3], b = w[i + 4];
            uint32_t a0, a1, b0, b1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            emit_extract_u64(&out, &c, b, &b0, &b1);
            uint32_t pair = new_id(&c), lo = new_id(&c), hi0 = new_id(&c), p1 = new_id(&c), p2 = new_id(&c), h1 = new_id(&c), hi = new_id(&c);
            sb_op5(&out, SPV_OP_UMUL_EXTENDED, c.pair_u32_ty, pair, a0, b0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, lo, pair, 0);
            sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, hi0, pair, 1);
            sb_op5(&out, SPV_OP_IMUL, c.u32_ty, p1, a0, b1);
            sb_op5(&out, SPV_OP_IMUL, c.u32_ty, p2, a1, b0);
            sb_op5(&out, SPV_OP_IADD, c.u32_ty, h1, hi0, p1);
            sb_op5(&out, SPV_OP_IADD, c.u32_ty, hi, h1, p2);
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
            i += n; continue;
        }

        // Shifts on 64-bit: ShiftLeftLogical / ShiftRightLogical / ShiftRightArithmetic
        if ((op == SPV_OP_SHIFT_LEFT_LOGICAL || op == SPV_OP_SHIFT_RIGHT_LOGICAL || op == SPV_OP_SHIFT_RIGHT_ARITHMETIC) &&
            n == 5 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], a = w[i + 3], sh_raw = w[i + 4];
            uint32_t a0, a1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            uint32_t sh;
            if (sh_raw < orig_bound && is_64[sh_raw]) {
                sh = new_id(&c);
                sb_op5(&out, SPV_OP_COMPOSITE_EXTRACT, c.u32_ty, sh, sh_raw, 0);
            } else {
                uint32_t shty = sh_raw < orig_bound ? res_ty[sh_raw] : c.u32_ty;
                sh = as_u32(&out, &c, sh_raw, shty);
            }
            uint32_t s5 = new_id(&c), s_hi = new_id(&c), lt32 = new_id(&c), is0 = new_id(&c), inv = new_id(&c);
            sb_op5(&out, SPV_OP_BITWISE_AND, c.u32_ty, s5, sh, c.c_u32_31);
            sb_op5(&out, SPV_OP_BITWISE_AND, c.u32_ty, s_hi, sh, c.c_u32_32);
            sb_op5(&out, SPV_OP_IEQUAL, c.bool_ty, lt32, s_hi, c.c_u32_0);
            sb_op5(&out, SPV_OP_IEQUAL, c.bool_ty, is0, s5, c.c_u32_0);
            sb_op5(&out, SPV_OP_ISUB, c.u32_ty, inv, c.c_u32_32, s5);

            uint32_t lo = new_id(&c), hi = new_id(&c);
            if (op == SPV_OP_SHIFT_LEFT_LOGICAL) {
                uint32_t lo_lt = new_id(&c), hi_sh = new_id(&c), cr = new_id(&c), hi_nz = new_id(&c), hi_lt = new_id(&c);
                sb_op5(&out, SPV_OP_SHIFT_LEFT_LOGICAL, c.u32_ty, lo_lt, a0, s5);
                sb_op5(&out, SPV_OP_SHIFT_LEFT_LOGICAL, c.u32_ty, hi_sh, a1, s5);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_LOGICAL, c.u32_ty, cr, a0, inv);
                sb_op5(&out, SPV_OP_BITWISE_OR, c.u32_ty, hi_nz, hi_sh, cr);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, hi_lt, is0, a1, hi_nz);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, lo, lt32, lo_lt, c.c_u32_0);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, hi, lt32, hi_lt, lo_lt);
            } else if (op == SPV_OP_SHIFT_RIGHT_LOGICAL) {
                uint32_t hi_lt = new_id(&c), lo_sh = new_id(&c), cr = new_id(&c), lo_nz = new_id(&c), lo_lt = new_id(&c);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_LOGICAL, c.u32_ty, hi_lt, a1, s5);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_LOGICAL, c.u32_ty, lo_sh, a0, s5);
                sb_op5(&out, SPV_OP_SHIFT_LEFT_LOGICAL, c.u32_ty, cr, a1, inv);
                sb_op5(&out, SPV_OP_BITWISE_OR, c.u32_ty, lo_nz, lo_sh, cr);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, lo_lt, is0, a0, lo_nz);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, lo, lt32, lo_lt, hi_lt);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, hi, lt32, hi_lt, c.c_u32_0);
            } else {   // ShiftRightArithmetic
                uint32_t a1_i = as_i32(&out, &c, a1, c.u32_ty);
                uint32_t hi_lt_i = new_id(&c), sign_i = new_id(&c);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_ARITHMETIC, c.i32_ty, hi_lt_i, a1_i, s5);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_ARITHMETIC, c.i32_ty, sign_i, a1_i, c.c_i32_31);
                uint32_t hi_lt = as_u32(&out, &c, hi_lt_i, c.i32_ty);
                uint32_t sign_u = as_u32(&out, &c, sign_i, c.i32_ty);
                uint32_t lo_sh = new_id(&c), cr = new_id(&c), lo_nz = new_id(&c), lo_lt = new_id(&c);
                sb_op5(&out, SPV_OP_SHIFT_RIGHT_LOGICAL, c.u32_ty, lo_sh, a0, s5);
                sb_op5(&out, SPV_OP_SHIFT_LEFT_LOGICAL, c.u32_ty, cr, a1, inv);
                sb_op5(&out, SPV_OP_BITWISE_OR, c.u32_ty, lo_nz, lo_sh, cr);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, lo_lt, is0, a0, lo_nz);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, lo, lt32, lo_lt, hi_lt);
                sb_op6(&out, SPV_OP_SELECT, c.u32_ty, hi, lt32, hi_lt, sign_u);
            }
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2u32_ty, rid, lo, hi);
            i += n; continue;
        }

        // 64-bit equality / inequality
        if ((op == SPV_OP_IEQUAL || op == SPV_OP_INOT_EQUAL) && n == 5 &&
            w[i + 3] < orig_bound && is_64[w[i + 3]]) {
            uint32_t rid = w[i + 2], a = w[i + 3], b = w[i + 4];
            uint32_t v = new_id(&c);
            sb_op5(&out, op, c.v2bool_ty, v, a, b);
            sb_op4(&out, op == SPV_OP_IEQUAL ? SPV_OP_ALL : SPV_OP_ANY, c.bool_ty, rid, v);
            i += n; continue;
        }

        // 64-bit relational comparisons
        if (op >= SPV_OP_UGREATER_THAN && op <= SPV_OP_SLESS_THAN_EQUAL && n == 5 &&
            w[i + 3] < orig_bound && is_64[w[i + 3]]) {
            uint32_t rid = w[i + 2], a = w[i + 3], b = w[i + 4];
            uint32_t a0, a1, b0, b1;
            emit_extract_u64(&out, &c, a, &a0, &a1);
            emit_extract_u64(&out, &c, b, &b0, &b1);
            int is_signed = (op == SPV_OP_SGREATER_THAN || op == SPV_OP_SGREATER_THAN_EQUAL ||
                             op == SPV_OP_SLESS_THAN || op == SPV_OP_SLESS_THAN_EQUAL);
            int is_gt = (op == SPV_OP_UGREATER_THAN || op == SPV_OP_SGREATER_THAN ||
                         op == SPV_OP_UGREATER_THAN_EQUAL || op == SPV_OP_SGREATER_THAN_EQUAL);
            int is_eq_inc = (op == SPV_OP_UGREATER_THAN_EQUAL || op == SPV_OP_SGREATER_THAN_EQUAL ||
                             op == SPV_OP_ULESS_THAN_EQUAL || op == SPV_OP_SLESS_THAN_EQUAL);
            uint32_t ha = is_signed ? as_i32(&out, &c, a1, c.u32_ty) : a1;
            uint32_t hb = is_signed ? as_i32(&out, &c, b1, c.u32_ty) : b1;
            uint32_t hi_op = is_signed ? (is_gt ? SPV_OP_SGREATER_THAN : SPV_OP_SLESS_THAN)
                                       : (is_gt ? SPV_OP_UGREATER_THAN : SPV_OP_ULESS_THAN);
            uint32_t lo_op = is_gt ? (is_eq_inc ? SPV_OP_UGREATER_THAN_EQUAL : SPV_OP_UGREATER_THAN)
                                   : (is_eq_inc ? SPV_OP_ULESS_THAN_EQUAL : SPV_OP_ULESS_THAN);
            uint32_t hi_cmp = new_id(&c), hi_eq = new_id(&c), lo_cmp = new_id(&c);
            sb_op5(&out, hi_op, c.bool_ty, hi_cmp, ha, hb);
            sb_op5(&out, SPV_OP_IEQUAL, c.bool_ty, hi_eq, a1, b1);
            sb_op5(&out, lo_op, c.bool_ty, lo_cmp, a0, b0);
            sb_op6(&out, SPV_OP_SELECT, c.bool_ty, rid, hi_eq, lo_cmp, hi_cmp);
            i += n; continue;
        }

        // OpSelect on 64-bit: SPIR-V 1.0-1.3 requires vector condition (v2bool) for vector result
        if (op == SPV_OP_SELECT && n == 6 && (w[i + 1] == c.u64_ty || w[i + 1] == c.i64_ty)) {
            uint32_t rid = w[i + 2], cond = w[i + 3], a = w[i + 4], b = w[i + 5];
            uint32_t c2 = new_id(&c);
            sb_op5(&out, SPV_OP_COMPOSITE_CONSTRUCT, c.v2bool_ty, c2, cond, cond);
            sb_op6(&out, SPV_OP_SELECT, c.v2u32_ty, rid, c2, a, b);
            i += n; continue;
        }

        // Default: copy instruction, remapping type-ID slots only (never literal operands).
        sb_reserve(&out, n);
        if (out.oom) break;
        out.d[out.n++] = w[i];
        for (uint32_t k = 1; k < n; k++) {
            uint32_t val = w[i + k];
            int is_ty_slot = 0;
            if (k == 1 && op_has_result_type(op)) is_ty_slot = 1;
            else if (op == SPV_OP_TYPE_POINTER && k == 3) is_ty_slot = 1;
            else if ((op == SPV_OP_TYPE_ARRAY || op == SPV_OP_TYPE_RUNTIME_ARRAY) && k == 2) is_ty_slot = 1;
            else if ((op == SPV_OP_TYPE_STRUCT || op == SPV_OP_TYPE_FUNCTION) && k >= 2) is_ty_slot = 1;
            out.d[out.n++] = is_ty_slot ? remap_ty(&c, val) : val;
        }
        i += n;
    }

    free(res_ty);
    free(is_64);
    if (out.oom) {
        free(out.d);
        return 0;
    }

    out.d[3] = c.bound;
    free(w);
    *pw = out.d;
    *pnw = out.n;
    return 1;
}
