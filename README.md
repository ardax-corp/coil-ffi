# coil-ffi

Call C functions chosen at run time from [Coil](https://github.com/ardax-corp/coil-lang):
open a shared library by path and sha256, look a function up by name with its
signature, and call it with a list of arguments. Read and write C memory by
address.

A C function known when you write the program belongs in an `extern "lib" { … }`
block instead: that call is a plain C call, with no signature to look up and
no argument list. Use coil-ffi when the library or the symbol is only known at
run time (plugins, a path from configuration), or to read C memory.

```coil
use coil_ffi::{Arg, FfiError, Library, Type};

fn cos_of_zero(string libm, string sha256) -> Result<float, FfiError> {
    let lib = Library::open(libm, sha256)?;
    let cos = lib.function("cos", Vec::from([Type::Float]), Type::Float)?;
    let v = cos.call(Vec::from([Arg::Float(0.0)]))?;
    return v.float();
}
```

## What is in it

| Item | What it does |
|------|--------------|
| `Library::open(path, sha256)` | Opens the library at `path` if its file has that sha256. Every library is pinned: the hash is read from the same open file that is loaded. |
| `lib.function(name, params, ret)` | A `Function` with a fixed signature. |
| `lib.variadic(name, fixed, ret)` | A `Variadic` such as `printf`: the fixed parameters, then C's default promotions. |
| `lib.symbol(name)` | A symbol's address. `Function::at(addr, params, ret, -1)` calls a function pointer. |
| `f.call(args)` | Calls with a `Vec<Arg>`; returns a `Value`. Arity and types are checked before the call. |
| `StructType::new(fields)` | A C struct's layout (offsets and size as the C ABI lays them out) for `Type::Struct`. |
| `Ptr::read_ints`, `Ptr::read_i64`, `Ptr::write_f64`, … | Typed reads and writes at an address; `Ptr::alloc` / `Ptr::free`, `Ptr::string`, `Ptr::read_string`. |

`Type` is `Void`, `Int`, `Float`, `Bool`, `Ptr`, `String`, `Int8` … `UInt64` and
`Struct(StructType)`. `Arg` and `Value` are `Int`, `Float`, `Bool`, `Ptr`, `Str`,
`Struct` (and `Value::Unit`). Errors are `FfiError::Error { kind, message }`
with a `FfiErrorKind`: `LibraryNotFound`, `HashMismatch`, `SymbolNotFound`,
`ArityMismatch`, `TypeMismatch`, `InvalidSignature`, `Unsupported`.

Native code runs with the full privileges of the process and is not checked: a
wrong signature or address can crash the program. C callbacks into Coil are
not supported yet; an `extern` block takes them (`fn(int x) -> int cb`).

## How it works

`native/coilffi.c` is a small C library over libffi and `dlopen` / `dlsym`
(`LoadLibrary` on Windows), with typed memory accessors and the sha256 check.
`src/coil_ffi.coil` calls it through an `extern "coilffi"` block, so each
step is a direct C call. The program grants that library like any other
(`--allow-dload coilffi`, plus a pin or `--dload-trusted coilffi`; spool does
this from `coil.toml`).

## Build and test

Needs a C compiler and libffi (`libffi-dev` on Debian/Ubuntu, `brew install
libffi` on macOS).

```sh
make native                  # native/libcoilffi.so
make test COIL=coil COIL_ROOTS='--root ../coil-stdlib/src'
```

The tests build `tests/native/ffitest.c` and open it by its sha256.

## Moving from the `ffi` module

The compiler's `ffi::{dload, declare, invoke, read_ints}` is being retired in
favour of `extern` blocks and this package:

| `ffi` | coil-ffi |
|-------|----------|
| `dload("sum")` + `--dload-pin` | `Library::open(path, sha256)` |
| `declare(lib, "sum", (Int, Int), Int)` | `lib.function("sum", Vec::from([Type::Int, Type::Int]), Type::Int)` |
| `invoke(lib, id, (40, 2))` | `f.call(Vec::from([Arg::Int(40), Arg::Int(2)]))` (a `Value`) |
| `read_ints(lib, ptr, n)` | `Ptr::read_ints(ptr, n)` |
| `Callback` | an `extern` block parameter `fn(…) -> T cb` |
