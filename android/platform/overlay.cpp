/*
** overlay.cpp
**
** Tyranor Next mkxp-z Android port: persistent per-game write overlay.
** See overlay.h for the layout and API contract.
**
** This file is part of the Tyranor Next mkxp-z port and is distributed under
** the same license as mkxp-z (GPL-2.0-or-later; GPL-3.0-or-later when built
** with OpenSSL features).
*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "overlay.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace tyoverlay {

namespace {

const char *kFormatHeader = "TYRANOR-OVERLAY 1";
const char *kStateHeader = "TYRANOR-OVERLAY-STATE 1";
const char *kJournalHeader = "TYRANOR-OVERLAY-JOURNAL 1";
const size_t kMaxPathLen = 3072;
const size_t kMaxComponentLen = 255;

std::atomic<unsigned long> gUniqueCounter(0);

std::string hexCounter() {
    unsigned long v = gUniqueCounter.fetch_add(1);
    char buf[64];
    snprintf(buf, sizeof(buf), "%lx", v);
    return std::string(buf);
}

std::string makeUniqueName(const char *prefix) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%s-%ld-%s", prefix, (long)getpid(), hexCounter().c_str());
    return std::string(buf);
}

bool startsWith(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool isPathUnderOrEqual(const std::string &parent, const std::string &child) {
    if (parent.empty())
        return true;
    if (child == parent)
        return true;
    return child.size() > parent.size() && child.compare(0, parent.size(), parent) == 0 &&
           child[parent.size()] == '/';
}

bool isStrictlyUnder(const std::string &parent, const std::string &child) {
    if (parent.empty())
        return !child.empty();
    return child.size() > parent.size() && child.compare(0, parent.size(), parent) == 0 &&
           child[parent.size()] == '/';
}

std::string joinPath(const std::string &a, const std::string &b) {
    if (a.empty())
        return b;
    if (b.empty())
        return a;
    return a + "/" + b;
}

std::vector<std::string> splitComponents(const std::string &rel) {
    std::vector<std::string> out;
    if (rel.empty())
        return out;
    size_t start = 0;
    while (start <= rel.size()) {
        size_t pos = rel.find('/', start);
        if (pos == std::string::npos) {
            if (start < rel.size())
                out.push_back(rel.substr(start));
            break;
        }
        if (pos > start)
            out.push_back(rel.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string parentRel(const std::string &rel) {
    size_t pos = rel.rfind('/');
    if (pos == std::string::npos)
        return std::string();
    return rel.substr(0, pos);
}

std::string baseName(const std::string &rel) {
    size_t pos = rel.rfind('/');
    if (pos == std::string::npos)
        return rel;
    return rel.substr(pos + 1);
}

std::string lowerAscii(const std::string &s) {
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (char)std::tolower((unsigned char)out[i]);
    return out;
}

ErrorCode errnoToCode(int e) {
    switch (e) {
    case ENOENT:
        return ErrorCode::NotFound;
    case EEXIST:
        return ErrorCode::AlreadyExists;
    case ENOTDIR:
        return ErrorCode::NotDirectory;
    case EISDIR:
        return ErrorCode::IsDirectory;
#ifdef ENOTEMPTY
    case ENOTEMPTY:
        return ErrorCode::NotEmpty;
#endif
#ifdef EEXIST
#endif
    case EACCES:
    case EPERM:
        return ErrorCode::PermissionDenied;
#ifdef EROFS
    case EROFS:
        return ErrorCode::ReadOnly;
#endif
#ifdef ENOSPC
    case ENOSPC:
        return ErrorCode::NoSpace;
#endif
#ifdef EDQUOT
    case EDQUOT:
        return ErrorCode::NoSpace;
#endif
    case EINVAL:
        return ErrorCode::InvalidArgument;
    case ENAMETOOLONG:
        return ErrorCode::InvalidArgument;
    default:
        return ErrorCode::IoError;
    }
}

void throwErrno(int e, const std::string &detail) {
    throw OverlayError(errnoToCode(e), e, detail);
}

std::string percentEncode(const std::string &in) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        unsigned char c = (unsigned char)in[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '.' || c == '_' || c == '-' || c == '/') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

bool percentDecode(const std::string &in, std::string &out) {
    out.clear();
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '%') {
            if (i + 2 >= in.size())
                return false;
            int hi = hexVal(in[i + 1]);
            int lo = hexVal(in[i + 2]);
            if (hi < 0 || lo < 0)
                return false;
            out.push_back((char)((hi << 4) | lo));
            i += 2;
        } else {
            out.push_back(c);
        }
    }
    return true;
}

bool validStagedName(const std::string &name) {
    if (name.empty() || name.size() > 64)
        return false;
    for (size_t i = 0; i < name.size(); ++i) {
        char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return false;
    }
    return name != "." && name != "..";
}

bool validTxId(const std::string &id) {
    return validStagedName(id);
}

uint64_t fnv1aUpdate(uint64_t h, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

std::string digestForData(const std::string &data) {
    uint64_t h = fnv1aUpdate(1469598103934665603ULL, data.data(), data.size());
    char buf[64];
    snprintf(buf, sizeof(buf), "%016llx:%llu", (unsigned long long)h,
             (unsigned long long)data.size());
    return std::string(buf);
}

bool parseDigestToken(const std::string &token, uint64_t *hashOut, uint64_t *sizeOut) {
    size_t colon = token.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= token.size())
        return false;
    uint64_t h = 0;
    for (size_t i = 0; i < colon; ++i) {
        char c = token[i];
        int v = hexVal(c);
        if (v < 0)
            return false;
        h = (h << 4) | (uint64_t)v;
    }
    uint64_t sz = 0;
    for (size_t i = colon + 1; i < token.size(); ++i) {
        char c = token[i];
        if (c < '0' || c > '9')
            return false;
        if (sz > (UINT64_MAX - (uint64_t)(c - '0')) / 10)
            return false;
        sz = sz * 10 + (uint64_t)(c - '0');
    }
    if (hashOut)
        *hashOut = h;
    if (sizeOut)
        *sizeOut = sz;
    return true;
}

std::string digestForFileAbs(const std::string &path) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throwErrno(errno, "open digest: " + path);
    uint64_t h = 1469598103934665603ULL;
    uint64_t total = 0;
    char buf[65536];
    try {
        while (true) {
            ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                throwErrno(errno, "read digest: " + path);
            }
            if (n == 0)
                break;
            h = fnv1aUpdate(h, buf, (size_t)n);
            total += (uint64_t)n;
        }
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
    char out[64];
    snprintf(out, sizeof(out), "%016llx:%llu", (unsigned long long)h,
             (unsigned long long)total);
    return std::string(out);
}

int lstatPath(const std::string &path, struct stat &st) {
    return ::lstat(path.c_str(), &st);
}

bool pathExists(const std::string &path, struct stat *outSt = NULL, bool *isSymlink = NULL) {
    struct stat st;
    if (lstatPath(path, st) != 0)
        return false;
    if (outSt)
        *outSt = st;
    if (isSymlink)
        *isSymlink = S_ISLNK(st.st_mode);
    return true;
}

void fsyncDir(const std::string &dirAbs) {
    int fd = ::open(dirAbs.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        throwErrno(errno, "open dir for fsync: " + dirAbs);
    int r = ::fsync(fd);
    int e = errno;
    ::close(fd);
    if (r != 0 && e != EINVAL)
        throwErrno(e, "fsync dir: " + dirAbs);
}

void writeAllFd(int fd, const char *data, size_t len, size_t chunkLimit = 0) {
    size_t off = 0;
    while (off < len) {
        size_t want = len - off;
        if (chunkLimit > 0 && want > chunkLimit)
            want = chunkLimit;
        ssize_t n = ::write(fd, data + off, want);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            throwErrno(errno, "write");
        }
        if (n == 0) {
            throw OverlayError(ErrorCode::IoError, EIO, "write returned 0");
        }
        off += (size_t)n;
    }
}

void pwriteAllFd(int fd, const char *data, size_t len, uint64_t offset,
                 size_t chunkLimit = 0) {
    size_t off = 0;
    while (off < len) {
        size_t want = len - off;
        if (chunkLimit > 0 && want > chunkLimit)
            want = chunkLimit;
        ssize_t n = ::pwrite(fd, data + off, want, (off_t)(offset + off));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            throwErrno(errno, "pwrite");
        }
        if (n == 0) {
            throw OverlayError(ErrorCode::IoError, EIO, "pwrite returned 0");
        }
        off += (size_t)n;
    }
}

void readWholeFd(int fd, std::string &out) {
    out.clear();
    char buf[65536];
    while (true) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            throwErrno(errno, "read");
        }
        if (n == 0)
            break;
        out.append(buf, (size_t)n);
    }
}

std::string readWholeFileAbs(const std::string &path) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        throwErrno(errno, "open read: " + path);
    std::string data;
    try {
        readWholeFd(fd, data);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
    return data;
}

void writeWholeFileFsyncAbs(const std::string &path, const std::string &data, mode_t mode = 0600) {
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0)
        throwErrno(errno, "open write: " + path);
    try {
        writeAllFd(fd, data.data(), data.size());
        if (::fsync(fd) != 0)
            throwErrno(errno, "fsync: " + path);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}

void writeAtomicFileFsyncAbs(const std::string &path, const std::string &data, mode_t mode = 0600) {
    std::string tmp = path + ".tmp";
    struct stat st;
    if (lstatPath(tmp, st) == 0) {
        if (S_ISDIR(st.st_mode))
            throw OverlayError(ErrorCode::InvalidArgument, EISDIR, "atomic temp is dir");
        if (::unlink(tmp.c_str()) != 0 && errno != ENOENT)
            throwErrno(errno, "unlink stale temp");
    }
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0)
        throwErrno(errno, "open atomic temp: " + tmp);
    try {
        writeAllFd(fd, data.data(), data.size());
        if (::fsync(fd) != 0)
            throwErrno(errno, "fsync atomic temp: " + tmp);
    } catch (...) {
        ::close(fd);
        ::unlink(tmp.c_str());
        throw;
    }
    ::close(fd);
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        int e = errno;
        ::unlink(tmp.c_str());
        throwErrno(e, "rename atomic temp: " + path);
    }
    fsyncDir(parentRel(path));
}

struct RawEntry {
    std::string name;
    unsigned char dtype;
};

bool listRawEntries(const std::string &dirAbs, std::vector<RawEntry> &out,
                    bool *exists = NULL) {
    out.clear();
    if (exists)
        *exists = false;
    DIR *d = ::opendir(dirAbs.c_str());
    if (!d) {
        if (errno == ENOENT || errno == ENOTDIR)
            return false;
        throwErrno(errno, "opendir: " + dirAbs);
    }
    if (exists)
        *exists = true;
    while (true) {
        errno = 0;
        struct dirent *ent = ::readdir(d);
        if (!ent) {
            if (errno != 0) {
                int e = errno;
                ::closedir(d);
                throwErrno(e, "readdir: " + dirAbs);
            }
            break;
        }
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        RawEntry e;
        e.name = name;
#ifdef DT_UNKNOWN
        e.dtype = ent->d_type;
#else
        e.dtype = 0;
#endif
        out.push_back(e);
    }
    ::closedir(d);
    std::sort(out.begin(), out.end(),
              [](const RawEntry &a, const RawEntry &b) { return a.name < b.name; });
    return true;
}

bool listRawNames(const std::string &dirAbs, std::vector<std::string> &out, bool *exists = NULL) {
    std::vector<RawEntry> entries;
    if (!listRawEntries(dirAbs, entries, exists))
        return false;
    out.clear();
    out.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        out.push_back(entries[i].name);
    return true;
}

void removeTreeAbs(const std::string &absPath) {
    struct stat st;
    if (lstatPath(absPath, st) != 0) {
        if (errno == ENOENT)
            return;
        throwErrno(errno, "lstat: " + absPath);
    }
    if (!S_ISDIR(st.st_mode)) {
        if (::unlink(absPath.c_str()) != 0 && errno != ENOENT)
            throwErrno(errno, "unlink: " + absPath);
        return;
    }
    std::vector<std::string> names;
    listRawNames(absPath, names);
    for (size_t i = 0; i < names.size(); ++i)
        removeTreeAbs(absPath + "/" + names[i]);
    if (::rmdir(absPath.c_str()) != 0 && errno != ENOENT)
        throwErrno(errno, "rmdir: " + absPath);
}

void mkdirOne(const std::string &absPath, mode_t mode) {
    if (::mkdir(absPath.c_str(), mode) != 0) {
        if (errno == EEXIST) {
            struct stat st;
            if (lstatPath(absPath, st) == 0) {
                if (S_ISLNK(st.st_mode))
                    throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink: " + absPath);
                if (S_ISDIR(st.st_mode))
                    return;
            }
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "exists non-dir: " + absPath);
        }
        throwErrno(errno, "mkdir: " + absPath);
    }
}

void mkdirPAbs(const std::string &absPath, mode_t mode) {
    if (absPath.empty() || absPath == "/")
        return;
    struct stat st;
    if (lstatPath(absPath, st) == 0) {
        if (S_ISLNK(st.st_mode))
            throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink: " + absPath);
        if (!S_ISDIR(st.st_mode))
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "not dir: " + absPath);
        return;
    }
    if (errno != ENOENT)
        throwErrno(errno, "lstat: " + absPath);
    std::string parent = parentRel(absPath);
    if (!parent.empty() && parent != absPath)
        mkdirPAbs(parent, mode);
    if (::mkdir(absPath.c_str(), mode) != 0 && errno != EEXIST)
        throwErrno(errno, "mkdir: " + absPath);
}

std::string realPathOrThrow(const std::string &path, ErrorCode code = ErrorCode::NotFound) {
    char *rp = ::realpath(path.c_str(), NULL);
    if (!rp) {
        int e = errno;
        if (e == ENOENT)
            throw OverlayError(code, e, "missing: " + path);
        throwErrno(e, "realpath: " + path);
    }
    std::string out(rp);
    ::free(rp);
    return out;
}

std::string lexicalAbsolutePath(const std::string &path) {
    std::string s = path;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    if (s.empty() || s[0] != '/') {
        std::string cwd = realPathOrThrow(".", ErrorCode::InvalidArgument);
        s = joinPath(cwd, s);
    }
    std::vector<std::string> stack;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find('/', start);
        std::string comp = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        if (comp.empty() || comp == ".") {
        } else if (comp == "..") {
            if (!stack.empty())
                stack.pop_back();
        } else {
            stack.push_back(comp);
        }
        if (pos == std::string::npos)
            break;
        start = pos + 1;
    }
    std::string out = "/";
    for (size_t i = 0; i < stack.size(); ++i)
        out = (i == 0) ? ("/" + stack[i]) : (out + "/" + stack[i]);
    return out;
}

/* Validate the overlay root path before creating any directory: reject a
 * symlink component, a root inside the lower layer, or a root that would
 * place the lower layer inside upper/meta. */
std::string preflightOverlayRoot(const std::string &rootDir, const std::string &lowerAbs) {
    if (rootDir.empty() || rootDir.find('\0') != std::string::npos)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "invalid root path");
    std::string abs = lexicalAbsolutePath(rootDir);
    if (abs == "/")
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "overlay root cannot be /");
    // Walk existing components with lstat so symlinks are rejected before any
    // mkdir happens.
    std::vector<std::string> comps = splitComponents(abs.substr(1));
    std::string existing = "/";
    std::string cur = "/";
    for (size_t i = 0; i < comps.size(); ++i) {
        std::string cand = joinPath(cur, comps[i]);
        struct stat st;
        if (lstatPath(cand, st) != 0) {
            if (errno != ENOENT)
                throwErrno(errno, "lstat root component: " + cand);
            break;
        }
        if (S_ISLNK(st.st_mode))
            throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink in overlay root path");
        if (!S_ISDIR(st.st_mode))
            throw OverlayError(ErrorCode::InvalidArgument, ENOTDIR, "overlay root ancestor not dir");
        existing = cand;
        cur = cand;
    }
    std::string canonical = realPathOrThrow(existing, ErrorCode::InvalidArgument);
    size_t existingCount = splitComponents(existing.substr(1)).size();
    for (size_t i = existingCount; i < comps.size(); ++i)
        canonical = joinPath(canonical, comps[i]);
    if (canonical == lowerAbs || startsWith(canonical, lowerAbs + "/"))
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "overlay root inside lower");
    std::string upper = joinPath(canonical, "upper");
    std::string meta = joinPath(canonical, "meta");
    if (isPathUnderOrEqual(upper, lowerAbs) || isPathUnderOrEqual(meta, lowerAbs))
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "lower inside overlay metadata");
    return canonical;
}

} // namespace

OverlayError::OverlayError(ErrorCode code, int sysErrno, const std::string &detail)
    : code_(code), sysErrno_(sysErrno), detail_(detail) {}

int errnoForCode(ErrorCode code) {
    switch (code) {
    case ErrorCode::Ok:
        return 0;
    case ErrorCode::NotFound:
        return ENOENT;
    case ErrorCode::AlreadyExists:
        return EEXIST;
    case ErrorCode::NotDirectory:
        return ENOTDIR;
    case ErrorCode::IsDirectory:
        return EISDIR;
    case ErrorCode::NotEmpty:
        return ENOTEMPTY;
    case ErrorCode::PermissionDenied:
        return EACCES;
    case ErrorCode::NoSpace:
        return ENOSPC;
    case ErrorCode::ReadOnly:
        return EROFS;
    case ErrorCode::PathEscape:
    case ErrorCode::SymlinkRejected:
        return EACCES;
    case ErrorCode::InvalidArgument:
        return EINVAL;
    case ErrorCode::IoError:
    case ErrorCode::RecoveryFailed:
    case ErrorCode::FaultInjected:
        return EIO;
    case ErrorCode::Conflict:
        return EBUSY;
    case ErrorCode::Unmanaged:
        return EROFS;
    case ErrorCode::Unsupported:
        return ENOTSUP;
    }
    return EIO;
}


// ---------------------------------------------------------------------------
// Metadata state
// ---------------------------------------------------------------------------

namespace {

struct MetaState {
    std::set<std::string> whiteouts;
    std::set<std::string> opaque;

    bool operator==(const MetaState &o) const {
        return whiteouts == o.whiteouts && opaque == o.opaque;
    }
    bool operator!=(const MetaState &o) const { return !(*this == o); }
};

bool parseStoredPath(const std::string &encoded, std::string &out) {
    std::string decoded;
    if (!percentDecode(encoded, decoded))
        return false;
    if (decoded.empty())
        return false;
    try {
        std::string norm = Overlay::normalizeRelative(decoded);
        if (norm != decoded)
            return false;
        out = norm;
        return true;
    } catch (const OverlayError &) {
        return false;
    }
}

std::string serializeState(const MetaState &st) {
    std::string out(kStateHeader);
    out += "\n";
    for (std::set<std::string>::const_iterator it = st.whiteouts.begin();
         it != st.whiteouts.end(); ++it) {
        out += "W ";
        out += percentEncode(*it);
        out += "\n";
    }
    for (std::set<std::string>::const_iterator it = st.opaque.begin();
         it != st.opaque.end(); ++it) {
        out += "O ";
        out += percentEncode(*it);
        out += "\n";
    }
    return out;
}

MetaState parseState(const std::string &data) {
    MetaState st;
    size_t pos = 0;
    bool first = true;
    while (pos <= data.size()) {
        size_t end = data.find('\n', pos);
        std::string line;
        if (end == std::string::npos) {
            line = data.substr(pos);
            pos = data.size() + 1;
        } else {
            line = data.substr(pos, end - pos);
            pos = end + 1;
        }
        if (first) {
            if (line != kStateHeader)
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid state header");
            first = false;
            continue;
        }
        if (line.empty())
            continue;
        if (line.size() < 3 || line[1] != ' ')
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid state line");
        char kind = line[0];
        if (kind != 'W' && kind != 'O')
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid state kind");
        std::string path;
        if (!parseStoredPath(line.substr(2), path))
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid state path");
        if (kind == 'W') {
            if (st.whiteouts.count(path))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "duplicate whiteout");
            st.whiteouts.insert(path);
        } else {
            if (st.opaque.count(path))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "duplicate opaque");
            st.opaque.insert(path);
        }
    }
    if (first)
        throw OverlayError(ErrorCode::RecoveryFailed, 0, "empty state file");
    for (std::set<std::string>::const_iterator it = st.whiteouts.begin();
         it != st.whiteouts.end(); ++it) {
        if (st.opaque.count(*it))
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "whiteout and opaque overlap");
    }
    return st;
}

struct JournalOp {
    enum Type { Put, Unlink, Rmdir, Rmtree, Mkdir, Meta };
    Type type;
    std::string a;
    std::string b;
    std::string digest; // <fnv1a64-hex>:<size> for Put and Meta
};

struct Journal {
    std::string txid;
    std::vector<JournalOp> ops;
};

std::string serializeJournal(const Journal &j) {
    std::string out(kJournalHeader);
    out += "\n";
    out += "txid ";
    out += j.txid;
    out += "\n";
    for (size_t i = 0; i < j.ops.size(); ++i) {
        const JournalOp &op = j.ops[i];
        out += "op ";
        switch (op.type) {
        case JournalOp::Put:
            out += "put ";
            out += op.a;
            out += " ";
            out += percentEncode(op.b);
            out += " ";
            out += op.digest;
            break;
        case JournalOp::Unlink:
            out += "unlink ";
            out += percentEncode(op.a);
            break;
        case JournalOp::Rmdir:
            out += "rmdir ";
            out += percentEncode(op.a);
            break;
        case JournalOp::Rmtree:
            out += "rmtree ";
            out += percentEncode(op.a);
            break;
        case JournalOp::Mkdir:
            out += "mkdir ";
            out += percentEncode(op.a);
            break;
        case JournalOp::Meta:
            out += "meta ";
            out += op.a;
            out += " ";
            out += op.digest;
            break;
        }
        out += "\n";
    }
    return out;
}

Journal parseJournal(const std::string &data) {
    Journal j;
    size_t pos = 0;
    bool first = true;
    bool haveTx = false;
    while (pos <= data.size()) {
        size_t end = data.find('\n', pos);
        std::string line;
        if (end == std::string::npos) {
            line = data.substr(pos);
            pos = data.size() + 1;
        } else {
            line = data.substr(pos, end - pos);
            pos = end + 1;
        }
        if (first) {
            if (line != kJournalHeader)
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal header");
            first = false;
            continue;
        }
        if (line.empty())
            continue;
        std::vector<std::string> parts;
        size_t s = 0;
        while (s <= line.size()) {
            size_t sp = line.find(' ', s);
            if (sp == std::string::npos) {
                parts.push_back(line.substr(s));
                break;
            }
            parts.push_back(line.substr(s, sp - s));
            s = sp + 1;
        }
        if (parts[0] == "txid") {
            if (parts.size() != 2 || !validTxId(parts[1]))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal txid");
            j.txid = parts[1];
            haveTx = true;
            continue;
        }
        if (parts[0] != "op" || parts.size() < 2)
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal line");
        if (parts[1] == "put") {
            if (parts.size() != 5 || !validStagedName(parts[2]) || !parseDigestToken(parts[4], NULL, NULL))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal put");
            JournalOp op;
            op.type = JournalOp::Put;
            op.a = parts[2];
            if (!parseStoredPath(parts[3], op.b))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal put path");
            op.digest = parts[4];
            j.ops.push_back(op);
        } else if (parts[1] == "unlink" || parts[1] == "rmdir" || parts[1] == "rmtree" ||
                   parts[1] == "mkdir") {
            if (parts.size() != 3)
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal path op");
            JournalOp op;
            if (parts[1] == "unlink")
                op.type = JournalOp::Unlink;
            else if (parts[1] == "rmdir")
                op.type = JournalOp::Rmdir;
            else if (parts[1] == "rmtree")
                op.type = JournalOp::Rmtree;
            else
                op.type = JournalOp::Mkdir;
            if (!parseStoredPath(parts[2], op.a))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal path");
            j.ops.push_back(op);
        } else if (parts[1] == "meta") {
            if (parts.size() != 4 || !validStagedName(parts[2]) ||
                !parseDigestToken(parts[3], NULL, NULL))
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid journal meta");
            JournalOp op;
            op.type = JournalOp::Meta;
            op.a = parts[2];
            op.digest = parts[3];
            j.ops.push_back(op);
        } else {
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "unknown journal op");
        }
    }
    if (first || !haveTx)
        throw OverlayError(ErrorCode::RecoveryFailed, 0, "incomplete journal");
    return j;
}

} // namespace

// ---------------------------------------------------------------------------
// Overlay::Impl
// ---------------------------------------------------------------------------

struct Overlay::Impl {
    std::string rootAbs;
    std::string lowerAbs;
    std::string upperAbs;
    std::string metaAbs;
    std::string txRootAbs;
    std::string tmpRootAbs;
    std::string stateAbs;
    std::string formatAbs;
    std::string journalAbs;
    std::string journalTmpAbs;

    MetaState state;
    bool failed = false;
    ErrorCode healthError = ErrorCode::Ok;
    std::string healthDetail;
    FaultHook *hook = NULL;
    std::recursive_mutex mtx;
    std::map<std::string, uint64_t> pathVersions;
    uint64_t globalGeneration = 0;

    struct VersionToken {
        uint64_t generation = 0;
        std::vector<std::pair<std::string, uint64_t> > entries;
    };

    static std::string versionKey(const std::string &rel) { return lowerAscii(rel); }

    uint64_t versionOf(const std::string &rel) const {
        std::map<std::string, uint64_t>::const_iterator it = pathVersions.find(versionKey(rel));
        return it == pathVersions.end() ? 0 : it->second;
    }

    void bumpVersion(const std::string &rel) {
        if (rel.empty())
            return;
        ++pathVersions[versionKey(rel)];
    }

    VersionToken captureVersionToken(const std::string &rel) const {
        VersionToken token;
        token.generation = globalGeneration;
        std::vector<std::string> comps = splitComponents(rel);
        std::string cur;
        for (size_t i = 0; i < comps.size(); ++i) {
            cur = joinPath(cur, comps[i]);
            token.entries.push_back(std::make_pair(versionKey(cur), versionOf(cur)));
        }
        return token;
    }

    bool versionTokenMatches(const VersionToken &token) const {
        // A completed recovery (including retryRecovery) may have replayed
        // committed deletes/renames/publishes without touching every path's
        // counter; invalidate every handle captured before that recovery.
        if (token.generation != globalGeneration)
            return false;
        for (size_t i = 0; i < token.entries.size(); ++i) {
            if (versionOf(token.entries[i].first) != token.entries[i].second)
                return false;
        }
        return true;
    }

    // ---- basic helpers ---------------------------------------------------

    std::string upperPath(const std::string &rel) const { return joinPath(upperAbs, rel); }
    std::string lowerPath(const std::string &rel) const { return joinPath(lowerAbs, rel); }

    int callFault(FaultPoint point, int opIndex, const std::string &rel) {
        if (!hook)
            return 0;
        return hook->onFault(point, opIndex, rel);
    }

    std::string redactDetail(const std::string &detail) const {
        // Health detail may be surfaced in host diagnostics; avoid leaking
        // absolute private overlay/lower paths while keeping the failure kind.
        std::string out = detail;
        const std::string *paths[] = {&metaAbs, &upperAbs, &lowerAbs, &rootAbs};
        const char *tokens[] = {"<meta>", "<upper>", "<lower>", "<root>"};
        for (int i = 0; i < 4; ++i) {
            const std::string &p = *paths[i];
            if (p.empty())
                continue;
            size_t pos = 0;
            while ((pos = out.find(p, pos)) != std::string::npos) {
                out.replace(pos, p.size(), tokens[i]);
                pos += strlen(tokens[i]);
            }
        }
        return out;
    }

    void markUnhealthy(const std::string &detail) {
        failed = true;
        healthError = ErrorCode::RecoveryFailed;
        healthDetail = redactDetail(detail);
    }

    void requireHealthy() {
        if (failed)
            throw OverlayError(ErrorCode::RecoveryFailed, EIO, healthDetail);
    }

    // ---- path resolution -------------------------------------------------

    struct Part {
        bool exists = false;
        bool isDir = false;
        bool notDir = false;
        int notDirAt = -1;
        std::string canonical;       // canonical rel path when exists
        std::vector<std::string> comps; // canonical existing components
    };

    Part resolveInBase(const std::string &baseAbs, const std::string &rel, bool allowCI) {
        Part res;
        std::vector<std::string> comps = splitComponents(rel);
        if (comps.empty()) {
            res.exists = true;
            res.isDir = true;
            return res;
        }
        std::string curRel;
        std::string curAbs = baseAbs;
        for (size_t i = 0; i < comps.size(); ++i) {
            const std::string &want = comps[i];
            std::string chosen = want;
            std::string candAbs = curAbs + "/" + chosen;
            struct stat st;
            int lr = lstatPath(candAbs, st);
            if (lr != 0) {
                if (errno != ENOENT)
                    throwErrno(errno, "lstat: " + candAbs);
                if (allowCI) {
                    std::vector<std::string> names;
                    bool dirExists = false;
                    listRawNames(curAbs, names, &dirExists);
                    if (dirExists) {
                        std::string wantLower = lowerAscii(want);
                        std::string found;
                        for (size_t n = 0; n < names.size(); ++n) {
                            if (lowerAscii(names[n]) == wantLower) {
                                found = names[n];
                                break; // names sorted, deterministic
                            }
                        }
                        if (!found.empty()) {
                            chosen = found;
                            candAbs = curAbs + "/" + chosen;
                            lr = lstatPath(candAbs, st);
                            if (lr != 0) {
                                if (errno == ENOENT) {
                                    res.notDir = false;
                                    return res;
                                }
                                throwErrno(errno, "lstat: " + candAbs);
                            }
                        }
                    }
                }
            }
            if (lr != 0) {
                // missing
                return res;
            }
            if (S_ISLNK(st.st_mode))
                throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink rejected: " + candAbs);
            bool isLast = (i + 1 == comps.size());
            if (!isLast && !S_ISDIR(st.st_mode)) {
                res.notDir = true;
                res.notDirAt = (int)i;
                return res;
            }
            res.comps.push_back(chosen);
            curRel = joinPath(curRel, chosen);
            curAbs = candAbs;
            if (isLast) {
                res.exists = true;
                res.isDir = S_ISDIR(st.st_mode);
                res.canonical = curRel;
            }
        }
        return res;
    }

    struct Resolved {
        bool exists = false;
        bool isDir = false;
        bool fromUpper = false;
        bool notDir = false;
        bool hidden = false;
        bool lowerBlocked = false;
        std::string upperRel;
        std::string lowerRel;
        std::string upperPrefix;
        std::string lowerPrefix;
    };

    static std::string joinPrefix(const std::vector<std::string> &comps, size_t count) {
        std::string out;
        for (size_t i = 0; i < count; ++i)
            out = joinPath(out, comps[i]);
        return out;
    }

    bool hiddenByWhiteout(const MetaState &st, const Part &lowerPart, bool *selfHit = NULL,
                          const std::string &requestedRel = std::string()) const {
        if (selfHit)
            *selfHit = false;
        for (size_t k = 1; k <= lowerPart.comps.size(); ++k) {
            std::string p = joinPrefix(lowerPart.comps, k);
            if (st.whiteouts.count(p)) {
                if (selfHit && k == lowerPart.comps.size())
                    *selfHit = true;
                return true;
            }
        }
        if (!requestedRel.empty()) {
            std::vector<std::string> comps = splitComponents(requestedRel);
            for (size_t k = 1; k <= comps.size(); ++k) {
                std::string p = joinPrefix(comps, k);
                if (st.whiteouts.count(p)) {
                    if (selfHit && k == comps.size())
                        *selfHit = true;
                    return true;
                }
            }
        }
        return false;
    }

    bool blockedByOpaque(const MetaState &st, const Part &upperPart,
                         bool includeSelf = true) const {
        size_t maxK = upperPart.comps.size();
        // An opaque upper directory itself is visible; only its descendants
        // (and the lower entries it masks) are blocked. Callers asking whether
        // a path itself is hidden pass includeSelf=false.
        if (!includeSelf && upperPart.exists && maxK > 0)
            --maxK;
        for (size_t k = 1; k <= maxK; ++k) {
            std::string p = joinPrefix(upperPart.comps, k);
            if (st.opaque.count(p))
                return true;
        }
        return false;
    }

    Resolved resolveMerged(const std::string &rel) {
        return resolveMergedWithState(rel, state);
    }

    Resolved resolveMergedWithState(const std::string &rel, const MetaState &st) {
        Resolved out;
        if (rel.empty()) {
            out.exists = true;
            out.isDir = true;
            out.fromUpper = true;
            return out;
        }
        Part up = resolveInBase(upperAbs, rel, true);
        Part lp = resolveInBase(lowerAbs, rel, true);
        out.upperPrefix = joinPrefix(up.comps, up.comps.size());
        out.lowerPrefix = joinPrefix(lp.comps, lp.comps.size());
        if (hiddenByWhiteout(st, lp, NULL, rel)) {
            out.hidden = true;
            return out;
        }
        out.lowerBlocked = blockedByOpaque(st, up);
        if (up.notDir) {
            out.notDir = true;
            return out;
        }
        if (up.exists) {
            out.exists = true;
            out.isDir = up.isDir;
            out.fromUpper = true;
            out.upperRel = up.canonical;
            if (lp.exists)
                out.lowerRel = lp.canonical;
            return out;
        }
        if (lp.notDir) {
            if (up.comps.size() < (size_t)(lp.notDirAt + 1)) {
                out.notDir = true;
                return out;
            }
        }
        if (out.lowerBlocked)
            return out;
        if (lp.exists) {
            out.exists = true;
            out.isDir = lp.isDir;
            out.fromUpper = false;
            out.lowerRel = lp.canonical;
            if (up.exists)
                out.upperRel = up.canonical;
            return out;
        }
        return out;
    }

    // Computes the canonical upper-layer relative path for rel without
    // creating anything. Existing upper components keep their actual on-disk
    // spelling (case-insensitive match), lower-only components use their
    // canonical lower spelling, and missing components use the requested
    // spelling. This matches what resolveUpperParentRel()/applyOp() create so
    // journal paths and metadata never disagree with the upper tree casing.
    std::string canonicalUpperRel(const std::string &rel) {
        std::vector<std::string> comps = splitComponents(rel);
        std::string out;
        std::string requestedPrefix;
        for (size_t i = 0; i < comps.size(); ++i) {
            requestedPrefix = joinPath(requestedPrefix, comps[i]);
            std::string chosen = comps[i];
            std::string candAbs = upperPath(joinPath(out, chosen));
            struct stat st;
            bool foundInUpper = false;
            if (lstatPath(candAbs, st) == 0) {
                foundInUpper = true;
            } else if (errno == ENOENT) {
                std::vector<std::string> names;
                bool dirExists = false;
                listRawNames(upperPath(out), names, &dirExists);
                if (dirExists) {
                    std::string wantLower = lowerAscii(chosen);
                    for (size_t n = 0; n < names.size(); ++n) {
                        if (lowerAscii(names[n]) == wantLower) {
                            chosen = names[n];
                            foundInUpper = true;
                            break;
                        }
                    }
                }
            } else {
                throwErrno(errno, "lstat: " + candAbs);
            }
            if (!foundInUpper) {
                Part lp = resolveInBase(lowerAbs, requestedPrefix, true);
                if (lp.exists && !lp.canonical.empty())
                    chosen = baseName(lp.canonical);
            } else {
                candAbs = upperPath(joinPath(out, chosen));
                if (lstatPath(candAbs, st) == 0 && S_ISLNK(st.st_mode))
                    throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink: " + candAbs);
            }
            out = joinPath(out, chosen);
        }
        return out;
    }

    // Resolves the parent directory of rel inside upper using the real
    // on-disk spelling of existing components. When create is true, missing
    // parent directories are created. Returns the canonical upper parent rel
    // (empty for the upper root). Throws NotFound when create is false and a
    // parent component is missing.
    std::string resolveUpperParentRel(const std::string &rel, bool create) {
        std::string parent = parentRel(rel);
        if (parent.empty())
            return std::string();
        std::vector<std::string> comps = splitComponents(parent);
        std::string curRel;
        for (size_t i = 0; i < comps.size(); ++i) {
            const std::string &want = comps[i];
            std::string chosen = want;
            std::string candRel = joinPath(curRel, chosen);
            std::string candAbs = upperPath(candRel);
            struct stat st;
            if (lstatPath(candAbs, st) != 0) {
                if (errno != ENOENT)
                    throwErrno(errno, "lstat: " + candAbs);
                // case-insensitive fallback among existing upper dirs
                std::vector<std::string> names;
                bool dirExists = false;
                listRawNames(upperPath(curRel), names, &dirExists);
                if (dirExists) {
                    std::string wantLower = lowerAscii(want);
                    for (size_t n = 0; n < names.size(); ++n) {
                        if (lowerAscii(names[n]) == wantLower) {
                            std::string tryRel = joinPath(curRel, names[n]);
                            std::string tryAbs = upperPath(tryRel);
                            struct stat trySt;
                            if (lstatPath(tryAbs, trySt) == 0) {
                                chosen = names[n];
                                candRel = tryRel;
                                candAbs = tryAbs;
                                st = trySt;
                            }
                            break;
                        }
                    }
                }
            }
            if (lstatPath(candAbs, st) != 0) {
                if (errno != ENOENT)
                    throwErrno(errno, "lstat: " + candAbs);
                if (!create)
                    throw OverlayError(ErrorCode::NotFound, ENOENT, "upper parent missing");
                if (::mkdir(candAbs.c_str(), 0755) != 0 && errno != EEXIST)
                    throwErrno(errno, "mkdir: " + candAbs);
                fsyncDir(upperPath(curRel));
                if (lstatPath(candAbs, st) != 0)
                    throwErrno(errno, "lstat: " + candAbs);
            }
            if (S_ISLNK(st.st_mode))
                throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "symlink: " + candAbs);
            if (!S_ISDIR(st.st_mode))
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "not dir: " + candAbs);
            curRel = candRel;
        }
        return curRel;
    }

    std::string ensureUpperParents(const std::string &rel) {
        return resolveUpperParentRel(rel, true);
    }

    void applyOp(const JournalOp &op, const std::string &txDirAbs) {
        switch (op.type) {
        case JournalOp::Put: {
            std::string stagedAbs = txDirAbs + "/" + op.a;
            std::string destRel = op.b;
            struct stat st;
            int lr = lstatPath(stagedAbs, st);
            if (lr == 0) {
                if (!S_ISREG(st.st_mode))
                    throw OverlayError(ErrorCode::IoError, EIO, "staged entry not regular");
                if (op.digest.empty())
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "put missing digest");
                uint64_t wantHash = 0, wantSize = 0;
                if (!parseDigestToken(op.digest, &wantHash, &wantSize))
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid put digest");
                std::string actual = digestForFileAbs(stagedAbs);
                uint64_t gotHash = 0, gotSize = 0;
                parseDigestToken(actual, &gotHash, &gotSize);
                if (gotHash != wantHash || gotSize != wantSize)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "staged put digest mismatch");
                std::string parentUpperRel = ensureUpperParents(destRel);
                std::string destAbs = upperPath(joinPath(parentUpperRel, baseName(destRel)));
                struct stat dst;
                if (lstatPath(destAbs, dst) == 0) {
                    if (S_ISDIR(dst.st_mode))
                        throw OverlayError(ErrorCode::IsDirectory, EISDIR, "put target dir");
                    if (S_ISLNK(dst.st_mode))
                        throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "put target symlink");
                }
                if (::rename(stagedAbs.c_str(), destAbs.c_str()) != 0)
                    throwErrno(errno, "rename staged: " + destAbs);
                fsyncDir(upperPath(parentUpperRel));
            } else if (errno == ENOENT) {
                // Idempotent replay: staged was already renamed into place (or
                // txDir was lost after apply). Verify the destination content
                // matches the digest recorded in the journal instead of blindly
                // accepting any existing file. Resolve the real parent spelling
                // so a journal path recorded with different case still finds
                // the file actually published in upper.
                std::string parentUpperRel;
                try {
                    parentUpperRel = resolveUpperParentRel(destRel, false);
                } catch (const OverlayError &e) {
                    if (e.code() == ErrorCode::NotFound)
                        throw OverlayError(ErrorCode::IoError, EIO,
                                           "replay put: staged and target missing");
                    throw;
                }
                std::string destAbs = upperPath(joinPath(parentUpperRel, baseName(destRel)));
                struct stat dst;
                if (lstatPath(destAbs, dst) != 0 || !S_ISREG(dst.st_mode))
                    throw OverlayError(ErrorCode::IoError, EIO, "replay put: staged and target missing");
                if (op.digest.empty())
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "replay put missing digest");
                uint64_t wantHash = 0, wantSize = 0;
                if (!parseDigestToken(op.digest, &wantHash, &wantSize))
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid put digest");
                std::string actual = digestForFileAbs(destAbs);
                uint64_t gotHash = 0, gotSize = 0;
                parseDigestToken(actual, &gotHash, &gotSize);
                if (gotHash != wantHash || gotSize != wantSize)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "replay put digest mismatch");
            } else {
                throwErrno(errno, "lstat staged: " + stagedAbs);
            }
            break;
        }
        case JournalOp::Unlink: {
            std::string destAbs = upperPath(op.a);
            struct stat st;
            if (lstatPath(destAbs, st) != 0) {
                if (errno == ENOENT)
                    break;
                throwErrno(errno, "lstat: " + destAbs);
            }
            if (S_ISLNK(st.st_mode))
                throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "unlink symlink");
            if (S_ISDIR(st.st_mode))
                throw OverlayError(ErrorCode::IsDirectory, EISDIR, "unlink dir");
            if (::unlink(destAbs.c_str()) != 0 && errno != ENOENT)
                throwErrno(errno, "unlink: " + destAbs);
            fsyncDir(upperPath(parentRel(op.a)));
            break;
        }
        case JournalOp::Rmdir: {
            std::string destAbs = upperPath(op.a);
            struct stat st;
            if (lstatPath(destAbs, st) != 0) {
                if (errno == ENOENT)
                    break;
                throwErrno(errno, "lstat: " + destAbs);
            }
            if (S_ISLNK(st.st_mode))
                throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "rmdir symlink");
            if (!S_ISDIR(st.st_mode))
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rmdir non-dir");
            if (::rmdir(destAbs.c_str()) != 0 && errno != ENOENT)
                throwErrno(errno, "rmdir: " + destAbs);
            fsyncDir(upperPath(parentRel(op.a)));
            break;
        }
        case JournalOp::Rmtree: {
            std::string destAbs = upperPath(op.a);
            struct stat st;
            if (lstatPath(destAbs, st) != 0) {
                if (errno == ENOENT)
                    break;
                throwErrno(errno, "lstat: " + destAbs);
            }
            removeTreeAbs(destAbs);
            fsyncDir(upperPath(parentRel(op.a)));
            break;
        }
        case JournalOp::Mkdir: {
            std::string destRel = op.a;
            std::string parentUpperRel = ensureUpperParents(destRel);
            std::string destAbs = upperPath(joinPath(parentUpperRel, baseName(destRel)));
            struct stat st;
            if (lstatPath(destAbs, st) == 0) {
                if (S_ISLNK(st.st_mode))
                    throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "mkdir symlink");
                if (!S_ISDIR(st.st_mode))
                    throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "mkdir target not dir");
                break;
            }
            if (errno != ENOENT)
                throwErrno(errno, "lstat: " + destAbs);
            if (::mkdir(destAbs.c_str(), 0755) != 0 && errno != EEXIST)
                throwErrno(errno, "mkdir: " + destAbs);
            fsyncDir(upperPath(parentUpperRel));
            break;
        }
        case JournalOp::Meta: {
            std::string stagedAbs = txDirAbs + "/" + op.a;
            struct stat st;
            if (lstatPath(stagedAbs, st) == 0) {
                if (!S_ISREG(st.st_mode))
                    throw OverlayError(ErrorCode::IoError, EIO, "staged meta not regular");
                if (op.digest.empty())
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "meta missing digest");
                std::string stagedData = readWholeFileAbs(stagedAbs);
                uint64_t wantHash = 0, wantSize = 0;
                if (!parseDigestToken(op.digest, &wantHash, &wantSize))
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid meta digest");
                uint64_t gotHash = 0, gotSize = 0;
                parseDigestToken(digestForData(stagedData), &gotHash, &gotSize);
                if (gotHash != wantHash || gotSize != wantSize)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "staged meta digest mismatch");
                parseState(stagedData);
                if (::rename(stagedAbs.c_str(), stateAbs.c_str()) != 0)
                    throwErrno(errno, "rename meta state");
                fsyncDir(metaAbs);
            } else if (errno == ENOENT) {
                // Idempotent replay: state was already installed (or txDir was
                // lost). The installed state must match the journal digest so a
                // lost staging directory cannot silently drop a deletion/rename
                // and resurrect lower files.
                if (!pathExists(stateAbs))
                    throw OverlayError(ErrorCode::IoError, EIO, "replay meta: state missing");
                std::string current = readWholeFileAbs(stateAbs);
                parseState(current);
                if (op.digest.empty())
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "replay meta missing digest");
                uint64_t wantHash = 0, wantSize = 0;
                if (!parseDigestToken(op.digest, &wantHash, &wantSize))
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "invalid meta digest");
                uint64_t gotHash = 0, gotSize = 0;
                parseDigestToken(digestForData(current), &gotHash, &gotSize);
                if (gotHash != wantHash || gotSize != wantSize)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "replay meta state mismatch");
            } else {
                throwErrno(errno, "lstat staged meta");
            }
            break;
        }
        }
    }

    void loadStateFile() {
        std::string data = readWholeFileAbs(stateAbs);
        state = parseState(data);
        validateState(state);
    }

    void parseStateFileRaw() {
        std::string data = readWholeFileAbs(stateAbs);
        state = parseState(data);
    }

    void validateState(const MetaState &st) {
        for (std::set<std::string>::const_iterator it = st.opaque.begin();
             it != st.opaque.end(); ++it) {
            std::string abs = upperPath(*it);
            struct stat sb;
            if (lstatPath(abs, sb) != 0 || S_ISLNK(sb.st_mode) || !S_ISDIR(sb.st_mode))
                throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                   "opaque directory missing in upper");
        }
    }

    void cleanupStaleLocked() {
        // Remove stale staging directories and temp files. Called only after
        // journal recovery succeeded.
        std::vector<std::string> names;
        bool exists = false;
        listRawNames(txRootAbs, names, &exists);
        for (size_t i = 0; i < names.size(); ++i)
            removeTreeAbs(txRootAbs + "/" + names[i]);
        if (exists)
            fsyncDir(txRootAbs);
        listRawNames(tmpRootAbs, names, &exists);
        for (size_t i = 0; i < names.size(); ++i)
            removeTreeAbs(tmpRootAbs + "/" + names[i]);
        if (exists)
            fsyncDir(tmpRootAbs);
    }

    // Read-only pre-validation of a committed journal before any operation is
    // applied. A journal whose staged/target digests cannot be satisfied (for
    // example because txDir or one staged file was lost) must fail closed
    // without letting an earlier Unlink/Rmtree/Rmdir op delete or modify
    // existing upper files.
    void prevalidateJournalLocked(const Journal &j, const std::string &txDirAbs) {
        for (size_t i = 0; i < j.ops.size(); ++i) {
            const JournalOp &op = j.ops[i];
            if (op.type == JournalOp::Put) {
                std::string stagedAbs = txDirAbs + "/" + op.a;
                struct stat st;
                if (lstatPath(stagedAbs, st) == 0) {
                    if (!S_ISREG(st.st_mode))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: staged put not regular");
                    if (op.digest.empty() || !parseDigestToken(op.digest, NULL, NULL))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: invalid put digest");
                    uint64_t wantHash = 0, wantSize = 0;
                    parseDigestToken(op.digest, &wantHash, &wantSize);
                    uint64_t gotHash = 0, gotSize = 0;
                    parseDigestToken(digestForFileAbs(stagedAbs), &gotHash, &gotSize);
                    if (gotHash != wantHash || gotSize != wantSize)
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: staged put digest mismatch");
                    // Earlier Mkdir ops may create the destination parent, so
                    // only inspect an already-resolvable destination parent.
                    std::string parentUpperRel;
                    bool haveParent = false;
                    try {
                        parentUpperRel = resolveUpperParentRel(op.b, false);
                        haveParent = true;
                    } catch (const OverlayError &e) {
                        if (e.code() != ErrorCode::NotFound)
                            throw;
                    }
                    if (haveParent) {
                        std::string destAbs =
                            upperPath(joinPath(parentUpperRel, baseName(op.b)));
                        struct stat dst;
                        if (lstatPath(destAbs, dst) == 0) {
                            if (S_ISDIR(dst.st_mode))
                                throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                                   "prevalidate: put target dir");
                            if (S_ISLNK(dst.st_mode))
                                throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                                   "prevalidate: put target symlink");
                        } else if (errno != ENOENT) {
                            throwErrno(errno, "lstat: " + destAbs);
                        }
                    }
                } else if (errno == ENOENT) {
                    std::string parentUpperRel;
                    try {
                        parentUpperRel = resolveUpperParentRel(op.b, false);
                    } catch (const OverlayError &e) {
                        if (e.code() == ErrorCode::NotFound)
                            throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                               "prevalidate: replay put target missing");
                        throw;
                    }
                    std::string destAbs =
                        upperPath(joinPath(parentUpperRel, baseName(op.b)));
                    struct stat dst;
                    if (lstatPath(destAbs, dst) != 0 || !S_ISREG(dst.st_mode))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: replay put target missing");
                    if (op.digest.empty() || !parseDigestToken(op.digest, NULL, NULL))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: invalid put digest");
                    uint64_t wantHash = 0, wantSize = 0;
                    parseDigestToken(op.digest, &wantHash, &wantSize);
                    uint64_t gotHash = 0, gotSize = 0;
                    parseDigestToken(digestForFileAbs(destAbs), &gotHash, &gotSize);
                    if (gotHash != wantHash || gotSize != wantSize)
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: replay put digest mismatch");
                } else {
                    throwErrno(errno, "lstat staged: " + stagedAbs);
                }
            } else if (op.type == JournalOp::Meta) {
                std::string stagedAbs = txDirAbs + "/" + op.a;
                struct stat st;
                if (lstatPath(stagedAbs, st) == 0) {
                    if (!S_ISREG(st.st_mode))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: staged meta not regular");
                    if (op.digest.empty() || !parseDigestToken(op.digest, NULL, NULL))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: invalid meta digest");
                    std::string stagedData = readWholeFileAbs(stagedAbs);
                    uint64_t wantHash = 0, wantSize = 0;
                    parseDigestToken(op.digest, &wantHash, &wantSize);
                    uint64_t gotHash = 0, gotSize = 0;
                    parseDigestToken(digestForData(stagedData), &gotHash, &gotSize);
                    if (gotHash != wantHash || gotSize != wantSize)
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: staged meta digest mismatch");
                    parseState(stagedData);
                } else if (errno == ENOENT) {
                    if (!pathExists(stateAbs))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: replay meta state missing");
                    std::string current = readWholeFileAbs(stateAbs);
                    parseState(current);
                    if (op.digest.empty() || !parseDigestToken(op.digest, NULL, NULL))
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: invalid meta digest");
                    uint64_t wantHash = 0, wantSize = 0;
                    parseDigestToken(op.digest, &wantHash, &wantSize);
                    uint64_t gotHash = 0, gotSize = 0;
                    parseDigestToken(digestForData(current), &gotHash, &gotSize);
                    if (gotHash != wantHash || gotSize != wantSize)
                        throw OverlayError(ErrorCode::RecoveryFailed, 0,
                                           "prevalidate: replay meta digest mismatch");
                } else {
                    throwErrno(errno, "lstat staged meta: " + stagedAbs);
                }
            }
        }
    }

    void recoverJournalLocked() {
        // Stale temporary journal file is ignored and removed.
        struct stat st;
        if (lstatPath(journalTmpAbs, st) == 0) {
            if (::unlink(journalTmpAbs.c_str()) != 0 && errno != ENOENT)
                throwErrno(errno, "unlink stale journal tmp");
        }
        if (lstatPath(journalAbs, st) != 0) {
            if (errno == ENOENT) {
                cleanupStaleLocked();
                return;
            }
            throwErrno(errno, "lstat journal");
        }
        if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode))
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "journal not regular");
        std::string data = readWholeFileAbs(journalAbs);
        Journal j = parseJournal(data);
        std::string txDirAbs = txRootAbs + "/" + j.txid;
        prevalidateJournalLocked(j, txDirAbs);
        for (size_t i = 0; i < j.ops.size(); ++i) {
            const JournalOp &op = j.ops[i];
            std::string hookPath = (op.type == JournalOp::Put) ? op.b : op.a;
            int rv = callFault(FaultPoint::RecoveryBeforeOp, (int)i, hookPath);
            if (rv != 0) {
                if (rv == kFaultCrash)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "crash injected during recovery");
                throw OverlayError(ErrorCode::RecoveryFailed, rv, "recovery fault injected");
            }
            applyOp(op, txDirAbs);
            rv = callFault(FaultPoint::RecoveryAfterOp, (int)i, hookPath);
            if (rv != 0) {
                if (rv == kFaultCrash)
                    throw OverlayError(ErrorCode::RecoveryFailed, 0, "crash injected during recovery");
                throw OverlayError(ErrorCode::RecoveryFailed, rv, "recovery fault injected");
            }
        }
        int rv = callFault(FaultPoint::RecoveryBeforeJournalRemove, (int)j.ops.size(), std::string());
        if (rv != 0) {
            if (rv == kFaultCrash)
                throw OverlayError(ErrorCode::RecoveryFailed, 0, "crash injected during recovery");
            throw OverlayError(ErrorCode::RecoveryFailed, rv, "recovery fault injected");
        }
        if (pathExists(txDirAbs))
            removeTreeAbs(txDirAbs);
        if (::unlink(journalAbs.c_str()) != 0 && errno != ENOENT)
            throwErrno(errno, "unlink journal");
        fsyncDir(metaAbs);
        cleanupStaleLocked();
    }

    void recoverLocked() {
        failed = false;
        healthError = ErrorCode::Ok;
        healthDetail.clear();
        try {
            // Parse the old state without validating opaque directories yet: a
            // committed journal may delete/rename an opaque directory before its
            // Meta operation is replayed. Validate only the final state.
            parseStateFileRaw();
            recoverJournalLocked();
            loadStateFile();
            // Recovery may have replayed committed mutations (delete/rename/
            // publish) without bumping individual path counters; invalidate
            // every VersionToken captured before this recovery so stale open
            // handles cannot resurrect deleted files or overwrite recovered
            // content.
            ++globalGeneration;
        } catch (const OverlayError &e) {
            failed = true;
            healthError = ErrorCode::RecoveryFailed;
            healthDetail = redactDetail(e.detail());
        } catch (const SimulatedCrash &) {
            failed = true;
            healthError = ErrorCode::RecoveryFailed;
            healthDetail = "simulated crash during recovery";
        } catch (const std::exception &e) {
            failed = true;
            healthError = ErrorCode::RecoveryFailed;
            healthDetail = redactDetail(e.what());
        }
    }

    // ---- transaction -----------------------------------------------------

    struct Transaction {
        Impl *o;
        std::string txid;
        std::string txDirAbs;
        std::vector<JournalOp> ops;
        MetaState newState;
        bool metaChanged = false;
        int stageCounter = 0;
        bool committed = false;
        bool finalized = false;
        bool crashed = false;

        explicit Transaction(Impl *owner) : o(owner) {
            txid = makeUniqueName("tx");
            txDirAbs = o->txRootAbs + "/" + txid;
            if (::mkdir(txDirAbs.c_str(), 0755) != 0)
                throwErrno(errno, "mkdir tx dir");
            try {
                fsyncDir(o->txRootAbs);
            } catch (...) {
                try {
                    ::rmdir(txDirAbs.c_str());
                } catch (...) {
                }
                throw;
            }
        }

        ~Transaction() {
            if (!committed && !finalized && !crashed) {
                try {
                    if (pathExists(txDirAbs)) {
                        removeTreeAbs(txDirAbs);
                        fsyncDir(o->txRootAbs);
                    }
                } catch (...) {
                }
            }
        }

        std::string stagedName() {
            char buf[32];
            snprintf(buf, sizeof(buf), "f%d", stageCounter++);
            return std::string(buf);
        }

        std::string stageBytes(const std::string &relPath, const std::string &data,
                               const std::string &name = std::string()) {
            std::string staged = name.empty() ? stagedName() : name;
            std::string abs = txDirAbs + "/" + staged;
            size_t chunkLimit = o->hook ? o->hook->maxWriteChunk(FaultPoint::StageWrite, 0, relPath) : 0;
            int fd = ::open(abs.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd < 0)
                throwErrno(errno, "create staged file");
            bool keepForCrash = false;
            try {
                size_t half = data.size() / 2;
                if (half > 0)
                    writeAllFd(fd, data.data(), half, chunkLimit);
                int rv = o->callFault(FaultPoint::StageWrite, 0, relPath);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        keepForCrash = true;
                        crashed = true;
                        ::close(fd);
                        throw SimulatedCrash();
                    }
                    ::close(fd);
                    ::unlink(abs.c_str());
                    throw OverlayError(errnoToCode(rv), rv, "stage write fault");
                }
                if (data.size() > half)
                    writeAllFd(fd, data.data() + half, data.size() - half, chunkLimit);
                rv = o->callFault(FaultPoint::StageFsync, 0, relPath);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        keepForCrash = true;
                        crashed = true;
                        ::close(fd);
                        throw SimulatedCrash();
                    }
                    ::close(fd);
                    ::unlink(abs.c_str());
                    throw OverlayError(errnoToCode(rv), rv, "stage fsync fault");
                }
                if (::fsync(fd) != 0) {
                    int e = errno;
                    ::close(fd);
                    ::unlink(abs.c_str());
                    throwErrno(e, "fsync staged");
                }
                ::close(fd);
                fd = -1;
            } catch (...) {
                if (fd >= 0)
                    ::close(fd);
                if (!keepForCrash)
                    ::unlink(abs.c_str());
                throw;
            }
            std::string digest = digestForData(data);
            if (name.empty()) {
                JournalOp op;
                op.type = JournalOp::Put;
                op.a = staged;
                op.b = relPath;
                op.digest = digest;
                ops.push_back(op);
            }
            return digest;
        }

        void stageFile(const std::string &relPath, const std::string &srcAbs, bool allowHardlink) {
            std::string staged = stagedName();
            std::string abs = txDirAbs + "/" + staged;
            if (allowHardlink) {
                if (::link(srcAbs.c_str(), abs.c_str()) == 0) {
                    int rv = o->callFault(FaultPoint::StageFsync, 0, relPath);
                    if (rv != 0) {
                        if (rv == kFaultCrash) {
                            crashed = true;
                            throw SimulatedCrash();
                        }
                        ::unlink(abs.c_str());
                        throw OverlayError(errnoToCode(rv), rv, "stage fsync fault");
                    }
                    int fd = ::open(abs.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
                    if (fd < 0) {
                        int e = errno;
                        ::unlink(abs.c_str());
                        throwErrno(e, "open staged hardlink");
                    }
                    if (::fsync(fd) != 0) {
                        int e = errno;
                        ::close(fd);
                        ::unlink(abs.c_str());
                        throwErrno(e, "fsync staged hardlink");
                    }
                    ::close(fd);
                    std::string digest;
                    try {
                        digest = digestForFileAbs(abs);
                    } catch (...) {
                        ::unlink(abs.c_str());
                        throw;
                    }
                    JournalOp op;
                    op.type = JournalOp::Put;
                    op.a = staged;
                    op.b = relPath;
                    op.digest = digest;
                    ops.push_back(op);
                    return;
                }
                // fall through to copy when hardlink is not possible
            }
            int srcFd = ::open(srcAbs.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
            if (srcFd < 0)
                throwErrno(errno, "open source for staging");
            int dstFd = ::open(abs.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (dstFd < 0) {
                int e = errno;
                ::close(srcFd);
                throwErrno(e, "create staged copy");
            }
            bool keepForCrash = false;
            uint64_t hash = 1469598103934665603ULL;
            uint64_t total = 0;
            size_t chunkLimit = o->hook ? o->hook->maxWriteChunk(FaultPoint::StageWrite, 0, relPath) : 0;
            try {
                bool hookCalled = false;
                char buf[65536];
                while (true) {
                    ssize_t n = ::read(srcFd, buf, sizeof(buf));
                    if (n < 0) {
                        if (errno == EINTR)
                            continue;
                        throwErrno(errno, "read source");
                    }
                    if (n == 0)
                        break;
                    hash = fnv1aUpdate(hash, buf, (size_t)n);
                    total += (uint64_t)n;
                    writeAllFd(dstFd, buf, (size_t)n, chunkLimit);
                    if (!hookCalled) {
                        hookCalled = true;
                        int rv = o->callFault(FaultPoint::StageWrite, 0, relPath);
                        if (rv != 0) {
                            if (rv == kFaultCrash) {
                                keepForCrash = true;
                                crashed = true;
                                throw SimulatedCrash();
                            }
                            throw OverlayError(errnoToCode(rv), rv, "stage write fault");
                        }
                    }
                }
                if (!hookCalled) {
                    int rv = o->callFault(FaultPoint::StageWrite, 0, relPath);
                    if (rv != 0) {
                        if (rv == kFaultCrash) {
                            keepForCrash = true;
                            crashed = true;
                            throw SimulatedCrash();
                        }
                        throw OverlayError(errnoToCode(rv), rv, "stage write fault");
                    }
                }
                int rv = o->callFault(FaultPoint::StageFsync, 0, relPath);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        keepForCrash = true;
                        crashed = true;
                        throw SimulatedCrash();
                    }
                    throw OverlayError(errnoToCode(rv), rv, "stage fsync fault");
                }
                if (::fsync(dstFd) != 0)
                    throwErrno(errno, "fsync staged copy");
                ::close(srcFd);
                srcFd = -1;
                ::close(dstFd);
                dstFd = -1;
            } catch (...) {
                if (srcFd >= 0)
                    ::close(srcFd);
                if (dstFd >= 0)
                    ::close(dstFd);
                if (!keepForCrash)
                    ::unlink(abs.c_str());
                throw;
            }
            char digestBuf[64];
            snprintf(digestBuf, sizeof(digestBuf), "%016llx:%llu", (unsigned long long)hash,
                     (unsigned long long)total);
            JournalOp op;
            op.type = JournalOp::Put;
            op.a = staged;
            op.b = relPath;
            op.digest = digestBuf;
            ops.push_back(op);
        }

        void addUnlink(const std::string &rel) {
            JournalOp op;
            op.type = JournalOp::Unlink;
            op.a = rel;
            ops.push_back(op);
        }
        void addRmdir(const std::string &rel) {
            JournalOp op;
            op.type = JournalOp::Rmdir;
            op.a = rel;
            ops.push_back(op);
        }
        void addRmtree(const std::string &rel) {
            JournalOp op;
            op.type = JournalOp::Rmtree;
            op.a = rel;
            ops.push_back(op);
        }
        void addMkdir(const std::string &rel) {
            JournalOp op;
            op.type = JournalOp::Mkdir;
            op.a = rel;
            ops.push_back(op);
        }
        void setMeta(const MetaState &ns) {
            if (ns != o->state) {
                newState = ns;
                metaChanged = true;
            }
        }

        void commit() {
            if (metaChanged) {
                std::string stateData = serializeState(newState);
                std::string stateDigest = stageBytes(std::string(), stateData, "state");
                // stageBytes with explicit name doesn't add a Put op; add Meta.
                JournalOp op;
                op.type = JournalOp::Meta;
                op.a = "state";
                op.digest = stateDigest;
                ops.push_back(op);
            }
            fsyncDir(txDirAbs);
            fsyncDir(o->txRootAbs);
            fsyncDir(o->rootAbs);
            int rv = o->callFault(FaultPoint::BeforeJournalCommit, 0, std::string());
            if (rv != 0) {
                if (rv == kFaultCrash) {
                    crashed = true;
                    throw SimulatedCrash();
                }
                throw OverlayError(errnoToCode(rv), rv, "before journal commit fault");
            }
            Journal j;
            j.txid = txid;
            j.ops = ops;
            std::string journalData = serializeJournal(j);
            writeWholeFileFsyncAbs(o->journalTmpAbs, journalData, 0600);
            if (::rename(o->journalTmpAbs.c_str(), o->journalAbs.c_str()) != 0)
                throwErrno(errno, "rename journal");
            // The rename is the commit point: keep txDir even if a later fsync
            // or apply step fails so recovery can replay the journal.
            committed = true;
            rv = o->callFault(FaultPoint::CommitFsync, 0, std::string());
            if (rv != 0) {
                if (rv == kFaultCrash) {
                    crashed = true;
                    throw SimulatedCrash();
                }
                o->markUnhealthy("commit fsync fault");
                throw OverlayError(ErrorCode::RecoveryFailed, rv, "commit fsync fault");
            }
            try {
                fsyncDir(o->metaAbs);
            } catch (const OverlayError &) {
                o->markUnhealthy("commit fsync failed");
                throw;
            }
            rv = o->callFault(FaultPoint::AfterJournalCommit, 0, std::string());
            if (rv != 0) {
                if (rv == kFaultCrash) {
                    crashed = true;
                    throw SimulatedCrash();
                }
                o->markUnhealthy("fault after journal commit");
                throw OverlayError(ErrorCode::RecoveryFailed, rv, "fault after journal commit");
            }
            for (size_t i = 0; i < ops.size(); ++i) {
                const JournalOp &op = ops[i];
                std::string hookPath = (op.type == JournalOp::Put) ? op.b : op.a;
                rv = o->callFault(FaultPoint::BeforeApplyOp, (int)i, hookPath);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        crashed = true;
                        throw SimulatedCrash();
                    }
                    o->markUnhealthy("fault before apply op");
                    throw OverlayError(ErrorCode::RecoveryFailed, rv, "fault before apply op");
                }
                try {
                    o->applyOp(op, txDirAbs);
                } catch (const OverlayError &e) {
                    o->markUnhealthy("apply op failed: " + e.detail());
                    throw;
                }
                rv = o->callFault(FaultPoint::AfterApplyOp, (int)i, hookPath);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        crashed = true;
                        throw SimulatedCrash();
                    }
                    o->markUnhealthy("fault after apply op");
                    throw OverlayError(ErrorCode::RecoveryFailed, rv, "fault after apply op");
                }
            }
            rv = o->callFault(FaultPoint::BeforeJournalRemove, (int)ops.size(), std::string());
            if (rv != 0) {
                if (rv == kFaultCrash) {
                    crashed = true;
                    throw SimulatedCrash();
                }
                o->markUnhealthy("fault before journal remove");
                throw OverlayError(ErrorCode::RecoveryFailed, rv, "fault before journal remove");
            }
            try {
                if (pathExists(txDirAbs)) {
                    removeTreeAbs(txDirAbs);
                    fsyncDir(o->txRootAbs);
                }
                if (::unlink(o->journalAbs.c_str()) != 0 && errno != ENOENT)
                    throwErrno(errno, "unlink journal");
                fsyncDir(o->metaAbs);
            } catch (const OverlayError &e) {
                o->markUnhealthy("journal cleanup failed: " + e.detail());
                throw;
            }
            finalized = true;
            if (metaChanged)
                o->state = newState;
        }
    };

    // ---- metadata helpers ------------------------------------------------

    static void eraseWhiteoutsUnder(MetaState &st, const std::string &prefix, bool includeSelf) {
        if (prefix.empty())
            return;
        std::vector<std::string> toErase;
        for (std::set<std::string>::const_iterator it = st.whiteouts.begin();
             it != st.whiteouts.end(); ++it) {
            if ((includeSelf && *it == prefix) || isStrictlyUnder(prefix, *it))
                toErase.push_back(*it);
        }
        for (size_t i = 0; i < toErase.size(); ++i)
            st.whiteouts.erase(toErase[i]);
    }

    static void eraseOpaqueUnder(MetaState &st, const std::string &prefix, bool includeSelf) {
        if (prefix.empty())
            return;
        std::vector<std::string> toErase;
        for (std::set<std::string>::const_iterator it = st.opaque.begin();
             it != st.opaque.end(); ++it) {
            if ((includeSelf && *it == prefix) || isStrictlyUnder(prefix, *it))
                toErase.push_back(*it);
        }
        for (size_t i = 0; i < toErase.size(); ++i)
            st.opaque.erase(toErase[i]);
    }

    // ---- read / query ----------------------------------------------------

    /* Uses readdir's d_type when the filesystem provides it (FUSE storage on
     * Android does), falling back to lstat only for DT_UNKNOWN entries. This
     * avoids one stat syscall per directory entry during path cache creation. */
    static bool entryIsVisible(const RawEntry &entry, const std::string &childAbs,
                               bool &isDir) {
        isDir = false;
#if defined(DT_UNKNOWN) && defined(DT_DIR) && defined(DT_REG) && defined(DT_LNK)
        if (entry.dtype == DT_DIR) {
            isDir = true;
            return true;
        }
        if (entry.dtype == DT_REG)
            return true;
        if (entry.dtype == DT_LNK)
            return false;
#endif
        struct stat st;
        if (lstatPath(childAbs, st) != 0)
            return false;
        if (S_ISLNK(st.st_mode))
            return false;
        isDir = S_ISDIR(st.st_mode);
        return true;
    }

    std::vector<DirEntry> listDirLocked(const std::string &rel, const Resolved &r) {
        std::vector<DirEntry> out;
        std::map<std::string, DirEntry> merged;
        std::string upperDirRel;
        std::string lowerDirRel;
        bool haveUpper = false;
        bool haveLower = false;
        if (rel.empty()) {
            haveUpper = true;
            haveLower = true;
            upperDirRel = "";
            lowerDirRel = "";
        } else {
            if (r.fromUpper && r.isDir) {
                haveUpper = true;
                upperDirRel = r.upperRel;
            }
            if (!r.lowerBlocked) {
                Part lp = resolveInBase(lowerAbs, rel, true);
                if (lp.exists && lp.isDir) {
                    haveLower = true;
                    lowerDirRel = lp.canonical;
                }
            }
        }
        if (haveUpper) {
            std::vector<RawEntry> names;
            bool exists = false;
            listRawEntries(upperPath(upperDirRel), names, &exists);
            if (exists) {
                for (size_t i = 0; i < names.size(); ++i) {
                    std::string childAbs = upperPath(joinPath(upperDirRel, names[i].name));
                    bool isDir = false;
                    if (!entryIsVisible(names[i], childAbs, isDir))
                        continue;
                    DirEntry e;
                    e.name = names[i].name;
                    e.isDirectory = isDir;
                    e.fromUpper = true;
                    merged[lowerAscii(names[i].name)] = e;
                }
            }
        }
        if (haveLower) {
            std::vector<RawEntry> names;
            bool exists = false;
            listRawEntries(lowerPath(lowerDirRel), names, &exists);
            if (exists) {
                for (size_t i = 0; i < names.size(); ++i) {
                    std::string key = lowerAscii(names[i].name);
                    if (merged.count(key))
                        continue;
                    std::string childRel = joinPath(lowerDirRel, names[i].name);
                    if (state.whiteouts.count(childRel))
                        continue;
                    std::string childAbs = lowerPath(childRel);
                    bool isDir = false;
                    if (!entryIsVisible(names[i], childAbs, isDir))
                        continue;
                    DirEntry e;
                    e.name = names[i].name;
                    e.isDirectory = isDir;
                    e.fromUpper = false;
                    merged[key] = e;
                }
            }
        }
        for (std::map<std::string, DirEntry>::const_iterator it = merged.begin();
             it != merged.end(); ++it) {
            out.push_back(it->second);
        }
        return out;
    }

    // ---- directory operation helpers ------------------------------------

    struct CreateDirPlan {
        std::vector<std::string> mkdirs; // in parent-to-child order
        MetaState newState;
    };

    // Creates a directory at rel (or path chain when parents=true).
    void makeDirLocked(const std::string &rel, bool parents) {
        if (rel.empty())
            throw OverlayError(ErrorCode::AlreadyExists, EEXIST, "mkdir root");
        std::vector<std::string> comps = splitComponents(rel);
        if (!parents && comps.size() > 1) {
            std::string parent = parentRel(rel);
            Resolved pr = resolveMerged(parent);
            if (!pr.exists) {
                if (pr.notDir)
                    throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "parent not dir");
                throw OverlayError(ErrorCode::NotFound, ENOENT, "parent missing");
            }
            if (!pr.isDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "parent not dir");
        }
        // Walk existing prefix.
        std::string existingPrefix; // canonical upper rel for the existing parent
        size_t existingCount = 0;
        std::string requestedPrefix;
        for (size_t i = 0; i < comps.size(); ++i) {
            requestedPrefix = joinPath(requestedPrefix, comps[i]);
            Resolved r = resolveMerged(requestedPrefix);
            if (i + 1 == comps.size()) {
                if (r.exists)
                    throw OverlayError(ErrorCode::AlreadyExists, EEXIST, "mkdir target exists");
                if (r.notDir)
                    throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "mkdir ancestor not dir");
                // Continue below with target creation.
                break;
            }
            if (!r.exists) {
                if (!parents) {
                    throw OverlayError(ErrorCode::NotFound, ENOENT, "mkdir parent missing");
                }
                break;
            }
            if (!r.isDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "mkdir ancestor not dir");
            existingPrefix = canonicalUpperRel(requestedPrefix);
            existingCount = i + 1;
        }
        // If parents=false and existingCount < comps.size()-1, parent missing.
        if (!parents && existingCount + 1 < comps.size())
            throw OverlayError(ErrorCode::NotFound, ENOENT, "mkdir parent missing");

        Transaction tx(this);
        MetaState ns = state;
        std::string currentUpper = existingPrefix;
        std::vector<std::string> createdDirs;
        for (size_t i = existingCount; i < comps.size(); ++i) {
            std::string requestedRel;
            for (size_t k = 0; k <= i; ++k)
                requestedRel = joinPath(requestedRel, comps[k]);
            Part lp = resolveInBase(lowerAbs, requestedRel, true);
            std::string targetUpper;
            if (lp.exists) {
                // Keep the canonical upper parent spelling while mirroring the
                // lower directory's canonical name.
                targetUpper = joinPath(currentUpper, baseName(lp.canonical));
            } else {
                targetUpper = joinPath(currentUpper, comps[i]);
            }
            if (lp.exists) {
                // If the lower path was hidden by a whiteout, clear it and make
                // the recreated directory opaque so old children stay hidden.
                bool whiteoutSelf = false;
                hiddenByWhiteout(ns, lp, &whiteoutSelf);
                if (whiteoutSelf) {
                    ns.whiteouts.erase(lp.canonical);
                    ns.opaque.insert(targetUpper);
                }
            }
            tx.addMkdir(targetUpper);
            createdDirs.push_back(targetUpper);
            currentUpper = targetUpper;
        }
        tx.setMeta(ns);
        tx.commit();
        bumpVersion(rel);
        for (size_t i = 0; i < createdDirs.size(); ++i)
            bumpVersion(createdDirs[i]);
    }

    void removeFileLocked(const std::string &rel) {
        if (rel.empty())
            throw OverlayError(ErrorCode::IsDirectory, EISDIR, "remove root");
        Resolved r = resolveMerged(rel);
        if (!r.exists) {
            if (r.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "unlink ancestor not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "unlink missing");
        }
        if (r.isDir)
            throw OverlayError(ErrorCode::IsDirectory, EISDIR, "unlink dir");
        Part lp = resolveInBase(lowerAbs, rel, true);
        Transaction tx(this);
        if (r.fromUpper)
            tx.addUnlink(r.upperRel);
        MetaState ns = state;
        if (lp.exists) {
            ns.whiteouts.insert(lp.canonical);
            eraseWhiteoutsUnder(ns, lp.canonical, false);
            eraseOpaqueUnder(ns, lp.canonical, true);
        }
        tx.setMeta(ns);
        tx.commit();
        bumpVersion(rel);
        if (!r.upperRel.empty())
            bumpVersion(r.upperRel);
        if (!r.lowerRel.empty())
            bumpVersion(r.lowerRel);
        if (lp.exists)
            bumpVersion(lp.canonical);
    }

    // True when a directory has any entry that would make rmdir/replacement
    // fail or leave a stale non-replaceable entry (notably symlinks, which are
    // not exposed in the merged listing).
    bool hasUnreplaceableDirEntries(const std::string &rel, const Resolved &r) {
        std::vector<DirEntry> entries = listDirLocked(rel, r);
        if (!entries.empty())
            return true;
        if (r.fromUpper && r.isDir) {
            std::vector<std::string> names;
            bool exists = false;
            listRawNames(upperPath(r.upperRel), names, &exists);
            if (exists && !names.empty())
                return true;
        }
        if (!r.lowerBlocked) {
            Part lp = resolveInBase(lowerAbs, rel, true);
            if (lp.exists && lp.isDir) {
                std::vector<std::string> names;
                bool exists = false;
                listRawNames(lowerPath(lp.canonical), names, &exists);
                if (exists) {
                    for (size_t i = 0; i < names.size(); ++i) {
                        std::string childRel = joinPath(lp.canonical, names[i]);
                        if (state.whiteouts.count(childRel))
                            continue;
                        struct stat st;
                        if (lstatPath(lowerPath(childRel), st) == 0 && S_ISLNK(st.st_mode))
                            return true;
                    }
                }
            }
        }
        return false;
    }

    void removeDirLocked(const std::string &rel) {
        if (rel.empty())
            throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rmdir root");
        Resolved r = resolveMerged(rel);
        if (!r.exists) {
            if (r.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rmdir ancestor not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "rmdir missing");
        }
        if (!r.isDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rmdir non-dir");
        if (hasUnreplaceableDirEntries(rel, r))
            throw OverlayError(ErrorCode::NotEmpty, ENOTEMPTY, "rmdir non-empty");
        Part lp = resolveInBase(lowerAbs, rel, true);
        Transaction tx(this);
        MetaState ns = state;
        std::string upperRel = r.fromUpper ? r.upperRel : std::string();
        if (!upperRel.empty())
            tx.addRmdir(upperRel);
        if (lp.exists) {
            ns.whiteouts.insert(lp.canonical);
            eraseWhiteoutsUnder(ns, lp.canonical, false);
        }
        if (!upperRel.empty())
            eraseOpaqueUnder(ns, upperRel, true);
        tx.setMeta(ns);
        tx.commit();
        bumpVersion(rel);
        if (!r.upperRel.empty())
            bumpVersion(r.upperRel);
        if (!r.lowerRel.empty())
            bumpVersion(r.lowerRel);
        if (lp.exists)
            bumpVersion(lp.canonical);
    }

    void removeAllLocked(const std::string &rel) {
        if (rel.empty())
            throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "remove root");
        Resolved r = resolveMerged(rel);
        if (!r.exists) {
            if (r.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "remove ancestor not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "remove missing");
        }
        Part lp = resolveInBase(lowerAbs, rel, true);
        Transaction tx(this);
        MetaState ns = state;
        std::string upperRel = r.fromUpper ? r.upperRel : std::string();
        if (!upperRel.empty()) {
            if (r.isDir)
                tx.addRmtree(upperRel);
            else
                tx.addUnlink(upperRel);
            eraseOpaqueUnder(ns, upperRel, true);
        }
        if (lp.exists) {
            ns.whiteouts.insert(lp.canonical);
            eraseWhiteoutsUnder(ns, lp.canonical, false);
        }
        tx.setMeta(ns);
        tx.commit();
        bumpVersion(rel);
        if (!r.upperRel.empty())
            bumpVersion(r.upperRel);
        if (!r.lowerRel.empty())
            bumpVersion(r.lowerRel);
        if (lp.exists)
            bumpVersion(lp.canonical);
    }

    struct DirCollectItem {
        bool isDir;
        std::string insideRel;
        bool fromUpper;
        std::string backingRel;
    };

    void collectSubtree(const std::string &srcRel, const std::string &inside,
                        std::vector<DirCollectItem> &out) {
        std::vector<DirEntry> entries = listDirLocked(srcRel, resolveMerged(srcRel));
        for (size_t i = 0; i < entries.size(); ++i) {
            const DirEntry &e = entries[i];
            std::string childRel = joinPath(srcRel, e.name);
            std::string childInside = joinPath(inside, e.name);
            Resolved cr = resolveMerged(childRel);
            if (!cr.exists)
                continue;
            DirCollectItem item;
            item.isDir = cr.isDir;
            item.insideRel = childInside;
            if (cr.isDir) {
                item.fromUpper = cr.fromUpper;
                item.backingRel = cr.fromUpper ? cr.upperRel : cr.lowerRel;
                out.push_back(item);
                collectSubtree(childRel, childInside, out);
            } else {
                item.fromUpper = cr.fromUpper;
                item.backingRel = cr.fromUpper ? cr.upperRel : cr.lowerRel;
                out.push_back(item);
            }
        }
    }

    void renameLocked(const std::string &fromRel, const std::string &toRel) {
        if (fromRel.empty() || toRel.empty())
            throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rename root");
        Resolved src = resolveMerged(fromRel);
        if (!src.exists) {
            if (src.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rename source ancestor not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "rename source missing");
        }
        std::string dstParent = parentRel(toRel);
        Resolved dstParentRes = resolveMerged(dstParent);
        if (!dstParentRes.exists) {
            if (dstParentRes.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rename dst parent not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "rename dst parent missing");
        }
        if (!dstParentRes.isDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rename dst parent not dir");
        Resolved dst = resolveMerged(toRel);
        if (dst.notDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rename dst ancestor not dir");

        // Same visible entry (including case-only rename under CI semantics) is a no-op.
        if (dst.exists) {
            if (src.fromUpper && dst.fromUpper && src.upperRel == dst.upperRel)
                return;
            if (!src.fromUpper && !dst.fromUpper && src.lowerRel == dst.lowerRel)
                return;
        } else if (!src.fromUpper) {
            Part dstLower = resolveInBase(lowerAbs, toRel, true);
            if (dstLower.exists && dstLower.canonical == src.lowerRel)
                return;
        }

        // Destination inside source directory is invalid.
        if (src.isDir) {
            std::string srcUpper = src.fromUpper ? src.upperRel : std::string();
            std::string srcLower = src.fromUpper ? std::string() : src.lowerRel;
            if (!srcUpper.empty() && isStrictlyUnder(srcUpper, toRel))
                throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rename into subdir");
            if (!srcLower.empty() && isStrictlyUnder(srcLower, toRel))
                throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rename into subdir");
            if (dst.exists) {
                if (!dst.isDir)
                    throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "rename dir over file");
                if (hasUnreplaceableDirEntries(toRel, dst))
                    throw OverlayError(ErrorCode::NotEmpty, ENOTEMPTY, "rename dir over non-empty dir");
            }
        } else {
            if (dst.exists && dst.isDir)
                throw OverlayError(ErrorCode::IsDirectory, EISDIR, "rename file over dir");
        }

        Part srcLowerPart = resolveInBase(lowerAbs, fromRel, true);
        Part dstLowerPart = resolveInBase(lowerAbs, toRel, true);
        std::string srcUpperRel = src.fromUpper ? src.upperRel : std::string();
        std::string srcLowerRel = srcLowerPart.exists ? srcLowerPart.canonical : std::string();
        std::string dstLowerRel = dstLowerPart.exists ? dstLowerPart.canonical : std::string();
        // Resolve the destination against the real upper parent spelling so
        // journal Mkdir/Put paths, opaque metadata and the directory actually
        // created by applyOp all agree even when the request uses different
        // case than an existing upper ancestor.
        std::string dstUpperRel = canonicalUpperRel(toRel);
        if (src.isDir) {
            if (!srcUpperRel.empty() && isPathUnderOrEqual(srcUpperRel, dstUpperRel))
                throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rename into subdir");
            if (!srcLowerRel.empty() && isPathUnderOrEqual(srcLowerRel, dstUpperRel))
                throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "rename into subdir");
        }

        MetaState ns = state;
        // Source hiding.
        if (!srcLowerRel.empty())
            ns.whiteouts.insert(srcLowerRel);
        if (!srcUpperRel.empty())
            eraseOpaqueUnder(ns, srcUpperRel, true);
        if (!srcLowerRel.empty())
            eraseWhiteoutsUnder(ns, srcLowerRel, false);
        // Destination replacement.
        if (!dstLowerRel.empty()) {
            ns.whiteouts.erase(dstLowerRel);
            eraseWhiteoutsUnder(ns, dstLowerRel, false);
        }
        ns.whiteouts.erase(toRel);
        ns.whiteouts.erase(dstUpperRel);
        if (src.isDir) {
            eraseOpaqueUnder(ns, dstUpperRel, true);
            ns.opaque.insert(dstUpperRel);
        } else {
            eraseOpaqueUnder(ns, dstUpperRel, true);
        }

        Transaction tx(this);
        if (src.isDir) {
            tx.addMkdir(dstUpperRel);
            std::vector<DirCollectItem> items;
            collectSubtree(fromRel, std::string(), items);
            for (size_t i = 0; i < items.size(); ++i) {
                const DirCollectItem &it = items[i];
                std::string target = joinPath(dstUpperRel, it.insideRel);
                if (it.isDir) {
                    tx.addMkdir(target);
                } else if (it.fromUpper) {
                    tx.stageFile(target, upperPath(it.backingRel), true);
                } else {
                    tx.stageFile(target, lowerPath(it.backingRel), false);
                }
            }
            if (!srcUpperRel.empty())
                tx.addRmtree(srcUpperRel);
        } else {
            if (src.fromUpper) {
                tx.stageFile(dstUpperRel, upperPath(srcUpperRel), true);
                tx.addUnlink(srcUpperRel);
            } else {
                tx.stageFile(dstUpperRel, lowerPath(srcLowerRel), false);
            }
        }
        tx.setMeta(ns);
        tx.commit();
        bumpVersion(fromRel);
        bumpVersion(toRel);
        if (!srcUpperRel.empty())
            bumpVersion(srcUpperRel);
        if (!srcLowerRel.empty())
            bumpVersion(srcLowerRel);
        if (!dstLowerRel.empty())
            bumpVersion(dstLowerRel);
        if (!dstUpperRel.empty())
            bumpVersion(dstUpperRel);
    }

    // ---- read-only handle helper ----------------------------------------

    std::string allocateTempLocked(const char *prefix) {
        return tmpRootAbs + "/" + makeUniqueName(prefix);
    }
};

// ---------------------------------------------------------------------------
// OverlayFile::Impl
// ---------------------------------------------------------------------------

struct OverlayFile::Impl {
    std::shared_ptr<Overlay::Impl> owner;
    std::string path;        // requested normalized relative path
    std::string targetRel;   // upper rel path where published
    std::string lowerTarget; // canonical lower rel path (for whiteout clearing)
    int flags = 0;
    bool readOnly = false;
    bool readable = false;
    bool writable = false;
    bool append = false;
    bool dirty = false;
    bool closed = false;
    bool failed = false;
    OverlayError storedError = OverlayError(ErrorCode::Ok, 0, std::string());
    int fd = -1;         // readOnly backing fd, or temp fd once materialized
    int backFd = -1;     // lazy write handle: backing read fd before copy-up
    std::string tempAbs; // meta/tmp/...
    bool tempAlive = false;
    bool materialized = false;
    bool existing = false;
    bool existingFromUpper = false;
    std::string existingBacking;
    uint64_t initialSize = 0;
    bool wantTruncate = false;
    Overlay::Impl::VersionToken versionToken;
    uint64_t pos = 0;

    void setFailure(ErrorCode code, int sysErrno, const std::string &detail) {
        failed = true;
        storedError = OverlayError(code, sysErrno, detail);
    }

    void discardTempLocked() {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
        if (backFd >= 0) {
            ::close(backFd);
            backFd = -1;
        }
        if (tempAlive && !tempAbs.empty()) {
            ::unlink(tempAbs.c_str());
            tempAlive = false;
        }
        materialized = false;
    }

    void verifyVersionLocked() {
        if (!owner->versionTokenMatches(versionToken)) {
            discardTempLocked();
            setFailure(ErrorCode::Conflict, EBUSY, "path changed while handle open");
            throw storedError;
        }
    }

    uint64_t currentSizeLocked() {
        if (readOnly) {
            if (fd < 0)
                throw OverlayError(ErrorCode::InvalidArgument, EBADF, "closed fd");
            struct stat st;
            if (::fstat(fd, &st) != 0)
                throwErrno(errno, "fstat handle");
            return (uint64_t)st.st_size;
        }
        if (materialized && fd >= 0) {
            struct stat st;
            if (::fstat(fd, &st) != 0)
                throwErrno(errno, "fstat handle");
            return (uint64_t)st.st_size;
        }
        if (wantTruncate)
            return 0;
        if (existing)
            return initialSize;
        return 0;
    }

    // Copies existing content into the temp fd. bytesToCopy is a prefix limit
    // (used by shrinking truncate); callHookOnEmpty preserves the original
    // StageWrite fault behavior for empty existing files.
    void copyExistingIntoFdLocked(uint64_t bytesToCopy, bool callHookOnEmpty) {
        size_t chunkLimit = owner->hook ? owner->hook->maxWriteChunk(FaultPoint::StageWrite, 0, path) : 0;
        bool hookCalled = false;
        bool ownSrcFd = false;
        int srcFd = backFd;
        if (srcFd < 0) {
            srcFd = ::open(existingBacking.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
            if (srcFd < 0)
                throwErrno(errno, "open existing for copy");
            ownSrcFd = true;
        }
        bool keepForCrash = false;
        try {
            char buf[65536];
            uint64_t copied = 0;
            while (copied < bytesToCopy) {
                size_t want = sizeof(buf);
                if (bytesToCopy - copied < (uint64_t)want)
                    want = (size_t)(bytesToCopy - copied);
                ssize_t n = ::pread(srcFd, buf, want, (off_t)copied);
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    throwErrno(errno, "read existing");
                }
                if (n == 0)
                    break;
                pwriteAllFd(fd, buf, (size_t)n, copied, chunkLimit);
                copied += (uint64_t)n;
                if (!hookCalled) {
                    hookCalled = true;
                    int rv = owner->callFault(FaultPoint::StageWrite, 0, path);
                    if (rv != 0) {
                        if (rv == kFaultCrash) {
                            keepForCrash = true;
                            throw SimulatedCrash();
                        }
                        throw OverlayError(errnoToCode(rv), rv, "copy write fault");
                    }
                }
            }
            if (!hookCalled && callHookOnEmpty) {
                int rv = owner->callFault(FaultPoint::StageWrite, 0, path);
                if (rv != 0) {
                    if (rv == kFaultCrash) {
                        keepForCrash = true;
                        throw SimulatedCrash();
                    }
                    throw OverlayError(errnoToCode(rv), rv, "copy write fault");
                }
            }
        } catch (...) {
            if (ownSrcFd && srcFd >= 0)
                ::close(srcFd);
            if (!keepForCrash) {
                // Keep temp file cleanup to the caller's discard path.
            }
            throw;
        }
        if (ownSrcFd && srcFd >= 0)
            ::close(srcFd);
    }

    void materializeLocked(bool copyExisting, uint64_t copyLimit) {
        if (materialized)
            return;
        owner->requireHealthy();
        verifyVersionLocked();
        if (tempAbs.empty())
            tempAbs = owner->allocateTempLocked("h");
        int tfd = ::open(tempAbs.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (tfd < 0) {
            int e = errno;
            setFailure(errnoToCode(e), e, "create temp file");
            throw storedError;
        }
        fd = tfd;
        tempAlive = true;
        materialized = true;
        try {
            if (copyExisting && existing && initialSize > 0 && copyLimit > 0) {
                uint64_t toCopy = initialSize < copyLimit ? initialSize : copyLimit;
                copyExistingIntoFdLocked(toCopy, false);
            }
        } catch (const SimulatedCrash &) {
            // Leave the partial temp file for recovery cleanup.
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
            tempAlive = false;
            materialized = false;
            throw;
        } catch (...) {
            discardTempLocked();
            throw;
        }
        if (backFd >= 0) {
            ::close(backFd);
            backFd = -1;
        }
    }

    void publishLocked() {
        std::lock_guard<std::recursive_mutex> lock(owner->mtx);
        owner->requireHealthy();
        verifyVersionLocked();
        if (!materialized)
            materializeLocked(existing && !wantTruncate, UINT64_MAX);
        int rv = owner->callFault(FaultPoint::StageFsync, 0, path);
        if (rv != 0) {
            if (rv == kFaultCrash) {
                if (fd >= 0) {
                    ::close(fd);
                    fd = -1;
                }
                materialized = false;
                // Leave temp file for recovery cleanup.
                throw SimulatedCrash();
            }
            discardTempLocked();
            throw OverlayError(errnoToCode(rv), rv, "publish fsync fault");
        }
        if (::fsync(fd) != 0) {
            int e = errno;
            discardTempLocked();
            throwErrno(e, "fsync handle");
        }
        ::close(fd);
        fd = -1;
        materialized = false;

        std::string digest;
        try {
            digest = digestForFileAbs(tempAbs);
        } catch (...) {
            discardTempLocked();
            throw;
        }

        Overlay::Impl::Transaction tx(owner.get());
        std::string stagedName = "f0";
        std::string stagedAbs = tx.txDirAbs + "/" + stagedName;
        if (::rename(tempAbs.c_str(), stagedAbs.c_str()) != 0) {
            int e = errno;
            ::unlink(tempAbs.c_str());
            tempAlive = false;
            throwErrno(e, "move temp into tx");
        }
        tempAlive = false;
        fsyncDir(tx.txDirAbs);
        fsyncDir(owner->tmpRootAbs);
        JournalOp op;
        op.type = JournalOp::Put;
        op.a = stagedName;
        op.b = targetRel;
        op.digest = digest;
        tx.ops.push_back(op);

        MetaState ns = owner->state;
        if (!lowerTarget.empty())
            ns.whiteouts.erase(lowerTarget);
        ns.whiteouts.erase(path);
        ns.whiteouts.erase(targetRel);
        tx.setMeta(ns);
        tx.commit();
        owner->bumpVersion(targetRel);
        if (path != targetRel)
            owner->bumpVersion(path);
        if (!lowerTarget.empty() && lowerTarget != targetRel)
            owner->bumpVersion(lowerTarget);
    }

    void closeLocked() {
        std::lock_guard<std::recursive_mutex> lock(owner->mtx);
        if (closed)
            return;
        closed = true;
        if (readOnly) {
            if (fd >= 0) {
                ::close(fd);
                fd = -1;
            }
            return;
        }
        if (owner->failed) {
            discardTempLocked();
            throw OverlayError(ErrorCode::RecoveryFailed, EIO, owner->healthDetail);
        }
        if (failed) {
            discardTempLocked();
            throw storedError;
        }
        if (!dirty) {
            discardTempLocked();
            return;
        }
        try {
            publishLocked();
        } catch (const SimulatedCrash &) {
            throw;
        } catch (...) {
            discardTempLocked();
            throw;
        }
    }
};

OverlayFile::OverlayFile(std::unique_ptr<Impl> impl) : p_(std::move(impl)) {}

OverlayFile::~OverlayFile() {
    if (!p_)
        return;
    if (!p_->closed) {
        try {
            p_->closeLocked();
        } catch (...) {
            if (p_->backFd >= 0) {
                ::close(p_->backFd);
                p_->backFd = -1;
            }
            if (!p_->tempAlive && p_->fd >= 0) {
                ::close(p_->fd);
                p_->fd = -1;
            }
        }
    }
}

size_t OverlayFile::read(char *buf, size_t len) {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "read closed");
    if (!p_->readable)
        throw OverlayError(ErrorCode::PermissionDenied, EBADF, "not readable");
    if (p_->failed)
        throw p_->storedError;
    if (len == 0)
        return 0;
    int srcFd = -1;
    if (p_->readOnly && p_->fd >= 0)
        srcFd = p_->fd;
    else if (p_->materialized && p_->fd >= 0)
        srcFd = p_->fd;
    else if (p_->backFd >= 0)
        srcFd = p_->backFd;
    else if (p_->wantTruncate || !p_->existing)
        return 0;
    else
        throw OverlayError(ErrorCode::IoError, EIO, "no backing file for read");
    ssize_t n;
    do {
        n = ::pread(srcFd, buf, len, (off_t)p_->pos);
    } while (n < 0 && errno == EINTR);
    if (n < 0)
        throwErrno(errno, "pread handle");
    p_->pos += (uint64_t)n;
    return (size_t)n;
}

void OverlayFile::write(const char *data, size_t len) {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "write closed");
    if (!p_->writable)
        throw OverlayError(ErrorCode::PermissionDenied, EBADF, "not writable");
    if (p_->failed)
        throw p_->storedError;
    if (p_->owner->failed) {
        p_->setFailure(ErrorCode::RecoveryFailed, EIO, p_->owner->healthDetail);
        throw p_->storedError;
    }
    if (len == 0)
        return;
    try {
        p_->verifyVersionLocked();
        if (!p_->materialized)
            p_->materializeLocked(p_->existing && !p_->wantTruncate, UINT64_MAX);
        if (p_->append)
            p_->pos = p_->currentSizeLocked();
        size_t chunkLimit = p_->owner->hook
                                ? p_->owner->hook->maxWriteChunk(FaultPoint::StageWrite, 0, p_->path)
                                : 0;
        size_t off = 0;
        while (off < len) {
            size_t want = len - off;
            if (chunkLimit > 0 && want > chunkLimit)
                want = chunkLimit;
            ssize_t n = ::pwrite(p_->fd, data + off, want, (off_t)p_->pos);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                int e = errno;
                p_->setFailure(errnoToCode(e), e, "pwrite handle");
                throw p_->storedError;
            }
            if (n == 0) {
                p_->setFailure(ErrorCode::IoError, EIO, "pwrite returned 0");
                throw p_->storedError;
            }
            p_->pos += (uint64_t)n;
            off += (size_t)n;
        }
        p_->dirty = true;
    } catch (const SimulatedCrash &) {
        throw;
    } catch (const OverlayError &e) {
        if (!p_->failed)
            p_->setFailure(e.code(), e.sysErrno(), e.detail());
        throw p_->storedError;
    }
}

uint64_t OverlayFile::seek(int64_t offset, int whence) {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "seek closed");
    uint64_t base = 0;
    if (whence == SEEK_SET) {
        base = 0;
    } else if (whence == SEEK_CUR) {
        base = p_->pos;
    } else if (whence == SEEK_END) {
        base = p_->currentSizeLocked();
    } else {
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "bad whence");
    }
    if (offset < 0 && (uint64_t)(-offset) > base)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "negative seek");
    p_->pos = (uint64_t)((int64_t)base + offset);
    return p_->pos;
}

uint64_t OverlayFile::tell() const {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    return p_->pos;
}

void OverlayFile::truncate(uint64_t size) {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "truncate closed");
    if (!p_->writable)
        throw OverlayError(ErrorCode::PermissionDenied, EBADF, "not writable");
    if (p_->failed)
        throw p_->storedError;
    if (p_->owner->failed) {
        p_->setFailure(ErrorCode::RecoveryFailed, EIO, p_->owner->healthDetail);
        throw p_->storedError;
    }
    try {
        p_->verifyVersionLocked();
        uint64_t cur = p_->currentSizeLocked();
        if (cur == size)
            return;
        if (!p_->materialized) {
            bool copyExisting = p_->existing && !p_->wantTruncate && size > 0;
            uint64_t limit = size < p_->initialSize ? size : UINT64_MAX;
            p_->materializeLocked(copyExisting, limit);
        }
        if (::ftruncate(p_->fd, (off_t)size) != 0) {
            int e = errno;
            p_->setFailure(errnoToCode(e), e, "ftruncate handle");
            throw p_->storedError;
        }
        p_->dirty = true;
    } catch (const SimulatedCrash &) {
        throw;
    } catch (const OverlayError &e) {
        if (!p_->failed)
            p_->setFailure(e.code(), e.sysErrno(), e.detail());
        throw p_->storedError;
    }
}

void OverlayFile::flush() {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "flush closed");
    if (p_->readOnly)
        return;
    if (p_->failed)
        throw p_->storedError;
    if (p_->owner->failed) {
        p_->setFailure(ErrorCode::RecoveryFailed, EIO, p_->owner->healthDetail);
        throw p_->storedError;
    }
    if (!p_->materialized)
        return;
    int rv = p_->owner->callFault(FaultPoint::StageFsync, 0, p_->path);
    if (rv != 0) {
        if (rv == kFaultCrash) {
            if (p_->fd >= 0) {
                ::close(p_->fd);
                p_->fd = -1;
            }
            p_->materialized = false;
            throw SimulatedCrash();
        }
        p_->setFailure(errnoToCode(rv), rv, "flush fault");
        throw p_->storedError;
    }
    if (::fsync(p_->fd) != 0) {
        int e = errno;
        p_->setFailure(errnoToCode(e), e, "fsync flush");
        throw p_->storedError;
    }
}

void OverlayFile::close() {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    p_->closeLocked();
}

bool OverlayFile::closed() const {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    return p_->closed;
}

uint64_t OverlayFile::size() const {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    if (p_->closed)
        throw OverlayError(ErrorCode::InvalidArgument, EBADF, "size closed");
    return p_->currentSizeLocked();
}

bool OverlayFile::readable() const {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    return p_->readable;
}

bool OverlayFile::writable() const {
    std::lock_guard<std::recursive_mutex> lock(p_->owner->mtx);
    return p_->writable;
}

const std::string &OverlayFile::path() const { return p_->path; }

// ---------------------------------------------------------------------------
// Overlay
// ---------------------------------------------------------------------------

std::string Overlay::normalizeRelative(const std::string &input) {
    if (input.find('\0') != std::string::npos)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "NUL in path");
    if (input.size() > kMaxPathLen)
        throw OverlayError(ErrorCode::InvalidArgument, ENAMETOOLONG, "path too long");
    std::string s = input;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    if (!s.empty() && s[0] == '/')
        throw OverlayError(ErrorCode::PathEscape, EACCES, "absolute path");
    if (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':')
        throw OverlayError(ErrorCode::PathEscape, EACCES, "drive path");
    std::vector<std::string> stack;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find('/', start);
        std::string comp = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        if (comp.empty() || comp == ".") {
            // skip
        } else if (comp == "..") {
            if (stack.empty())
                throw OverlayError(ErrorCode::PathEscape, EACCES, "path escapes root");
            stack.pop_back();
        } else {
            if (comp.size() > kMaxComponentLen)
                throw OverlayError(ErrorCode::InvalidArgument, ENAMETOOLONG, "component too long");
            stack.push_back(comp);
        }
        if (pos == std::string::npos)
            break;
        start = pos + 1;
    }
    std::string out;
    for (size_t i = 0; i < stack.size(); ++i)
        out = joinPath(out, stack[i]);
    if (out.size() > kMaxPathLen)
        throw OverlayError(ErrorCode::InvalidArgument, ENAMETOOLONG, "path too long");
    return out;
}

Overlay::Overlay(const std::string &rootDir, const std::string &lowerDir) : p_(new Impl()) {
    if (lowerDir.empty())
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "lower directory required");
    if (rootDir.empty())
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "root directory required");
    p_->lowerAbs = realPathOrThrow(lowerDir, ErrorCode::NotFound);
    struct stat lst;
    if (lstatPath(p_->lowerAbs, lst) != 0 || !S_ISDIR(lst.st_mode))
        throw OverlayError(ErrorCode::InvalidArgument, ENOTDIR, "lower not dir");

    // Validate the root path before creating anything: never create directories
    // inside the read-only lower layer or follow a symlink escape.
    std::string canonicalRoot = preflightOverlayRoot(rootDir, p_->lowerAbs);
    mkdirPAbs(rootDir, 0755);
    p_->rootAbs = realPathOrThrow(rootDir, ErrorCode::NotFound);
    if (p_->rootAbs == p_->lowerAbs || startsWith(p_->rootAbs, p_->lowerAbs + "/"))
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "root inside lower");
    if (p_->rootAbs != canonicalRoot) {
        // A race changed the path between preflight and mkdir; re-validate.
        std::string checked = preflightOverlayRoot(rootDir, p_->lowerAbs);
        if (checked != p_->rootAbs)
            throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "overlay root changed during setup");
    }

    p_->upperAbs = joinPath(p_->rootAbs, "upper");
    p_->metaAbs = joinPath(p_->rootAbs, "meta");
    p_->txRootAbs = joinPath(p_->metaAbs, "tx");
    p_->tmpRootAbs = joinPath(p_->metaAbs, "tmp");
    p_->stateAbs = joinPath(p_->metaAbs, "state");
    p_->formatAbs = joinPath(p_->metaAbs, "format");
    p_->journalAbs = joinPath(p_->metaAbs, "journal");
    p_->journalTmpAbs = joinPath(p_->metaAbs, "journal.tmp");

    if (isPathUnderOrEqual(p_->upperAbs, p_->lowerAbs) ||
        isPathUnderOrEqual(p_->metaAbs, p_->lowerAbs))
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "lower inside overlay metadata");

    mkdirOne(p_->upperAbs, 0755);
    mkdirOne(p_->metaAbs, 0755);
    mkdirOne(p_->txRootAbs, 0755);
    mkdirOne(p_->tmpRootAbs, 0755);
    fsyncDir(p_->rootAbs);
    fsyncDir(p_->metaAbs);
    fsyncDir(p_->txRootAbs);
    fsyncDir(p_->tmpRootAbs);

    // Format/state initialization is atomic and commits the format marker last:
    // a crash before the format rename leaves an uncommitted root that can be
    // rebuilt when upper/tx/tmp are empty.
    struct stat fst;
    bool formatExists = false;
    bool formatValid = false;
    std::string formatData;
    if (lstatPath(p_->formatAbs, fst) == 0) {
        if (S_ISLNK(fst.st_mode) || !S_ISREG(fst.st_mode)) {
            p_->markUnhealthy("invalid format marker");
            return;
        }
        formatExists = true;
        formatData = readWholeFileAbs(p_->formatAbs);
        while (!formatData.empty() &&
               (formatData[formatData.size() - 1] == '\n' || formatData[formatData.size() - 1] == '\r'))
            formatData.erase(formatData.size() - 1);
        formatValid = (formatData == kFormatHeader);
    } else if (errno != ENOENT) {
        throwErrno(errno, "lstat format");
    }

    if (!formatValid) {
        std::vector<std::string> upNames;
        bool upExists = false;
        listRawNames(p_->upperAbs, upNames, &upExists);
        std::vector<std::string> txNames;
        bool txExists = false;
        listRawNames(p_->txRootAbs, txNames, &txExists);
        std::vector<std::string> tmpNames;
        bool tmpExists = false;
        listRawNames(p_->tmpRootAbs, tmpNames, &tmpExists);
        bool journalDirty = pathExists(p_->journalAbs) || pathExists(p_->journalTmpAbs);
        bool safeEmpty = upNames.empty() && txNames.empty() && tmpNames.empty() && !journalDirty;
        bool stateHasData = false;
        if (safeEmpty && pathExists(p_->stateAbs)) {
            try {
                MetaState old = parseState(readWholeFileAbs(p_->stateAbs));
                stateHasData = !old.whiteouts.empty() || !old.opaque.empty();
            } catch (const OverlayError &) {
                // Truncated leftovers from an interrupted first init are
                // replaceable while upper/tx/tmp are empty and no journal exists.
                stateHasData = false;
            }
        }
        if (!safeEmpty || stateHasData) {
            p_->markUnhealthy(formatExists ? "unsupported overlay format"
                                           : "overlay root has data but no format marker");
            return;
        }
        writeAtomicFileFsyncAbs(p_->stateAbs, serializeState(MetaState()), 0600);
        writeAtomicFileFsyncAbs(p_->formatAbs, std::string(kFormatHeader) + "\n", 0600);
        fsyncDir(p_->metaAbs);
    } else {
        if (!pathExists(p_->stateAbs)) {
            p_->markUnhealthy("state file missing");
            return;
        }
    }

    p_->recoverLocked();
}

Overlay::~Overlay() {}

bool Overlay::healthy() const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    return !p_->failed;
}

ErrorCode Overlay::healthError() const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    return p_->healthError;
}

std::string Overlay::healthDetail() const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    return p_->healthDetail;
}

bool Overlay::retryRecovery() {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    if (!p_->failed)
        return true;
    try {
        struct stat fst;
        if (lstatPath(p_->formatAbs, fst) != 0 || S_ISLNK(fst.st_mode) || !S_ISREG(fst.st_mode))
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "format missing");
        std::string fmt = readWholeFileAbs(p_->formatAbs);
        while (!fmt.empty() && (fmt[fmt.size() - 1] == '\n' || fmt[fmt.size() - 1] == '\r'))
            fmt.erase(fmt.size() - 1);
        if (fmt != kFormatHeader)
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "bad format");
        if (!pathExists(p_->stateAbs))
            throw OverlayError(ErrorCode::RecoveryFailed, 0, "state missing");
    } catch (const OverlayError &e) {
        p_->failed = true;
        p_->healthError = ErrorCode::RecoveryFailed;
        p_->healthDetail = p_->redactDetail(e.detail());
        return false;
    }
    p_->recoverLocked();
    return !p_->failed;
}

std::string Overlay::resolvePath(const std::string &input) const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    if (input.find('\0') != std::string::npos)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "NUL in path");
    std::string s = input;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    bool absolute = (!s.empty() && s[0] == '/') ||
                    (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':');
    if (!absolute)
        return normalizeRelative(s);
    if (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':') {
        // Windows-style absolute path is never managed on Android/Linux.
        throw OverlayError(ErrorCode::Unmanaged, EROFS, "unmanaged drive path");
    }
    // Lexically normalize the absolute path.
    std::vector<std::string> stack;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find('/', start);
        std::string comp = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        if (comp.empty() || comp == ".") {
        } else if (comp == "..") {
            if (!stack.empty())
                stack.pop_back();
        } else {
            stack.push_back(comp);
        }
        if (pos == std::string::npos)
            break;
        start = pos + 1;
    }
    std::string norm = "/";
    for (size_t i = 0; i < stack.size(); ++i)
        norm = (i == 0) ? ("/" + stack[i]) : (norm + "/" + stack[i]);
    const std::string &lower = p_->lowerAbs;
    const std::string &upper = p_->upperAbs;
    if (norm == lower)
        return std::string();
    if (startsWith(norm, lower + "/"))
        return normalizeRelative(norm.substr(lower.size() + 1));
    if (norm == upper)
        return std::string();
    if (startsWith(norm, upper + "/"))
        return normalizeRelative(norm.substr(upper.size() + 1));
    throw OverlayError(ErrorCode::Unmanaged, EROFS, "path outside overlay");
}

bool Overlay::isInternalPath(const std::string &input) const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    if (input.empty() || input.find('\0') != std::string::npos)
        return false;
    std::string s = input;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    bool absolute = (!s.empty() && s[0] == '/') ||
                    (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':');
    if (!absolute)
        return false;
    if (s.size() >= 2 && std::isalpha((unsigned char)s[0]) && s[1] == ':')
        return false;
    std::string norm;
    try {
        norm = lexicalAbsolutePath(s);
    } catch (...) {
        return false;
    }
    const std::string &lower = p_->lowerAbs;
    const std::string &upper = p_->upperAbs;
    const std::string &root = p_->rootAbs;
    if (norm == lower || startsWith(norm, lower + "/"))
        return false;
    if (norm == upper || startsWith(norm, upper + "/"))
        return false;
    if (norm == root || startsWith(norm, root + "/"))
        return true;
    char *rp = ::realpath(s.c_str(), NULL);
    if (rp) {
        std::string canon(rp);
        ::free(rp);
        if (canon == root || startsWith(canon, root + "/") || canon == lower ||
            startsWith(canon, lower + "/"))
            return true;
    }
    return false;
}

bool Overlay::exists(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    return p_->resolveMerged(rel).exists;
}

StatInfo Overlay::stat(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    StatInfo out;
    if (rel.empty()) {
        out.exists = true;
        out.isDirectory = true;
        out.fromUpper = true;
        struct stat st;
        if (lstatPath(p_->upperAbs, st) == 0) {
            out.size = (uint64_t)st.st_size;
            out.mtimeSec = (int64_t)st.st_mtime;
            out.mtimeNsec = st.st_mtim.tv_nsec;
        }
        return out;
    }
    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!r.exists)
        return out;
    std::string abs = r.fromUpper ? p_->upperPath(r.upperRel) : p_->lowerPath(r.lowerRel);
    struct stat st;
    if (lstatPath(abs, st) != 0) {
        if (errno == ENOENT)
            return out;
        throwErrno(errno, "stat");
    }
    out.exists = true;
    out.isDirectory = S_ISDIR(st.st_mode);
    out.fromUpper = r.fromUpper;
    out.size = (uint64_t)st.st_size;
    out.mtimeSec = (int64_t)st.st_mtime;
    out.mtimeNsec = st.st_mtim.tv_nsec;
    return out;
}

std::string Overlay::readFile(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    if (rel.empty())
        throw OverlayError(ErrorCode::IsDirectory, EISDIR, "read root");
    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!r.exists) {
        if (r.notDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "read ancestor not dir");
        throw OverlayError(ErrorCode::NotFound, ENOENT, "read missing");
    }
    if (r.isDir)
        throw OverlayError(ErrorCode::IsDirectory, EISDIR, "read dir");
    std::string abs = r.fromUpper ? p_->upperPath(r.upperRel) : p_->lowerPath(r.lowerRel);
    return readWholeFileAbs(abs);
}

std::vector<DirEntry> Overlay::listDirectory(const std::string &dirPath) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(dirPath);
    if (rel.empty())
        return p_->listDirLocked(rel, p_->resolveMerged(rel));
    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!r.exists) {
        if (r.notDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "list ancestor not dir");
        throw OverlayError(ErrorCode::NotFound, ENOENT, "list missing");
    }
    if (!r.isDir)
        throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "list non-dir");
    return p_->listDirLocked(rel, r);
}

std::string Overlay::backingPath(const std::string &path, bool *fromUpper) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    if (rel.empty()) {
        if (fromUpper)
            *fromUpper = true;
        return p_->upperAbs;
    }
    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!r.exists)
        throw OverlayError(ErrorCode::NotFound, ENOENT, "backing path missing");
    if (fromUpper)
        *fromUpper = r.fromUpper;
    return r.fromUpper ? p_->upperPath(r.upperRel) : p_->lowerPath(r.lowerRel);
}

std::string Overlay::logicalPath(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    if (rel.empty())
        return p_->lowerAbs;
    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!r.exists)
        throw OverlayError(ErrorCode::NotFound, ENOENT, "logical path missing");
    std::string canonical = r.fromUpper ? r.upperRel : r.lowerRel;
    return joinPath(p_->lowerAbs, canonical);
}

std::unique_ptr<OverlayFile> Overlay::openFile(const std::string &path, int flags) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    if (rel.empty())
        throw OverlayError(ErrorCode::IsDirectory, EISDIR, "open root");
    bool wantRead = (flags & OpenRead) != 0;
    bool wantWrite = (flags & OpenWrite) != 0;
    bool wantAppend = (flags & OpenAppend) != 0;
    bool wantCreate = (flags & OpenCreate) != 0;
    bool wantTrunc = (flags & OpenTruncate) != 0;
    bool wantExcl = (flags & OpenExclusive) != 0;
    if (!wantRead && !wantWrite)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "open needs read or write");
    if ((wantAppend || wantTrunc || wantCreate || wantExcl) && !wantWrite)
        throw OverlayError(ErrorCode::InvalidArgument, EINVAL, "write flag without write");

    Overlay::Impl::Resolved r = p_->resolveMerged(rel);
    if (!wantWrite) {
        if (!r.exists) {
            if (r.notDir)
                throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "open ancestor not dir");
            throw OverlayError(ErrorCode::NotFound, ENOENT, "open missing");
        }
        if (r.isDir)
            throw OverlayError(ErrorCode::IsDirectory, EISDIR, "open dir");
        std::string abs = r.fromUpper ? p_->upperPath(r.upperRel) : p_->lowerPath(r.lowerRel);
        int fd = ::open(abs.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            throwErrno(errno, "open read-only");
        std::unique_ptr<OverlayFile::Impl> fi(new OverlayFile::Impl());
        fi->owner = p_;
        fi->path = rel;
        fi->flags = flags;
        fi->readOnly = true;
        fi->readable = true;
        fi->writable = false;
        fi->fd = fd;
        fi->pos = 0;
        fi->closed = false;
        return std::unique_ptr<OverlayFile>(new OverlayFile(std::move(fi)));
    }

    // Write path: parent must exist and be a directory in merged view.
    std::string parent = parentRel(rel);
    Overlay::Impl::Resolved pr = p_->resolveMerged(parent);
    if (!pr.exists) {
        if (pr.notDir)
            throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "open parent ancestor not dir");
        throw OverlayError(ErrorCode::NotFound, ENOENT, "open parent missing");
    }
    if (!pr.isDir)
        throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "open parent not dir");
    if (r.notDir)
        throw OverlayError(ErrorCode::NotDirectory, ENOTDIR, "open ancestor not dir");
    if (r.exists && r.isDir)
        throw OverlayError(ErrorCode::IsDirectory, EISDIR, "open dir for write");
    if (!r.exists && !wantCreate)
        throw OverlayError(ErrorCode::NotFound, ENOENT, "open missing");
    if (r.exists && wantExcl)
        throw OverlayError(ErrorCode::AlreadyExists, EEXIST, "exclusive open exists");

    Overlay::Impl::Part lowerPart = p_->resolveInBase(p_->lowerAbs, rel, true);
    std::string existingBacking;
    bool existing = r.exists;
    std::string targetName;
    if (existing) {
        if (r.fromUpper) {
            targetName = baseName(r.upperRel);
            existingBacking = p_->upperPath(r.upperRel);
        } else {
            targetName = baseName(r.lowerRel);
            existingBacking = p_->lowerPath(r.lowerRel);
        }
    } else if (lowerPart.exists) {
        targetName = baseName(lowerPart.canonical);
    } else {
        targetName = baseName(rel);
    }
    // Use the resolved real parent directory spelling (upper parent if it
    // exists there, otherwise canonical lower parent) so new files are always
    // published under a path consistent with existing upper ancestors.
    std::string parentCanonical = pr.fromUpper ? pr.upperRel : pr.lowerRel;
    std::string targetRel = joinPath(parentCanonical, targetName);
    std::string lowerTarget = lowerPart.exists ? lowerPart.canonical : std::string();

    std::unique_ptr<OverlayFile::Impl> fi(new OverlayFile::Impl());
    fi->owner = p_;
    fi->path = rel;
    fi->targetRel = targetRel;
    fi->lowerTarget = lowerTarget;
    fi->flags = flags;
    fi->readOnly = false;
    fi->readable = wantRead;
    fi->writable = true;
    fi->append = wantAppend;
    fi->wantTruncate = wantTrunc;
    fi->existing = existing;
    fi->existingFromUpper = existing && r.fromUpper;
    fi->existingBacking = existingBacking;
    fi->tempAbs = p_->allocateTempLocked("h");
    fi->versionToken = p_->captureVersionToken(targetRel);
    if (existing) {
        struct stat est;
        if (lstatPath(existingBacking.c_str(), est) != 0)
            throwErrno(errno, "lstat existing backing");
        if (S_ISLNK(est.st_mode))
            throw OverlayError(ErrorCode::SymlinkRejected, EACCES, "existing backing symlink");
        if (!S_ISREG(est.st_mode))
            throw OverlayError(ErrorCode::IoError, EIO, "existing backing not regular");
        fi->initialSize = (uint64_t)est.st_size;
    }

    // r+/a+ handles delay copy-up until the first mutating operation; reads use
    // the backing fd and closing without writes never copies the lower file.
    bool lazyCopy = existing && wantRead && wantWrite && !wantTrunc;
    if (lazyCopy) {
        int bfd = ::open(existingBacking.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (bfd < 0)
            throwErrno(errno, "open existing for read");
        fi->backFd = bfd;
        fi->materialized = false;
        fi->fd = -1;
        fi->dirty = false;
        fi->pos = wantAppend ? fi->initialSize : 0;
        fi->closed = false;
        return std::unique_ptr<OverlayFile>(new OverlayFile(std::move(fi)));
    }

    int tfd = ::open(fi->tempAbs.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (tfd < 0)
        throwErrno(errno, "create temp file");
    fi->fd = tfd;
    fi->tempAlive = true;
    fi->materialized = true;

    try {
        if (existing && !wantTrunc)
            fi->copyExistingIntoFdLocked(fi->initialSize, true);
        fi->dirty = (!existing) || wantTrunc;
        if (!wantAppend)
            fi->pos = 0;
        else if (existing && !wantTrunc)
            fi->pos = fi->initialSize;
        else
            fi->pos = 0;
        fi->closed = false;
        return std::unique_ptr<OverlayFile>(new OverlayFile(std::move(fi)));
    } catch (const SimulatedCrash &) {
        if (fi->fd >= 0) {
            ::close(fi->fd);
            fi->fd = -1;
        }
        fi->materialized = false;
        fi->tempAlive = false;
        throw;
    } catch (...) {
        // cleanup temp on open failure
        if (fi->tempAlive) {
            if (fi->fd >= 0) {
                ::close(fi->fd);
                fi->fd = -1;
            }
            ::unlink(fi->tempAbs.c_str());
            fi->tempAlive = false;
            fi->materialized = false;
        }
        throw;
    }
}

void Overlay::writeFile(const std::string &path, const std::string &data, bool append) {
    int flags = OpenWrite | OpenCreate | (append ? OpenAppend : OpenTruncate);
    std::unique_ptr<OverlayFile> f = openFile(path, flags);
    try {
        if (!data.empty())
            f->write(data.data(), data.size());
        f->close();
    } catch (...) {
        throw;
    }
}

void Overlay::truncateFile(const std::string &path, uint64_t size) {
    std::unique_ptr<OverlayFile> f = openFile(path, OpenRead | OpenWrite);
    try {
        f->truncate(size);
        f->close();
    } catch (...) {
        throw;
    }
}

void Overlay::makeDirectory(const std::string &path, bool parents) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    p_->makeDirLocked(rel, parents);
}

void Overlay::removeFile(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    p_->removeFileLocked(resolvePath(path));
}

void Overlay::removeDirectory(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    p_->removeDirLocked(resolvePath(path));
}

void Overlay::removeAll(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    p_->removeAllLocked(resolvePath(path));
}

void Overlay::rename(const std::string &from, const std::string &to) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    p_->renameLocked(resolvePath(from), resolvePath(to));
}

std::vector<std::string> Overlay::whiteouts() const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    return std::vector<std::string>(p_->state.whiteouts.begin(), p_->state.whiteouts.end());
}

std::vector<std::string> Overlay::opaqueDirectories() const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    return std::vector<std::string>(p_->state.opaque.begin(), p_->state.opaque.end());
}

bool Overlay::isWhiteout(const std::string &path) const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    std::string rel = normalizeRelative(path);
    return p_->state.whiteouts.count(rel) != 0;
}

bool Overlay::isOpaque(const std::string &path) const {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    std::string rel = normalizeRelative(path);
    return p_->state.opaque.count(rel) != 0;
}

bool Overlay::isHidden(const std::string &path) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    std::string rel = resolvePath(path);
    if (rel.empty())
        return false;
    Overlay::Impl::Part up = p_->resolveInBase(p_->upperAbs, rel, true);
    Overlay::Impl::Part lp = p_->resolveInBase(p_->lowerAbs, rel, true);
    if (p_->hiddenByWhiteout(p_->state, lp, NULL, rel))
        return true;
    if (p_->blockedByOpaque(p_->state, up, false))
        return true;
    // An upper non-directory ancestor shadows the whole subtree; never fall
    // back to PhysFS/RTP for paths below it.
    if (up.notDir)
        return true;
    return false;
}

const std::string &Overlay::rootDir() const { return p_->rootAbs; }
const std::string &Overlay::lowerRoot() const { return p_->lowerAbs; }
const std::string &Overlay::upperRoot() const { return p_->upperAbs; }

std::string Overlay::allocateTempPath() {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->requireHealthy();
    return p_->allocateTempLocked("tmp");
}

void Overlay::setFaultHook(FaultHook *hook) {
    std::lock_guard<std::recursive_mutex> lock(p_->mtx);
    p_->hook = hook;
}

} // namespace tyoverlay
