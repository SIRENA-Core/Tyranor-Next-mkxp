// Host-side regression tests for the mkxp-z Android host contract.
// Built with the build host compiler (WSL g++) and, compile-only, with the
// Android NDK. No SDL/Ruby dependency.

#include "mkxp_host_contract.h"
#include "mkxp_managed_config.h"
#include "mkxp_utf8.h"
#include "host_hooks.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace mkxp_host;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

std::string tempRoot;

std::string makeDir(const std::string &relative)
{
    const std::string path = tempRoot + "/" + relative;
    ::mkdir(path.c_str(), 0755);
    return path;
}

std::string makeFile(const std::string &relative)
{
    const std::string path = tempRoot + "/" + relative;
    FILE *file = std::fopen(path.c_str(), "wb");
    if (file)
        std::fclose(file);
    return path;
}

LaunchRequest validRequest()
{
    LaunchRequest request;
    request.sessionId = "session-0123456789abcdef";
    request.gameRoot = makeDir("game");
    request.overlayRoot = makeDir("overlay");
    request.runtimeRoot = makeDir("runtime");
    request.rtpRoots.push_back(makeDir("rtp"));
    request.fontRoots.push_back(makeDir("fonts"));
    request.rgssMode = RGSS3;
    request.managedConfigJson = "{}";
    request.windowTitle = "Test Game";
    request.width = 1280;
    request.height = 720;
    return request;
}

void testUtf8Conversion()
{
    {
        std::vector<uint16_t> units;
        CHECK(utf8ToUtf16("A\xe4\xb8\xad\xf0\x9f\x98\x80", &units));
        CHECK(units.size() == 4);
        CHECK(units[0] == 'A');
        CHECK(units[1] == 0x4e2d);
        CHECK(units[2] >= 0xd800 && units[2] <= 0xdbff);
        CHECK(units[3] >= 0xdc00 && units[3] <= 0xdfff);
        std::string back;
        CHECK(utf16ToUtf8(units.data(), units.size(), &back));
        CHECK(back == "A\xe4\xb8\xad\xf0\x9f\x98\x80");
    }
    {
        // NUL is a valid standard UTF-8 scalar value and must roundtrip.
        std::string input("a\0b", 3);
        std::vector<uint16_t> units;
        CHECK(utf8ToUtf16(input, &units));
        CHECK(units.size() == 3 && units[1] == 0);
        std::string back;
        CHECK(utf16ToUtf8(units.data(), units.size(), &back));
        CHECK(back == input);
    }
    {
        // Modified UTF-8 (CESU-8 surrogate pair / C0 80) is not standard UTF-8.
        std::vector<uint16_t> units;
        CHECK(!utf8ToUtf16("\xed\xa0\xbd\xed\xb8\x80", &units));
        CHECK(!utf8ToUtf16("\xc0\x80", &units));
        CHECK(!utf8ToUtf16("\xf0\x9f\x98", &units));
        CHECK(!isValidUtf8("\xff"));
    }
    {
        const uint16_t loneHigh[1] = {0xd83d};
        std::string out;
        CHECK(!utf16ToUtf8(loneHigh, 1, &out));
        const uint16_t loneLow[1] = {0xde00};
        CHECK(!utf16ToUtf8(loneLow, 1, &out));
    }
}

void testPathLexical()
{
    CHECK(isAbsoluteNormalizedPath("/data/user/0/pkg/files/game"));
    CHECK(!isAbsoluteNormalizedPath(""));
    CHECK(!isAbsoluteNormalizedPath("relative/path"));
    CHECK(!isAbsoluteNormalizedPath("/data/../game"));
    CHECK(!isAbsoluteNormalizedPath("/data/./game"));
    CHECK(!isAbsoluteNormalizedPath("/data//game"));
    CHECK(!isAbsoluteNormalizedPath("/data/game/"));
    CHECK(isAbsoluteNormalizedPath("/"));
    CHECK(!isAbsoluteNormalizedPath(std::string("/data/\0game", 11)));
    CHECK(isPathWithin("/a/b/c", "/a/b"));
    CHECK(isPathWithin("/a/b", "/a/b"));
    CHECK(!isPathWithin("/a/bc", "/a/b"));
    CHECK(!isPathWithin("/a", "/a/b"));
}

void testRequestValidation()
{
    {
        LaunchRequest request = validRequest();
        std::string detail;
        CHECK(validateLaunchRequest(request, &detail) == OK);
        CHECK(detail.empty());
    }
    {
        LaunchRequest request = validRequest();
        request.sessionId = "bad session id";
        CHECK(validateLaunchRequest(request) == INVALID_SESSION);
    }
    {
        LaunchRequest request = validRequest();
        request.rgssMode = 0;
        CHECK(validateLaunchRequest(request) == UNSUPPORTED_RGSS_MODE);
    }
    {
        LaunchRequest request = validRequest();
        request.gameRoot = "relative/game";
        CHECK(validateLaunchRequest(request) == INVALID_GAME_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.overlayRoot = request.gameRoot + "/overlay";
        CHECK(validateLaunchRequest(request) == INVALID_OVERLAY_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.overlayRoot = request.gameRoot;
        CHECK(validateLaunchRequest(request) == INVALID_OVERLAY_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.runtimeRoot = request.gameRoot + "/runtime";
        CHECK(validateLaunchRequest(request) == INVALID_RUNTIME_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.runtimeRoot = request.overlayRoot + "/runtime";
        CHECK(validateLaunchRequest(request) == INVALID_RUNTIME_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.rtpRoots.push_back(request.gameRoot + "/rtp");
        CHECK(validateLaunchRequest(request) == INVALID_RTP_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.fontRoots.push_back(request.overlayRoot + "/fonts");
        CHECK(validateLaunchRequest(request) == INVALID_FONT_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        request.preloadScripts.push_back(makeFile("outside_preload.rb"));
        CHECK(validateLaunchRequest(request) == INVALID_PRELOAD_SCRIPT);
    }
    {
        LaunchRequest request = validRequest();
        request.preloadScripts.push_back(makeFile("runtime/preload.rb"));
        CHECK(validateLaunchRequest(request) == OK);
    }
    {
        LaunchRequest request = validRequest();
        request.rubyLoadpaths.push_back(request.gameRoot);
        CHECK(validateLaunchRequest(request) == INVALID_RUBY_LOADPATH);
    }
    {
        LaunchRequest request = validRequest();
        request.rubyLoadpaths.push_back(makeDir("runtime/ruby"));
        CHECK(validateLaunchRequest(request) == OK);
    }
    {
        LaunchRequest request = validRequest();
        request.windowTitle = "bad\ntitle";
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
    {
        LaunchRequest request = validRequest();
        request.windowTitle = std::string(512, 'a');
        CHECK(validateLaunchRequest(request) == OK);
        request.windowTitle = std::string(513, 'a');
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
    {
        // UTF-8 byte limits: 170 CJK chars = 510 bytes OK, 171 = 513 bytes rejected.
        LaunchRequest request = validRequest();
        std::string title;
        for (int i = 0; i < 170; ++i) title += "\xe4\xb8\xad";
        request.windowTitle = title;
        CHECK(validateLaunchRequest(request) == OK);
        title += "\xe4\xb8\xad";
        request.windowTitle = title;
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
    {
        // 128 four-byte emoji = 512 bytes; 129 = 516 bytes rejected.
        LaunchRequest request = validRequest();
        std::string title;
        for (int i = 0; i < 128; ++i) title += "\xf0\x9f\x98\x80";
        request.windowTitle = title;
        CHECK(validateLaunchRequest(request) == OK);
        title += "\xf0\x9f\x98\x80";
        request.windowTitle = title;
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
    {
        LaunchRequest request = validRequest();
        request.windowTitle = "\xff";
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
    {
        LaunchRequest request = validRequest();
        request.fontRoots.push_back(request.fontRoots[0]);
        CHECK(validateLaunchRequest(request) == INVALID_FONT_ROOT);
    }
    {
        LaunchRequest request = validRequest();
        const std::string link = tempRoot + "/game-link";
        if (::symlink(request.gameRoot.c_str(), link.c_str()) == 0) {
            request.gameRoot = link;
            CHECK(validateLaunchRequest(request) == INVALID_GAME_ROOT);
        }
    }
    {
        LaunchRequest request = validRequest();
        request.width = -1;
        CHECK(validateLaunchRequest(request) == INVALID_WINDOW);
    }
}

void testManagedConfig()
{
    {
        ManagedConfigResult result = sanitizeManagedConfig("");
        CHECK(result.error == OK);
        CHECK(result.sanitizedJson == "{}");
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig(
            "{\"smoothScaling\":2,\"fontScale\":1.25,\"fontSub\":[\"Arial\",\"SimHei\"],"
            "\"bindingNames\":{\"a\":\"Z\",\"b\":\"X\"},\"vsync\":true}");
        CHECK(result.error == OK);
        CHECK(result.sanitizedJson.find("\"smoothScaling\":2") != std::string::npos);
        CHECK(result.sanitizedJson.find("\"fontScale\":1.25") != std::string::npos);
        CHECK(result.sanitizedJson.find("\"bindingNames\"") != std::string::npos);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"gameFolder\":\"/tmp\"}");
        CHECK(result.error == INVALID_CONFIG);
        CHECK(result.reason != nullptr && std::strcmp(result.reason, "unknown_key") == 0);
    }
    const char *protectedKeys[] = {
        "dataPathApp", "dataPathOrg", "customScript", "preloadScript", "postloadScript",
        "rubyLoadpath", "RTP", "patches", "allowSymlinks", "enableSettings", "enableReset",
        "execName", "iconPath", "windowTitle", "rgssVersion", "midiSoundFont", "solidFonts",
        "anyAltToggleFS", "winConsole", "dumpAtlas", "fullscreen", "renderer",
    };
    for (const char *key : protectedKeys) {
        ManagedConfigResult result =
            sanitizeManagedConfig(std::string("{\"") + key + "\":true}");
        CHECK(result.error == INVALID_CONFIG);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"smoothScaling\":9}");
        CHECK(result.error == INVALID_CONFIG);
        CHECK(result.reason != nullptr && std::strcmp(result.reason, "int_range") == 0);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"smoothScaling\":1.5}");
        CHECK(result.error == INVALID_CONFIG);
        CHECK(result.reason != nullptr && std::strcmp(result.reason, "int_type") == 0);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"vsync\":\"yes\"}");
        CHECK(result.error == INVALID_CONFIG);
        CHECK(result.reason != nullptr && std::strcmp(result.reason, "bool_type") == 0);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"fontSub\":[\"../evil\"]}");
        CHECK(result.error == INVALID_CONFIG);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"bindingNames\":{\"q\":\"A\"}}");
        CHECK(result.error == INVALID_CONFIG);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("{\"bindingNames\":{\"a\":\"A B\"}}");
        CHECK(result.error == INVALID_CONFIG);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("not json");
        CHECK(result.error == INVALID_CONFIG);
        CHECK(result.reason != nullptr && std::strcmp(result.reason, "json_parse") == 0);
    }
    {
        ManagedConfigResult result = sanitizeManagedConfig("[1,2]");
        CHECK(result.error == INVALID_CONFIG);
    }
}

void testGateLifecycleAndFiltering()
{
    SessionGate gate;
    LaunchRequest request = validRequest();
    CHECK(gate.prepare(request) == OK);
    CHECK(gate.state() == HostState::Prepared);
    CHECK(gate.prepare(request) == SESSION_CONFLICT);
    CHECK(gate.markStarted());
    CHECK(gate.state() == HostState::Running);
    CHECK(!gate.markStarted());

    const std::string session = request.sessionId;

    // No surface yet: first frame is rejected.
    CHECK(gate.notifyFirstFrame(session, 1) == FirstFrameResult::NoSurface);
    CHECK(gate.attachSurface(1, 1280, 720));
    CHECK(!gate.attachSurface(1, 1280, 720)); // non-monotonic
    CHECK(!gate.attachSurface(0, 1280, 720));
    CHECK(gate.notifyFirstFrame("other-session", 1) == FirstFrameResult::StaleSession);
    CHECK(gate.notifyFirstFrame(session, 0) == FirstFrameResult::StaleGeneration);
    CHECK(gate.notifyFirstFrame(session, 2) == FirstFrameResult::StaleGeneration);
    CHECK(gate.notifyFirstFrame(session, 1, false) == FirstFrameResult::SwapFailed);
    CHECK(!gate.firstFrameDelivered());
    CHECK(gate.notifyFirstFrame(session, 1) == FirstFrameResult::Accepted);
    CHECK(gate.firstFrameDelivered());
    CHECK(gate.notifyFirstFrame(session, 1) == FirstFrameResult::AlreadyDelivered);
    CHECK(gate.notifyFirstFrame(session, 1, false) == FirstFrameResult::SwapFailed);

    // Pause/resume and surface recreation never re-arm first frame delivery.
    CHECK(gate.pause());
    CHECK(gate.state() == HostState::Paused);
    CHECK(gate.pause());
    CHECK(gate.notifyFirstFrame(session, 1) == FirstFrameResult::AlreadyDelivered);
    CHECK(gate.resume());
    CHECK(gate.state() == HostState::Running);
    CHECK(gate.detachSurface(1));
    CHECK(!gate.hasSurface());
    CHECK(!gate.detachSurface(1));
    CHECK(gate.notifyFirstFrame(session, 1) == FirstFrameResult::AlreadyDelivered);
    CHECK(gate.attachSurface(2, 1920, 1080));
    CHECK(gate.notifyFirstFrame(session, 2) == FirstFrameResult::AlreadyDelivered);

    // Surface generation before first frame: stale generation is rejected.
    SessionGate second;
    CHECK(second.prepare(request) == OK);
    CHECK(second.markStarted());
    CHECK(second.attachSurface(1, 640, 480));
    CHECK(second.detachSurface(1));
    CHECK(second.attachSurface(2, 640, 480));
    CHECK(second.notifyFirstFrame(session, 1) == FirstFrameResult::StaleGeneration);
    CHECK(second.notifyFirstFrame(session, 2) == FirstFrameResult::Accepted);

    // Error callback: stale session / stale generation while a different surface is attached.
    CHECK(gate.notifyError("other-session", 2, ENGINE_SCRIPT_LOAD_FAILED, "SCRIPT_LOAD") ==
          CallbackResult::StaleSession);
    CHECK(gate.notifyError(session, 1, ENGINE_SCRIPT_LOAD_FAILED, "SCRIPT_LOAD") ==
          CallbackResult::StaleGeneration);
    CHECK(gate.notifyError(session, 2, ENGINE_SCRIPT_LOAD_FAILED, "SCRIPT_LOAD") ==
          CallbackResult::Accepted);
    CHECK(gate.errorDelivered());
    CHECK(gate.state() == HostState::Failed);
    CHECK(gate.lastErrorCode() == ENGINE_SCRIPT_LOAD_FAILED);
    CHECK(gate.notifyError(session, 2, ENGINE_SCRIPT_RUNTIME_ERROR, "SCRIPT_RUNTIME") ==
          CallbackResult::Duplicate);
    CHECK(gate.notifyFirstFrame(session, 2) == FirstFrameResult::Terminal);

    // Exit after an error is still accepted once; stale session/generation are dropped.
    CHECK(gate.notifyExit("other-session", 2, EXIT_SCRIPT_ERROR, 1) == CallbackResult::StaleSession);
    CHECK(gate.notifyExit(session, 1, EXIT_SCRIPT_ERROR, 1) == CallbackResult::StaleGeneration);
    CHECK(gate.notifyExit(session, 2, EXIT_SCRIPT_ERROR, 1) == CallbackResult::Accepted);
    CHECK(gate.exitDelivered());
    CHECK(gate.state() == HostState::Exited);
    CHECK(gate.notifyExit(session, 2, EXIT_SCRIPT_ERROR, 1) == CallbackResult::Duplicate);
    CHECK(!gate.acceptMessageBox(session));

    // Destroy drops every late callback.
    SessionGate third;
    CHECK(third.prepare(request) == OK);
    CHECK(third.markStarted());
    CHECK(third.attachSurface(7, 800, 600));
    CHECK(third.acceptMessageBox(session));
    third.markDestroyed();
    CHECK(third.state() == HostState::Destroyed);
    CHECK(third.notifyFirstFrame(session, 7) == FirstFrameResult::StaleSession);
    CHECK(third.notifyError(session, 7, ENGINE_ABORTED, "ABORT") == CallbackResult::StaleSession);
    CHECK(third.notifyExit(session, 7, EXIT_DESTROYED, 0) == CallbackResult::StaleSession);
    CHECK(!third.acceptMessageBox(session));

    // Failed state still allows a requestExit so the host can stop the engine.
    SessionGate failedExit;
    CHECK(failedExit.prepare(request) == OK);
    CHECK(failedExit.markStarted());
    CHECK(failedExit.attachSurface(1, 640, 480));
    CHECK(failedExit.notifyError(session, 1, ENGINE_GL_INIT_FAILED, "GL_INIT") ==
          CallbackResult::Accepted);
    CHECK(failedExit.state() == HostState::Failed);
    CHECK(failedExit.beginExit());
    CHECK(failedExit.state() == HostState::Exiting);
    CHECK(failedExit.beginExit());

    // Generation 0 startup error is session-scoped even after a surface attaches.
    SessionGate fourth;
    CHECK(fourth.prepare(request) == OK);
    CHECK(fourth.markStarted());
    CHECK(fourth.attachSurface(1, 640, 480));
    CHECK(fourth.notifyError(session, 0, ENGINE_SDL_INIT_FAILED, "SDL_INIT") ==
          CallbackResult::Accepted);
    CHECK(fourth.state() == HostState::Failed);
    CHECK(fourth.notifyExit(session, 0, EXIT_STARTUP_FAILED, ENGINE_SDL_INIT_FAILED) ==
          CallbackResult::Accepted);
    CHECK(fourth.state() == HostState::Exited);
}

int g_messageBoxCalls = 0;
int g_frameCalls = 0;
int g_scriptErrorCalls = 0;
int g_lastErrorCode = -1;

void sinkFrame(void *, void *window)
{
    ++g_frameCalls;
    (void)window;
}

void sinkError(void *, int code, const char *)
{
    ++g_scriptErrorCalls;
    g_lastErrorCode = code;
}

int sinkMessageBox(void *, const char *, const char *, int flags)
{
    ++g_messageBoxCalls;
    return (flags & 1) ? 0 : -1;
}

bool sinkAllowProcess(void *) { return false; }
bool sinkAllowMount(void *, const char *) { return false; }

void testHostHooks()
{
    CHECK(mkxp_host_hooks::allowProcessLaunch());
    CHECK(mkxp_host_hooks::allowMountPath("/anything"));
    CHECK(!mkxp_host_hooks::hasMessageBox());
    CHECK(mkxp_host_hooks::showMessageBox("t", "b", 0) == -1);

    mkxp_host_hooks::Sink sink = {
        nullptr, sinkFrame, sinkError, sinkMessageBox, sinkAllowProcess, sinkAllowMount,
    };
    mkxp_host_hooks::install(&sink);
    CHECK(mkxp_host_hooks::hasMessageBox());
    mkxp_host_hooks::notifyFramePresented(reinterpret_cast<void *>(0x1234));
    mkxp_host_hooks::notifyScriptError(mkxp_host_hooks::SCRIPT_ERROR_SCRIPT_LOAD, "SCRIPT_LOAD");
    CHECK(g_frameCalls == 1);
    CHECK(g_scriptErrorCalls == 1);
    CHECK(g_lastErrorCode == 25);
    CHECK(mkxp_host_hooks::showMessageBox("t", "b", 1) == 0);
    CHECK(mkxp_host_hooks::showMessageBox("t", "b", 0) == -1);
    CHECK(g_messageBoxCalls == 2);
    CHECK(!mkxp_host_hooks::allowProcessLaunch());
    CHECK(!mkxp_host_hooks::allowMountPath("/data"));
    mkxp_host_hooks::uninstall();
    CHECK(mkxp_host_hooks::allowProcessLaunch());
    CHECK(!mkxp_host_hooks::hasMessageBox());
}

} // namespace

int main()
{
    char templ[] = "/tmp/mkxp_host_contract_XXXXXX";
    char *created = ::mkdtemp(templ);
    if (created == nullptr) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 2;
    }
    tempRoot = created;
    makeDir("game");
    makeDir("overlay");
    makeDir("runtime");
    makeDir("rtp");
    makeDir("fonts");

    testPathLexical();
    testRequestValidation();
    testUtf8Conversion();
    testManagedConfig();
    testGateLifecycleAndFiltering();
    testHostHooks();

    std::string cleanup = "rm -rf '" + tempRoot + "'";
    (void)std::system(cleanup.c_str());

    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("mkxp_host_contract_test: all checks passed\n");
    return 0;
}
