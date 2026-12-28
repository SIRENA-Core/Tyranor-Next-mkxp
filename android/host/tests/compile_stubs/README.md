# Java compile-only stubs

These stubs exist ONLY for `javac` syntax/type checking of
`android/host/java/com/core/mkxp/*.java` against `android.jar` before the
main repo additions (EngineHostDiagnostic.ENGINE_MKXP_*, EngineSessionRegistry.HOST_MKXP,
NativeRuntimePack.PACK_MKXP, GamePlaytimeRuntime support, manifest entry) are
merged. They are not product code and must be deleted/ignored once the host is
integrated into the main repository.
