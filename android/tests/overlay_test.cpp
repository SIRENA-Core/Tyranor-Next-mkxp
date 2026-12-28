/*
** overlay_test.cpp
**
** Standalone behavior tests for the Tyranor Next mkxp-z write overlay.
** Uses only standard C++14 + POSIX + temporary directories; no Android
** runtime is required.
**
** Build (WSL/Linux):
**   g++ -std=gnu++14 -Wall -Wextra -O1 -g \
**       android/platform/overlay.cpp android/tests/overlay_test.cpp \
**       -o /tmp/overlay_test && /tmp/overlay_test
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../platform/overlay.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace tyoverlay;

namespace {

int gFailures = 0;
int gChecks = 0;
std::string gCurrentTest;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++gChecks;                                                                       \
        if (!(cond)) {                                                                   \
            ++gFailures;                                                                 \
            std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":" << __LINE__ \
                      << ": " << #cond << std::endl;                                     \
        }                                                                                \
    } while (0)

#define CHECK_EQ(a, b)                                                                   \
    do {                                                                                 \
        ++gChecks;                                                                       \
        if (!((a) == (b))) {                                                             \
            ++gFailures;                                                                 \
            std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":" << __LINE__ \
                      << ": " << #a << " == " << #b << std::endl;                        \
        }                                                                                \
    } while (0)

#define CHECK_MSG(cond, msg)                                                             \
    do {                                                                                 \
        ++gChecks;                                                                       \
        if (!(cond)) {                                                                   \
            ++gFailures;                                                                 \
            std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":" << __LINE__ \
                      << ": " << #cond << " (" << (msg) << ")" << std::endl;             \
        }                                                                                \
    } while (0)

#define CHECK_THROWS_CODE(expr, wantCode)                                                \
    do {                                                                                 \
        ++gChecks;                                                                       \
        bool caught = false;                                                             \
        try {                                                                            \
            expr;                                                                        \
        } catch (const OverlayError &e) {                                                \
            caught = true;                                                               \
            if (e.code() != (wantCode)) {                                                \
                ++gFailures;                                                             \
                std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":"         \
                          << __LINE__ << ": " << #expr << " threw wrong code "           \
                          << (int)e.code() << " want " << (int)(wantCode) << std::endl;  \
            }                                                                            \
        } catch (const std::exception &e) {                                              \
            caught = true;                                                               \
            ++gFailures;                                                                 \
            std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":" << __LINE__ \
                      << ": " << #expr << " threw non-overlay exception: " << e.what()   \
                      << std::endl;                                                      \
        }                                                                                \
        if (!caught) {                                                                   \
            ++gFailures;                                                                 \
            std::cerr << "FAIL [" << gCurrentTest << "] " << __FILE__ << ":" << __LINE__ \
                      << ": " << #expr << " did not throw " << (int)(wantCode)           \
                      << std::endl;                                                      \
        }                                                                                \
    } while (0)

bool rawExists(const std::string &p) {
    struct stat st;
    return ::lstat(p.c_str(), &st) == 0;
}

std::string rawRead(const std::string &p) {
    int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return std::string("<open-failed>");
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof(buf))) > 0)
        out.append(buf, (size_t)n);
    ::close(fd);
    return out;
}

void rawMkdirs(const std::string &p);

void rawWrite(const std::string &p, const std::string &data) {
    std::string parent = p.substr(0, p.rfind('/'));
    if (!parent.empty())
        rawMkdirs(parent);
    int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::cerr << "rawWrite failed: " << p << " errno=" << errno << std::endl;
        ::exit(2);
    }
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n <= 0)
            break;
        off += (size_t)n;
    }
    ::close(fd);
}

void rawMkdirs(const std::string &p) {
    std::string cur;
    size_t i = 0;
    if (!p.empty() && p[0] == '/') {
        cur = "/";
        i = 1;
    }
    while (i <= p.size()) {
        size_t pos = p.find('/', i);
        std::string comp = (pos == std::string::npos) ? p.substr(i) : p.substr(i, pos - i);
        if (!comp.empty()) {
            if (!cur.empty() && cur != "/")
                cur += "/";
            cur += comp;
            ::mkdir(cur.c_str(), 0755);
        }
        if (pos == std::string::npos)
            break;
        i = pos + 1;
    }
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

void rawListNames(const std::string &dir, std::vector<std::string> &out) {
    out.clear();
    DIR *d = ::opendir(dir.c_str());
    if (!d)
        return;
    struct dirent *e;
    while ((e = ::readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        out.push_back(e->d_name);
    }
    ::closedir(d);
    std::sort(out.begin(), out.end());
}

struct TempDir {
    std::string path;
    TempDir() {
        const char *base = getenv("TMPDIR");
        if (!base || !*base)
            base = "/tmp";
        std::string tmpl = std::string(base) + "/tyoverlay-XXXXXX";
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

struct Fixture {
    TempDir tmp;
    std::string root;
    std::string lower;
    Fixture() {
        root = tmp.path + "/root";
        lower = tmp.path + "/lower";
        rawMkdirs(lower);
        rawMkdirs(root);
    }
};

uint64_t fnv1a(uint64_t h, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void hashTreeRec(const std::string &base, const std::string &rel, uint64_t &h) {
    std::string abs = rel.empty() ? base : (base + "/" + rel);
    struct stat st;
    if (::lstat(abs.c_str(), &st) != 0)
        return;
    if (S_ISDIR(st.st_mode)) {
        h = fnv1a(h, "D", 1);
        h = fnv1a(h, rel.data(), rel.size());
        std::vector<std::string> names;
        DIR *d = ::opendir(abs.c_str());
        if (d) {
            struct dirent *e;
            while ((e = ::readdir(d)) != NULL) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                    continue;
                names.push_back(e->d_name);
            }
            ::closedir(d);
        }
        std::sort(names.begin(), names.end());
        for (size_t i = 0; i < names.size(); ++i)
            hashTreeRec(base, rel.empty() ? names[i] : rel + "/" + names[i], h);
    } else {
        h = fnv1a(h, "F", 1);
        h = fnv1a(h, rel.data(), rel.size());
        std::string data = rawRead(abs);
        uint64_t len = (uint64_t)data.size();
        h = fnv1a(h, &len, sizeof(len));
        h = fnv1a(h, data.data(), data.size());
    }
}

uint64_t lowerHash(const std::string &lower) {
    uint64_t h = 1469598103934665603ULL;
    hashTreeRec(lower, std::string(), h);
    return h;
}

bool hasEntry(const std::vector<DirEntry> &entries, const std::string &name, bool isDir) {
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].name == name && entries[i].isDirectory == isDir)
            return true;
    }
    return false;
}

struct Hook : public FaultHook {
    FaultPoint point;
    int opIndex; // -1 = any
    int rv;
    int skipMatches;
    int calls;
    int matched;
    size_t maxChunk;
    int chunkCalls;

    Hook(FaultPoint p, int idx, int r, int skip = 0)
        : point(p), opIndex(idx), rv(r), skipMatches(skip), calls(0), matched(0),
          maxChunk(0), chunkCalls(0) {}

    int onFault(FaultPoint p, int idx, const std::string &) override {
        ++calls;
        if (p != point)
            return 0;
        if (opIndex >= 0 && idx != opIndex)
            return 0;
        ++matched;
        if (matched <= skipMatches)
            return 0;
        return rv;
    }

    size_t maxWriteChunk(FaultPoint, int, const std::string &) override {
        if (maxChunk == 0)
            return 0;
        ++chunkCalls;
        return maxChunk;
    }
};

// ---------------------------------------------------------------------------

void testLayoutAndLowerRead() {
    Fixture f;
    rawWrite(f.lower + "/Game.ini", "ini");
    rawWrite(f.lower + "/Data/Scripts.rvdata2", "scripts");
    rawWrite(f.lower + "/Save01.rvdata2", "old");

    Overlay ov(f.root, f.lower);
    CHECK(ov.healthy());
    CHECK(rawExists(f.root + "/upper"));
    CHECK(rawExists(f.root + "/meta"));
    CHECK(!rawExists(f.root + "/meta/state") == false);
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("old"));
    CHECK_EQ(ov.readFile("Data/Scripts.rvdata2"), std::string("scripts"));
    CHECK(ov.exists("Save01.rvdata2"));
    CHECK(!ov.exists("Missing.rvdata2"));
    StatInfo st = ov.stat("Save01.rvdata2");
    CHECK(st.exists);
    CHECK(!st.isDirectory);
    CHECK(!st.fromUpper);
    CHECK_EQ(st.size, (uint64_t)3);
    CHECK_EQ(ov.stat("Data").isDirectory, true);
    // Metadata must never show up in game listings.
    std::vector<DirEntry> rootEntries = ov.listDirectory("");
    CHECK(hasEntry(rootEntries, "Data", true));
    CHECK(hasEntry(rootEntries, "Save01.rvdata2", false));
    CHECK(!hasEntry(rootEntries, "upper", true));
    CHECK(!hasEntry(rootEntries, "meta", true));
    {
        uint64_t h = 1469598103934665603ULL;
        hashTreeRec(f.lower, std::string(), h);
        CHECK_EQ(lowerHash(f.lower), h);
    }
}

void testWriteCopyOnWriteAppendTruncate() {
    Fixture f;
    rawWrite(f.lower + "/Save01.rvdata2", "old");
    uint64_t h0 = lowerHash(f.lower);

    Overlay ov(f.root, f.lower);
    ov.writeFile("Save01.rvdata2", "new");
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("new"));
    CHECK_EQ(rawRead(f.root + "/upper/Save01.rvdata2"), std::string("new"));
    CHECK_EQ(rawRead(f.lower + "/Save01.rvdata2"), std::string("old"));
    CHECK(ov.stat("Save01.rvdata2").fromUpper);
    CHECK_EQ(ov.stat("Save01.rvdata2").size, (uint64_t)3);

    // Append copies existing content then appends.
    ov.writeFile("Save01.rvdata2", "+", true);
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("new+"));
    CHECK_EQ(rawRead(f.root + "/upper/Save01.rvdata2"), std::string("new+"));
    CHECK_EQ(rawRead(f.lower + "/Save01.rvdata2"), std::string("old"));

    // Truncate does not copy old content.
    ov.writeFile("Fresh.rvdata2", "");
    CHECK_EQ(ov.readFile("Fresh.rvdata2"), std::string(""));
    CHECK_EQ(rawRead(f.root + "/upper/Fresh.rvdata2"), std::string(""));

    // Nested subdirectory write requires an existing parent directory; the
    // parent is mirrored into upper only when needed.
    CHECK_THROWS_CODE(ov.writeFile("Data/Sub/file.bin", "abc"), ErrorCode::NotFound);
    ov.makeDirectory("Data/Sub", true);
    CHECK(ov.exists("Data/Sub"));
    ov.writeFile("Data/Sub/file.bin", "abc");
    CHECK_EQ(ov.readFile("Data/Sub/file.bin"), std::string("abc"));
    CHECK(rawExists(f.root + "/upper/Data/Sub/file.bin"));
    CHECK(!rawExists(f.lower + "/Data"));
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("new+"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testHandlesRandomAccessAppendTruncate() {
    Fixture f;
    rawWrite(f.lower + "/slot.dat", "0123456789");
    rawWrite(f.lower + "/readonly.dat", "lower");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // r+ handle: copy on open, random write, read back, publish on close.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("slot.dat", OpenRead | OpenWrite);
        CHECK(fh->readable());
        CHECK(fh->writable());
        char buf[16];
        CHECK_EQ(fh->read(buf, 4), (size_t)4);
        CHECK_EQ(std::string(buf, 4), std::string("0123"));
        fh->seek(2, SEEK_SET);
        fh->write("XY", 2);
        fh->seek(0, SEEK_SET);
        size_t n = fh->read(buf, 10);
        CHECK_EQ(n, (size_t)10);
        CHECK_EQ(std::string(buf, n), std::string("01XY456789"));
        // Before close the visible merged file is still the old one.
        CHECK_EQ(ov.readFile("slot.dat"), std::string("0123456789"));
        fh->close();
        CHECK(fh->closed());
    }
    CHECK_EQ(ov.readFile("slot.dat"), std::string("01XY456789"));
    CHECK_EQ(rawRead(f.root + "/upper/slot.dat"), std::string("01XY456789"));

    // a+ handle appends regardless of seek.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("slot.dat", OpenRead | OpenWrite | OpenAppend | OpenCreate);
        fh->seek(0, SEEK_SET);
        fh->write("!", 1);
        fh->seek(0, SEEK_SET);
        char buf[32];
        size_t n = fh->read(buf, sizeof(buf));
        CHECK_EQ(std::string(buf, n), std::string("01XY456789!"));
        fh->close();
    }
    CHECK_EQ(ov.readFile("slot.dat"), std::string("01XY456789!"));

    // Truncate handle (w): no copy, publishes empty/truncated content.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("slot.dat", OpenWrite | OpenCreate | OpenTruncate);
        CHECK(!fh->readable());
        fh->write("short", 5);
        fh->close();
    }
    CHECK_EQ(ov.readFile("slot.dat"), std::string("short"));

    // truncateFile extends with zeros / shrinks.
    ov.truncateFile("slot.dat", 2);
    CHECK_EQ(ov.readFile("slot.dat"), std::string("sh"));
    ov.truncateFile("slot.dat", 4);
    CHECK_EQ(ov.readFile("slot.dat"), std::string("sh\0\0", 4));

    // r+ without modification does not copy lower file into upper.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("readonly.dat", OpenRead | OpenWrite);
        char buf[8];
        fh->read(buf, 5);
        fh->close();
    }
    CHECK(!rawExists(f.root + "/upper/readonly.dat"));
    CHECK_EQ(ov.readFile("readonly.dat"), std::string("lower"));

    // 'wb' on lower file with zero writes still shadows lower with empty.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("readonly.dat", OpenWrite | OpenCreate | OpenTruncate);
        fh->close();
    }
    CHECK_EQ(ov.readFile("readonly.dat"), std::string(""));
    CHECK_EQ(rawRead(f.root + "/upper/readonly.dat"), std::string(""));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testPathNormalizationAndEscape() {
    Fixture f;
    rawWrite(f.lower + "/Dir/File.txt", "content");
    Overlay ov(f.root, f.lower);

    CHECK_EQ(ov.readFile("Dir\\File.txt"), std::string("content"));
    CHECK_EQ(ov.readFile("./Dir//File.txt"), std::string("content"));
    CHECK_EQ(ov.readFile("Dir/../Dir/File.txt"), std::string("content"));
    CHECK_EQ(Overlay::normalizeRelative("a\\b\\..\\c"), std::string("a/c"));
    CHECK_EQ(Overlay::normalizeRelative("."), std::string(""));

    CHECK_THROWS_CODE(ov.readFile("../outside.txt"), ErrorCode::PathEscape);
    CHECK_THROWS_CODE(ov.readFile("Dir/../../outside.txt"), ErrorCode::PathEscape);
    CHECK_THROWS_CODE(ov.writeFile("../escape.txt", "x"), ErrorCode::PathEscape);
    CHECK_THROWS_CODE(ov.readFile("/etc/passwd"), ErrorCode::Unmanaged);
    CHECK_THROWS_CODE(ov.readFile("C:\\Windows\\win.ini"), ErrorCode::Unmanaged);
    CHECK_THROWS_CODE(ov.readFile(std::string("bad\0name", 8)), ErrorCode::InvalidArgument);

    // Absolute paths under the lower root map back to the overlay.
    CHECK_EQ(ov.readFile(f.lower + "/Dir/File.txt"), std::string("content"));
    ov.writeFile(f.lower + "/Dir/File.txt", "updated");
    CHECK_EQ(ov.readFile("Dir/File.txt"), std::string("updated"));
    CHECK_EQ(rawRead(f.lower + "/Dir/File.txt"), std::string("content"));
    // Absolute path under upper root maps back too.
    CHECK_EQ(ov.readFile(f.root + "/upper/Dir/File.txt"), std::string("updated"));
    // Absolute path under root/meta is unmanaged.
    CHECK_THROWS_CODE(ov.readFile(f.root + "/meta/state"), ErrorCode::Unmanaged);
}

void testSymlinkRejection() {
    Fixture f;
    std::string outside = f.tmp.path + "/outside.txt";
    rawWrite(outside, "secret");
    rawMkdirs(f.lower + "/Dir");
    rawWrite(f.lower + "/Dir/ok.txt", "ok");
    if (::symlink(outside.c_str(), (f.lower + "/leak").c_str()) != 0) {
        std::cerr << "symlink not supported, skipping symlink test" << std::endl;
        return;
    }
    CHECK(::symlink(outside.c_str(), (f.lower + "/Dir/leak2").c_str()) == 0);
    CHECK(::symlink("/etc", (f.lower + "/etc_link").c_str()) == 0);

    Overlay ov(f.root, f.lower);
    CHECK_THROWS_CODE(ov.readFile("leak"), ErrorCode::SymlinkRejected);
    CHECK_THROWS_CODE(ov.readFile("Dir/leak2"), ErrorCode::SymlinkRejected);
    CHECK_THROWS_CODE(ov.writeFile("leak", "x"), ErrorCode::SymlinkRejected);
    CHECK_THROWS_CODE(ov.listDirectory("etc_link"), ErrorCode::SymlinkRejected);
    // Symlinks are not exposed in merged listings.
    std::vector<DirEntry> entries = ov.listDirectory("");
    CHECK(!hasEntry(entries, "leak", false));
    CHECK(!hasEntry(entries, "etc_link", true));
    CHECK(hasEntry(entries, "Dir", true));
    CHECK_EQ(ov.readFile("Dir/ok.txt"), std::string("ok"));

    // Symlink placed inside upper is rejected as well.
    CHECK(::symlink(outside.c_str(), (f.root + "/upper/upLeak").c_str()) == 0);
    CHECK_THROWS_CODE(ov.readFile("upLeak"), ErrorCode::SymlinkRejected);
}

void testCaseCompatibility() {
    Fixture f;
    rawWrite(f.lower + "/Save01.rvdata2", "old");
    rawWrite(f.lower + "/Graphics/Pictures/Title.png", "png");
    Overlay ov(f.root, f.lower);

    CHECK_EQ(ov.readFile("save01.RVDATA2"), std::string("old"));
    CHECK_EQ(ov.readFile("graphics/pictures/title.png"), std::string("png"));
    CHECK(ov.exists("SAVE01.RVDATA2"));

    // Writing with different case modifies the same logical file.
    ov.writeFile("save01.rvdata2", "new");
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("new"));
    CHECK_EQ(ov.readFile("save01.rvdata2"), std::string("new"));
    CHECK_EQ(rawRead(f.lower + "/Save01.rvdata2"), std::string("old"));

    // Listing merges case-insensitively and dedupes upper over lower.
    std::vector<DirEntry> entries = ov.listDirectory("graphics/PICTURES");
    CHECK(hasEntry(entries, "Title.png", false));
    ov.writeFile("Graphics/Pictures/title.png", "newpng");
    entries = ov.listDirectory("Graphics/Pictures");
    int count = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].name == "Title.png" || entries[i].name == "title.png")
            ++count;
    }
    CHECK_EQ(count, 1);
    CHECK_EQ(ov.readFile("Graphics/Pictures/Title.png"), std::string("newpng"));
}

void testDeleteTombstoneAndRecreate() {
    Fixture f;
    rawWrite(f.lower + "/Save01.rvdata2", "old");
    rawWrite(f.lower + "/Other.rvdata2", "other");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    ov.removeFile("Save01.rvdata2");
    CHECK(!ov.exists("Save01.rvdata2"));
    CHECK(!ov.exists("save01.rvdata2"));
    CHECK(ov.isWhiteout("Save01.rvdata2"));
    CHECK_THROWS_CODE(ov.readFile("Save01.rvdata2"), ErrorCode::NotFound);
    std::vector<DirEntry> entries = ov.listDirectory("");
    CHECK(!hasEntry(entries, "Save01.rvdata2", false));
    CHECK(hasEntry(entries, "Other.rvdata2", false));
    CHECK_EQ(lowerHash(f.lower), h0);

    // Recreation clears the whiteout; delete again re-adds it.
    ov.writeFile("Save01.rvdata2", "new");
    CHECK(ov.exists("Save01.rvdata2"));
    CHECK(!ov.isWhiteout("Save01.rvdata2"));
    CHECK_EQ(ov.readFile("Save01.rvdata2"), std::string("new"));
    ov.removeFile("Save01.rvdata2");
    CHECK(ov.isWhiteout("Save01.rvdata2"));
    CHECK(!ov.exists("Save01.rvdata2"));

    // Deleting an upper-only file needs no whiteout.
    ov.writeFile("upperonly.txt", "u");
    ov.removeFile("upperonly.txt");
    CHECK(!ov.exists("upperonly.txt"));
    CHECK(!ov.isWhiteout("upperonly.txt"));
    CHECK_EQ(lowerHash(f.lower), h0);

    // Deleting upper file that shadows a lower file hides the lower one.
    ov.writeFile("Other.rvdata2", "upper-other");
    CHECK_EQ(ov.readFile("Other.rvdata2"), std::string("upper-other"));
    ov.removeFile("Other.rvdata2");
    CHECK(!ov.exists("Other.rvdata2"));
    CHECK(ov.isWhiteout("Other.rvdata2"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testDirectoryDeleteRecreateNoResurrect() {
    Fixture f;
    rawMkdirs(f.lower + "/Saves");
    rawWrite(f.lower + "/Saves/a.rvdata2", "a");
    rawWrite(f.lower + "/Saves/b.rvdata2", "b");
    rawMkdirs(f.lower + "/Saves/nested");
    rawWrite(f.lower + "/Saves/nested/c.rvdata2", "c");
    rawMkdirs(f.lower + "/EmptyDir");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Non-empty directory cannot be removed with rmdir.
    CHECK_THROWS_CODE(ov.removeDirectory("Saves"), ErrorCode::NotEmpty);

    // Delete recursively, then recreate the directory.
    ov.removeAll("Saves");
    CHECK(!ov.exists("Saves"));
    CHECK(!ov.exists("Saves/a.rvdata2"));
    CHECK_THROWS_CODE(ov.listDirectory("Saves"), ErrorCode::NotFound);

    ov.makeDirectory("Saves");
    CHECK(ov.exists("Saves"));
    CHECK(ov.stat("Saves").isDirectory);
    CHECK(ov.isOpaque("Saves"));
    CHECK(!ov.exists("Saves/a.rvdata2"));
    CHECK(!ov.exists("Saves/b.rvdata2"));
    CHECK(!ov.exists("Saves/nested"));
    CHECK(!ov.exists("Saves/nested/c.rvdata2"));
    std::vector<DirEntry> entries = ov.listDirectory("Saves");
    CHECK(entries.empty());

    // New files under the recreated directory work and old ones stay hidden.
    ov.writeFile("Saves/new.rvdata2", "new");
    CHECK_EQ(ov.readFile("Saves/new.rvdata2"), std::string("new"));
    entries = ov.listDirectory("Saves");
    CHECK_EQ(entries.size(), (size_t)1);
    CHECK_EQ(entries[0].name, std::string("new.rvdata2"));
    CHECK(!ov.exists("Saves/a.rvdata2"));

    // Deleting individual child then directory also keeps things hidden.
    ov.makeDirectory("Other");
    ov.writeFile("Other/x.txt", "x");
    ov.removeFile("Other/x.txt");
    ov.removeDirectory("Other");
    CHECK(!ov.exists("Other"));
    ov.makeDirectory("Other");
    CHECK(ov.listDirectory("Other").empty());
    CHECK_EQ(lowerHash(f.lower), h0);

    // Lower-only directory: mkdir fails while it is visible, succeeds after delete.
    CHECK_THROWS_CODE(ov.makeDirectory("EmptyDir"), ErrorCode::AlreadyExists);
    ov.removeDirectory("EmptyDir");
    CHECK(!ov.exists("EmptyDir"));
    ov.makeDirectory("EmptyDir");
    CHECK(ov.exists("EmptyDir"));
    CHECK(ov.listDirectory("EmptyDir").empty());
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testRenameFileLowerAndUpper() {
    Fixture f;
    rawWrite(f.lower + "/Save01.rvdata2", "old");
    rawWrite(f.lower + "/slot.tmp", "new");
    rawWrite(f.lower + "/target.rvdata2", "target-old");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Rename lower-only file to new name: source hidden, target gets content.
    ov.rename("Save01.rvdata2", "Backup.rvdata2");
    CHECK(!ov.exists("Save01.rvdata2"));
    CHECK(ov.isWhiteout("Save01.rvdata2"));
    CHECK_EQ(ov.readFile("Backup.rvdata2"), std::string("old"));
    CHECK(ov.stat("Backup.rvdata2").fromUpper);
    CHECK_EQ(rawRead(f.lower + "/Save01.rvdata2"), std::string("old"));

    // Temp-save rename over existing lower target.
    ov.rename("slot.tmp", "target.rvdata2");
    CHECK(!ov.exists("slot.tmp"));
    CHECK_EQ(ov.readFile("target.rvdata2"), std::string("new"));
    CHECK_EQ(rawRead(f.lower + "/target.rvdata2"), std::string("target-old"));

    // Rename upper file over lower file.
    ov.writeFile("upper1.dat", "u1");
    ov.rename("upper1.dat", "target.rvdata2");
    CHECK(!ov.exists("upper1.dat"));
    CHECK_EQ(ov.readFile("target.rvdata2"), std::string("u1"));

    // Deleting an upper file whose path did not exist in lower leaves no whiteout.
    ov.removeFile("Backup.rvdata2");
    CHECK(!ov.isWhiteout("Backup.rvdata2"));
    CHECK(!ov.exists("Backup.rvdata2"));

    // Rename an existing upper file onto a path that has a whiteout clears it.
    ov.writeFile("temp2.dat", "t2");
    ov.removeFile("target.rvdata2");
    CHECK(ov.isWhiteout("target.rvdata2"));
    ov.rename("temp2.dat", "target.rvdata2");
    CHECK(!ov.isWhiteout("target.rvdata2"));
    CHECK_EQ(ov.readFile("target.rvdata2"), std::string("t2"));
    CHECK(!ov.exists("temp2.dat"));
    CHECK_EQ(lowerHash(f.lower), h0);

    // Errors.
    CHECK_THROWS_CODE(ov.rename("missing", "x"), ErrorCode::NotFound);
    CHECK_THROWS_CODE(ov.rename("target.rvdata2", "NoSuchDir/x"), ErrorCode::NotFound);
    CHECK_THROWS_CODE(ov.rename("target.rvdata2", ""), ErrorCode::InvalidArgument);
    CHECK_EQ(ov.readFile("target.rvdata2"), std::string("t2"));
}

void testRenameDirectory() {
    Fixture f;
    rawMkdirs(f.lower + "/src/sub");
    rawWrite(f.lower + "/src/a.txt", "la");
    rawWrite(f.lower + "/src/sub/b.txt", "lb");
    rawMkdirs(f.lower + "/src/empty");
    rawMkdirs(f.lower + "/dst");
    rawWrite(f.lower + "/dst/old.txt", "old");
    rawMkdirs(f.lower + "/emptyTarget");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Non-empty dst cannot be replaced by a directory rename.
    CHECK_THROWS_CODE(ov.rename("src", "dst"), ErrorCode::NotEmpty);
    CHECK_THROWS_CODE(ov.rename("src", "src/sub/into"), ErrorCode::InvalidArgument);
    ov.rename("src", "src"); // no-op does not throw
    CHECK(ov.exists("src"));
    CHECK_THROWS_CODE(ov.rename("src/a.txt", "src"), ErrorCode::IsDirectory);

    // Add an upper file and delete a lower child before renaming.
    ov.writeFile("src/upper.txt", "upper");
    ov.removeFile("src/sub/b.txt");
    ov.writeFile("src/sub/new.txt", "new");

    ov.rename("src", "moved");
    CHECK(!ov.exists("src"));
    CHECK(!ov.exists("src/a.txt"));
    CHECK(!ov.exists("src/upper.txt"));
    CHECK(!ov.exists("src/sub/new.txt"));
    CHECK(ov.exists("moved"));
    CHECK_EQ(ov.readFile("moved/a.txt"), std::string("la"));
    CHECK_EQ(ov.readFile("moved/upper.txt"), std::string("upper"));
    CHECK_EQ(ov.readFile("moved/sub/new.txt"), std::string("new"));
    CHECK(!ov.exists("moved/sub/b.txt"));
    CHECK(ov.exists("moved/empty"));
    CHECK(ov.stat("moved/empty").isDirectory);
    std::vector<DirEntry> entries = ov.listDirectory("moved/sub");
    CHECK(hasEntry(entries, "new.txt", false));
    CHECK(!hasEntry(entries, "b.txt", false));

    // Rename dir over an empty visible lower dir replaces it opaquely.
    ov.rename("moved/empty", "emptyTarget");
    CHECK(ov.exists("emptyTarget"));
    CHECK(!ov.exists("moved/empty"));
    CHECK(ov.isOpaque("emptyTarget"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

// C++ equivalent of the planned Ruby session A/B script.
void testSessionABScriptEquivalence() {
    Fixture f;
    const std::string save = "Save01.rvdata2";
    rawWrite(f.lower + "/" + save, "old");
    uint64_t h0 = lowerHash(f.lower);

    // Session A (process 1).
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile(save), std::string("old"));
        {
            std::unique_ptr<OverlayFile> fh = ov.openFile(save, OpenWrite | OpenAppend);
            CHECK_EQ(fh->size(), (uint64_t)3);
            fh->write("+", 1);
            fh->close();
        }
        CHECK_EQ(ov.readFile(save), std::string("old+"));
        ov.removeFile(save);
        CHECK(!ov.exists(save));
        std::vector<DirEntry> entries = ov.listDirectory("");
        for (size_t i = 0; i < entries.size(); ++i)
            CHECK_MSG(entries[i].name.find("Save") == std::string::npos, entries[i].name);
        // Glob-like match: 'Save*' should match nothing.
        std::vector<std::string> matched;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].name.compare(0, 4, "Save") == 0)
                matched.push_back(entries[i].name);
        }
        CHECK(matched.empty());
    }
    CHECK_EQ(lowerHash(f.lower), h0);

    // Session B (process 2, fresh Overlay instance on same root).
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists(save));
        ov.writeFile("slot.tmp", "new");
        ov.rename("slot.tmp", save);
        CHECK_EQ(ov.readFile(save), std::string("new"));
        CHECK(!ov.exists("slot.tmp"));
        CHECK_EQ(ov.stat(save).size, (uint64_t)3);
        CHECK(ov.stat(save).fromUpper);
    }
    // Lower hash unchanged across both sessions.
    CHECK_EQ(lowerHash(f.lower), h0);
    CHECK_EQ(rawRead(f.lower + "/" + save), std::string("old"));
    // Restart again: new save persists.
    {
        Overlay ov(f.root, f.lower);
        CHECK_EQ(ov.readFile(save), std::string("new"));
        CHECK(!ov.exists("slot.tmp"));
    }
}

void testFaultInjectionPrepareFailures() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    rawWrite(f.lower + "/del.dat", "d");
    rawWrite(f.lower + "/crash.dat", "c");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // ENOSPC while copying lower content into temp during append open.
    {
        Hook hook(FaultPoint::StageWrite, -1, ENOSPC);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(
            ({
                std::unique_ptr<OverlayFile> fh = ov.openFile("save.dat", OpenWrite | OpenAppend);
                fh->write("+", 1);
                fh->close();
            }),
            ErrorCode::NoSpace);
        ov.setFaultHook(NULL);
        CHECK(hook.matched > 0);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("save.dat"), std::string("old"));
        CHECK(!rawExists(f.root + "/upper/save.dat"));
        CHECK(!ov.isWhiteout("save.dat"));
        // Retry succeeds after failure.
        ov.writeFile("save.dat", "+", true);
        CHECK_EQ(ov.readFile("save.dat"), std::string("old+"));
    }

    // EROFS at staging fsync during a delete transaction.
    {
        Hook hook(FaultPoint::StageFsync, -1, EROFS);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(ov.writeFile("fresh.dat", "x"), ErrorCode::ReadOnly);
        ov.setFaultHook(NULL);
        CHECK(hook.matched > 0);
        CHECK(ov.healthy());
        CHECK(!ov.exists("fresh.dat"));
        CHECK(!rawExists(f.root + "/upper/fresh.dat"));
        CHECK_EQ(ov.readFile("del.dat"), std::string("d"));
    }

    // Crash before journal commit leaves no visible change; stale staging is
    // cleaned on next open.
    {
        Hook hook(FaultPoint::BeforeJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.writeFile("crash.dat", "newc");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
    }
    {
        Overlay ov2(f.root, f.lower);
        CHECK(ov2.healthy());
        CHECK_EQ(ov2.readFile("crash.dat"), std::string("c"));
        CHECK(!rawExists(f.root + "/upper/crash.dat"));
        // Stale tx/tmp directories were cleaned up.
        std::vector<std::string> txNames;
        DIR *d = ::opendir((f.root + "/meta/tx").c_str());
        if (d) {
            struct dirent *e;
            while ((e = ::readdir(d)) != NULL) {
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                    txNames.push_back(e->d_name);
            }
            ::closedir(d);
        }
        CHECK(txNames.empty());
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testFaultInjectionCommitAndApplyCrashes() {
    Fixture f;
    rawWrite(f.lower + "/a.txt", "A");
    rawWrite(f.lower + "/b.txt", "B");
    rawMkdirs(f.lower + "/dir/sub");
    rawWrite(f.lower + "/dir/x.txt", "X");
    rawWrite(f.lower + "/dir/sub/y.txt", "Y");
    uint64_t h0 = lowerHash(f.lower);

    // 1) Crash after journal commit, before apply: recovery rolls forward.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.writeFile("a.txt", "A2");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        CHECK(rawExists(f.root + "/meta/journal"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("a.txt"), std::string("A2"));
        CHECK(!rawExists(f.root + "/meta/journal"));
    }

    // 2) Crash mid-apply of a multi-step directory rename: recovery yields
    //    only the complete new state.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::BeforeApplyOp, 1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.rename("dir", "dir2");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        CHECK(hook.matched > 0);
        CHECK(rawExists(f.root + "/meta/journal"));
        ov.setFaultHook(NULL);
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("dir"));
        CHECK(!ov.exists("dir/x.txt"));
        CHECK(ov.exists("dir2"));
        CHECK_EQ(ov.readFile("dir2/x.txt"), std::string("X"));
        CHECK_EQ(ov.readFile("dir2/sub/y.txt"), std::string("Y"));
        std::vector<DirEntry> entries = ov.listDirectory("");
        CHECK(!hasEntry(entries, "dir", true));
        CHECK(hasEntry(entries, "dir2", true));
    }

    // 3) Crash before journal removal: replay is idempotent.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::BeforeJournalRemove, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("b.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        CHECK(rawExists(f.root + "/meta/journal"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("b.txt"));
        CHECK(ov.isWhiteout("b.txt"));
        CHECK(!rawExists(f.root + "/meta/journal"));
        CHECK_EQ(ov.readFile("a.txt"), std::string("A2"));
    }

    // 4) Crash during a delete's apply: recovery completes deletion.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::BeforeApplyOp, 0, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("a.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("a.txt"));
        CHECK(ov.isWhiteout("a.txt"));
        CHECK_EQ(rawRead(f.lower + "/a.txt"), std::string("A"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testFaultInjectionApplyErrorThenRecovery() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    Overlay ov(f.root, f.lower);
    // Make sure there is an existing upper file that must survive failures.
    ov.writeFile("keep.txt", "KEEP");
    CHECK(ov.healthy());

    Hook hook(FaultPoint::BeforeApplyOp, 0, EIO);
    ov.setFaultHook(&hook);
    CHECK_THROWS_CODE(ov.writeFile("save.dat", "new"), ErrorCode::RecoveryFailed);
    ov.setFaultHook(NULL);
    CHECK(!ov.healthy());
    CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
    CHECK_THROWS_CODE(ov.writeFile("anything.txt", "x"), ErrorCode::RecoveryFailed);
    CHECK_THROWS_CODE(ov.readFile("save.dat"), ErrorCode::RecoveryFailed);
    // Upper content is not cleared; journal remains for recovery.
    CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));
    CHECK(rawExists(f.root + "/meta/journal"));

    // Reopen without fault hook: recovery rolls the committed write forward.
    {
        Overlay ov2(f.root, f.lower);
        CHECK(ov2.healthy());
        CHECK_EQ(ov2.readFile("save.dat"), std::string("new"));
        CHECK_EQ(ov2.readFile("keep.txt"), std::string("KEEP"));
        CHECK(!rawExists(f.root + "/meta/journal"));
    }
}

void testRecoveryFailureBlocksWritesPreservesUpper() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    {
        Overlay ov(f.root, f.lower);
        ov.writeFile("keep.txt", "KEEP");
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.writeFile("save.dat", "new");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
    }
    CHECK(rawExists(f.root + "/meta/journal"));
    CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));

    // Recovery fails due to injected error: overlay must refuse writes and
    // keep upper/journal intact (no clearing).
    {
        Overlay ov(f.root, f.lower);
        // Note: constructor recovery already succeeded before hook could be set.
        // Simulate a fresh recovery failure via retryRecovery on a new pending tx.
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("save.dat"), std::string("new"));
        ov.writeFile("keep2.txt", "KEEP2");
        // Create another committed journal, then fail recovery in a new object.
        Hook crashHook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&crashHook);
        bool crashed = false;
        try {
            ov.writeFile("save.dat", "newer");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));
        CHECK_EQ(rawRead(f.root + "/upper/keep2.txt"), std::string("KEEP2"));
    }

    // Now force recovery failure on a fresh object by making the journal op
    // impossible? Instead, inject via FaultHook: the hook must be installed
    // before construction, so we use a small static hook registry in a
    // separate test helper below. For this test, verify corrupted journal
    // causes failure and upper preservation.
    std::string journalPath = f.root + "/meta/journal";
    std::string goodJournal = rawRead(journalPath);
    rawWrite(journalPath, "TYRANOR-OVERLAY-JOURNAL 1\ntxid bad/../id\nop mkdir x\n");
    {
        Overlay ov(f.root, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK_THROWS_CODE(ov.writeFile("x.txt", "x"), ErrorCode::RecoveryFailed);
        CHECK_THROWS_CODE(ov.readFile("keep.txt"), ErrorCode::RecoveryFailed);
        CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));
        CHECK_EQ(rawRead(f.root + "/upper/keep2.txt"), std::string("KEEP2"));
        CHECK(rawExists(journalPath));
        CHECK(!ov.retryRecovery());
        CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));
    }
    // Restore the valid journal and confirm recovery completes.
    rawWrite(journalPath, goodJournal);
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("save.dat"), std::string("newer"));
        CHECK_EQ(ov.readFile("keep.txt"), std::string("KEEP"));
        CHECK(!rawExists(journalPath));
    }
}

void testRecoveryFaultHook() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    {
        Overlay ov(f.root, f.lower);
        ov.writeFile("keep.txt", "KEEP");
        Hook crashHook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&crashHook);
        bool crashed = false;
        try {
            ov.writeFile("save.dat", "new");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
    }
    CHECK(rawExists(f.root + "/meta/journal"));

    // Constructor runs recovery; a static hook can't be installed before the
    // constructor through the public API. To exercise recovery fault
    // injection, use a failed in-process recovery via retryRecovery after
    // installing the hook: first force failure by corrupting? Instead, we
    // reopen normally (recovery succeeds), then create a new committed tx and
    // inject an apply error so the overlay is unhealthy, install a recovery
    // hook, and call retryRecovery().
    Overlay ov(f.root, f.lower);
    CHECK(ov.healthy());
    CHECK_EQ(ov.readFile("save.dat"), std::string("new"));
    Hook applyErr(FaultPoint::BeforeApplyOp, 0, EIO);
    ov.setFaultHook(&applyErr);
    CHECK_THROWS_CODE(ov.writeFile("save.dat", "newer"), ErrorCode::RecoveryFailed);
    CHECK(!ov.healthy());
    ov.setFaultHook(NULL);
    CHECK(rawExists(f.root + "/meta/journal"));
    CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));

    // retryRecovery with an injected recovery failure must stay unhealthy and
    // preserve upper + journal.
    Hook recErr(FaultPoint::RecoveryBeforeOp, 0, EIO);
    ov.setFaultHook(&recErr);
    CHECK(!ov.retryRecovery());
    CHECK(!ov.healthy());
    CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
    CHECK_THROWS_CODE(ov.writeFile("blocked.txt", "x"), ErrorCode::RecoveryFailed);
    CHECK_EQ(rawRead(f.root + "/upper/keep.txt"), std::string("KEEP"));
    CHECK(rawExists(f.root + "/meta/journal"));
    ov.setFaultHook(NULL);

    // retryRecovery without the fault now completes and unblocks writes.
    CHECK(ov.retryRecovery());
    CHECK(ov.healthy());
    CHECK_EQ(ov.readFile("save.dat"), std::string("newer"));
    CHECK_EQ(ov.readFile("keep.txt"), std::string("KEEP"));
    CHECK(!rawExists(f.root + "/meta/journal"));
    ov.writeFile("after.txt", "ok");
    CHECK_EQ(ov.readFile("after.txt"), std::string("ok"));
}

void testHandleFaultInjectionClose() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    rawWrite(f.lower + "/partial.dat", "OLDSAVE");
    uint64_t h0 = lowerHash(f.lower);

    // Crash during handle close publish after journal commit: recovery
    // publishes complete new content.
    {
        Overlay ov(f.root, f.lower);
        std::unique_ptr<OverlayFile> fh = ov.openFile("save.dat", OpenWrite | OpenAppend);
        fh->write("+", 1);
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            fh->close();
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK_EQ(ov.readFile("save.dat"), std::string("old")); // not visible before recovery
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("save.dat"), std::string("old+"));
    }

    // ENOSPC at fsync on handle close: temp discarded, old content preserved.
    {
        Overlay ov(f.root, f.lower);
        std::unique_ptr<OverlayFile> fh = ov.openFile("save.dat", OpenWrite | OpenAppend);
        fh->write("!", 1);
        Hook hook(FaultPoint::StageFsync, -1, ENOSPC);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(fh->close(), ErrorCode::NoSpace);
        ov.setFaultHook(NULL);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("save.dat"), std::string("old+"));
    }

    // Write error inside a handle marks it failed; close discards temp so old
    // save is not shadowed by a partial file.
    {
        Overlay ov(f.root, f.lower);
        std::unique_ptr<OverlayFile> fh = ov.openFile("partial.dat", OpenWrite | OpenAppend);
        fh->write("X", 1);
        // Force a failure inside the handle using an invalid large seek? Use
        // fault on flush instead to simulate a failing sync; then write again.
        Hook hook(FaultPoint::StageFsync, -1, ENOSPC);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(fh->flush(), ErrorCode::NoSpace);
        ov.setFaultHook(NULL);
        CHECK_THROWS_CODE(fh->close(), ErrorCode::NoSpace);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("partial.dat"), std::string("OLDSAVE"));
        CHECK(!rawExists(f.root + "/upper/partial.dat"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testDeleteCrashRecovery() {
    Fixture f;
    rawWrite(f.lower + "/delme.txt", "d");
    rawWrite(f.lower + "/keep.txt", "k");
    uint64_t h0 = lowerHash(f.lower);

    // Crash before commit: deletion did not happen.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::BeforeJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("delme.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(ov.exists("delme.txt"));
        CHECK(!ov.isWhiteout("delme.txt"));
    }
    // Crash after journal commit before apply: deletion completes on recovery.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("delme.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("delme.txt"));
        CHECK(ov.isWhiteout("delme.txt"));
        CHECK(ov.exists("keep.txt"));
        CHECK_EQ(rawRead(f.lower + "/delme.txt"), std::string("d"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testMultiGameIsolationAndNonAscii() {
    Fixture f;
    std::string rootA = f.tmp.path + "/rootA";
    std::string rootB = f.tmp.path + "/rootB";
    std::string lowerA = f.tmp.path + "/lowerA";
    std::string lowerB = f.tmp.path + "/lowerB";
    rawMkdirs(rootA);
    rawMkdirs(rootB);
    rawMkdirs(lowerA);
    rawMkdirs(lowerB);
    rawWrite(lowerA + "/Save01.rvdata2", "A-old");
    rawWrite(lowerB + "/Save01.rvdata2", "B-old");
    rawWrite(lowerA + "/中文目录/存档.rvdata2", "中文");
    rawWrite(lowerA + "/データ/セーブ.dat", "日本語");

    Overlay a(rootA, lowerA);
    Overlay b(rootB, lowerB);
    a.writeFile("Save01.rvdata2", "A-new");
    b.writeFile("Save01.rvdata2", "B-new");
    CHECK_EQ(a.readFile("Save01.rvdata2"), std::string("A-new"));
    CHECK_EQ(b.readFile("Save01.rvdata2"), std::string("B-new"));
    CHECK_EQ(a.readFile("中文目录/存档.rvdata2"), std::string("中文"));
    CHECK_EQ(a.readFile("データ/セーブ.dat"), std::string("日本語"));
    a.writeFile("中文目录/新存档.rvdata2", "新");
    CHECK_EQ(a.readFile("中文目录/新存档.rvdata2"), std::string("新"));
    CHECK(!b.exists("中文目录/新存档.rvdata2"));
    std::vector<DirEntry> entries = a.listDirectory("中文目录");
    CHECK(hasEntry(entries, "存档.rvdata2", false));
    CHECK(hasEntry(entries, "新存档.rvdata2", false));
    CHECK_EQ(rawRead(lowerA + "/Save01.rvdata2"), std::string("A-old"));
    CHECK_EQ(rawRead(lowerB + "/Save01.rvdata2"), std::string("B-old"));
}

void testOpenModesAndErrors() {
    Fixture f;
    rawWrite(f.lower + "/f.dat", "hello");
    Overlay ov(f.root, f.lower);

    CHECK_THROWS_CODE(ov.openFile("f.dat", OpenRead | OpenWrite | OpenCreate | OpenExclusive), ErrorCode::AlreadyExists);
    CHECK_THROWS_CODE(ov.openFile("missing.dat", OpenRead), ErrorCode::NotFound);
    CHECK_THROWS_CODE(ov.openFile("missing.dat", OpenRead | OpenWrite), ErrorCode::NotFound);
    CHECK_THROWS_CODE(ov.openFile("f.dat/x", OpenWrite | OpenCreate), ErrorCode::NotDirectory);
    CHECK_THROWS_CODE(ov.openFile("nodir/x", OpenWrite | OpenCreate), ErrorCode::NotFound);
    CHECK_THROWS_CODE(ov.openFile("missing.dat", OpenWrite), ErrorCode::NotFound); // no create
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("f.dat", OpenWrite);
        fh->close();
    }
    CHECK_THROWS_CODE(ov.openFile("", OpenRead), ErrorCode::IsDirectory);
    CHECK_THROWS_CODE(ov.openFile("f.dat", 0), ErrorCode::InvalidArgument);
    CHECK_THROWS_CODE(ov.readFile("f.dat/x"), ErrorCode::NotDirectory);
    CHECK_THROWS_CODE(ov.listDirectory("f.dat"), ErrorCode::NotDirectory);
    CHECK_THROWS_CODE(ov.makeDirectory("f.dat"), ErrorCode::AlreadyExists);
    CHECK_THROWS_CODE(ov.makeDirectory("nodir/x"), ErrorCode::NotFound);
    ov.makeDirectory("nodir/x", true); // parents=true succeeds
    CHECK(ov.exists("nodir/x"));
    CHECK_THROWS_CODE(ov.removeDirectory("f.dat"), ErrorCode::NotDirectory);
    CHECK_THROWS_CODE(ov.removeFile("nodir"), ErrorCode::IsDirectory);
    CHECK_THROWS_CODE(ov.removeDirectory("nodir"), ErrorCode::NotEmpty);
    ov.rename("f.dat", "f.dat"); // no-op succeeds

    // Exclusive create succeeds for new path.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("brandnew.dat", OpenWrite | OpenCreate | OpenExclusive);
        fh->write("z", 1);
        fh->close();
    }
    CHECK_EQ(ov.readFile("brandnew.dat"), std::string("z"));

    // Write-only handle rejects read; read-only handle rejects write.
    {
        std::unique_ptr<OverlayFile> wo = ov.openFile("brandnew.dat", OpenWrite | OpenCreate);
        char buf[4];
        CHECK_THROWS_CODE(wo->read(buf, 1), ErrorCode::PermissionDenied);
        wo->close();
        std::unique_ptr<OverlayFile> ro = ov.openFile("brandnew.dat", OpenRead);
        CHECK_THROWS_CODE(ro->write("x", 1), ErrorCode::PermissionDenied);
        ro->close();
    }
}

void testCaseMirrorParentsAndOpenCopyCrash() {
    Fixture f;
    rawMkdirs(f.lower + "/Dir");
    rawWrite(f.lower + "/Dir/a.txt", "a");
    rawWrite(f.lower + "/save.dat", "old");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Writing under a lower-only directory with different case merges properly.
    ov.writeFile("dir/b.txt", "b");
    CHECK_EQ(ov.readFile("Dir/a.txt"), std::string("a"));
    CHECK_EQ(ov.readFile("dir/a.txt"), std::string("a"));
    CHECK_EQ(ov.readFile("Dir/b.txt"), std::string("b"));
    CHECK_EQ(ov.readFile("dir/b.txt"), std::string("b"));
    std::vector<DirEntry> entries = ov.listDirectory("Dir");
    CHECK_EQ(entries.size(), (size_t)2);
    CHECK(hasEntry(entries, "a.txt", false));
    CHECK(hasEntry(entries, "b.txt", false));

    // Crash while copying existing content into a handle temp leaves no
    // visible change; recovery cleans stale temp files.
    {
        Hook hook(FaultPoint::StageWrite, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.openFile("save.dat", OpenWrite | OpenAppend);
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK_EQ(ov.readFile("save.dat"), std::string("old"));
    }
    {
        Overlay ov2(f.root, f.lower);
        CHECK(ov2.healthy());
        CHECK_EQ(ov2.readFile("save.dat"), std::string("old"));
        CHECK(!rawExists(f.root + "/upper/save.dat"));
        std::vector<std::string> names;
        DIR *d = ::opendir((f.root + "/meta/tmp").c_str());
        if (d) {
            struct dirent *e;
            while ((e = ::readdir(d)) != NULL) {
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                    names.push_back(e->d_name);
            }
            ::closedir(d);
        }
        CHECK(names.empty());
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testRootIsolationAndInvalidSetup() {
    Fixture f;
    rawWrite(f.lower + "/x.txt", "x");
    // Root inside lower is rejected.
    CHECK_THROWS_CODE(Overlay(f.lower + "/rootinside", f.lower), ErrorCode::InvalidArgument);
    // Missing lower is rejected.
    CHECK_THROWS_CODE(Overlay(f.root, f.tmp.path + "/missing-lower"), ErrorCode::NotFound);
    // Non-empty unknown root without format marker is rejected (unhealthy).
    std::string unknown = f.tmp.path + "/unknownroot";
    rawMkdirs(unknown + "/upper");
    rawWrite(unknown + "/upper/stray.txt", "stray");
    Overlay ov(unknown, f.lower);
    CHECK(!ov.healthy());
    CHECK_THROWS_CODE(ov.readFile("x.txt"), ErrorCode::RecoveryFailed);
    CHECK_EQ(rawRead(unknown + "/upper/stray.txt"), std::string("stray"));
}

void testRecoveryOrderOpaqueDirBeforeMeta() {
    Fixture f;
    rawMkdirs(f.lower + "/Opaque");
    rawWrite(f.lower + "/Opaque/a.txt", "a");
    rawMkdirs(f.lower + "/DirA");
    rawWrite(f.lower + "/DirA/a.txt", "a");
    uint64_t h0 = lowerHash(f.lower);
    {
        Overlay ov(f.root, f.lower);
        ov.removeAll("Opaque");
        ov.makeDirectory("Opaque");
        CHECK(ov.isOpaque("Opaque"));
        // removeAll: ops = Rmtree [0], Meta [1]; crash before Meta after Rmtree.
        Hook hook(FaultPoint::BeforeApplyOp, 1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeAll("Opaque");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        CHECK(hook.matched > 0);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK(!rawExists(f.root + "/upper/Opaque"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("Opaque"));
        CHECK(!ov.exists("Opaque/a.txt"));
        CHECK(ov.isWhiteout("Opaque"));
        CHECK(!ov.isOpaque("Opaque"));
        CHECK(!rawExists(f.root + "/meta/journal"));
    }
    {
        Overlay ov(f.root, f.lower);
        ov.removeAll("DirA");
        ov.makeDirectory("DirA");
        CHECK(ov.isOpaque("DirA"));
        // rename dir: ops = Mkdir(DirB) [0], Rmtree(DirA) [1], Meta [2].
        Hook hook(FaultPoint::BeforeApplyOp, 2, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.rename("DirA", "DirB");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        CHECK(hook.matched > 0);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK(!rawExists(f.root + "/upper/DirA"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("DirA"));
        CHECK(!ov.exists("DirA/a.txt"));
        CHECK(ov.exists("DirB"));
        CHECK(ov.isOpaque("DirB"));
        CHECK(ov.isWhiteout("DirA"));
        CHECK(ov.listDirectory("DirB").empty());
        CHECK(!rawExists(f.root + "/meta/journal"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testCommitDurabilityAndTxDirLoss() {
    Fixture f;
    rawWrite(f.lower + "/del.txt", "d");
    rawWrite(f.lower + "/keep.txt", "k");
    uint64_t h0 = lowerHash(f.lower);

    // Commit fsync failure: journal rename already committed, txDir retained,
    // overlay unhealthy until a fresh instance replays the journal.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::CommitFsync, -1, EIO);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(ov.writeFile("new.txt", "new"), ErrorCode::RecoveryFailed);
        ov.setFaultHook(NULL);
        CHECK(!ov.healthy());
        CHECK(rawExists(f.root + "/meta/journal"));
        std::vector<std::string> txNames;
        DIR *d = ::opendir((f.root + "/meta/tx").c_str());
        if (d) {
            struct dirent *e;
            while ((e = ::readdir(d)) != NULL) {
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                    txNames.push_back(e->d_name);
            }
            ::closedir(d);
        }
        CHECK(!txNames.empty());
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("new.txt"), std::string("new"));
        CHECK(!rawExists(f.root + "/meta/journal"));
    }

    // txDir lost before Meta replay: recovery must fail closed, not silently
    // accept the old state and resurrect a deleted lower file.
    {
        Overlay ov(f.root, f.lower);
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("del.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
        rawRemoveTree(f.root + "/meta/tx");
        rawMkdirs(f.root + "/meta/tx");
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK(rawRead(f.root + "/meta/state").find("del.txt") == std::string::npos);
    }

    // txDir lost after Meta was already applied: digest matches installed state
    // so replay is idempotent and the deletion stays effective.
    std::string root2 = f.tmp.path + "/root2";
    rawMkdirs(root2);
    {
        Overlay ov(root2, f.lower);
        Hook hook(FaultPoint::BeforeJournalRemove, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("del.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(root2 + "/meta/journal"));
        CHECK(rawRead(root2 + "/meta/state").find("del.txt") != std::string::npos);
        rawRemoveTree(root2 + "/meta/tx");
        rawMkdirs(root2 + "/meta/tx");
    }
    {
        Overlay ov(root2, f.lower);
        CHECK(ov.healthy());
        CHECK(!ov.exists("del.txt"));
        CHECK(ov.isWhiteout("del.txt"));
        CHECK(!rawExists(root2 + "/meta/journal"));
        CHECK(ov.exists("keep.txt"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testInitializationAtomicityAndTruncatedState() {
    Fixture f;
    rawWrite(f.lower + "/x.txt", "x");

    // Interrupted first init: no format, empty upper/tx/tmp, truncated state and
    // stale temp files -> rebuild atomically.
    std::string root1 = f.tmp.path + "/init1";
    rawMkdirs(root1 + "/upper");
    rawMkdirs(root1 + "/meta/tx");
    rawMkdirs(root1 + "/meta/tmp");
    rawWrite(root1 + "/meta/state", "TYRANOR-OVERLAY-STATE 1\nW ");
    rawWrite(root1 + "/meta/state.tmp", "garbage");
    rawWrite(root1 + "/meta/format.tmp", "garbage");
    {
        Overlay ov(root1, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("x.txt"), std::string("x"));
        CHECK_EQ(rawRead(root1 + "/meta/format"), std::string("TYRANOR-OVERLAY 1\n"));
        CHECK_EQ(rawRead(root1 + "/meta/state"), std::string("TYRANOR-OVERLAY-STATE 1\n"));
        CHECK(!rawExists(root1 + "/meta/state.tmp"));
        CHECK(!rawExists(root1 + "/meta/format.tmp"));
    }

    // Truncated format marker with empty upper/tx/tmp -> rebuild.
    std::string root2 = f.tmp.path + "/init2";
    rawMkdirs(root2 + "/upper");
    rawMkdirs(root2 + "/meta/tx");
    rawMkdirs(root2 + "/meta/tmp");
    rawWrite(root2 + "/meta/format", "TYRANOR-OVERL");
    rawWrite(root2 + "/meta/state", "");
    {
        Overlay ov(root2, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("x.txt"), std::string("x"));
        CHECK_EQ(rawRead(root2 + "/meta/format"), std::string("TYRANOR-OVERLAY 1\n"));
    }

    // Truncated state with committed format -> fail closed, preserve upper.
    std::string root3 = f.tmp.path + "/init3";
    {
        Overlay ov(root3, f.lower);
        CHECK(ov.healthy());
        ov.writeFile("keep.txt", "KEEP");
    }
    rawWrite(root3 + "/meta/state", "TYRANOR-OVERLAY-STATE 1\nW ");
    {
        Overlay ov(root3, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK_EQ(rawRead(root3 + "/upper/keep.txt"), std::string("KEEP"));
        CHECK_THROWS_CODE(ov.readFile("x.txt"), ErrorCode::RecoveryFailed);
    }

    // Missing state with committed format -> fail closed, preserve upper.
    std::string root4 = f.tmp.path + "/init4";
    {
        Overlay ov(root4, f.lower);
        CHECK(ov.healthy());
        ov.writeFile("keep.txt", "KEEP");
    }
    CHECK(::unlink((root4 + "/meta/state").c_str()) == 0);
    {
        Overlay ov(root4, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK_EQ(rawRead(root4 + "/upper/keep.txt"), std::string("KEEP"));
    }

    // Truncated format with non-empty upper -> fail closed.
    std::string root5 = f.tmp.path + "/init5";
    {
        Overlay ov(root5, f.lower);
        CHECK(ov.healthy());
        ov.writeFile("keep.txt", "KEEP");
    }
    rawWrite(root5 + "/meta/format", "TYRANOR");
    {
        Overlay ov(root5, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(rawRead(root5 + "/upper/keep.txt"), std::string("KEEP"));
    }
}

void testLazyCopyAndTruncateSemantics() {
    Fixture f;
    rawWrite(f.lower + "/big.dat", "0123456789ABCDEF");
    rawWrite(f.lower + "/shrink.dat", "0123456789");
    rawWrite(f.lower + "/lazy.dat", "old");
    rawWrite(f.lower + "/append.dat", "old");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // truncate to 0 must not copy existing content and must succeed under
    // injected StageWrite ENOSPC.
    {
        Hook hook(FaultPoint::StageWrite, -1, ENOSPC);
        ov.setFaultHook(&hook);
        ov.truncateFile("big.dat", 0);
        ov.setFaultHook(NULL);
        CHECK_EQ(hook.matched, 0);
        CHECK_EQ(ov.readFile("big.dat"), std::string(""));
        CHECK_EQ(rawRead(f.root + "/upper/big.dat"), std::string(""));
        CHECK_EQ(rawRead(f.lower + "/big.dat"), std::string("0123456789ABCDEF"));
    }

    // Shrinking truncate copies only the needed prefix (result is exact).
    ov.truncateFile("shrink.dat", 4);
    CHECK_EQ(ov.readFile("shrink.dat"), std::string("0123"));
    CHECK_EQ(rawRead(f.root + "/upper/shrink.dat"), std::string("0123"));
    CHECK_EQ(rawRead(f.lower + "/shrink.dat"), std::string("0123456789"));

    // r+ open/read/close does not copy up; opening succeeds even with ENOSPC.
    {
        Hook hook(FaultPoint::StageWrite, -1, ENOSPC);
        ov.setFaultHook(&hook);
        std::unique_ptr<OverlayFile> fh = ov.openFile("lazy.dat", OpenRead | OpenWrite);
        CHECK_EQ(hook.matched, 0);
        char buf[8];
        CHECK_EQ(fh->read(buf, 3), (size_t)3);
        CHECK_EQ(std::string(buf, 3), std::string("old"));
        fh->close();
        ov.setFaultHook(NULL);
        CHECK_EQ(hook.matched, 0);
    }
    CHECK(!rawExists(f.root + "/upper/lazy.dat"));

    // a+ open/read/close does not copy up either.
    {
        Hook hook(FaultPoint::StageWrite, -1, ENOSPC);
        ov.setFaultHook(&hook);
        std::unique_ptr<OverlayFile> fh =
            ov.openFile("append.dat", OpenRead | OpenWrite | OpenAppend | OpenCreate);
        CHECK_EQ(hook.matched, 0);
        fh->seek(0, SEEK_SET);
        char buf[8];
        CHECK_EQ(fh->read(buf, 3), (size_t)3);
        CHECK_EQ(std::string(buf, 3), std::string("old"));
        fh->close();
        ov.setFaultHook(NULL);
        CHECK_EQ(hook.matched, 0);
    }
    CHECK(!rawExists(f.root + "/upper/append.dat"));

    // First write on r+ copies up lazily and publishes on close.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("lazy.dat", OpenRead | OpenWrite);
        fh->seek(1, SEEK_SET);
        fh->write("X", 1);
        fh->close();
    }
    CHECK_EQ(ov.readFile("lazy.dat"), std::string("oXd"));

    // a+ write appends to copied content.
    {
        std::unique_ptr<OverlayFile> fh =
            ov.openFile("append.dat", OpenRead | OpenWrite | OpenAppend | OpenCreate);
        fh->write("+", 1);
        fh->close();
    }
    CHECK_EQ(ov.readFile("append.dat"), std::string("old+"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testShortWriteCopyUp() {
    Fixture f;
    std::string data;
    for (int i = 0; i < 200; ++i)
        data.push_back((char)('A' + (i % 26)));
    rawWrite(f.lower + "/short.dat", data);
    rawWrite(f.lower + "/lazy.dat", data);
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);
    Hook hook(FaultPoint::StageWrite, -1, 0);
    hook.maxChunk = 3;
    ov.setFaultHook(&hook);

    // Non-lazy copy-up path (write-only append copies at open).
    ov.writeFile("short.dat", "!", true);
    CHECK_EQ(ov.readFile("short.dat"), data + "!");
    CHECK(hook.chunkCalls > 1);

    // Lazy r+ copy-up path.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("lazy.dat", OpenRead | OpenWrite);
        fh->seek((int64_t)data.size(), SEEK_SET);
        fh->write("XY", 2);
        fh->close();
    }
    CHECK_EQ(ov.readFile("lazy.dat"), data + "XY");
    CHECK(hook.chunkCalls > 2);
    ov.setFaultHook(NULL);
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testRootPreflightPreservesLower() {
    Fixture f;
    rawWrite(f.lower + "/x.txt", "x");
    uint64_t h0 = lowerHash(f.lower);
    CHECK_THROWS_CODE(Overlay(f.lower + "/rootinside", f.lower), ErrorCode::InvalidArgument);
    CHECK(!rawExists(f.lower + "/rootinside"));
    CHECK_EQ(lowerHash(f.lower), h0);

    std::string outside = f.tmp.path + "/outside-dir";
    rawMkdirs(outside);
    std::string linkRoot = f.tmp.path + "/link-root";
    if (::symlink(f.lower.c_str(), linkRoot.c_str()) == 0) {
        CHECK_THROWS_CODE(Overlay(linkRoot, f.lower), ErrorCode::SymlinkRejected);
        CHECK(!rawExists(f.lower + "/upper"));
        CHECK(!rawExists(f.lower + "/meta"));
        CHECK_EQ(lowerHash(f.lower), h0);
        std::string linkDir = f.tmp.path + "/link-dir";
        CHECK(::symlink(f.lower.c_str(), linkDir.c_str()) == 0);
        CHECK_THROWS_CODE(Overlay(linkDir + "/nested-root", f.lower), ErrorCode::SymlinkRejected);
        CHECK(!rawExists(f.lower + "/nested-root"));
        CHECK_EQ(lowerHash(f.lower), h0);
    }
}

void testOpenHandleConcurrentMutation() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    rawWrite(f.lower + "/ren.dat", "ren");
    rawWrite(f.lower + "/same.dat", "same");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Delete after write before close: stale close must not resurrect.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("save.dat", OpenRead | OpenWrite);
        fh->seek(0, SEEK_SET);
        fh->write("X", 1);
        ov.removeFile("save.dat");
        CHECK_THROWS_CODE(fh->close(), ErrorCode::Conflict);
        CHECK(!ov.exists("save.dat"));
        CHECK(ov.isWhiteout("save.dat"));
        CHECK(!rawExists(f.root + "/upper/save.dat"));
    }

    // Delete before write: write/close fail and do not resurrect.
    {
        std::unique_ptr<OverlayFile> fh = ov.openFile("ren.dat", OpenRead | OpenWrite);
        ov.rename("ren.dat", "renamed.dat");
        CHECK_EQ(ov.readFile("renamed.dat"), std::string("ren"));
        CHECK_THROWS_CODE(fh->write("Y", 1), ErrorCode::Conflict);
        CHECK_THROWS_CODE(fh->close(), ErrorCode::Conflict);
        CHECK(!ov.exists("ren.dat"));
        CHECK(ov.isWhiteout("ren.dat"));
        CHECK_EQ(ov.readFile("renamed.dat"), std::string("ren"));
    }

    // Concurrent publish: second stale close must not lose the first update.
    {
        std::unique_ptr<OverlayFile> h1 = ov.openFile("same.dat", OpenRead | OpenWrite);
        std::unique_ptr<OverlayFile> h2 = ov.openFile("same.dat", OpenRead | OpenWrite);
        h1->write("1", 1);
        h2->write("2", 1);
        h1->close();
        CHECK_EQ(ov.readFile("same.dat"), std::string("1ame"));
        CHECK_THROWS_CODE(h2->close(), ErrorCode::Conflict);
        CHECK_EQ(ov.readFile("same.dat"), std::string("1ame"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testSymlinkDirNotEmpty() {
    Fixture f;
    std::string outside = f.tmp.path + "/outside.txt";
    rawWrite(outside, "secret");
    rawMkdirs(f.lower + "/lowerlink");
    if (::symlink(outside.c_str(), (f.lower + "/lowerlink/leak").c_str()) != 0) {
        std::cerr << "symlink not supported, skipping symlink dir test" << std::endl;
        return;
    }
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Lower dir containing only a symlink is not replaceable/removable empty.
    CHECK_THROWS_CODE(ov.removeDirectory("lowerlink"), ErrorCode::NotEmpty);
    CHECK(ov.healthy());
    CHECK(!rawExists(f.root + "/meta/journal"));

    // Upper dir containing a symlink must not be committed as empty rmdir.
    ov.makeDirectory("updir");
    CHECK(::symlink(outside.c_str(), (f.root + "/upper/updir/link").c_str()) == 0);
    CHECK_THROWS_CODE(ov.removeDirectory("updir"), ErrorCode::NotEmpty);
    CHECK(ov.healthy());
    CHECK(!rawExists(f.root + "/meta/journal"));
    CHECK(rawExists(f.root + "/upper/updir"));

    // Rename over a target dir containing a symlink is rejected before commit.
    ov.makeDirectory("srcdir");
    ov.writeFile("srcdir/f.txt", "f");
    ov.makeDirectory("targetdir");
    CHECK(::symlink(outside.c_str(), (f.root + "/upper/targetdir/link").c_str()) == 0);
    CHECK_THROWS_CODE(ov.rename("srcdir", "targetdir"), ErrorCode::NotEmpty);
    CHECK(ov.healthy());
    CHECK(!rawExists(f.root + "/meta/journal"));
    CHECK_EQ(ov.readFile("srcdir/f.txt"), std::string("f"));
    CHECK(!ov.exists("targetdir/f.txt"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testHiddenFallbackAncestors() {
    Fixture f;
    rawMkdirs(f.lower + "/Saves");
    rawWrite(f.lower + "/Saves/old.txt", "old");
    rawMkdirs(f.lower + "/Dir");
    rawWrite(f.lower + "/Dir/a.txt", "a");
    rawWrite(f.lower + "/visible.txt", "v");
    Overlay ov(f.root, f.lower);

    // Whiteout ancestor hides RTP/PhysFS-only children that do not exist lower.
    ov.removeAll("Saves");
    CHECK(ov.isHidden("Saves"));
    CHECK(ov.isHidden("Saves/rtp_only.ttf"));
    CHECK(!ov.exists("Saves/rtp_only.ttf"));
    CHECK_THROWS_CODE(ov.readFile("Saves/rtp_only.ttf"), ErrorCode::NotFound);

    // Opaque directory ancestor hides nonexistent children too.
    ov.removeAll("Dir");
    ov.makeDirectory("Dir");
    CHECK(ov.isOpaque("Dir"));
    CHECK(ov.exists("Dir"));
    CHECK(!ov.isHidden("Dir"));
    CHECK(ov.isHidden("Dir/a.txt"));
    CHECK(ov.isHidden("Dir/rtp_only.ttf"));
    CHECK(!ov.exists("Dir/rtp_only.ttf"));

    // Upper non-directory ancestor blocks its whole subtree.
    ov.writeFile("blocker", "file");
    CHECK(ov.isHidden("blocker/rtp_only.ttf"));
    CHECK(!ov.exists("blocker/rtp_only.ttf"));
    CHECK(!ov.isHidden("blocker"));

    // Visible lower entry is not hidden; whiteouted file itself is hidden.
    CHECK(!ov.isHidden("visible.txt"));
    CHECK(ov.exists("visible.txt"));
    ov.removeFile("visible.txt");
    CHECK(ov.isHidden("visible.txt"));
    CHECK(!ov.exists("visible.txt"));
}

void testCaseInsensitiveParentCanonicalization() {
    Fixture f;
    rawMkdirs(f.lower + "/Dir/Sub");
    rawWrite(f.lower + "/Dir/a.txt", "lower-a");
    rawWrite(f.lower + "/Dir/target.txt", "T");
    rawWrite(f.lower + "/Dir/Sub/keep.txt", "lower-k");
    uint64_t h0 = lowerHash(f.lower);

    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());

        // New file under a lower-only directory requested with different case.
        ov.writeFile("dir/b.txt", "new-b");
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("Dir/b.txt"), std::string("new-b"));
        CHECK_EQ(ov.readFile("dir/B.TXT"), std::string("new-b"));
        CHECK(rawExists(f.root + "/upper/Dir/b.txt"));
        CHECK(!rawExists(f.root + "/upper/dir"));
        std::vector<DirEntry> entries = ov.listDirectory("Dir");
        CHECK(hasEntry(entries, "a.txt", false));
        CHECK(hasEntry(entries, "b.txt", false));
        CHECK(hasEntry(entries, "Sub", true));

        // Overwriting the lower file afterwards must keep the same parent
        // spelling and stay healthy (previously applyOp hit ENOENT and left
        // the overlay permanently RecoveryFailed).
        ov.writeFile("Dir/a.txt", "upper-a");
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("Dir/a.txt"), std::string("upper-a"));
        CHECK_EQ(ov.readFile("dir/A.TXT"), std::string("upper-a"));
        CHECK_EQ(rawRead(f.lower + "/Dir/a.txt"), std::string("lower-a"));
        CHECK_EQ(rawRead(f.root + "/upper/Dir/a.txt"), std::string("upper-a"));

        // Upper directory created with one case, then written/mkdir'ed with
        // other case variants.
        ov.makeDirectory("Made");
        ov.writeFile("made/file.txt", "F");
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("MADE/FILE.TXT"), std::string("F"));
        CHECK(rawExists(f.root + "/upper/Made/file.txt"));
        CHECK(!rawExists(f.root + "/upper/made"));

        ov.makeDirectory("made/Sub");
        CHECK(ov.healthy());
        CHECK(ov.exists("MADE/SUB"));
        ov.writeFile("MADE/SUB/deep.txt", "D");
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("made/sub/deep.txt"), std::string("D"));
        CHECK(rawExists(f.root + "/upper/Made/Sub/deep.txt"));

        // Lower-only visible parent chain mixed with upper ancestors.
        ov.makeDirectory("dir/Sub/New", true);
        CHECK(ov.healthy());
        CHECK(ov.exists("Dir/Sub/New"));
        CHECK(ov.exists("dir/sub/new"));
        CHECK(ov.stat("DIR/SUB/NEW").isDirectory);
        CHECK(rawExists(f.root + "/upper/Dir/Sub/New"));
        entries = ov.listDirectory("Dir/Sub");
        CHECK(hasEntry(entries, "keep.txt", false));
        CHECK(hasEntry(entries, "New", true));

        // Crash after commit of a mixed-case Put: recovery must replay to the
        // canonical parent spelling instead of failing with ENOENT.
        Hook crashHook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&crashHook);
        bool crashed = false;
        try {
            ov.writeFile("made/crash.txt", "C");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("made/crash.txt"), std::string("C"));
        CHECK_EQ(ov.readFile("MADE/CRASH.TXT"), std::string("C"));
        CHECK(rawExists(f.root + "/upper/Made/crash.txt"));
        CHECK(!rawExists(f.root + "/upper/made"));
        CHECK(!rawExists(f.root + "/meta/journal"));

        // Crash after commit of a mixed-case mkdir chain.
        Hook mkdirCrash(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&mkdirCrash);
        bool crashed = false;
        try {
            ov.makeDirectory("dir/Sub/Recovered", true);
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(f.root + "/meta/journal"));
    }
    {
        Overlay ov(f.root, f.lower);
        CHECK(ov.healthy());
        CHECK(ov.exists("Dir/Sub/Recovered"));
        CHECK(ov.exists("dir/sub/recovered"));
        CHECK(ov.stat("DIR/SUB/RECOVERED").isDirectory);
        CHECK(rawExists(f.root + "/upper/Dir/Sub/Recovered"));
        CHECK(!rawExists(f.root + "/meta/journal"));
        CHECK_EQ(ov.readFile("Dir/a.txt"), std::string("upper-a"));
        CHECK_EQ(ov.readFile("dir/b.txt"), std::string("new-b"));
        CHECK_EQ(ov.readFile("made/file.txt"), std::string("F"));
        CHECK_EQ(ov.readFile("MADE/SUB/deep.txt"), std::string("D"));
    }

    // Legacy upper tree created by the previous mixed-case bug: upper/dir
    // shadows lower Dir. Writes, mkdir and rename must reuse the real upper
    // parent spelling instead of failing with ENOENT.
    std::string legacyRoot = f.tmp.path + "/legacyRoot";
    {
        Overlay init(legacyRoot, f.lower);
        CHECK(init.healthy());
    }
    rawMkdirs(legacyRoot + "/upper/dir");
    rawWrite(legacyRoot + "/upper/dir/legacy.txt", "L");
    {
        Overlay ov(legacyRoot, f.lower);
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("Dir/legacy.txt"), std::string("L"));
        ov.writeFile("Dir/a.txt", "A2");
        CHECK(ov.healthy());
        CHECK_EQ(ov.readFile("dir/a.txt"), std::string("A2"));
        CHECK(rawExists(legacyRoot + "/upper/dir/a.txt"));
        CHECK(!rawExists(legacyRoot + "/upper/Dir"));
        ov.makeDirectory("Dir/NewSub", true);
        CHECK(ov.healthy());
        CHECK(rawExists(legacyRoot + "/upper/dir/NewSub"));
        ov.rename("dir/legacy.txt", "Dir/target.txt");
        CHECK(ov.healthy());
        CHECK(!ov.exists("dir/legacy.txt"));
        CHECK_EQ(ov.readFile("Dir/target.txt"), std::string("L"));
        CHECK(rawExists(legacyRoot + "/upper/dir/target.txt"));
        CHECK(!rawExists(legacyRoot + "/upper/Dir"));
        CHECK(!rawExists(legacyRoot + "/meta/journal"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testOpaqueDirSymlinkLowerIgnored() {
    Fixture f;
    std::string outside = f.tmp.path + "/outside.txt";
    rawWrite(outside, "secret");
    rawMkdirs(f.lower + "/OpaqueDir");
    if (::symlink(outside.c_str(), (f.lower + "/OpaqueDir/leak").c_str()) != 0) {
        std::cerr << "symlink not supported, skipping opaque symlink test" << std::endl;
        return;
    }
    rawWrite(f.lower + "/OpaqueDir/data.txt", "d");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);

    // Recreate the lower directory as opaque; lower's symlink is masked and
    // must not block removing/renaming the opaque upper directory.
    ov.removeAll("OpaqueDir");
    ov.makeDirectory("OpaqueDir");
    CHECK(ov.healthy());
    CHECK(ov.isOpaque("OpaqueDir"));
    CHECK(!ov.isHidden("OpaqueDir"));
    CHECK(ov.exists("OpaqueDir"));
    ov.removeDirectory("OpaqueDir");
    CHECK(ov.healthy());
    CHECK(!ov.exists("OpaqueDir"));
    CHECK(!ov.isOpaque("OpaqueDir"));
    CHECK(ov.isWhiteout("OpaqueDir"));
    CHECK(!rawExists(f.root + "/meta/journal"));
    CHECK_EQ(lowerHash(f.lower), h0);

    ov.makeDirectory("OpaqueDir");
    CHECK(ov.isOpaque("OpaqueDir"));
    ov.rename("OpaqueDir", "MovedOpaque");
    CHECK(ov.healthy());
    CHECK(!ov.exists("OpaqueDir"));
    CHECK(ov.exists("MovedOpaque"));
    CHECK(ov.isOpaque("MovedOpaque"));
    CHECK(ov.isWhiteout("OpaqueDir"));
    CHECK(ov.listDirectory("MovedOpaque").empty());
    CHECK(!rawExists(f.root + "/meta/journal"));
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testRecoveryPrevalidationPreservesUpper() {
    Fixture f;
    rawWrite(f.lower + "/keep.txt", "LOWER");
    rawWrite(f.lower + "/put.txt", "OLD");
    uint64_t h0 = lowerHash(f.lower);

    // A) Unlink + Meta journal with txDir lost: pre-validation must fail
    //    before the Unlink deletes the existing upper file.
    std::string rootA = f.tmp.path + "/rootA";
    rawMkdirs(rootA);
    {
        Overlay ov(rootA, f.lower);
        ov.writeFile("keep.txt", "UPPER");
        CHECK_EQ(rawRead(rootA + "/upper/keep.txt"), std::string("UPPER"));
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.removeFile("keep.txt");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(rootA + "/meta/journal"));
    }
    rawRemoveTree(rootA + "/meta/tx");
    rawMkdirs(rootA + "/meta/tx");
    {
        Overlay ov(rootA, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK(rawExists(rootA + "/meta/journal"));
        CHECK(rawExists(rootA + "/upper/keep.txt"));
        CHECK_EQ(rawRead(rootA + "/upper/keep.txt"), std::string("UPPER"));
        CHECK(rawRead(rootA + "/meta/state").find("keep.txt") == std::string::npos);
        CHECK_MSG(ov.healthDetail().find(rootA) == std::string::npos, ov.healthDetail());
        CHECK(!ov.retryRecovery());
        CHECK(rawExists(rootA + "/upper/keep.txt"));
        CHECK_EQ(rawRead(rootA + "/upper/keep.txt"), std::string("UPPER"));
    }

    // B) Put + Meta journal with the staged Meta file lost: pre-validation
    //    must fail before the Put creates upper/put.txt.
    std::string rootB = f.tmp.path + "/rootB";
    rawMkdirs(rootB);
    std::string txDirB;
    std::string savedStateB;
    {
        Overlay ov(rootB, f.lower);
        ov.removeFile("put.txt");
        CHECK(ov.isWhiteout("put.txt"));
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.writeFile("put.txt", "B");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(rootB + "/meta/journal"));
        std::vector<std::string> txNames;
        rawListNames(rootB + "/meta/tx", txNames);
        CHECK_EQ(txNames.size(), (size_t)1);
        if (txNames.size() == 1) {
            txDirB = rootB + "/meta/tx/" + txNames[0];
            savedStateB = rawRead(txDirB + "/state");
            CHECK(!savedStateB.empty());
            CHECK(::unlink((txDirB + "/state").c_str()) == 0);
        }
    }
    {
        Overlay ov(rootB, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK(rawExists(rootB + "/meta/journal"));
        CHECK(!rawExists(rootB + "/upper/put.txt"));
        CHECK(rawExists(txDirB + "/f0"));
        CHECK(rawRead(rootB + "/meta/state").find("put.txt") != std::string::npos);
        CHECK(!ov.retryRecovery());
        CHECK(!rawExists(rootB + "/upper/put.txt"));
        if (!txDirB.empty() && !savedStateB.empty()) {
            rawWrite(txDirB + "/state", savedStateB);
            CHECK(ov.retryRecovery());
            CHECK(ov.healthy());
            CHECK(!ov.isWhiteout("put.txt"));
            CHECK_EQ(ov.readFile("put.txt"), std::string("B"));
            CHECK_EQ(rawRead(rootB + "/upper/put.txt"), std::string("B"));
            CHECK(!rawExists(rootB + "/meta/journal"));
        }
    }

    // C) Put + Meta directory rename journal with txDir lost: pre-validation
    //    must fail before Mkdir creates upper/dst, leaving src untouched.
    std::string rootC = f.tmp.path + "/rootC";
    rawMkdirs(rootC);
    {
        Overlay ov(rootC, f.lower);
        ov.makeDirectory("src");
        ov.writeFile("src/f.txt", "F");
        CHECK_EQ(rawRead(rootC + "/upper/src/f.txt"), std::string("F"));
        Hook hook(FaultPoint::AfterJournalCommit, -1, kFaultCrash);
        ov.setFaultHook(&hook);
        bool crashed = false;
        try {
            ov.rename("src", "dst");
        } catch (const SimulatedCrash &) {
            crashed = true;
        }
        CHECK(crashed);
        ov.setFaultHook(NULL);
        CHECK(rawExists(rootC + "/meta/journal"));
        CHECK(!rawExists(rootC + "/upper/dst"));
    }
    rawRemoveTree(rootC + "/meta/tx");
    rawMkdirs(rootC + "/meta/tx");
    {
        Overlay ov(rootC, f.lower);
        CHECK(!ov.healthy());
        CHECK_EQ(ov.healthError(), ErrorCode::RecoveryFailed);
        CHECK(rawExists(rootC + "/meta/journal"));
        CHECK(rawExists(rootC + "/upper/src/f.txt"));
        CHECK_EQ(rawRead(rootC + "/upper/src/f.txt"), std::string("F"));
        CHECK(!rawExists(rootC + "/upper/dst"));
        CHECK(rawRead(rootC + "/meta/state").find("dst") == std::string::npos);
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

void testRecoveryInvalidatesOpenHandleVersions() {
    Fixture f;
    rawWrite(f.lower + "/save.dat", "old");
    rawWrite(f.lower + "/save2.dat", "old2");
    uint64_t h0 = lowerHash(f.lower);
    Overlay ov(f.root, f.lower);
    CHECK(ov.healthy());

    // Handle open across a failed delete transaction + recovery: stale write
    // and close must conflict instead of resurrecting the deleted file.
    {
        std::unique_ptr<OverlayFile> h = ov.openFile("save.dat", OpenRead | OpenWrite);
        Hook hook(FaultPoint::BeforeApplyOp, 0, EIO);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(ov.removeFile("save.dat"), ErrorCode::RecoveryFailed);
        ov.setFaultHook(NULL);
        CHECK(!ov.healthy());
        CHECK(rawExists(f.root + "/meta/journal"));
        CHECK(ov.retryRecovery());
        CHECK(ov.healthy());
        CHECK(!ov.exists("save.dat"));
        CHECK(ov.isWhiteout("save.dat"));
        CHECK_THROWS_CODE(h->write("Y", 1), ErrorCode::Conflict);
        CHECK_THROWS_CODE(h->close(), ErrorCode::Conflict);
        CHECK(!ov.exists("save.dat"));
        CHECK(ov.isWhiteout("save.dat"));
        CHECK(!rawExists(f.root + "/upper/save.dat"));
    }

    // Dirty handle materialized before the failed transaction: close after
    // recovery must conflict and discard its temp instead of publishing.
    {
        std::unique_ptr<OverlayFile> h = ov.openFile("save2.dat", OpenRead | OpenWrite);
        h->write("Z", 1);
        Hook hook(FaultPoint::BeforeApplyOp, 0, EIO);
        ov.setFaultHook(&hook);
        CHECK_THROWS_CODE(ov.removeFile("save2.dat"), ErrorCode::RecoveryFailed);
        ov.setFaultHook(NULL);
        CHECK(!ov.healthy());
        CHECK(ov.retryRecovery());
        CHECK(ov.healthy());
        CHECK(!ov.exists("save2.dat"));
        CHECK_THROWS_CODE(h->close(), ErrorCode::Conflict);
        CHECK(!ov.exists("save2.dat"));
        CHECK(ov.isWhiteout("save2.dat"));
        CHECK(!rawExists(f.root + "/upper/save2.dat"));
    }
    CHECK_EQ(lowerHash(f.lower), h0);
}

} // namespace

struct TestCase {
    const char *name;
    void (*fn)();
};

int main() {
    TestCase tests[] = {
        {"layout_and_lower_read", testLayoutAndLowerRead},
        {"write_copy_on_write_append_truncate", testWriteCopyOnWriteAppendTruncate},
        {"handles_random_access_append_truncate", testHandlesRandomAccessAppendTruncate},
        {"path_normalization_and_escape", testPathNormalizationAndEscape},
        {"symlink_rejection", testSymlinkRejection},
        {"case_compatibility", testCaseCompatibility},
        {"delete_tombstone_and_recreate", testDeleteTombstoneAndRecreate},
        {"directory_delete_recreate_no_resurrect", testDirectoryDeleteRecreateNoResurrect},
        {"rename_file_lower_and_upper", testRenameFileLowerAndUpper},
        {"rename_directory", testRenameDirectory},
        {"session_ab_script_equivalence", testSessionABScriptEquivalence},
        {"fault_injection_prepare_failures", testFaultInjectionPrepareFailures},
        {"fault_injection_commit_and_apply_crashes", testFaultInjectionCommitAndApplyCrashes},
        {"fault_injection_apply_error_then_recovery", testFaultInjectionApplyErrorThenRecovery},
        {"recovery_failure_blocks_writes_preserves_upper", testRecoveryFailureBlocksWritesPreservesUpper},
        {"recovery_fault_hook", testRecoveryFaultHook},
        {"handle_fault_injection_close", testHandleFaultInjectionClose},
        {"delete_crash_recovery", testDeleteCrashRecovery},
        {"multi_game_isolation_and_non_ascii", testMultiGameIsolationAndNonAscii},
        {"open_modes_and_errors", testOpenModesAndErrors},
        {"case_mirror_parents_and_open_copy_crash", testCaseMirrorParentsAndOpenCopyCrash},
        {"root_isolation_and_invalid_setup", testRootIsolationAndInvalidSetup},
        {"recovery_order_opaque_dir_before_meta", testRecoveryOrderOpaqueDirBeforeMeta},
        {"commit_durability_and_txdir_loss", testCommitDurabilityAndTxDirLoss},
        {"initialization_atomicity_and_truncated_state", testInitializationAtomicityAndTruncatedState},
        {"lazy_copy_and_truncate_semantics", testLazyCopyAndTruncateSemantics},
        {"short_write_copy_up", testShortWriteCopyUp},
        {"root_preflight_preserves_lower", testRootPreflightPreservesLower},
        {"open_handle_concurrent_mutation", testOpenHandleConcurrentMutation},
        {"symlink_dir_not_empty", testSymlinkDirNotEmpty},
        {"hidden_fallback_ancestors", testHiddenFallbackAncestors},
        {"case_insensitive_parent_canonicalization", testCaseInsensitiveParentCanonicalization},
        {"opaque_dir_symlink_lower_ignored", testOpaqueDirSymlinkLowerIgnored},
        {"recovery_prevalidation_preserves_upper", testRecoveryPrevalidationPreservesUpper},
        {"recovery_invalidates_open_handle_versions", testRecoveryInvalidatesOpenHandleVersions},
    };
    int count = (int)(sizeof(tests) / sizeof(tests[0]));
    for (int i = 0; i < count; ++i) {
        gCurrentTest = tests[i].name;
        int before = gFailures;
        try {
            tests[i].fn();
        } catch (const std::exception &e) {
            ++gFailures;
            std::cerr << "FAIL [" << gCurrentTest << "] unexpected exception: " << e.what()
                      << std::endl;
        }
        if (gFailures == before)
            std::cout << "PASS " << tests[i].name << std::endl;
        else
            std::cout << "FAIL " << tests[i].name << std::endl;
    }
    std::cout << "checks=" << gChecks << " failures=" << gFailures << std::endl;
    return gFailures == 0 ? 0 : 1;
}
