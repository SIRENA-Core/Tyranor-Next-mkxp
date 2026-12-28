/*
** overlay.h
**
** Tyranor Next mkxp-z Android port: persistent per-game write overlay.
**
** Layout under the per-game private root:
**   <root>/upper/   files and directories created or modified by the game
**   <root>/meta/    format, metadata state (whiteouts / opaque dirs),
**                   transaction journal and staging area; never listed to games
**
** The lower layer (game directory) is treated as strictly read-only.
**
** This file is part of the Tyranor Next mkxp-z port and is distributed under
** the same license as mkxp-z (GPL-2.0-or-later; GPL-3.0-or-later when built
** with OpenSSL features).
*/

#ifndef TYRANOR_ANDROID_OVERLAY_H
#define TYRANOR_ANDROID_OVERLAY_H

/*
 * Full API is built on Android (MKXPZ_ANDROID_OVERLAY from Meson, or the
 * compiler's __ANDROID__ for hand-maintained build files) and in the
 * standalone overlay tests. Other targets get inline stubs below so the
 * shared engine sources keep compiling for upstream desktop targets.
 */
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#if defined(MKXPZ_ANDROID_OVERLAY) || defined(__ANDROID__)
#define TYRANOR_OVERLAY_ACTIVE 1

namespace tyoverlay {

enum class ErrorCode {
    Ok = 0,
    NotFound,
    AlreadyExists,
    NotDirectory,
    IsDirectory,
    NotEmpty,
    PermissionDenied,
    NoSpace,
    ReadOnly,
    PathEscape,
    SymlinkRejected,
    InvalidArgument,
    IoError,
    RecoveryFailed,
    Unmanaged,
    Unsupported,
    FaultInjected,
    /* Path changed (delete/rename/another publish) while a write handle was
     * open; the stale handle is rejected instead of overwriting/resurrecting. */
    Conflict
};

/* Maps an overlay error code to a POSIX errno value (useful for language
 * bindings that raise Errno::* exceptions). */
int errnoForCode(ErrorCode code);

class OverlayError : public std::exception {
public:
    OverlayError(ErrorCode code, int sysErrno = 0, const std::string &detail = std::string());
    ErrorCode code() const { return code_; }
    int sysErrno() const { return sysErrno_; }
    const std::string &detail() const { return detail_; }
    const char *what() const noexcept override { return detail_.c_str(); }

private:
    ErrorCode code_;
    int sysErrno_;
    std::string detail_;
};

/* Thrown by the fault hook when it returns kFaultCrash. The operation leaves
 * all on-disk state exactly as an abrupt process termination would: staged
 * files or a committed journal may remain, but no cleanup is performed. */
class SimulatedCrash : public std::exception {
public:
    const char *what() const noexcept override { return "simulated crash"; }
};

enum class FaultPoint {
    StageWrite,             /* during staging copy, after writing partial data */
    StageFsync,             /* before fsync of a staged file / temp file */
    BeforeJournalCommit,    /* staging complete, before journal rename */
    CommitFsync,            /* journal renamed, before fsync of meta directory */
    AfterJournalCommit,     /* journal durable, before applying operations */
    BeforeApplyOp,          /* before applying operation #opIndex */
    AfterApplyOp,           /* after applying operation #opIndex */
    BeforeJournalRemove,    /* all operations applied, before journal removal */
    RecoveryBeforeOp,       /* recovery: before applying operation #opIndex */
    RecoveryAfterOp,        /* recovery: after applying operation #opIndex */
    RecoveryBeforeJournalRemove /* recovery: before removing journal/staging */
};

static const int kFaultCrash = -1000;

class FaultHook {
public:
    virtual ~FaultHook() {}
    /* Return 0 to continue; return a positive errno value (e.g. ENOSPC, EROFS,
     * EIO) to inject an I/O failure at this point; return kFaultCrash to
     * simulate abrupt process termination. */
    virtual int onFault(FaultPoint point, int opIndex, const std::string &relPath) = 0;
    /* Optional test hook: return a positive maximum byte count for each
     * write/pwrite call (0 = unlimited) to exercise short-write loops. */
    virtual size_t maxWriteChunk(FaultPoint point, int opIndex, const std::string &relPath) {
        (void)point;
        (void)opIndex;
        (void)relPath;
        return 0;
    }
};

enum OpenFlags {
    OpenRead = 1 << 0,
    OpenWrite = 1 << 1,
    OpenAppend = 1 << 2,
    OpenCreate = 1 << 3,
    OpenTruncate = 1 << 4,
    OpenExclusive = 1 << 5
};

struct StatInfo {
    bool exists = false;
    bool isDirectory = false;
    bool fromUpper = false;
    uint64_t size = 0;
    int64_t mtimeSec = 0;
    long mtimeNsec = 0;
};

struct DirEntry {
    std::string name;
    bool isDirectory = false;
    bool fromUpper = false;
};

class Overlay;

/* A read or write handle. Write handles work on a same-volume staging file
 * under meta/tmp and atomically publish into upper/ on close(). Read handles
 * open the backing upper or lower file directly. */
class OverlayFile {
public:
    ~OverlayFile();

    size_t read(char *buf, size_t len);
    void write(const char *data, size_t len);
    uint64_t seek(int64_t offset, int whence);
    uint64_t tell() const;
    void truncate(uint64_t size);
    void flush();
    void close();
    bool closed() const;
    uint64_t size() const;
    bool readable() const;
    bool writable() const;
    const std::string &path() const;

private:
    friend class Overlay;
    struct Impl;
    explicit OverlayFile(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> p_;

    OverlayFile(const OverlayFile &) = delete;
    OverlayFile &operator=(const OverlayFile &) = delete;
};

class Overlay {
public:
    /* Creates the overlay root layout if needed, loads metadata and recovers
     * any pending transaction before returning. Fatal setup errors throw
     * OverlayError. Recovery failures leave the object in an unhealthy
     * (write-blocked and access-blocked) state; inspect healthy()/healthError(). */
    Overlay(const std::string &rootDir, const std::string &lowerDir);
    ~Overlay();

    Overlay(const Overlay &) = delete;
    Overlay &operator=(const Overlay &) = delete;

    bool healthy() const;
    ErrorCode healthError() const;
    std::string healthDetail() const;
    bool writeBlocked() const { return !healthy(); }

    /* Path resolution. Relative paths are normalized (backslashes, '.', '..'
     * within the root). Absolute paths under lowerRoot()/upperRoot() are
     * mapped to relative overlay paths. Absolute paths elsewhere throw
     * ErrorCode::Unmanaged. Escaping relative paths throw PathEscape. */
    std::string resolvePath(const std::string &input) const;
    static std::string normalizeRelative(const std::string &input);

    bool exists(const std::string &path);
    StatInfo stat(const std::string &path);
    std::string readFile(const std::string &path);
    std::vector<DirEntry> listDirectory(const std::string &dirPath);
    /* Absolute OS path of the visible backing entry (upper or lower). */
    std::string backingPath(const std::string &path, bool *fromUpper = nullptr);
    /* Logical absolute path under lowerRoot() for a visible entry. */
    std::string logicalPath(const std::string &path);

    void writeFile(const std::string &path, const std::string &data, bool append = false);
    std::unique_ptr<OverlayFile> openFile(const std::string &path, int flags);
    void truncateFile(const std::string &path, uint64_t size);

    void makeDirectory(const std::string &path, bool parents = false);
    void removeFile(const std::string &path);
    void removeDirectory(const std::string &path);
    void removeAll(const std::string &path);
    void rename(const std::string &from, const std::string &to);

    /* Metadata inspection (tests / host diagnostics). */
    std::vector<std::string> whiteouts() const;
    std::vector<std::string> opaqueDirectories() const;
    bool isWhiteout(const std::string &path) const;
    bool isOpaque(const std::string &path) const;
    /* True when the lower entry at path is hidden by a whiteout or opaque
     * directory mask (used by the engine path cache to avoid resurrecting
     * deleted lower entries while still allowing RTP/archive fallbacks). */
    bool isHidden(const std::string &path);
    /* True for absolute paths inside the overlay private root that are not
     * part of the game-visible merged tree (meta/state, journal, root config,
     * or an external symlink resolving into the root). Callers must reject
     * these instead of falling back to native/PhysFS reads. */
    bool isInternalPath(const std::string &input) const;

    const std::string &rootDir() const;
    const std::string &lowerRoot() const;
    const std::string &upperRoot() const;
    /* Absolute path in meta/tmp for integration helpers (file not created). */
    std::string allocateTempPath();

    void setFaultHook(FaultHook *hook);
    bool retryRecovery();

private:
    friend class OverlayFile;
    struct Impl;
    std::shared_ptr<Impl> p_;
};

} // namespace tyoverlay
#else
namespace tyoverlay {

/*
 * Non-Android builds: the Tyranor write overlay is Android-only. Keep the API
 * surface as inert inline stubs so the shared engine sources compile unchanged
 * for upstream desktop targets (macOS / Windows / Linux); overlayRoot is never
 * set on those platforms, so none of these methods are reached at runtime.
 */
enum class ErrorCode {
    Ok = 0,
    NotFound,
    AlreadyExists,
    NotDirectory,
    IsDirectory,
    NotEmpty,
    PermissionDenied,
    NoSpace,
    ReadOnly,
    PathEscape,
    SymlinkRejected,
    InvalidArgument,
    IoError,
    RecoveryFailed,
    Unmanaged,
    Unsupported,
    FaultInjected,
    Conflict
};

inline int errnoForCode(ErrorCode) { return 0; }

class OverlayError : public std::exception {
public:
    OverlayError(ErrorCode code, int sysErrno = 0, const std::string &detail = std::string())
        : code_(code), sysErrno_(sysErrno), detail_(detail) {}
    ErrorCode code() const { return code_; }
    int sysErrno() const { return sysErrno_; }
    const std::string &detail() const { return detail_; }
    const char *what() const noexcept override { return detail_.c_str(); }

private:
    ErrorCode code_;
    int sysErrno_;
    std::string detail_;
};

enum OpenFlags {
    OpenRead = 1 << 0,
    OpenWrite = 1 << 1,
    OpenAppend = 1 << 2,
    OpenCreate = 1 << 3,
    OpenTruncate = 1 << 4,
    OpenExclusive = 1 << 5
};

struct StatInfo {
    bool exists = false;
    bool isDirectory = false;
    bool fromUpper = false;
    uint64_t size = 0;
    int64_t mtimeSec = 0;
    long mtimeNsec = 0;
};

struct DirEntry {
    std::string name;
    bool isDirectory = false;
    bool fromUpper = false;
};

class OverlayFile {
public:
    ~OverlayFile() {}
    size_t read(char *, size_t) { return 0; }
    void write(const char *, size_t) {}
    uint64_t seek(int64_t, int) { return 0; }
    uint64_t tell() const { return 0; }
    void truncate(uint64_t) {}
    void flush() {}
    void close() {}
    bool closed() const { return true; }
    uint64_t size() const { return 0; }
    bool readable() const { return false; }
    bool writable() const { return false; }
    const std::string &path() const { return path_; }

private:
    std::string path_;
};

class Overlay {
public:
    Overlay(const std::string &, const std::string &) {}
    ~Overlay() {}
    Overlay(const Overlay &) = delete;
    Overlay &operator=(const Overlay &) = delete;

    bool healthy() const { return false; }
    ErrorCode healthError() const { return ErrorCode::Unsupported; }
    std::string healthDetail() const { return std::string(); }
    bool writeBlocked() const { return true; }

    std::string resolvePath(const std::string &) const { return std::string(); }
    static std::string normalizeRelative(const std::string &input) { return input; }

    bool exists(const std::string &) { return false; }
    StatInfo stat(const std::string &) { return StatInfo(); }
    std::string readFile(const std::string &) { return std::string(); }
    std::vector<DirEntry> listDirectory(const std::string &) { return std::vector<DirEntry>(); }
    std::string backingPath(const std::string &, bool * = nullptr) { return std::string(); }
    std::string logicalPath(const std::string &) { return std::string(); }

    void writeFile(const std::string &, const std::string &, bool = false) {}
    std::unique_ptr<OverlayFile> openFile(const std::string &, int) { return nullptr; }
    void truncateFile(const std::string &, uint64_t) {}
    void makeDirectory(const std::string &, bool = false) {}
    void removeFile(const std::string &) {}
    void removeDirectory(const std::string &) {}
    void removeAll(const std::string &) {}
    void rename(const std::string &, const std::string &) {}

    std::vector<std::string> whiteouts() const { return std::vector<std::string>(); }
    std::vector<std::string> opaqueDirectories() const { return std::vector<std::string>(); }
    bool isWhiteout(const std::string &) const { return false; }
    bool isOpaque(const std::string &) const { return false; }
    bool isHidden(const std::string &) { return false; }
    bool isInternalPath(const std::string &) const { return false; }

    const std::string &rootDir() const { return empty_; }
    const std::string &lowerRoot() const { return empty_; }
    const std::string &upperRoot() const { return empty_; }
    std::string allocateTempPath() { return std::string(); }

    bool retryRecovery() { return false; }

private:
    std::string empty_;
};

} // namespace tyoverlay
#endif


#endif // TYRANOR_ANDROID_OVERLAY_H
