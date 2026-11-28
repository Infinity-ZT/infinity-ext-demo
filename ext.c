/* 宏扩展载体 A 方案 · v4：声明位宏生成**新类型**+函数。
 *
 *   @ext::counter
 *   struct Pair { x: i32, y: i32 }
 *   ⇒ struct Pair_counter { count: i32 }
 *     fn Pair_counter_new() -> Pair_counter { return Pair_counter { count: 0 }; }
 *     fn Pair_counter_bump(this: *mut Pair_counter) -> i32 {
 *         (*this).count = (*this).count + 1;
 *         return (*this).count;
 *     }
 *
 * 覆盖 v4 新增服务：ast_struct_begin / ast_struct_field / ast_assign。
 * ABI 见 `plans/builtin-macros.md` §9.1 与 `infinity-compiler/src/ext.rs`。
 * 编译：clang -shared -o ext_generate.dll ext_generate.c
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct MacroLowerCtx MacroLowerCtx;

/* 与 HostApiV4 平铺布局一致（v1 → v2 → v3 → v4）。 */
typedef struct HostApiV4 {
    /* —— v1 —— */
    uint32_t version;
    const char *(*macro_name)(MacroLowerCtx *);
    const char *(*macro_path)(MacroLowerCtx *);
    uint32_t (*macro_arg_count)(MacroLowerCtx *);
    uint64_t (*macro_arg)(MacroLowerCtx *, uint32_t index);
    uint64_t (*ast_int)(MacroLowerCtx *, int64_t value);
    uint64_t (*ast_ident)(MacroLowerCtx *, const char *name);
    uint64_t (*ast_binary)(MacroLowerCtx *, const char *op, uint64_t left, uint64_t right);
    uint64_t (*ast_copy)(MacroLowerCtx *, uint64_t handle);
    void (*error)(MacroLowerCtx *, const char *message);
    /* —— v2 —— */
    uint64_t (*macro_target)(MacroLowerCtx *);
    const char *(*ast_name)(MacroLowerCtx *, uint64_t handle);
    uint32_t (*ast_field_count)(MacroLowerCtx *, uint64_t handle);
    const char *(*ast_field_name)(MacroLowerCtx *, uint64_t handle, uint32_t index);
    uint64_t (*ast_field_type)(MacroLowerCtx *, uint64_t handle, uint32_t index);
    uint64_t (*ast_type)(MacroLowerCtx *, const char *name);
    uint64_t (*ast_ptr_type)(MacroLowerCtx *, uint64_t elem, uint32_t mutable);
    uint64_t (*ast_field)(MacroLowerCtx *, uint64_t base, const char *name);
    uint64_t (*ast_deref)(MacroLowerCtx *, uint64_t pointer);
    uint64_t (*ast_return)(MacroLowerCtx *, uint64_t value);
    uint64_t (*ast_fn_begin)(MacroLowerCtx *, const char *name);
    uint32_t (*ast_fn_param)(MacroLowerCtx *, uint64_t fn, const char *name, uint64_t ty);
    uint32_t (*ast_fn_ret)(MacroLowerCtx *, uint64_t fn, uint64_t ty);
    uint32_t (*ast_fn_body)(MacroLowerCtx *, uint64_t fn, uint64_t block);
    uint64_t (*ast_block_begin)(MacroLowerCtx *);
    uint32_t (*ast_block_push)(MacroLowerCtx *, uint64_t block, uint64_t stmt);
    /* —— v3 —— */
    uint64_t (*ast_bool)(MacroLowerCtx *, uint32_t value);
    uint64_t (*ast_let)(MacroLowerCtx *, const char *name, uint64_t ty, uint64_t init);
    uint64_t (*ast_if)(MacroLowerCtx *, uint64_t cond, uint64_t then_block, uint64_t else_expr);
    uint64_t (*ast_struct_lit)(MacroLowerCtx *, uint64_t type_handle);
    uint32_t (*ast_struct_lit_field)(MacroLowerCtx *, uint64_t lit, const char *name,
                                     uint64_t value);
    /* —— v4 —— */
    uint64_t (*ast_struct_begin)(MacroLowerCtx *, const char *name);
    uint32_t (*ast_struct_field)(MacroLowerCtx *, uint64_t structure, const char *name,
                                 uint64_t ty);
    uint64_t (*ast_assign)(MacroLowerCtx *, uint64_t target, uint64_t value);
} HostApiV4;

typedef struct MacroLowerMeta {
    uint32_t version;
    const char *package;
    const char *const *names;
    uint32_t name_count;
    uint32_t (*macro_expand)(MacroLowerCtx *ctx, uint64_t *out);
    const char *const *decl_names;
    uint32_t decl_name_count;
    uint32_t (*macro_expand_decl)(MacroLowerCtx *ctx, uint64_t *out, uint32_t *out_count,
                                  uint32_t capacity);
} MacroLowerMeta;

static const HostApiV4 *HOST;

static uint32_t no_expr(MacroLowerCtx *ctx, uint64_t *out) {
    (void)ctx;
    (void)out;
    return 0u;
}

static uint32_t fail(MacroLowerCtx *ctx, const char *message) {
    HOST->error(ctx, message);
    return 3u; /* EXT_STATUS_ERROR */
}

/* `<T>_counter` 类型 + `_new` / `_bump` 两个函数。 */
static uint32_t counter_decl(MacroLowerCtx *ctx, uint64_t *out, uint32_t *out_count,
                             uint32_t capacity) {
    (void)capacity;
    uint64_t target = HOST->macro_target(ctx);
    const char *struct_name = target ? HOST->ast_name(ctx, target) : NULL;
    if (struct_name == NULL || HOST->ast_field_count(ctx, target) == 0u) {
        return fail(ctx, "@counter 只能修饰带字段的结构体");
    }
    char counter_name[256];
    char new_name[256];
    char bump_name[256];
    snprintf(counter_name, sizeof counter_name, "%s_counter", struct_name);
    snprintf(new_name, sizeof new_name, "%s_new", counter_name);
    snprintf(bump_name, sizeof bump_name, "%s_bump", counter_name);

    /* struct T_counter { count: i32 } */
    uint64_t i32_ty = HOST->ast_type(ctx, "i32");
    uint64_t decl = HOST->ast_struct_begin(ctx, counter_name);
    if (!decl || !HOST->ast_struct_field(ctx, decl, "count", i32_ty)) {
        return fail(ctx, "@counter 生成结构体失败");
    }
    uint64_t counter_ty = HOST->ast_type(ctx, counter_name);

    /* fn T_counter_new() -> T_counter { return T_counter { count: 0 }; } */
    uint64_t new_fn = HOST->ast_fn_begin(ctx, new_name);
    HOST->ast_fn_ret(ctx, new_fn, counter_ty);
    uint64_t literal = HOST->ast_struct_lit(ctx, counter_ty);
    HOST->ast_struct_lit_field(ctx, literal, "count", HOST->ast_int(ctx, 0));
    uint64_t new_body = HOST->ast_block_begin(ctx);
    HOST->ast_block_push(ctx, new_body, HOST->ast_return(ctx, literal));
    HOST->ast_fn_body(ctx, new_fn, new_body);

    /* fn T_counter_bump(this: *mut T_counter) -> i32 { … } */
    uint64_t bump_fn = HOST->ast_fn_begin(ctx, bump_name);
    HOST->ast_fn_param(ctx, bump_fn, "this", HOST->ast_ptr_type(ctx, counter_ty, 1u));
    HOST->ast_fn_ret(ctx, bump_fn, i32_ty);
    uint64_t bump_body = HOST->ast_block_begin(ctx);
    uint64_t field = HOST->ast_field(ctx, HOST->ast_deref(ctx, HOST->ast_ident(ctx, "this")),
                                     "count");
    uint64_t plus_one = HOST->ast_binary(ctx, "+", field, HOST->ast_int(ctx, 1));
    HOST->ast_block_push(ctx, bump_body, HOST->ast_assign(ctx, field, plus_one));
    uint64_t field_again =
        HOST->ast_field(ctx, HOST->ast_deref(ctx, HOST->ast_ident(ctx, "this")), "count");
    HOST->ast_block_push(ctx, bump_body, HOST->ast_return(ctx, field_again));
    HOST->ast_fn_body(ctx, bump_fn, bump_body);

    out[0] = decl;
    out[1] = new_fn;
    out[2] = bump_fn;
    *out_count = 3u;
    return 4u; /* EXT_STATUS_APPEND */
}

static const char *const DECL_NAMES[] = {"counter"};

static const MacroLowerMeta COUNTER_META = {
    4u,             /* version */
    "ext",          /* package */
    NULL, 0u,       /* 表达式位：无 */
    no_expr,
    DECL_NAMES, 1u, /* 声明位：counter */
    counter_decl,
};

__declspec(dllexport) const MacroLowerMeta *macro_lower_init(const HostApiV4 *host) {
    HOST = host;
    return &COUNTER_META;
}
