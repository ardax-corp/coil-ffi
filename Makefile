# coil-ffi: build libcoilffi (native/coilffi.c over libffi) and run the tests.
#
#   make native  — native/libcoilffi.so (libcoilffi.dylib on macOS)
#   make test    — the coil tests (needs `coil` on PATH, libffi and a C compiler)

.PHONY: all native test clean

COIL ?= coil
CC ?= cc
# Extra module roots for `make test` (CI passes the coil-stdlib checkout).
COIL_ROOTS ?=

UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
  SO := dylib
  SHARED := -dynamiclib
else
  SO := so
  SHARED := -shared -fPIC
endif

FFI_CFLAGS := $(shell pkg-config --cflags libffi 2>/dev/null)
FFI_LIBS := $(shell pkg-config --libs libffi 2>/dev/null || echo -lffi)
LIBDL := $(if $(filter Linux,$(UNAME)),-ldl,)

sha256 = $(shell if command -v sha256sum >/dev/null 2>&1; then sha256sum "$(1)"; \
	else shasum -a 256 "$(1)"; fi 2>/dev/null | awk '{print $$1}')

LIB := native/libcoilffi.$(SO)
TESTLIB := tests/native/libffitest.$(SO)

all: native

native: $(LIB)

$(LIB): native/coilffi.c
	$(CC) $(SHARED) -O2 -Wall -Wextra $(FFI_CFLAGS) -o $@ $< $(FFI_LIBS) $(LIBDL)

$(TESTLIB): tests/native/ffitest.c
	$(CC) $(SHARED) -O2 -Wall -o $@ $<

test: $(LIB) $(TESTLIB)
	COIL_FFI_TESTLIB=$(abspath $(TESTLIB)) COIL_FFI_TESTLIB_SHA256=$(call sha256,$(TESTLIB)) \
		$(COIL) test tests \
		--allow-dload coilffi --dload-trusted coilffi --ffi-search-path native \
		--allow-env --root src $(COIL_ROOTS)

clean:
	rm -f $(LIB) $(TESTLIB)
