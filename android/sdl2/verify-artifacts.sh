#!/usr/bin/env bash
# Shared fail-closed ELF verification helpers for mkxp Android artifacts.
# The SDL2 checks mirror android/sdl2/build-sdl2-android.sh; keep both in sync.
# Source this file after defining `die` (or callers handle the return code).

mkxp_find_ndk_elf_tools() {
    local ndk_root="$1"
    MKXP_READELF=""
    MKXP_NM=""
    local host_tag candidate_dir
    for host_tag in linux-x86_64 windows-x86_64 darwin-x86_64; do
        candidate_dir="$ndk_root/toolchains/llvm/prebuilt/$host_tag/bin"
        if [ -x "$candidate_dir/llvm-readelf" ] && [ -x "$candidate_dir/llvm-nm" ]; then
            MKXP_READELF="$candidate_dir/llvm-readelf"
            MKXP_NM="$candidate_dir/llvm-nm"
            return 0
        fi
    done
    printf '[verify] ERROR: llvm-readelf/llvm-nm not found under %s/toolchains/llvm/prebuilt/*/bin\n' \
        "$ndk_root" >&2
    return 1
}

mkxp_verify_elf_common() {
    local readelf="$1" so="$2" min_api="${3:-26}"
    local header class data type machine osabi
    header="$("$readelf" -h "$so")"
    class="$(printf '%s\n' "$header" | awk -F: '/Class:/ {gsub(/ /,"",$2); print $2}')"
    data="$(printf '%s\n' "$header" | awk -F: '/Data:/ {gsub(/^ +| +$/,"",$2); print $2}')"
    type="$(printf '%s\n' "$header" | awk -F: '/Type:/ {gsub(/^ +| +$/,"",$2); print $2}')"
    machine="$(printf '%s\n' "$header" | awk -F: '/Machine:/ {gsub(/^ +| +$/,"",$2); print $2}')"
    osabi="$(printf '%s\n' "$header" | awk -F: '/OS\/ABI:/ {gsub(/^ +| +$/,"",$2); print $2}')"
    if [ "$class" != "ELF64" ] || [ "$data" != "2's complement, little endian" ] ||
       [ "$machine" != "AArch64" ] || [[ "$type" != DYN* ]]; then
        printf '[verify] ERROR: %s invalid ELF identity class=%s data=%s machine=%s type=%s\n' \
            "$so" "$class" "$data" "$machine" "$type" >&2
        return 1
    fi
    case "$osabi" in
        *UNIX*System\ V*|*Android*|*GNU/Linux*|*UNIX*Linux*) ;;
        *)
            printf '[verify] ERROR: %s unexpected OS/ABI: %s\n' "$so" "$osabi" >&2
            return 1
            ;;
    esac
    # Program headers: exact 16 KB LOAD alignment, vaddr/offset congruence, filesz<=memsz.
    local loads load_align vaddr offset filesz memsz
    loads="$("$readelf" -lW "$so" | awk '$1 == "LOAD"')"
    if [ -z "$loads" ]; then
        printf '[verify] ERROR: no LOAD segments found in %s\n' "$so" >&2
        return 1
    fi
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        # readelf -lW columns: Type Offset VirtAddr PhysAddr FileSiz MemSiz Flg Align
        offset="$(printf '%s\n' "$line" | awk '{print $2}')"
        vaddr="$(printf '%s\n' "$line" | awk '{print $3}')"
        filesz="$(printf '%s\n' "$line" | awk '{print $5}')"
        memsz="$(printf '%s\n' "$line" | awk '{print $6}')"
        load_align="$(printf '%s\n' "$line" | awk '{print $NF}')"
        case "$load_align" in
            0x*|[0-9]*) ;;
            *)
                printf '[verify] ERROR: unparseable LOAD alignment %s in %s\n' "$load_align" "$so" >&2
                return 1
                ;;
        esac
        if [ $((load_align)) -ne 16384 ]; then
            printf '[verify] ERROR: %s LOAD alignment %s is not 0x4000\n' "$so" "$load_align" >&2
            return 1
        fi
        if [ $(((vaddr - offset) % 16384)) -ne 0 ]; then
            printf '[verify] ERROR: %s LOAD vaddr/offset not congruent mod 16 KB (%s %s)\n' \
                "$so" "$vaddr" "$offset" >&2
            return 1
        fi
        if [ $((filesz)) -gt $((memsz)) ]; then
            printf '[verify] ERROR: %s LOAD filesz > memsz\n' "$so" >&2
            return 1
        fi
    done <<< "$loads"
    # Android API note (NT_ANDROID_TYPE_IDENT 1): description data starts with
    # a little-endian uint32 API level (e.g. "1a 00 00 00" = 26).
    local notes api="" lo hi
    notes="$("$readelf" -n "$so" 2>/dev/null || true)"
    if printf '%s\n' "$notes" | grep -q 'Android'; then
        local hexbytes
        hexbytes="$(printf '%s\n' "$notes" | awk '/Android/ {f=1; next} f && /description data:/ {print $3 " " $4; exit}')"
        if [ -n "$hexbytes" ]; then
            lo="${hexbytes%% *}"
            hi="${hexbytes##* }"
            if [ -n "$lo" ] && [ -n "$hi" ]; then
                api=$(( (16#$lo) + (16#$hi) * 256 ))
            fi
        fi
    fi
    if [ -z "$api" ] || [ "$api" -lt "$min_api" ]; then
        printf '[verify] ERROR: %s missing or too low Android API note (need >= %s, got %s)\n' \
            "$so" "$min_api" "${api:-none}" >&2
        return 1
    fi
    return 0
}

mkxp_verify_needed_allowlist() {
    local so="$1" needed="$2"
    shift 2
    local allowed="$*"
    local lib
    while IFS= read -r lib; do
        [ -n "$lib" ] || continue
        case " $allowed " in
            *" $lib "*) ;;
            *)
                printf '[verify] ERROR: %s unexpected DT_NEEDED: %s\n' "$so" "$lib" >&2
                return 1
                ;;
        esac
    done <<< "$needed"
    return 0
}

mkxp_verify_libcxx_so() {
    local readelf="$1" nm="$2" so="$3"
    if [ ! -f "$so" ]; then
        printf '[verify] ERROR: missing libc++ artifact: %s\n' "$so" >&2
        return 1
    fi
    mkxp_verify_elf_common "$readelf" "$so" 21 || return 1
    local dynamic soname needed
    dynamic="$("$readelf" -d "$so")"
    soname="$(printf '%s\n' "$dynamic" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -1)"
    if [ "$soname" != "libc++_shared.so" ]; then
        printf '[verify] ERROR: %s unexpected SONAME: %s\n' "$so" "'$soname'" >&2
        return 1
    fi
    needed="$(printf '%s\n' "$dynamic" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')"
    mkxp_verify_needed_allowlist "$so" "$needed" \
        libc.so libm.so libdl.so liblog.so libandroid.so libunwindstack.so libstdc++.so || return 1
    printf '[verify] %s: SONAME=%s DT_NEEDED=%s\n' "$so" "$soname" "$(printf '%s\n' "$needed" | tr '\n' ' ')"
    return 0
}

# Verify the dedicated mkxp SDL2 shared library. Mirrors build-sdl2-android.sh.
mkxp_verify_sdl2_so() {
    local readelf="$1" nm="$2" so="$3"
    if [ ! -f "$so" ]; then
        printf '[verify] ERROR: missing SDL2 artifact: %s\n' "$so" >&2
        return 1
    fi
    local dynamic soname needed symbols names jni_symbols jni_count dup jni_onload required
    dynamic="$("$readelf" -d "$so")"
    soname="$(printf '%s\n' "$dynamic" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -1)"
    if [ "$soname" != "libSDL2_mkxp.so" ]; then
        printf '[verify] ERROR: %s unexpected SONAME: %s\n' "$so" "'$soname'" >&2
        return 1
    fi
    needed="$(printf '%s\n' "$dynamic" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')"
    if printf '%s\n' "$needed" | grep -E '^(libSDL2\.so|libSDL2x\.so)$' >/dev/null; then
        printf '[verify] ERROR: %s forbidden DT_NEEDED present: %s\n' "$so" "$needed" >&2
        return 1
    fi
    mkxp_verify_elf_common "$readelf" "$so" 26 || return 1
    mkxp_verify_needed_allowlist "$so" "$needed" \
        libdl.so libGLESv1_CM.so libGLESv2.so libOpenSLES.so liblog.so libandroid.so \
        libc.so libm.so libstdc++.so libc++_shared.so libEGL.so libOpenSLES.so libaaudio.so || return 1
    symbols="$("$nm" -D --defined-only "$so")"
    names="$(printf '%s\n' "$symbols" | awk '{print $NF}')"
    if printf '%s\n' "$symbols" | grep -E 'Java_org_libsdl_(app|app32)_' >/dev/null; then
        printf '[verify] ERROR: %s contains old org.libsdl.app/app32 JNI symbols\n' "$so" >&2
        return 1
    fi
    jni_symbols="$(printf '%s\n' "$names" | grep '^Java_org_libsdl_mkxp_' || true)"
    if [ -z "$jni_symbols" ]; then
        printf '[verify] ERROR: %s has no org.libsdl.mkxp JNI symbols\n' "$so" >&2
        return 1
    fi
    jni_count="$(printf '%s\n' "$jni_symbols" | wc -l | tr -d ' ')"
    dup="$(printf '%s\n' "$jni_symbols" | sort | uniq -d)"
    if [ -n "$dup" ]; then
        printf '[verify] ERROR: %s duplicate exported JNI symbols: %s\n' "$so" "$dup" >&2
        return 1
    fi
    jni_onload="$(printf '%s\n' "$names" | grep -c '^JNI_OnLoad$' || true)"
    if [ "$jni_onload" != "1" ]; then
        printf '[verify] ERROR: %s expected exactly one JNI_OnLoad, found %s\n' \
            "$so" "$jni_onload" >&2
        return 1
    fi
    for required in SDL_Init SDL_CreateWindow SDL_GL_SwapWindow SDL_GL_SwapWindowWithResult; do
        if ! printf '%s\n' "$names" | grep -Fx "$required" >/dev/null; then
            printf '[verify] ERROR: %s required exported SDL symbol missing: %s\n' \
                "$so" "$required" >&2
            return 1
        fi
    done
    if printf '%s\n' "$names" | grep -Fx 'SDL_main' >/dev/null; then
        printf '[verify] ERROR: %s must not export SDL_main\n' "$so" >&2
        return 1
    fi
    printf '[verify] %s: SONAME=%s DT_NEEDED=%s JNI_org.libsdl.mkxp=%s JNI_OnLoad=1\n' \
        "$so" "$soname" "$(printf '%s\n' "$needed" | tr '\n' ' ')" "$jni_count"
    return 0
}

# Verify the main mkxp-z library (single JNI_OnLoad, SDL_main, SDL2_mkxp linkage).
mkxp_verify_mkxp_so() {
    local readelf="$1" nm="$2" so="$3"
    if [ ! -f "$so" ]; then
        printf '[verify] ERROR: missing mkxp artifact: %s\n' "$so" >&2
        return 1
    fi
    local dynamic soname needed symbols names jni_onload dup
    dynamic="$("$readelf" -d "$so")"
    soname="$(printf '%s\n' "$dynamic" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -1)"
    if [ "$soname" != "libmkxp-z.so" ]; then
        printf '[verify] ERROR: %s unexpected SONAME: %s\n' "$so" "'$soname'" >&2
        return 1
    fi
    needed="$(printf '%s\n' "$dynamic" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')"
    if ! printf '%s\n' "$needed" | grep -Fx 'libSDL2_mkxp.so' >/dev/null; then
        printf '[verify] ERROR: %s DT_NEEDED does not contain libSDL2_mkxp.so: %s\n' \
            "$so" "$needed" >&2
        return 1
    fi
    if printf '%s\n' "$needed" | grep -E '^(libSDL2\.so|libSDL2x\.so)$' >/dev/null; then
        printf '[verify] ERROR: %s forbidden DT_NEEDED present: %s\n' "$so" "$needed" >&2
        return 1
    fi
    mkxp_verify_elf_common "$readelf" "$so" 26 || return 1
    mkxp_verify_needed_allowlist "$so" "$needed" \
        libSDL2_mkxp.so libc++_shared.so libstdc++.so libc.so libm.so libdl.so liblog.so \
        libandroid.so libOpenSLES.so libGLESv1_CM.so libGLESv2.so libEGL.so libaaudio.so \
        libOpenSLES.so libunwindstack.so libz.so || return 1
    symbols="$("$nm" -D --defined-only "$so")"
    names="$(printf '%s\n' "$symbols" | awk '{print $NF}')"
    if printf '%s\n' "$names" | grep -Fx 'SDL_main' >/dev/null; then
        :
    else
        printf '[verify] ERROR: %s must export SDL_main\n' "$so" >&2
        return 1
    fi
    jni_onload="$(printf '%s\n' "$names" | grep -c '^JNI_OnLoad$' || true)"
    if [ "$jni_onload" != "1" ]; then
        printf '[verify] ERROR: %s expected exactly one JNI_OnLoad, found %s\n' \
            "$so" "$jni_onload" >&2
        return 1
    fi
    if printf '%s\n' "$names" | grep -E '^Java_org_libsdl_' >/dev/null; then
        printf '[verify] ERROR: %s must not export SDL backend JNI symbols\n' "$so" >&2
        return 1
    fi
    if ! printf '%s\n' "$names" | grep -E '^Java_com_core_mkxp_NativeMkxp_' >/dev/null; then
        printf '[verify] ERROR: %s missing com.core.mkxp NativeMkxp JNI exports\n' "$so" >&2
        return 1
    fi
    dup="$(printf '%s\n' "$names" | grep '^Java_' | sort | uniq -d)"
    if [ -n "$dup" ]; then
        printf '[verify] ERROR: %s duplicate exported Java_* symbols: %s\n' "$so" "$dup" >&2
        return 1
    fi
    printf '[verify] %s: SONAME=%s DT_NEEDED=%s SDL_main=1 JNI_OnLoad=1\n' \
        "$so" "$soname" "$(printf '%s\n' "$needed" | tr '\n' ' ')"
    return 0
}

# Fail if a legacy/conflicting libSDL2.so was produced next to the mkxp library.
mkxp_verify_no_legacy_sdl2_file() {
    local dir="$1"
    if [ -e "$dir/libSDL2.so" ] || [ -e "$dir/libSDL2.so.0" ]; then
        printf '[verify] ERROR: unexpected legacy libSDL2.so in %s\n' "$dir" >&2
        return 1
    fi
    return 0
}
