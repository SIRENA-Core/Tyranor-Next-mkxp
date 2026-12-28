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

mkxp_verify_load_align() {
    local readelf="$1" so="$2"
    local aligns align value
    aligns="$("$readelf" -lW "$so" | awk '$1 == "LOAD" {print $NF}')"
    if [ -z "$aligns" ]; then
        printf '[verify] ERROR: no LOAD segments found in %s\n' "$so" >&2
        return 1
    fi
    while IFS= read -r align; do
        [ -n "$align" ] || continue
        case "$align" in
            0x*|[0-9]*) ;;
            *)
                printf '[verify] ERROR: unparseable LOAD alignment %s in %s\n' "$align" "$so" >&2
                return 1
                ;;
        esac
        value=$((align))
        if [ "$value" -lt 16384 ]; then
            printf '[verify] ERROR: %s LOAD segment alignment %s is smaller than 16 KB\n' \
                "$so" "$align" >&2
            return 1
        fi
    done <<< "$aligns"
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
    mkxp_verify_load_align "$readelf" "$so" || return 1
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
    mkxp_verify_load_align "$readelf" "$so" || return 1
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
