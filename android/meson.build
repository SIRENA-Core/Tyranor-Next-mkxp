# Android build target. Included from the top-level meson.build only when
# host_machine.system() == 'android'.
#
# libmkxp-z.so owns exactly one JNI_OnLoad (mkxp_jni.cpp) and exports SDL_main
# (mkxp_android.cpp), which SDLActivity's SDLMain thread invokes once. The
# dedicated SDL2 backend (org.libsdl.mkxp / libSDL2_mkxp.so) is linked through
# the patched subproject and loaded by MkxpActivity before this library.

android_platform_sources = files(
    'platform/mkxp_android.cpp',
    'platform/mkxp_jni.cpp',
    'platform/mkxp_host_contract.cpp',
    'platform/mkxp_managed_config.cpp',
    'platform/mkxp_engine_bridge.cpp',
    'platform/mkxp_engine_entry.cpp',
    'platform/mkxp_utf8.cpp',
)

mkxp_android = shared_library(
    'mkxp-z',
    sources: [git_hash_file] + android_platform_sources,
    dependencies: global_dependencies,
    link_with: libmkxp,
    include_directories: global_include_dirs,
    c_args: global_args,
    cpp_args: global_args + global_cpp_args,
    link_args: global_link_args + ['-Wl,-u,SDL_main', '-llog', '-landroid'],
    override_options: {'c_std': c_std, 'cpp_std': cpp_std},
    install: true,
    install_tag: meson.project_name(),
)
