#!/usr/bin/env bash
# Builds the Windows component worker, shared.dll and the test fixture on Linux or macOS.
# Output goes where worker/build.ps1 puts it: worker/build/x64 and worker/build/Win32.
set -euo pipefail

usage() {
  cat <<'U'
usage: tools/build-worker.sh [--clean] [--reconfigure] [--accept-license] [x64|x86|all]

The first run downloads the Microsoft C++ runtime and Windows SDK with xwin (cached in
$LUVAR_XWIN_DIR, default ~/.cache/luvar-xwin). Microsoft's license applies to those
files, and xwin asks you to accept it. --accept-license skips the question; use it only
if you have read and accept the license: https://go.microsoft.com/fwlink/?LinkId=2086102
U
}

arches="x64 x86" clean=0 reconfigure=0 accept=()
args=("$@")
while (($#)); do
  case $1 in
    x64 | x86) arches=$1 ;;
    all) arches="x64 x86" ;;
    --clean) clean=1 ;;
    --reconfigure) reconfigure=1 ;;
    --accept-license) accept=(--accept-license) ;;
    -h | --help) usage; exit ;;
    *) usage >&2; exit 2 ;;
  esac
  shift
done

root=$(cd "$(dirname "$0")/.." && pwd)

missing=()
for tool in cmake ninja xwin lld-link llvm-lib; do
  command -v "$tool" >/dev/null || missing+=("$tool")
done
[[ -n ${CLANG_CL:-} ]] || command -v clang-cl >/dev/null || missing+=(clang-cl)
if ((${#missing[@]})); then
  if command -v nix >/dev/null && [[ -z ${LUVAR_IN_NIX:-} ]]; then
    export LUVAR_IN_NIX=1
    cd "$root"
    exec nix --extra-experimental-features 'nix-command flakes' develop \
      --command "$BASH" "$root/tools/build-worker.sh" ${args[@]+"${args[@]}"}
  fi
  echo "error: missing ${missing[*]}. Install them, or install Nix." >&2
  exit 1
fi

# Pinned, so that everyone builds against the same headers.
sdk_version=10.0.26100 crt_version=14.44.17.14
cache=${LUVAR_XWIN_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/luvar-xwin}
splat=$cache/$crt_version-$sdk_version
if [[ ! -e $splat/.complete ]]; then
  echo "Fetching the Microsoft C++ runtime and Windows SDK into $splat"
  rm -rf "$splat"
  xwin ${accept[@]+"${accept[@]}"} --cache-dir "$cache/download" --arch x86,x86_64 \
    --sdk-version "$sdk_version" --crt-version "$crt_version" splat --output "$splat"
  # Spellings used by the component SDK that xwin does not link itself.
  ln -s sdkddkver.h "$splat/sdk/include/shared/SDKDDKVer.h"
  ln -s mmreg.h "$splat/sdk/include/shared/MMReg.h"
  ln -s objbase.h "$splat/sdk/include/um/Objbase.h"
  for dir in x86 x86_64; do ln -s shlwapi.lib "$splat/sdk/lib/um/$dir/Shlwapi.lib"; done
  touch "$splat/.complete"
  rm -rf "$cache/download"
fi

# Allow ccache to cache PCH-consuming clang-cl invocations cleanly.
export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:-pch_defines,time_macros,include_file_mtime,include_file_ctime}"
export CCACHE_BASEDIR="${CCACHE_BASEDIR:-$root}"

for arch in $arches; do
  platform=x64
  [[ $arch == x86 ]] && platform=Win32
  build=$root/build-worker/$arch out=$root/worker/build/$platform
  ((clean)) && rm -rf "$build"
  if ((reconfigure)) || [[ ! -f $build/CMakeCache.txt ]]; then
    cmake -S "$root/worker" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$root/cmake/clang-cl-xwin.cmake" -DXWIN_DIR="$splat" -DWIN_ARCH="$arch"
  fi
  cmake --build "$build"
  mkdir -p "$out"
  cp "$build"/luvar-worker??.exe "$build/shared.dll" "$build/foo_dsp_fixture.dll" "$out/"
  echo "built $out"
done
