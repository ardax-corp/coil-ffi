// coil-ffi's native half: dlopen/dlsym, libffi calls, raw memory reads and
// writes, and a sha256 for pinned opens, behind a word-sized C API that
// coil's `extern "coilffi"` block calls directly. Every handle, pointer and
// address crosses as an int64_t.

#include <ffi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define EXPORT __attribute__((visibility("default")))

static _Thread_local char last_error[512];

static void set_error(const char *msg) {
    if (!msg) {
        msg = "unknown error";
    }
    strncpy(last_error, msg, sizeof last_error - 1);
    last_error[sizeof last_error - 1] = 0;
}

// The message of the last failing call on this thread ("" when none).
EXPORT const char *coil_ffi_last_error(void) { return last_error; }

// ---- Libraries -----------------------------------------------------------

// The address of `name` in `lib`, or 0 with the error set.
EXPORT int64_t coil_ffi_symbol(int64_t lib, const char *name) {
#ifdef _WIN32
    FARPROC p = GetProcAddress((HMODULE)(intptr_t)lib, name);
    if (!p) {
        set_error("symbol not found");
    }
    return (int64_t)(intptr_t)p;
#else
    dlerror();
    void *p = dlsym((void *)(intptr_t)lib, name);
    if (!p) {
        const char *e = dlerror();
        set_error(e ? e : "symbol is null");
    }
    return (int64_t)(intptr_t)p;
#endif
}

EXPORT void coil_ffi_close(int64_t lib) {
#ifdef _WIN32
    FreeLibrary((HMODULE)(intptr_t)lib);
#else
    dlclose((void *)(intptr_t)lib);
#endif
}

// ---- Types ---------------------------------------------------------------

// Type codes, as coil-ffi's `Type::code` gives them.
enum {
    T_VOID = 0, T_INT = 1, T_FLOAT = 2, T_BOOL = 3, T_PTR = 4,
    T_I8 = 5, T_I16 = 6, T_I32 = 7, T_U8 = 8, T_U16 = 9, T_U32 = 10, T_U64 = 11,
    T_STRUCT = 12,
};

static ffi_type *scalar_type(int64_t code) {
    switch (code) {
    case T_VOID: return &ffi_type_void;
    case T_INT: return &ffi_type_sint64;
    case T_FLOAT: return &ffi_type_double;
    case T_BOOL: return &ffi_type_uint8;
    case T_PTR: return &ffi_type_pointer;
    case T_I8: return &ffi_type_sint8;
    case T_I16: return &ffi_type_sint16;
    case T_I32: return &ffi_type_sint32;
    case T_U8: return &ffi_type_uint8;
    case T_U16: return &ffi_type_uint16;
    case T_U32: return &ffi_type_uint32;
    case T_U64: return &ffi_type_uint64;
    default: return NULL;
    }
}

// A type list being built: struct fields or call arguments, appended one
// at a time (a scalar code, or T_STRUCT with a struct type's handle).
typedef struct {
    int64_t n, cap;
    ffi_type **types;
    int bad;
} List;

static ffi_type *type_of(int64_t code, int64_t handle) {
    return code == T_STRUCT ? (ffi_type *)(intptr_t)handle : scalar_type(code);
}

// A new, empty type list.
EXPORT int64_t coil_ffi_list(void) { return (int64_t)(intptr_t)calloc(1, sizeof(List)); }

// Append the type `code` (`handle` for a struct) to `list`.
EXPORT void coil_ffi_list_push(int64_t list, int64_t code, int64_t handle) {
    List *l = (List *)(intptr_t)list;
    ffi_type *t = type_of(code, handle);
    if (!t || t == &ffi_type_void) {
        l->bad = 1;
        return;
    }
    if (l->n + 2 > l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->types = realloc(l->types, (size_t)l->cap * sizeof *l->types);
    }
    l->types[l->n++] = t;
    l->types[l->n] = NULL;
}

// The struct type of `list`'s fields (the list is consumed), or 0 with the
// error set. Its size is `coil_ffi_type_size`, and field i's offset
// `coil_ffi_type_offset`. Types live until the process ends.
EXPORT int64_t coil_ffi_struct_type(int64_t list) {
    List *l = (List *)(intptr_t)list;
    if (l->bad || l->n == 0) {
        set_error(l->bad ? "a struct field has no type" : "a struct needs at least one field");
        return 0;
    }
    ffi_type *t = calloc(1, sizeof *t);
    size_t n = (size_t)l->n;
    // The fields, their NULL, then their offsets.
    ffi_type **elems = calloc(n + 1 + n, sizeof(void *) > sizeof(size_t) ? sizeof(void *) : sizeof(size_t));
    memcpy(elems, l->types, n * sizeof *elems);
    t->type = FFI_TYPE_STRUCT;
    t->elements = elems;
    if (ffi_get_struct_offsets(FFI_DEFAULT_ABI, t, (size_t *)(elems + n + 1)) != FFI_OK) {
        set_error("libffi rejected the struct layout");
        return 0;
    }
    free(l->types);
    free(l);
    return (int64_t)(intptr_t)t;
}

EXPORT int64_t coil_ffi_type_size(int64_t type) { return (int64_t)((ffi_type *)(intptr_t)type)->size; }

EXPORT int64_t coil_ffi_type_offset(int64_t type, int64_t i) {
    ffi_type *t = (ffi_type *)(intptr_t)type;
    size_t n = 0;
    while (t->elements[n]) {
        n++;
    }
    return (int64_t)((size_t *)(t->elements + n + 1))[i];
}

// ---- Calls ---------------------------------------------------------------

// A call signature over `list`'s argument types (consumed) and the result
// `ret_code` (`ret_handle` for a struct); for a variadic function `fixed`
// is how many leading arguments are fixed (< 0 for a plain one). Returns
// its handle, or 0 with the error set.
EXPORT int64_t coil_ffi_prepare(int64_t list, int64_t ret_code, int64_t ret_handle, int64_t fixed) {
    List *l = (List *)(intptr_t)list;
    if (l->bad) {
        set_error("an argument has no type (void is a result type only)");
        return 0;
    }
    ffi_type *ret = type_of(ret_code, ret_handle);
    if (!ret) {
        set_error("the result has no type");
        return 0;
    }
    ffi_cif *cif = calloc(1, sizeof *cif);
    ffi_status s = fixed >= 0
        ? ffi_prep_cif_var(cif, FFI_DEFAULT_ABI, (unsigned)fixed, (unsigned)l->n, ret, l->types)
        : ffi_prep_cif(cif, FFI_DEFAULT_ABI, (unsigned)l->n, ret, l->types);
    if (s != FFI_OK) {
        set_error("libffi rejected the signature");
        return 0;
    }
    // The cif keeps `l->types`; the list header goes.
    free(l);
    return (int64_t)(intptr_t)cif;
}

// Arguments: one 8-byte slot per argument, for scalars, plus a pointer per
// slot to what libffi reads (the slot itself, or a struct's bytes).
typedef struct {
    int64_t n;
    uint64_t *slots;
    void **values;
} Args;

EXPORT int64_t coil_ffi_args(int64_t n) {
    Args *a = calloc(1, sizeof *a);
    a->n = n;
    a->slots = calloc((size_t)(n > 0 ? n : 1), sizeof *a->slots);
    a->values = calloc((size_t)(n > 0 ? n : 1), sizeof *a->values);
    for (int64_t i = 0; i < n; i++) {
        a->values[i] = &a->slots[i];
    }
    return (int64_t)(intptr_t)a;
}

EXPORT void coil_ffi_args_free(int64_t args) {
    Args *a = (Args *)(intptr_t)args;
    free(a->slots);
    free(a->values);
    free(a);
}

// Each setter stores the value as its C type at the front of slot i.
#define SETTER(name, ctype, intype) \
    EXPORT void coil_ffi_set_##name(int64_t args, int64_t i, intype v) { \
        Args *a = (Args *)(intptr_t)args; \
        a->slots[i] = 0; \
        *(ctype *)&a->slots[i] = (ctype)v; \
    }
SETTER(i64, int64_t, int64_t)
SETTER(i32, int32_t, int64_t)
SETTER(i16, int16_t, int64_t)
SETTER(i8, int8_t, int64_t)
SETTER(u64, uint64_t, int64_t)
SETTER(u32, uint32_t, int64_t)
SETTER(u16, uint16_t, int64_t)
SETTER(u8, uint8_t, int64_t)
SETTER(f64, double, double)
SETTER(ptr, void *, intptr_t)

// Slot i reads the struct bytes at `addr` (which must live through the call).
EXPORT void coil_ffi_set_struct(int64_t args, int64_t i, int64_t addr) {
    ((Args *)(intptr_t)args)->values[i] = (void *)(intptr_t)addr;
}

// Calls `fn` with `args` under `call`; the result goes to `out`, which holds
// at least `max(8, result size)` bytes.
EXPORT void coil_ffi_call(int64_t call, int64_t fn, int64_t args, int64_t out) {
    ffi_call((ffi_cif *)(intptr_t)call, FFI_FN((void *)(intptr_t)fn), (void *)(intptr_t)out, ((Args *)(intptr_t)args)->values);
}

// ---- Memory --------------------------------------------------------------

EXPORT int64_t coil_ffi_alloc(int64_t size) {
    void *p = calloc(1, (size_t)(size > 0 ? size : 1));
    if (!p) {
        set_error("out of memory");
    }
    return (int64_t)(intptr_t)p;
}

EXPORT void coil_ffi_free(int64_t p) { free((void *)(intptr_t)p); }

// A malloc'd NUL-terminated copy of `s` (free it with coil_ffi_free).
EXPORT int64_t coil_ffi_strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) {
        memcpy(p, s, n);
    }
    return (int64_t)(intptr_t)p;
}

// The C string at `p`, for coil to copy (an extern `-> string` copies it).
EXPORT const char *coil_ffi_cstr(int64_t p) { return p ? (const char *)(intptr_t)p : ""; }

EXPORT void coil_ffi_copy_in(int64_t dst, const uint8_t *src, int64_t n) {
    memcpy((void *)(intptr_t)dst, src, (size_t)n);
}

EXPORT void coil_ffi_copy_out(uint8_t *dst, int64_t src, int64_t n) {
    memcpy(dst, (const void *)(intptr_t)src, (size_t)n);
}

// Typed reads and writes at `addr + off` (any alignment).
#define ACCESS(name, ctype, outtype) \
    EXPORT outtype coil_ffi_read_##name(int64_t addr, int64_t off) { \
        ctype v; \
        memcpy(&v, (const char *)(intptr_t)addr + off, sizeof v); \
        return (outtype)v; \
    } \
    EXPORT void coil_ffi_write_##name(int64_t addr, int64_t off, outtype v) { \
        ctype c = (ctype)v; \
        memcpy((char *)(intptr_t)addr + off, &c, sizeof c); \
    }
ACCESS(i64, int64_t, int64_t)
ACCESS(i32, int32_t, int64_t)
ACCESS(i16, int16_t, int64_t)
ACCESS(i8, int8_t, int64_t)
ACCESS(u64, uint64_t, int64_t)
ACCESS(u32, uint32_t, int64_t)
ACCESS(u16, uint16_t, int64_t)
ACCESS(u8, uint8_t, int64_t)
ACCESS(f64, double, double)
ACCESS(f32, float, double)

// ---- sha256 (pinned opens) -----------------------------------------------

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256_hex(FILE *f, char out[65]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    uint64_t total = 0;
    size_t n;
    while ((n = fread(buf, 1, 64, f)) == 64) {
        sha256_block(h, buf);
        total += 64;
    }
    total += n;
    buf[n++] = 0x80;
    if (n > 56) {
        memset(buf + n, 0, 64 - n);
        sha256_block(h, buf);
        n = 0;
    }
    memset(buf + n, 0, 56 - n);
    uint64_t bits = total * 8;
    for (int i = 0; i < 8; i++) {
        buf[63 - i] = (uint8_t)(bits >> (8 * i));
    }
    sha256_block(h, buf);
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        uint8_t byte = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
        out[2 * i] = digits[byte >> 4];
        out[2 * i + 1] = digits[byte & 15];
    }
    out[64] = 0;
}

static int hex_equal(const char *a, const char *b) {
    for (int i = 0; i < 64; i++) {
        char c = b[i];
        if (c >= 'A' && c <= 'F') {
            c = (char)(c + 32);
        }
        if (a[i] != c) {
            return 0;
        }
    }
    return b[64] == 0;
}

static _Thread_local char hex_seen[65];

// The sha256 the last pinned open read ("" when it read none).
EXPORT const char *coil_ffi_last_sha256(void) { return hex_seen; }

// Opens the library at `path` only if the file's sha256 is `sha256` (64 hex
// digits). The file is hashed through one open descriptor, and on Linux
// that same descriptor is what gets loaded (`/proc/self/fd/N`), so the file
// cannot be swapped between the check and the load. Returns the handle,
// 0 with the error set when the file cannot be read or loaded, or -1 when
// the hash differs.
EXPORT int64_t coil_ffi_open_pinned(const char *path, const char *sha256) {
    hex_seen[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_error("cannot read the library file");
        return 0;
    }
    sha256_hex(f, hex_seen);
    if (!hex_equal(hex_seen, sha256)) {
        fclose(f);
        set_error("the library's sha256 is not the pinned one");
        return -1;
    }
#ifdef _WIN32
    fclose(f);
    HMODULE h = LoadLibraryA(path);
    if (!h) {
        set_error("LoadLibrary failed");
    }
    return (int64_t)(intptr_t)h;
#else
#ifdef __linux__
    char fd_path[64];
    snprintf(fd_path, sizeof fd_path, "/proc/self/fd/%d", fileno(f));
    void *h = dlopen(fd_path, RTLD_NOW | RTLD_LOCAL);
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
    fclose(f);
    if (!h) {
        set_error(dlerror());
    }
    return (int64_t)(intptr_t)h;
#endif
}
