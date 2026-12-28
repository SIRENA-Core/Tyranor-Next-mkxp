/*
** keybindings_path_test.cpp
**
** Regression test for keybindings storage path joining and customDataPath
** trailing-separator handling. Uses stub SDL headers and links only
** src/input/keybindings.cpp (no full engine build required).
**
** Build (WSL/Linux):
**   g++ -std=gnu++14 -Wall -Wextra -I src -I src/input -I src/util \
**       -I android/tests/stub_sdl \
**       android/tests/keybindings_path_test.cpp src/input/keybindings.cpp \
**       -o /tmp/keybindings_path_test && /tmp/keybindings_path_test
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "keybindings.h"
#include "config.h"
#include "util/path-util.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <iostream>
#include <string>
#include <vector>

// keybindings.cpp only reads Config fields; provide the constructor in the
// test binary since config.cpp is not linked.
Config::Config() {}

namespace {

int gChecks = 0;
int gFailures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++gChecks;                                                               \
        if (!(cond)) {                                                           \
            ++gFailures;                                                         \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond \
                      << std::endl;                                              \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        ++gChecks;                                                               \
        if (!((a) == (b))) {                                                     \
            ++gFailures;                                                         \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #a    \
                      << " == " << #b << std::endl;                              \
        }                                                                        \
    } while (0)

bool rawExists(const std::string &p) {
    struct stat st;
    return ::lstat(p.c_str(), &st) == 0;
}

void rawRemoveTree(const std::string &p) {
    struct stat st;
    if (::lstat(p.c_str(), &st) != 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        ::unlink(p.c_str());
        return;
    }
    DIR *d = ::opendir(p.c_str());
    if (d) {
        struct dirent *e;
        while ((e = ::readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            rawRemoveTree(p + "/" + e->d_name);
        }
        ::closedir(d);
    }
    ::rmdir(p.c_str());
}

struct TempDir {
    std::string path;
    TempDir() {
        const char *base = getenv("TMPDIR");
        if (!base || !*base)
            base = "/tmp";
        std::string tmpl = std::string(base) + "/mkxp-keybind-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        char *res = ::mkdtemp(&buf[0]);
        if (!res) {
            std::cerr << "mkdtemp failed" << std::endl;
            ::exit(2);
        }
        path = res;
    }
    ~TempDir() { rawRemoveTree(path); }
};

void testPathHelpers() {
    CHECK_EQ(mkxp_path::ensureTrailingSeparator("/overlay"), std::string("/overlay/"));
    CHECK_EQ(mkxp_path::ensureTrailingSeparator("/overlay/"), std::string("/overlay/"));
    CHECK_EQ(mkxp_path::ensureTrailingSeparator(""), std::string(""));
    CHECK(mkxp_path::hasTrailingSeparator("C:\\overlay\\"));
    CHECK_EQ(mkxp_path::ensureTrailingSeparator("C:\\overlay"), std::string("C:\\overlay/"));
    CHECK_EQ(mkxp_path::joinPath("/overlay", "keybindings.mkxp3"),
             std::string("/overlay/keybindings.mkxp3"));
    CHECK_EQ(mkxp_path::joinPath("/overlay/", "keybindings.mkxp3"),
             std::string("/overlay/keybindings.mkxp3"));
    CHECK_EQ(mkxp_path::joinPath("", "keybindings.mkxp3"),
             std::string("keybindings.mkxp3"));
}

void testKeybindingsStayInOverlayRoot() {
    TempDir tmp;
    std::string overlayDir = tmp.path + "/overlay";
    CHECK(::mkdir(overlayDir.c_str(), 0755) == 0);

    Config conf;
    conf.rgssVersion = 3;
    BDescVec defaults = genDefaultBindings(conf);
    CHECK(!defaults.empty());

    // customDataPath without trailing separator must still place the file
    // inside the overlay root (not as a sibling path prefix).
    conf.customDataPath = overlayDir;
    storeBindings(defaults, conf);
    CHECK(rawExists(overlayDir + "/keybindings.mkxp3"));
    CHECK(!rawExists(tmp.path + "/overlaykeybindings.mkxp3"));
    BDescVec loaded = loadBindings(conf);
    CHECK_EQ(loaded.size(), defaults.size());

    // Trailing separator also works.
    conf.customDataPath = overlayDir + "/";
    storeBindings(defaults, conf);
    CHECK(rawExists(overlayDir + "/keybindings.mkxp3"));
    BDescVec loaded2 = loadBindings(conf);
    CHECK_EQ(loaded2.size(), defaults.size());

    // Empty customDataPath: load falls back to defaults, store is a no-op.
    conf.customDataPath = "";
    BDescVec fallback = loadBindings(conf);
    CHECK_EQ(fallback.size(), defaults.size());
    storeBindings(defaults, conf);
    CHECK(!rawExists(tmp.path + "/keybindings.mkxp3"));
}

} // namespace

int main() {
    testPathHelpers();
    testKeybindingsStayInOverlayRoot();
    std::cout << "checks=" << gChecks << " failures=" << gFailures << std::endl;
    return gFailures == 0 ? 0 : 1;
}
