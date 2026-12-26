# 3dslibris test build helper
# Usage: source test_build.sh
# Then call: build_test <test_name> <source_files...> [-l<lib>...] [-I<include>...]
# Use -- before raw compiler arguments when include order matters.

set -eu

if [ -n "${BASH_SOURCE:-}" ]; then
  TEST_ROOT="$(CDPATH= cd -- "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
else
  TEST_ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
fi
TEST_OUTDIR="${TMPDIR:-/tmp}/3dslibris-tests"
mkdir -p "$TEST_OUTDIR"

CC_BIN="${CC:-cc}"
CXX_BIN="${CXX:-c++}"

# Keep assert-based test contracts active, and char unsigned as on the console,
# including direct compiler invocations in integration runners that source this
# helper.
export CXXFLAGS="${CXXFLAGS:-} -UNDEBUG -funsigned-char"

# Keep executable/fixture output isolated per run, but reuse immutable objects.
# Ephemeral CI runners do not benefit from a persistent object cache by default.
cache_default=1
case "${CI:-}" in true|1) cache_default=0;; esac
export DSLIBRIS_TEST_CACHE="${DSLIBRIS_TEST_CACHE:-$cache_default}"
if [ "$DSLIBRIS_TEST_CACHE" != 0 ]; then
  if [ "$CC_BIN" != "$TEST_ROOT/tests/host_cc.sh" ]; then
    export DSLIBRIS_HOST_REAL_CC="$CC_BIN"
  fi
  if [ "$CXX_BIN" != "$TEST_ROOT/tests/host_cxx.sh" ]; then
    export DSLIBRIS_HOST_REAL_CXX="$CXX_BIN"
  fi
  export DSLIBRIS_HOST_CACHE_DIR="${DSLIBRIS_HOST_CACHE_DIR:-$TEST_ROOT/build-tests/host-cache}"
  export CC="$TEST_ROOT/tests/host_cc.sh" CXX="$TEST_ROOT/tests/host_cxx.sh"
  CC_BIN="$CC"
  CXX_BIN="$CXX"
fi

split_flags() {
  if [ -n "${1:-}" ]; then
    # Intentionally split on shell whitespace for compiler flag env vars.
    # shellcheck disable=SC2086
    set -- $1
    printf '%s\n' "$@"
  fi
}

# Compile third-party C dependencies once
_build_third_party_objs() {
  local -a objs
  objs=()

  # utf8proc
  if [ -f "$TEST_ROOT/third_party/utf8proc/utf8proc.c" ]; then
    if [ ! -f "$TEST_OUTDIR/utf8proc.o" ]; then
      local -a ccflags
      ccflags=()
      while IFS= read -r flag; do
        [ -n "$flag" ] || continue
        ccflags+=("$flag")
      done <<EOF
$(split_flags "${CFLAGS:-}")
EOF
      "$CC_BIN" -std=c99 ${ccflags[@]+"${ccflags[@]}"} -c "$TEST_ROOT/third_party/utf8proc/utf8proc.c" \
        -I"$TEST_ROOT/third_party/utf8proc" \
        -o "$TEST_OUTDIR/utf8proc.o"
    fi
    objs+=("$TEST_OUTDIR/utf8proc.o")
  fi

  # libunibreak
  if [ -d "$TEST_ROOT/third_party/libunibreak/src" ]; then
    for f in linebreak linebreakdata linebreakdef eastasianwidthdata eastasianwidthdef unibreakbase unibreakdef; do
      local src="$TEST_ROOT/third_party/libunibreak/src/${f}.c"
      if [ -f "$src" ] && [ ! -f "$TEST_OUTDIR/${f}.o" ]; then
        local -a ccflags
        ccflags=()
        while IFS= read -r flag; do
          [ -n "$flag" ] || continue
          ccflags+=("$flag")
        done <<EOF
$(split_flags "${CFLAGS:-}")
EOF
        "$CC_BIN" -std=c99 ${ccflags[@]+"${ccflags[@]}"} -c "$src" -I"$TEST_ROOT/third_party/libunibreak/src" -o "$TEST_OUTDIR/${f}.o"
      fi
      if [ -f "$TEST_OUTDIR/${f}.o" ]; then
        objs+=("$TEST_OUTDIR/${f}.o")
      fi
    done
  fi

  for obj in "${objs[@]}"; do
    printf '%s\n' "$obj"
  done
}

THIRD_PARTY_OBJS=()
while IFS= read -r obj; do
  [ -n "$obj" ] || continue
  THIRD_PARTY_OBJS+=("$obj")
done <<EOF
$(_build_third_party_objs)
EOF

# Compile expat once — only included when tests pass --expat
_build_expat_objs() {
  local -a objs
  objs=()
  if [ -f "$TEST_ROOT/third_party/expat/xmlparse.c" ]; then
    # Match the parser integration build regardless of which suite runs first.
    local expat_flags=""
    case "$(uname -s)" in
      Linux) expat_flags="-DHAVE_GETRANDOM -DHAVE_SYS_RANDOM_H" ;;
      Darwin) expat_flags="-DHAVE_ARC4RANDOM_BUF" ;;
    esac
    local expat_inc="-I$TEST_ROOT/third_party/expat -I$TEST_ROOT/include"
    for f in xmlparse xmlrole xmltok; do
      local src="$TEST_ROOT/third_party/expat/${f}.c"
      if [ -f "$src" ] && [ ! -f "$TEST_OUTDIR/expat_${f}.o" ]; then
        local -a ccflags expat_split
        ccflags=()
        expat_split=()
        while IFS= read -r flag; do
          [ -n "$flag" ] || continue
          ccflags+=("$flag")
        done <<EOF
$(split_flags "${CFLAGS:-}")
EOF
        while IFS= read -r flag; do
          [ -n "$flag" ] || continue
          expat_split+=("$flag")
        done <<EOF
$(split_flags "$expat_flags $expat_inc")
EOF
        "$CC_BIN" -std=c99 ${ccflags[@]+"${ccflags[@]}"} ${expat_split[@]+"${expat_split[@]}"} -c "$src" -o "$TEST_OUTDIR/expat_${f}.o"
      fi
      if [ -f "$TEST_OUTDIR/expat_${f}.o" ]; then
        objs+=("$TEST_OUTDIR/expat_${f}.o")
      fi
    done
  fi
  for obj in "${objs[@]}"; do
    printf '%s\n' "$obj"
  done
}

# Host build of the vendored DjVuLibre decoder, cached in TEST_OUTDIR.
# Unlike the app (-fno-exceptions) libdjvu needs C++ exceptions, so it is
# compiled separately and linked into the tests that exercise DjVu.
# Prints the archive path; DJVU_HOST_LDLIBS holds the extra link libraries.
DJVU_HOST_LDLIBS="-lpthread"
if [ "$(uname -s)" = Darwin ]; then
  DJVU_HOST_LDLIBS="-lpthread -framework CoreFoundation"
fi
build_djvu_host_lib() {
  local dir="$TEST_OUTDIR/djvu-host"
  local archive="$dir/libdjvu.a"
  local src="$TEST_ROOT/third_party/djvulibre"
  mkdir -p "$dir"
  if [ ! -f "$archive" ]; then
    local -a flags
    flags=()
    while IFS= read -r flag; do
      [ -n "$flag" ] || continue
      flags+=("$flag")
    done <<DJVUFLAGS
$(split_flags "${CXXFLAGS:-}")
DJVUFLAGS
    local f name
    for f in "$src"/libdjvu/*.cpp; do
      name="$(basename "$f" .cpp)"
      "$CXX_BIN" -std=gnu++11 ${flags[@]+"${flags[@]}"} -fexceptions -w -O1 \
        -DHAVE_CONFIG_H -I"$src" -I"$src/libdjvu" -c "$f" -o "$dir/$name.o" &
      # Keep at most 8 compiles in flight.
      while [ "$(jobs -r | wc -l)" -ge 8 ]; do sleep 0.1; done
    done
    wait
    if [ "$(ls "$dir"/*.o | wc -l)" -ne "$(ls "$src"/libdjvu/*.cpp | wc -l)" ]; then
      echo "djvulibre host build failed" >&2
      return 1
    fi
    rm -f "$archive.tmp"
    ar rcs "$archive.tmp" "$dir"/*.o
    mv "$archive.tmp" "$archive"
  fi
  printf '%s\n' "$archive"
}

build_test() {
  local name="$1"
  shift

  local -a sources
  local -a libs
  local -a includes
  local -a stubs
  local use_expat=0
  sources=()
  libs=()
  stubs=()
  includes=(
    "-I$TEST_ROOT/include"
    "-I$TEST_ROOT/third_party/utf8proc"
    "-I$TEST_ROOT/third_party/libunibreak/src"
    "-I$TEST_ROOT/third_party/mupdf/thirdparty/zlib/contrib"
  )

  while [ $# -gt 0 ]; do
    case "$1" in
      --)
        shift
        sources+=("$@")
        break
        ;;
      -l*)
        libs+=("$1")
        ;;
      -I*)
        includes+=("$1")
        ;;
      --stubs)
        shift
        stubs+=("$TEST_ROOT/tests/stubs/$1")
        ;;
      --expat)
        use_expat=1
        ;;
      *)
        sources+=("$1")
        ;;
    esac
    shift
  done

  local -a expat_objs
  local -a cxxflags
  local -a ldflags
  expat_objs=()
  cxxflags=()
  ldflags=()
  while IFS= read -r flag; do
    [ -n "$flag" ] || continue
    cxxflags+=("$flag")
  done <<EOF
$(split_flags "${CXXFLAGS:-}")
EOF
  while IFS= read -r flag; do
    [ -n "$flag" ] || continue
    ldflags+=("$flag")
  done <<EOF
$(split_flags "${LDFLAGS:-}")
EOF
  if [ "$use_expat" = "1" ]; then
    while IFS= read -r obj; do
      [ -n "$obj" ] || continue
      expat_objs+=("$obj")
    done <<EOFEXPAT
$(_build_expat_objs)
EOFEXPAT
  fi

  local -a cmd
  cmd=("$CXX_BIN" -std=c++11)
  if [ ${#cxxflags[@]} -gt 0 ]; then
    cmd+=("${cxxflags[@]}")
  fi
  if [ ${#sources[@]} -gt 0 ]; then
    cmd+=("${sources[@]}")
  fi
  if [ ${#stubs[@]} -gt 0 ]; then
    cmd+=("${stubs[@]}")
  fi
  if [ ${#THIRD_PARTY_OBJS[@]} -gt 0 ]; then
    cmd+=("${THIRD_PARTY_OBJS[@]}")
  fi
  if [ ${#expat_objs[@]} -gt 0 ]; then
    cmd+=("${expat_objs[@]}")
  fi
  if [ ${#includes[@]} -gt 0 ]; then
    cmd+=("${includes[@]}")
  fi
  if [ ${#libs[@]} -gt 0 ]; then
    cmd+=("${libs[@]}")
  fi
  if [ ${#ldflags[@]} -gt 0 ]; then
    cmd+=("${ldflags[@]}")
  fi
  cmd+=(-o "$TEST_OUTDIR/$name")

  "${cmd[@]}"

  # Distinguish variants compiled with different defines in the same suite.
  if [ -n "${DSLIBRIS_COVERAGE_BIN:-}" ]; then
    LLVM_PROFILE_FILE="$DSLIBRIS_COVERAGE_BIN/../$name-%p-%m.profraw" "$TEST_OUTDIR/$name"
  else
    "$TEST_OUTDIR/$name"
  fi
}
