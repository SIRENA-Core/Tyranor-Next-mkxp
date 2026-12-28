/*
 * eventthread_test_support.cpp
 *
 * Minimal host-side definitions for symbols referenced by
 * src/eventthread.cpp that are unrelated to pause/resume/SyncPoint. Linked
 * only by android/tests/mkxp_pause_state_test; never part of the engine build.
 */

#include "config.h"
#include "sharedstate.h"
#include "settingsmenu.h"

#include <SDL.h>

Config::Config()
{
    rgssVersion = 0;
    debugMode = false;
    winConsole = false;
    renderer = 0;
    displayFPS = false;
    printFPS = false;
    winResizable = false;
    fullscreen = false;
    fixedAspectRatio = false;
    smoothScaling = 0;
    smoothScalingDown = 0;
    bitmapSmoothScaling = 0;
    bitmapSmoothScalingDown = 0;
    smoothScalingMipmaps = false;
    bicubicSharpness = 0;
#ifdef MKXPZ_HAVE_EXTRA_SHADERS
    xbrzScalingFactor = 1;
#endif
    enableHires = false;
    textureScalingFactor = 1;
    framebufferScalingFactor = 1;
    atlasScalingFactor = 1;
    vsync = false;
    defScreenW = 640;
    defScreenH = 480;
    windowTitle = "mkxp-z-test";
    fixedFramerate = 0;
    frameSkip = false;
    syncToRefreshrate = false;
    subImageFix = false;
    enableBlitting = false;
    maxTextureSize = 0;
    integerScaling.active = false;
    integerScaling.lastMileScaling = false;
    manualFolderSelect = false;
    anyAltToggleFS = false;
    enableReset = false;
    enableSettings = false;
    allowSymlinks = false;
    pathCache = false;
    midi.chorus = false;
    midi.reverb = false;
    SE.sourceCount = 1;
    BGM.trackCount = 1;
    useScriptNames = false;
    fontScale = 1;
    fontKerning = true;
    fontHinting = 0;
    fontHeightReporting = 0;
    fontOutlineCrop = false;
    editor.debug = false;
    editor.battleTest = false;
    jit.enabled = false;
    jit.verboseLevel = 0;
    jit.maxCache = 0;
    jit.minCalls = 0;
    yjit.enabled = false;
    dumpAtlas = false;
}

SharedState *SharedState::instance = nullptr;
int SharedState::rgssVersion = 0;

SettingsMenu::SettingsMenu(RGSSThreadData &) : p(nullptr) {}
SettingsMenu::~SettingsMenu() {}
bool SettingsMenu::onEvent(const SDL_Event &) { return false; }
void SettingsMenu::raise() {}
bool SettingsMenu::destroyReq() const { return false; }
