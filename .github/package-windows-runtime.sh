#!/usr/bin/env bash
# Collect the Windows runtime files and their exact MSYS2 sources and notices.
set -euo pipefail
shopt -s nullglob

build=$1
runtime=$2
mkdir -- "$runtime"
mkdir -p "$runtime/bin" "$runtime/licenses" "$runtime/sources"
: > "$runtime/packages.txt"

dlls=("$build"/*.dll)
if ((${#dlls[@]} == 0)); then
    echo "No Windows runtime DLLs were built" >&2
    exit 1
fi

collect_package() {
    local owner=$1
    local package version source notices file notice
    local files=()

    if [[ -d "$runtime/licenses/$owner" ]]; then
        return
    fi

    package=$(pacman -Q "$owner")
    printf '%s\n' "$package" >> "$runtime/packages.txt"
    version=${package#* }
    case "$owner" in
        mingw-w64-ucrt-x86_64-SDL2|mingw-w64-ucrt-x86_64-sdl2-compat|mingw-w64-ucrt-x86_64-sdl3|mingw-w64-ucrt-x86_64-libiconv|mingw-w64-ucrt-x86_64-winpthreads)
            source="mingw-w64-${owner#mingw-w64-ucrt-x86_64-}-${version/:/~}.src.tar.zst" ;;
        *)
            echo "Verify the source and license for Windows runtime package $owner" >&2
            exit 1 ;;
    esac
    curl --fail --silent --show-error --location --retry 3 --max-time 120 \
        --output "$runtime/sources/$source" "https://mirror.msys2.org/mingw/sources/$source"

    notices="$runtime/licenses/$owner"
    mkdir -p "$notices"
    while IFS= read -r file; do
        if [[ "$file" = "$MSYSTEM_PREFIX"/share/licenses/* && -f "$file" ]]; then
            notice="$notices/${file#"$MSYSTEM_PREFIX/share/licenses/"}"
            mkdir -p -- "${notice%/*}"
            cp -- "$file" "$notice"
        fi
    done < <(pacman -Qql "$owner")
    files=("$notices"/*)
    if ((${#files[@]} == 0)); then
        echo "Missing license notices for $owner" >&2
        exit 1
    fi
}

# The Makefile links this library into both executables.
winpthreads=$(pacman -Qoq "$MSYSTEM_PREFIX/lib/libwinpthread.a")
collect_package "$winpthreads"

for dll in "${dlls[@]}"; do
    installed="$MSYSTEM_PREFIX/bin/${dll##*/}"
    built_digest=$(sha256sum < "$dll")
    installed_digest=$(sha256sum < "$installed")
    if [[ "$built_digest" != "$installed_digest" ]]; then
        echo "Windows runtime DLL differs from the installed copy: $dll" >&2
        exit 1
    fi
    cp -- "$installed" "$runtime/bin/"
    owner=$(pacman -Qoq "$installed")
    collect_package "$owner"
done
