/*
** filesystem.cpp
**
** This file is part of mkxp.
**
** Copyright (C) 2013 - 2021 Amaryllis Kulla <ancurio@mapleshrine.eu>
**
** mkxp is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 2 of the License, or
** (at your option) any later version.
**
** mkxp is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with mkxp.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "filesystem.h"

#include "android/platform/overlay.h"

#include "util/boost-hash.h"
#include "util/debugwriter.h"
#include "util/exception.h"
#include "util/util.h"
#include "display/font.h"
#include "crypto/rgssad.h"

#include "eventthread.h"
#include "sharedstate.h"

#include <physfs.h>

#include <algorithm>
#include <errno.h>
#include <fcntl.h>
#include <set>
#include <stack>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

#ifdef __APPLE__
#include <iconv.h>
#endif

#ifdef __ANDROID__
#include <SDL_system.h>
#endif

#ifdef __WIN32__
#include <direct.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#endif

struct SDLRWIoContext {
  SDL_RWops *ops;
  std::string filename;

  SDLRWIoContext(const char *filename)
      : ops(SDL_RWFromFile(filename, "r")), filename(filename) {
    if (!ops)
      throw Exception(Exception::SDLError, "Failed to open file: %s",
                      SDL_GetError());
  }

  ~SDLRWIoContext() { SDL_RWclose(ops); }
};

static PHYSFS_Io *createSDLRWIo(const char *filename);

static SDL_RWops *getSDLRWops(PHYSFS_Io *io) {
  return static_cast<SDLRWIoContext *>(io->opaque)->ops;
}

static PHYSFS_sint64 SDLRWIoRead(struct PHYSFS_Io *io, void *buf,
                                 PHYSFS_uint64 len) {
  return SDL_RWread(getSDLRWops(io), buf, 1, len);
}

static int SDLRWIoSeek(struct PHYSFS_Io *io, PHYSFS_uint64 offset) {
  return (SDL_RWseek(getSDLRWops(io), offset, RW_SEEK_SET) != -1);
}

static PHYSFS_sint64 SDLRWIoTell(struct PHYSFS_Io *io) {
  return SDL_RWseek(getSDLRWops(io), 0, RW_SEEK_CUR);
}

static PHYSFS_sint64 SDLRWIoLength(struct PHYSFS_Io *io) {
  return SDL_RWsize(getSDLRWops(io));
}

static struct PHYSFS_Io *SDLRWIoDuplicate(struct PHYSFS_Io *io) {
  SDLRWIoContext *ctx = static_cast<SDLRWIoContext *>(io->opaque);
  int64_t offset = io->tell(io);
  PHYSFS_Io *dup = createSDLRWIo(ctx->filename.c_str());

  if (dup)
    SDLRWIoSeek(dup, offset);

  return dup;
}

static void SDLRWIoDestroy(struct PHYSFS_Io *io) {
  delete static_cast<SDLRWIoContext *>(io->opaque);
  delete io;
}

static PHYSFS_Io SDLRWIoTemplate = {0,
                                    0, /* version, opaque */
                                    SDLRWIoRead,
                                    0, /* write */
                                    SDLRWIoSeek,
                                    SDLRWIoTell,
                                    SDLRWIoLength,
                                    SDLRWIoDuplicate,
                                    0, /* flush */
                                    SDLRWIoDestroy};

static PHYSFS_Io *createSDLRWIo(const char *filename) {
  SDLRWIoContext *ctx;

  try {
    ctx = new SDLRWIoContext(filename);
  } catch (const Exception &e) {
    Debug() << "Failed mounting" << filename;
    return 0;
  }

  PHYSFS_Io *io = new PHYSFS_Io;
  *io = SDLRWIoTemplate;
  io->opaque = ctx;

  return io;
}

static inline PHYSFS_File *sdlPHYS(SDL_RWops *ops) {
  return static_cast<PHYSFS_File *>(ops->hidden.unknown.data1);
}

static Sint64 SDL_RWopsSize(SDL_RWops *ops) {
  PHYSFS_File *f = sdlPHYS(ops);

  if (!f)
    return -1;

  return PHYSFS_fileLength(f);
}

static Sint64 SDL_RWopsSeek(SDL_RWops *ops, int64_t offset, int whence) {
  PHYSFS_File *f = sdlPHYS(ops);

  if (!f)
    return -1;

  int64_t base;

  switch (whence) {
  default:
  case RW_SEEK_SET:
    base = 0;
    break;
  case RW_SEEK_CUR:
    base = PHYSFS_tell(f);
    break;
  case RW_SEEK_END:
    base = PHYSFS_fileLength(f);
    break;
  }

  int result = PHYSFS_seek(f, base + offset);

  return (result != 0) ? PHYSFS_tell(f) : -1;
}

static size_t SDL_RWopsRead(SDL_RWops *ops, void *buffer, size_t size,
                            size_t maxnum) {
  PHYSFS_File *f = sdlPHYS(ops);

  if (!f)
    return 0;

  PHYSFS_sint64 result = PHYSFS_readBytes(f, buffer, size * maxnum);

  return (result != -1) ? (result / size) : 0;
}

static size_t SDL_RWopsWrite(SDL_RWops *ops, const void *buffer, size_t size,
                             size_t num) {
  PHYSFS_File *f = sdlPHYS(ops);

  if (!f)
    return 0;

  PHYSFS_sint64 result = PHYSFS_writeBytes(f, buffer, size * num);

  return (result != -1) ? (result / size) : 0;
}

static int SDL_RWopsClose(SDL_RWops *ops) {
  PHYSFS_File *f = sdlPHYS(ops);

  if (!f)
    return -1;

  int result = PHYSFS_close(f);
  ops->hidden.unknown.data1 = 0;

  return (result != 0) ? 0 : -1;
}

static int SDL_RWopsCloseFree(SDL_RWops *ops) {
  int result = SDL_RWopsClose(ops);

  SDL_FreeRW(ops);

  return result;
}

/* Copies the first srcN characters from src into dst,
 * or the full string if srcN == -1. Never writes more
 * than dstMax, and guarantees dst to be null terminated.
 * Returns copied bytes (minus terminating null) */
static size_t strcpySafe(char *dst, const char *src, size_t dstMax, int srcN) {
  if (srcN < 0)
    srcN = strlen(src);

  size_t cpyMax = std::min<size_t>(dstMax - 1, srcN);

  memcpy(dst, src, cpyMax);
  dst[cpyMax] = '\0';

  return cpyMax;
}

/* Attempt to locate an extension string in a filename.
 * Either a pointer into the input string pointing at the
 * extension, or null is returned */
static const char *findExt(const char *filename) {
  size_t len;

  for (len = strlen(filename); len > 0; --len) {
    if (filename[len] == '/')
      return 0;

    if (filename[len] == '.')
      return &filename[len + 1];
  }

  return 0;
}

static void initReadOps(PHYSFS_File *handle, SDL_RWops &ops, bool freeOnClose) {
  ops.size = SDL_RWopsSize;
  ops.seek = SDL_RWopsSeek;
  ops.read = SDL_RWopsRead;
  ops.write = SDL_RWopsWrite;

  if (freeOnClose)
    ops.close = SDL_RWopsCloseFree;
  else
    ops.close = SDL_RWopsClose;

  ops.type = SDL_RWOPS_PHYSFS;
  ops.hidden.unknown.data1 = handle;
}

static void strTolower(std::string &str) {
  for (size_t i = 0; i < str.size(); ++i)
    str[i] = tolower(str[i]);
}

static std::string strLower(std::string str) {
  strTolower(str);
  return str;
}

const Uint32 SDL_RWOPS_PHYSFS = SDL_RWOPS_UNKNOWN + 10;
const Uint32 SDL_RWOPS_OVERLAY = SDL_RWOPS_UNKNOWN + 11;

namespace {

struct OverlayRWopsCtx {
  int fd;
  Sint64 size;
  bool freeOnClose;
};

Sint64 overlayRWopsSize(SDL_RWops *ops) {
  OverlayRWopsCtx *ctx = static_cast<OverlayRWopsCtx *>(ops->hidden.unknown.data1);
  return ctx ? ctx->size : -1;
}

Sint64 overlayRWopsSeek(SDL_RWops *ops, int64_t offset, int whence) {
  OverlayRWopsCtx *ctx = static_cast<OverlayRWopsCtx *>(ops->hidden.unknown.data1);
  if (!ctx)
    return -1;
  Sint64 base = 0;
  switch (whence) {
  case RW_SEEK_SET:
    base = 0;
    break;
  case RW_SEEK_CUR:
    base = ::lseek(ctx->fd, 0, SEEK_CUR);
    break;
  case RW_SEEK_END:
    base = ctx->size;
    break;
  default:
    return -1;
  }
  Sint64 target = base + offset;
  if (target < 0 || target > ctx->size)
    return -1;
  if (::lseek(ctx->fd, (off_t)target, SEEK_SET) < 0)
    return -1;
  return target;
}

size_t overlayRWopsRead(SDL_RWops *ops, void *ptr, size_t size, size_t maxnum) {
  OverlayRWopsCtx *ctx = static_cast<OverlayRWopsCtx *>(ops->hidden.unknown.data1);
  if (!ctx || size == 0 || maxnum == 0)
    return 0;
  size_t want = size * maxnum;
  size_t got = 0;
  char *dst = static_cast<char *>(ptr);
  while (got < want) {
    ssize_t n = ::read(ctx->fd, dst + got, want - got);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (n == 0)
      break;
    got += (size_t)n;
  }
  return got / size;
}

size_t overlayRWopsWrite(SDL_RWops *, const void *, size_t, size_t) {
  return 0;
}

int overlayRWopsClose(SDL_RWops *ops) {
  OverlayRWopsCtx *ctx = static_cast<OverlayRWopsCtx *>(ops->hidden.unknown.data1);
  if (!ctx)
    return -1;
  bool freeOnClose = ctx->freeOnClose;
  if (ctx->fd >= 0)
    ::close(ctx->fd);
  delete ctx;
  ops->hidden.unknown.data1 = 0;
  if (freeOnClose)
    SDL_FreeRW(ops);
  return 0;
}

bool openOverlayReadOps(SDL_RWops &ops, const std::string &absPath, bool freeOnClose) {
  int fd = ::open(absPath.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return false;
  struct stat st;
  if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
    ::close(fd);
    return false;
  }
  OverlayRWopsCtx *ctx = new OverlayRWopsCtx();
  ctx->fd = fd;
  ctx->size = (Sint64)st.st_size;
  ctx->freeOnClose = freeOnClose;
  ops.size = overlayRWopsSize;
  ops.seek = overlayRWopsSeek;
  ops.read = overlayRWopsRead;
  ops.write = overlayRWopsWrite;
  ops.close = overlayRWopsClose;
  ops.type = SDL_RWOPS_OVERLAY;
  ops.hidden.unknown.data1 = ctx;
  return true;
}

bool matchOpenReadBase(const std::string &fname, const std::string &base, bool ci) {
  if (fname.size() < base.size())
    return false;
  if (ci) {
    if (strLower(fname.substr(0, base.size())) != strLower(base))
      return false;
  } else {
    if (fname.compare(0, base.size(), base) != 0)
      return false;
  }
  if (fname.size() > base.size()) {
    char last = fname[base.size()];
    if (last != '.' && last != '\0')
      return false;
  }
  return true;
}

void throwOverlayException(const tyoverlay::OverlayError &e, const char *filename) {
  if (e.code() == tyoverlay::ErrorCode::RecoveryFailed)
    throw Exception(Exception::IOError, "Overlay recovery failed");
  if (e.code() == tyoverlay::ErrorCode::NoSpace)
    throw Exception(Exception::IOError, "Overlay: no space left");
  if (e.code() == tyoverlay::ErrorCode::PermissionDenied ||
      e.code() == tyoverlay::ErrorCode::ReadOnly)
    throw Exception(Exception::IOError, "Overlay: permission denied");
  throw Exception(Exception::NoFileError, "%s", filename);
}

} // namespace

struct FileSystemPrivate {
  /* Maps: lower case full filepath,
   * To:   mixed case full filepath */
  BoostHash<std::string, std::string> pathCache;
  /* Maps: lower case directory path,
   * To:   list of lower case filenames */
  BoostHash<std::string, std::vector<std::string>> fileLists;

  /* This is for compatibility with games that take Windows'
   * case insensitivity for granted */
  bool havePathCache;

  /* Optional Tyranor write overlay (not owned). */
  tyoverlay::Overlay *overlay;
};

static void throwPhysfsError(const char *desc) {
  PHYSFS_ErrorCode ec = PHYSFS_getLastErrorCode();
  const char *englishStr;
    if (ec == 0) {
        // Sometimes on Windows PHYSFS_init can return null
        // but the error code never changes
        englishStr = "unknown error";
    } else {
        englishStr = PHYSFS_getErrorByCode(ec);
    }

  throw Exception(Exception::PHYSFSError, "%s: %s", desc, englishStr);
}

FileSystem::FileSystem(const char *argv0, bool allowSymlinks) {
#ifdef __ANDROID__
  /* PhysicsFS on Android expects a PHYSFS_AndroidInit pointer as argv0
   * instead of the executable path. */
  PHYSFS_AndroidInit androidInit;
  androidInit.jnienv = SDL_AndroidGetJNIEnv();
  androidInit.context = SDL_AndroidGetActivity();
  if (PHYSFS_init(reinterpret_cast<const char *>(&androidInit)) == 0)
#else
  if (PHYSFS_init(argv0) == 0)
#endif
    throwPhysfsError("Error initializing PhysFS");

  /* One error (=return 0) turns the whole product to 0 */

  int er = 1;

  er *= PHYSFS_registerArchiver(&RGSS1_Archiver);
  er *= PHYSFS_registerArchiver(&RGSS2_Archiver);
  er *= PHYSFS_registerArchiver(&RGSS3_Archiver);

  if (er == 0)
    throwPhysfsError("Error registering PhysFS RGSS archiver");

  p = new FileSystemPrivate;
  p->havePathCache = false;
  p->overlay = 0;

  if (allowSymlinks)
    PHYSFS_permitSymbolicLinks(1);
}

FileSystem::~FileSystem() {
  delete p;

  if (PHYSFS_deinit() == 0)
    Debug() << "PhyFS failed to deinit.";
}

void FileSystem::attachOverlay(tyoverlay::Overlay *overlay) {
  p->overlay = overlay;
}

tyoverlay::Overlay *FileSystem::overlay() const {
  return p->overlay;
}

void FileSystem::addPath(const char *path, const char *mountpoint, bool reload) {
  /* Try the normal mount first */
    int state = PHYSFS_mount(path, mountpoint, 1);
  if (!state) {
    /* If it didn't work, try mounting via a wrapped
     * SDL_RWops */
    PHYSFS_Io *io = createSDLRWIo(path);

    if (io)
      state = PHYSFS_mountIo(io, path, 0, 1);
  }
    if (!state) {
        PHYSFS_ErrorCode err = PHYSFS_getLastErrorCode();
        throw Exception(Exception::PHYSFSError, "Failed to mount %s (%s)", path, PHYSFS_getErrorByCode(err));
    }
    
    if (reload) reloadPathCache();
}

void FileSystem::removePath(const char *path, bool reload) {
    
    if (!PHYSFS_unmount(path)) {
        PHYSFS_ErrorCode err = PHYSFS_getLastErrorCode();
        throw Exception(Exception::PHYSFSError, "Failed to unmount %s (%s)", path, PHYSFS_getErrorByCode(err));
    }
    
    if (reload) reloadPathCache();
}

struct CacheEnumData {
  FileSystemPrivate *p;
  tyoverlay::Overlay *overlay;
  std::stack<std::vector<std::string> *> fileLists;

  /* Overlay-mode bookkeeping. The merged overlay tree (upper + lower) is
   * already inserted by overlayCacheDir(); these let cacheEnumCB skip
   * PhysFS entries that are already cached or hidden without per-entry
   * PHYSFS_stat / overlay lstat queries (which are prohibitively slow on
   * Android FUSE storage for large games). */
  std::set<std::string> hiddenPrefixes;   /* lower-case whiteout / opaque paths */
  std::set<std::string> upperFiles;       /* lower-case upper-layer file paths */
  std::set<std::string> visitedDirs;      /* directory spellings already recursed */
  bool skipPhysfs = false;

#ifdef __APPLE__
  iconv_t nfd2nfc;
  char buf[512];
#endif

  CacheEnumData(FileSystemPrivate *p, const std::set<std::string> &upperFileKeys)
      : p(p), overlay(p->overlay), upperFiles(upperFileKeys) {
    if (overlay) {
      try {
        std::vector<std::string> whiteouts = overlay->whiteouts();
        for (size_t i = 0; i < whiteouts.size(); ++i)
          hiddenPrefixes.insert(strLower(whiteouts[i]));
        std::vector<std::string> opaque = overlay->opaqueDirectories();
        for (size_t i = 0; i < opaque.size(); ++i)
          hiddenPrefixes.insert(strLower(opaque[i]));
      } catch (const tyoverlay::OverlayError &) {
        /* Cannot safely classify PhysFS entries without overlay metadata;
         * keep the merged overlay tree and skip the fallback enumeration. */
        hiddenPrefixes.clear();
        upperFiles.clear();
        skipPhysfs = true;
      }
    }
#ifdef __APPLE__
    nfd2nfc = iconv_open("utf-8", "utf-8-mac");
#endif
  }

  ~CacheEnumData() {
#ifdef __APPLE__
    iconv_close(nfd2nfc);
#endif
  }

  /* Converts in-place */
  void toNFC(char *inout) {
#ifdef __APPLE__
    size_t srcSize = strlen(inout);
    size_t bufSize = sizeof(buf);
    char *bufPtr = buf;
    char *inoutPtr = inout;

    /* Reserve room for null terminator */
    --bufSize;

    iconv(nfd2nfc, &inoutPtr, &srcSize, &bufPtr, &bufSize);
    /* Null-terminate */
    *bufPtr = 0;
    strcpy(inout, buf);
#else
    (void)inout;
#endif
  }
};

static bool hiddenByOverlayPrefixes(const CacheEnumData &data, const std::string &lowerPath) {
  if (data.hiddenPrefixes.empty() && data.upperFiles.empty())
    return false;
  size_t start = 0;
  while (true) {
    size_t slash = lowerPath.find('/', start);
    std::string prefix = (slash == std::string::npos)
                             ? lowerPath
                             : lowerPath.substr(0, slash);
    if (data.hiddenPrefixes.count(prefix))
      return true;
    /* An upper non-directory ancestor shadows the whole subtree. */
    if (data.upperFiles.count(prefix))
      return true;
    if (slash == std::string::npos)
      return false;
    start = slash + 1;
  }
}

static PHYSFS_EnumerateCallbackResult cacheEnumCB(void *d, const char *origdir,
                                                  const char *fname) {
  if (shState && shState->rtData().rqTerm)
    throw Exception(Exception::MKXPError, "Game close requested. Aborting path cache enumeration.");

  CacheEnumData &data = *static_cast<CacheEnumData *>(d);
  char fullPath[512];

  if (!*origdir)
    snprintf(fullPath, sizeof(fullPath), "%s", fname);
  else
    snprintf(fullPath, sizeof(fullPath), "%s/%s", origdir, fname);

  /* Deal with OSX' weird UTF-8 standards */
  data.toNFC(fullPath);

  std::string mixedCase(fullPath);
  std::string lowerCase = mixedCase;
  strTolower(lowerCase);

  if (data.overlay) {
    /* With the Tyranor overlay active, the merged overlay tree (upper + lower)
     * has already been inserted into the cache by overlayCacheDir(). Avoid
     * per-entry PHYSFS_stat / overlay lstat queries here: on Android FUSE
     * storage, doing them for every game file makes path cache creation take
     * minutes. Only RTP / archive / font-root entries need to be added. */
    if (data.p->fileLists.contains(lowerCase)) {
      /* Directory already present in the overlay tree: recurse once per
       * spelling to pick up RTP-only files that live under the same
       * directory. */
      if (data.visitedDirs.count(mixedCase))
        return PHYSFS_ENUM_OK;
      data.visitedDirs.insert(mixedCase);
      std::vector<std::string> &list = data.p->fileLists[lowerCase];
      data.fileLists.push(&list);
      PHYSFS_enumerate(fullPath, cacheEnumCB, d);
      data.fileLists.pop();
      return PHYSFS_ENUM_OK;
    }
    if (data.p->pathCache.contains(lowerCase))
      return PHYSFS_ENUM_OK;
    if (hiddenByOverlayPrefixes(data, lowerCase))
      return PHYSFS_ENUM_OK;

    PHYSFS_Stat stat;
    if (!PHYSFS_stat(fullPath, &stat))
      return PHYSFS_ENUM_OK;

    if (stat.filetype == PHYSFS_FILETYPE_DIRECTORY) {
      if (data.visitedDirs.count(mixedCase))
        return PHYSFS_ENUM_OK;
      data.visitedDirs.insert(mixedCase);
      std::vector<std::string> &list = data.p->fileLists[lowerCase];
      data.fileLists.push(&list);
      PHYSFS_enumerate(fullPath, cacheEnumCB, d);
      data.fileLists.pop();
    } else {
      std::vector<std::string> &list = *data.fileLists.top();
      std::string lowerFilename(fname);
      strTolower(lowerFilename);
      list.push_back(lowerFilename);
      data.p->pathCache.insert(lowerCase, mixedCase);
    }
    return PHYSFS_ENUM_OK;
  }

  PHYSFS_Stat stat;
  PHYSFS_stat(fullPath, &stat);

  if (stat.filetype == PHYSFS_FILETYPE_DIRECTORY) {
    /* Create a new list for this directory */
    std::vector<std::string> &list = data.p->fileLists[lowerCase];

    /* Iterate over its contents */
    data.fileLists.push(&list);
    PHYSFS_enumerate(fullPath, cacheEnumCB, d);
    data.fileLists.pop();
  } else {
    /* Get the file list for the directory we're currently
     * traversing and append this filename to it */
    std::vector<std::string> &list = *data.fileLists.top();

    std::string lowerFilename(fname);
    strTolower(lowerFilename);
    list.push_back(lowerFilename);

    /* Add the lower -> mixed mapping of the file's full path */
    data.p->pathCache.insert(lowerCase, mixedCase);
  }

  return PHYSFS_ENUM_OK;
}

static void overlayCacheDir(tyoverlay::Overlay *overlay, const std::string &dirRel,
                            FileSystemPrivate *p, std::set<std::string> &upperFileKeys) {
  std::vector<tyoverlay::DirEntry> entries;
  try {
    entries = overlay->listDirectory(dirRel);
  } catch (const tyoverlay::OverlayError &) {
    return;
  }
  std::string dirLower = strLower(dirRel);
  std::vector<std::string> &list = p->fileLists[dirLower];
  for (size_t i = 0; i < entries.size(); ++i) {
    const tyoverlay::DirEntry &e = entries[i];
    std::string childRel = dirRel.empty() ? e.name : (dirRel + "/" + e.name);
    if (e.isDirectory) {
      overlayCacheDir(overlay, childRel, p, upperFileKeys);
    } else {
      std::string lowerKey = strLower(childRel);
      list.push_back(strLower(e.name));
      p->pathCache.insert(lowerKey, childRel);
      if (e.fromUpper)
        upperFileKeys.insert(lowerKey);
    }
  }
}

void FileSystem::createPathCache() {
  Debug() << "Loading path cache...";

  std::set<std::string> upperFileKeys;
  if (p->overlay)
    overlayCacheDir(p->overlay, std::string(), p, upperFileKeys);

  CacheEnumData data(p, upperFileKeys);
  if (!data.skipPhysfs) {
    data.fileLists.push(&p->fileLists[""]);
    PHYSFS_enumerate("", cacheEnumCB, &data);
  }

  p->havePathCache = true;

  Debug() << "Path cache completed.";
}

void FileSystem::reloadPathCache() {
    if (!p->havePathCache) return;
    
    p->fileLists.clear();
    p->pathCache.clear();
    createPathCache();
}

struct FontSetsCBData {
  FileSystemPrivate *p;
  SharedFontState *sfs;
};

static bool isFontFileName(const char *fname) {
  const char *ext = findExt(fname);
  if (!ext)
    return false;

  char lowExt[8];
  size_t i;
  for (i = 0; i < sizeof(lowExt) - 1 && ext[i]; ++i)
    lowExt[i] = (char)tolower((unsigned char)ext[i]);
  lowExt[i] = '\0';

  return strcmp(lowExt, "ttf") == 0 || strcmp(lowExt, "otf") == 0;
}

static void initOverlayFontFile(tyoverlay::Overlay *ov, const std::string &rel,
                                const std::string &filename, SharedFontState &sfs) {
  try {
    if (ov->isHidden(rel))
      return;
    tyoverlay::StatInfo st = ov->stat(rel);
    if (!st.exists || st.isDirectory)
      return;
    std::string abs = ov->backingPath(rel);
    SDL_RWops ops;
    if (!openOverlayReadOps(ops, abs, false))
      return;
    sfs.initFontSetCB(ops, filename);
    SDL_RWclose(&ops);
  } catch (const tyoverlay::OverlayError &) {
  }
}

static void initOverlayFontsInDir(tyoverlay::Overlay *ov, const std::string &dirRel,
                                  const std::string &displayDir, SharedFontState &sfs) {
  std::vector<tyoverlay::DirEntry> entries;
  try {
    entries = ov->listDirectory(dirRel);
  } catch (const tyoverlay::OverlayError &) {
    return;
  }
  for (size_t i = 0; i < entries.size(); ++i) {
    const tyoverlay::DirEntry &e = entries[i];
    if (e.isDirectory || !isFontFileName(e.name.c_str()))
      continue;
    std::string childRel = dirRel.empty() ? e.name : (dirRel + "/" + e.name);
    std::string display = displayDir.empty() ? e.name : (displayDir + "/" + e.name);
    initOverlayFontFile(ov, childRel, display, sfs);
  }
}

static void initOverlayFonts(tyoverlay::Overlay *ov, SharedFontState &sfs) {
  std::vector<tyoverlay::DirEntry> root;
  try {
    root = ov->listDirectory("");
  } catch (const tyoverlay::OverlayError &) {
    return;
  }
  for (size_t i = 0; i < root.size(); ++i) {
    const tyoverlay::DirEntry &e = root[i];
    if (!e.isDirectory || strLower(e.name) != "fonts")
      continue;
    initOverlayFontsInDir(ov, e.name, e.name, sfs);
  }
}

static PHYSFS_EnumerateCallbackResult fontSetEnumCB(void *data, const char *dir,
                                                    const char *fname) {
  FontSetsCBData *d = static_cast<FontSetsCBData *>(data);

  if (!isFontFileName(fname))
    return PHYSFS_ENUM_OK;

  char filename[512];
  if (dir && *dir)
    snprintf(filename, sizeof(filename), "%s/%s", dir, fname);
  else
    snprintf(filename, sizeof(filename), "%s", fname);

  /* Never resurrect fonts hidden by the overlay or read them through PhysFS
   * when the overlay already provided the visible copy. */
  if (d->p->overlay) {
    try {
      if (d->p->overlay->isHidden(filename))
        return PHYSFS_ENUM_OK;
      if (d->p->overlay->exists(filename))
        return PHYSFS_ENUM_OK;
    } catch (const tyoverlay::OverlayError &) {
      return PHYSFS_ENUM_OK;
    }
  }

  PHYSFS_File *handle = PHYSFS_openRead(filename);
  if (!handle)
    return PHYSFS_ENUM_OK;

  SDL_RWops ops;
  initReadOps(handle, ops, false);
  d->sfs->initFontSetCB(ops, filename);
  SDL_RWclose(&ops);

  return PHYSFS_ENUM_OK;
}

/* Basically just a case-insensitive search
 * for the folder "Fonts"... */
static PHYSFS_EnumerateCallbackResult
findFontsFolderCB(void *data, const char *, const char *fname) {
  size_t i = 0;
  char buffer[512];
  const char *s = fname;

  while (*s && i < sizeof(buffer) - 1)
    buffer[i++] = (char)tolower((unsigned char)*s++);

  buffer[i] = '\0';

  if (strcmp(buffer, "fonts") != 0)
    return PHYSFS_ENUM_OK;

  FontSetsCBData *d = static_cast<FontSetsCBData *>(data);
  if (d->p->overlay) {
    try {
      if (d->p->overlay->isHidden(fname))
        return PHYSFS_ENUM_OK;
    } catch (const tyoverlay::OverlayError &) {
      return PHYSFS_ENUM_OK;
    }
  }
  PHYSFS_enumerate(fname, fontSetEnumCB, data);

  return PHYSFS_ENUM_OK;
}

void FileSystem::initFontSets(SharedFontState &sfs) {
  FontSetsCBData d = {p, &sfs};

  if (p->overlay)
    initOverlayFonts(p->overlay, sfs);
  PHYSFS_enumerate("", findFontsFolderCB, &d);
}

struct OpenReadEnumData {
  FileSystem::OpenHandler &handler;
  SDL_RWops ops;

  /* The filename (without directory) we're looking for */
  const char *filename;
  size_t filenameN;

  /* Optional hash to translate full filepaths
   * (used with path cache) */
  BoostHash<std::string, std::string> *pathTrans;

  /* Optional overlay used to skip hidden / already visible entries */
  tyoverlay::Overlay *overlay;

  /* Number of files we've attempted to read and parse */
  size_t matchCount;
  bool stopSearching;

  /* In case of a PhysFS error, save it here so it
   * doesn't get changed before we get back into our code */
  const char *physfsError;

  OpenReadEnumData(FileSystem::OpenHandler &handler, const char *filename,
                   size_t filenameN,
                   BoostHash<std::string, std::string> *pathTrans,
                   tyoverlay::Overlay *overlay)
      : handler(handler), filename(filename), filenameN(filenameN),
        pathTrans(pathTrans), overlay(overlay), matchCount(0),
        stopSearching(false), physfsError(0) {}
};

static PHYSFS_EnumerateCallbackResult
openReadEnumCB(void *d, const char *dirpath, const char *filename) {
  OpenReadEnumData &data = *static_cast<OpenReadEnumData *>(d);
  char buffer[512];
  const char *fullPath;

  if (data.stopSearching)
    return PHYSFS_ENUM_STOP;

  /* If there's not even a partial match, continue searching */
  if (strncmp(filename, data.filename, data.filenameN) != 0)
    return PHYSFS_ENUM_OK;

  if (!*dirpath) {
    fullPath = filename;
  } else {
    snprintf(buffer, sizeof(buffer), "%s/%s", dirpath, filename);
    fullPath = buffer;
  }

  char last = filename[data.filenameN];
  /* If fname matches up to a following '.' (meaning the rest is part
   * of the extension), or up to a following '\0' (full match), we've
   * found our file */
  if (last != '.' && last != '\0')
    return PHYSFS_ENUM_OK;

  /* Skip entries hidden by the overlay (whiteouts/opaque dirs) and entries
   * already served from the overlay. */
  if (data.overlay) {
    try {
      if (data.overlay->isHidden(fullPath))
        return PHYSFS_ENUM_OK;
      if (data.overlay->exists(fullPath))
        return PHYSFS_ENUM_OK;
    } catch (const tyoverlay::OverlayError &e) {
      if (e.code() != tyoverlay::ErrorCode::Unmanaged)
        return PHYSFS_ENUM_OK;
    }
  }

  /* If the path cache is active, translate from lower case
   * to mixed case path */
  if (data.pathTrans)
    fullPath = (*data.pathTrans)[fullPath].c_str();

  PHYSFS_File *phys = PHYSFS_openRead(fullPath);

  if (!phys) {
    /* Failing to open this file here means there must
     * be a deeper rooted problem somewhere within PhysFS.
     * Just abort alltogether. */
    data.stopSearching = true;
    data.physfsError = PHYSFS_getErrorByCode(PHYSFS_getLastErrorCode());

    return PHYSFS_ENUM_ERROR;
  }
  initReadOps(phys, data.ops, false);

  const char *ext = findExt(filename);

  if (data.handler.tryRead(data.ops, ext))
    data.stopSearching = true;

  ++data.matchCount;
  return PHYSFS_ENUM_OK;
}

static bool openOverlayOpenRead(FileSystemPrivate *p, FileSystem::OpenHandler &handler,
                                const char *filename, const std::string &rel) {
  tyoverlay::Overlay *ov = p->overlay;
  if (rel.empty())
    throw Exception(Exception::NoFileError, "%s", filename);
  size_t slash = rel.rfind('/');
  std::string dirRel = (slash == std::string::npos) ? std::string() : rel.substr(0, slash);
  std::string base = (slash == std::string::npos) ? rel : rel.substr(slash + 1);
  if (base.empty())
    throw Exception(Exception::NoFileError, "%s", filename);

  size_t matchCount = 0;
  std::set<std::string> triedLower;

  /* 1. Exact rel fast path through overlay stat/backingPath. */
  try {
    tyoverlay::StatInfo exact = ov->stat(rel);
    if (exact.exists) {
      triedLower.insert(strLower(rel));
      if (!exact.isDirectory) {
        std::string abs = ov->backingPath(rel);
        SDL_RWops ops;
        if (openOverlayReadOps(ops, abs, false)) {
          ++matchCount;
          const char *ext = findExt(rel.c_str());
          if (handler.tryRead(ops, ext))
            return true;
        }
      }
    } else if (ov->isHidden(rel)) {
      throw Exception(Exception::NoFileError, "%s", filename);
    }
  } catch (const tyoverlay::OverlayError &e) {
    if (e.code() == tyoverlay::ErrorCode::Unmanaged)
      return false;
    throwOverlayException(e, filename);
  }

  /* 2. Parent directory visibility / fallback to PhysFS for RTP-only dirs. */
  bool parentExists = false;
  bool parentHidden = false;
  try {
    tyoverlay::StatInfo ps = ov->stat(dirRel);
    if (ps.exists && !ps.isDirectory)
      throw Exception(Exception::NoFileError, "%s", filename);
    parentExists = ps.exists;
    if (!ps.exists)
      parentHidden = ov->isHidden(dirRel);
  } catch (const tyoverlay::OverlayError &e) {
    if (e.code() != tyoverlay::ErrorCode::Unmanaged)
      throwOverlayException(e, filename);
    return false;
  }
  if (!parentExists) {
    if (parentHidden)
      throw Exception(Exception::NoFileError, "%s", filename);
    // Directory is not in the game overlay (for example an RTP-only folder):
    // fall back to the regular PhysFS search path.
    return false;
  }

  const bool ci = p->havePathCache;

  /* 3. Overlay merged directory listing (includes runtime upper additions). */
  std::vector<tyoverlay::DirEntry> overlayEntries;
  try {
    overlayEntries = ov->listDirectory(dirRel);
  } catch (const tyoverlay::OverlayError &e) {
    if (e.code() == tyoverlay::ErrorCode::Unmanaged)
      return false;
    throwOverlayException(e, filename);
  }
  for (size_t i = 0; i < overlayEntries.size(); ++i) {
    const tyoverlay::DirEntry &e = overlayEntries[i];
    if (e.isDirectory)
      continue;
    if (!matchOpenReadBase(e.name, base, ci))
      continue;
    std::string childRel = dirRel.empty() ? e.name : (dirRel + "/" + e.name);
    std::string lowerKey = strLower(childRel);
    if (!triedLower.insert(lowerKey).second)
      continue;
    bool hidden = false;
    try {
      hidden = ov->isHidden(childRel);
    } catch (const tyoverlay::OverlayError &) {
      hidden = true;
    }
    if (hidden)
      continue;
    std::string abs;
    try {
      abs = ov->backingPath(childRel);
    } catch (const tyoverlay::OverlayError &) {
      continue;
    }
    SDL_RWops ops;
    if (!openOverlayReadOps(ops, abs, false))
      continue;
    ++matchCount;
    const char *ext = findExt(e.name.c_str());
    if (handler.tryRead(ops, ext))
      return true;
  }

  /* 4. PhysFS / RTP / archive candidates not visible in the overlay. */
  if (p->havePathCache) {
    const std::vector<std::string> &fileList = p->fileLists[strLower(dirRel)];
    for (size_t i = 0; i < fileList.size(); ++i) {
      const std::string &name = fileList[i];
      if (!matchOpenReadBase(name, base, true))
        continue;
      std::string lowerChild = strLower(dirRel.empty() ? name : (dirRel + "/" + name));
      std::string mapped = p->pathCache.value(lowerChild, std::string());
      if (mapped.empty())
        continue;
      if (!triedLower.insert(strLower(mapped)).second)
        continue;
      bool inOverlay = false;
      bool hidden = false;
      try {
        inOverlay = ov->exists(mapped);
        if (!inOverlay)
          hidden = ov->isHidden(mapped);
      } catch (const tyoverlay::OverlayError &e) {
        if (e.code() != tyoverlay::ErrorCode::Unmanaged)
          hidden = true;
      }
      if (inOverlay || hidden)
        continue;
      PHYSFS_File *phys = PHYSFS_openRead(mapped.c_str());
      if (!phys)
        continue;
      SDL_RWops ops;
      initReadOps(phys, ops, false);
      ++matchCount;
      const char *ext = findExt(name.c_str());
      if (handler.tryRead(ops, ext))
        return true;
    }
  } else {
    const char *physDir = dirRel.empty() ? "" : dirRel.c_str();
    char **list = PHYSFS_enumerateFiles(physDir);
    if (list) {
      for (char **it = list; *it; ++it) {
        const std::string name = *it;
        if (!matchOpenReadBase(name, base, false))
          continue;
        std::string childRel = dirRel.empty() ? name : (dirRel + "/" + name);
        if (!triedLower.insert(strLower(childRel)).second)
          continue;
        bool inOverlay = false;
        bool hidden = false;
        try {
          inOverlay = ov->exists(childRel);
          if (!inOverlay)
            hidden = ov->isHidden(childRel);
        } catch (const tyoverlay::OverlayError &e) {
          if (e.code() != tyoverlay::ErrorCode::Unmanaged)
            hidden = true;
        }
        if (inOverlay || hidden)
          continue;
        PHYSFS_File *phys = PHYSFS_openRead(childRel.c_str());
        if (!phys)
          continue;
        SDL_RWops ops;
        initReadOps(phys, ops, false);
        ++matchCount;
        const char *ext = findExt(name.c_str());
        if (handler.tryRead(ops, ext))
          return true;
      }
      PHYSFS_freeList(list);
    }
  }

  if (matchCount == 0)
    throw Exception(Exception::NoFileError, "%s", filename);
  return true;
}

void FileSystem::openRead(OpenHandler &handler, const char *filename) {
  std::string physName(filename);
  if (p->overlay) {
    try {
      std::string rel = p->overlay->resolvePath(filename);
      if (rel.empty())
        throw Exception(Exception::NoFileError, "%s", filename);
      physName = rel;
      if (openOverlayOpenRead(p, handler, filename, rel))
        return;
    } catch (const tyoverlay::OverlayError &e) {
      if (e.code() != tyoverlay::ErrorCode::Unmanaged)
        throwOverlayException(e, filename);
      if (p->overlay->isInternalPath(filename))
        throw Exception(Exception::NoFileError, "%s", filename);
      physName = filename;
    }
  }
  std::string filename_nm = normalize(physName.c_str(), false, false);
  char buffer[512];
  size_t len = strcpySafe(buffer, filename_nm.c_str(), sizeof(buffer), -1);
  char *delim;

  if (p->havePathCache)
    for (size_t i = 0; i < len; ++i)
      buffer[i] = tolower(buffer[i]);

  /* Find the deliminator separating directory and file name */
  for (delim = buffer + len; delim > buffer; --delim)
    if (*delim == '/')
      break;

  const bool root = (delim == buffer);

  const char *file = buffer;
  const char *dir = "";

  if (!root) {
    /* Cut the buffer in half so we can use it
     * for both filename and directory path */
    *delim = '\0';
    file = delim + 1;
    dir = buffer;
  }
  OpenReadEnumData data(handler, file, len + buffer - delim - !root,
                        p->havePathCache ? &p->pathCache : 0, p->overlay);

  if (p->havePathCache) {
    /* Get the list of files contained in this directory
     * and manually iterate over them */
    const std::vector<std::string> &fileList = p->fileLists[dir];

    for (size_t i = 0; i < fileList.size(); ++i)
      openReadEnumCB(&data, dir, fileList[i].c_str());
  } else {
    PHYSFS_enumerate(dir, openReadEnumCB, &data);
  }

  if (data.physfsError)
    throw Exception(Exception::PHYSFSError, "PhysFS: %s", data.physfsError);

  if (data.matchCount == 0)
    throw Exception(Exception::NoFileError, "%s", filename);
}

void FileSystem::openReadRaw(SDL_RWops &ops, const char *filename,
                             bool freeOnClose) {
  std::string physName(filename);
  if (p->overlay) {
    try {
      std::string rel = p->overlay->resolvePath(filename);
      if (rel.empty())
        throw Exception(Exception::NoFileError, "%s", filename);
      physName = rel;
      tyoverlay::StatInfo st = p->overlay->stat(rel);
      if (st.exists) {
        if (st.isDirectory)
          throw Exception(Exception::NoFileError, "%s", filename);
        std::string abs = p->overlay->backingPath(rel);
        if (!openOverlayReadOps(ops, abs, freeOnClose))
          throw Exception(Exception::NoFileError, "%s", filename);
        return;
      }
      if (p->overlay->isHidden(rel))
        throw Exception(Exception::NoFileError, "%s", filename);
      // Not in the game overlay: fall back to PhysFS (RTP / archives) using rel.
    } catch (const tyoverlay::OverlayError &e) {
      if (e.code() != tyoverlay::ErrorCode::Unmanaged)
        throwOverlayException(e, filename);
      if (p->overlay->isInternalPath(filename))
        throw Exception(Exception::NoFileError, "%s", filename);
      physName = filename;
    }
  }

  PHYSFS_File *handle = PHYSFS_openRead(normalize(physName.c_str(), 0, 0).c_str());

  if (!handle)
    throw Exception(Exception::NoFileError, "%s", filename);

  initReadOps(handle, ops, freeOnClose);
    return;
}

std::string FileSystem::normalize(const char *pathname, bool preferred,
                            bool absolute) {
    return filesystemImpl::normalizePath(pathname, preferred, absolute);
}

bool FileSystem::exists(const char *filename) {
  std::string physName(filename);
  if (p->overlay) {
    try {
      std::string rel = p->overlay->resolvePath(filename);
      physName = rel;
      if (p->overlay->exists(rel))
        return true;
      if (p->overlay->isHidden(rel))
        return false;
    } catch (const tyoverlay::OverlayError &e) {
      if (e.code() != tyoverlay::ErrorCode::Unmanaged)
        return false;
      if (p->overlay->isInternalPath(filename))
        return false;
      physName = filename;
    }
  }
  return PHYSFS_exists(normalize(physName.c_str(), false, false).c_str());
}

const char *FileSystem::desensitize(const char *filename) {
  std::string fn_lower(filename);
    
  std::transform(fn_lower.begin(), fn_lower.end(), fn_lower.begin(), [](unsigned char c){
      return std::tolower(c);
  });
  if (p->havePathCache && p->pathCache.contains(fn_lower))
    return p->pathCache[fn_lower].c_str();
  return filename;
}
