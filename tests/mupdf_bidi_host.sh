# Sourced after test_build.sh. MUPDF_BIDI_HOST lists what a test links to get
# MuPDF's real bidi analysis, built from third_party without libmupdf.

# -idirafter: mupdf/ucdn.h comes from third_party, the stub headers still win.
MUPDF_BIDI_HOST=("$TEST_ROOT/tests/stubs/mupdf_bidi_stub.cpp"
  -idirafter "$TEST_ROOT/third_party/mupdf/include")
for src in "$TEST_ROOT/third_party/mupdf/source/fitz/bidi.c" \
    "$TEST_ROOT/third_party/mupdf/source/fitz/bidi-std.c" \
    "$TEST_ROOT/third_party/mupdf/source/fitz/ucdn.c" \
    "$TEST_ROOT/tests/stubs/mupdf_bidi_runtime.c"; do
  obj="$TEST_OUTDIR/bidi_host_$(basename "$src" .c).o"
  if [ ! -f "$obj" ]; then
    "$CC_BIN" -std=gnu11 ${CFLAGS:-} -I"$TEST_ROOT/third_party/mupdf/include" \
      -c "$src" -o "$obj"
  fi
  MUPDF_BIDI_HOST+=("$obj")
done
