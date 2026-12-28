/*
** overlay-binding.cpp
**
** Tyranor Next mkxp-z Android port: Ruby File / IO / Dir / FileTest adapter
** for the persistent write overlay.
**
** Only loaded when the overlay is enabled (config overlayRoot). The native
** OverlayFS module exposes overlay primitives; the embedded Ruby script wraps
** Ruby's file APIs so that managed game paths resolve through the overlay
** while unmanaged absolute read-only paths keep their original behavior.
**
** This file is part of the Tyranor Next mkxp-z port and is distributed under
** the same license as mkxp-z (GPL-2.0-or-later; GPL-3.0-or-later when built
** with OpenSSL features).
*/

#include "android/platform/overlay.h"

#include "filesystem.h"
#include "sharedstate.h"
#include "binding-util.h"
#include "exception.h"
#include "host_hooks.h"

#if RAPI_FULL > 187
#include <ruby/encoding.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace {

VALUE utf8Str(const std::string &s) {
#if RAPI_FULL > 187
    return rb_utf8_str_new(s.data(), (long)s.size());
#else
    return rb_str_new(s.data(), (long)s.size());
#endif
}

tyoverlay::Overlay *overlayOrRaise() {
    tyoverlay::Overlay *ov = (shState && shState->fileSystem().overlay())
                                 ? shState->fileSystem().overlay()
                                 : NULL;
    if (!ov)
        rb_raise(rb_eRuntimeError, "overlay is not enabled");
    return ov;
}

std::string valueToPath(VALUE v) {
    StringValue(v);
    return std::string(RSTRING_PTR(v), (size_t)RSTRING_LEN(v));
}

std::string resolveOverlayPath(tyoverlay::Overlay *ov, const std::string &path) {
    try {
        return ov->resolvePath(path);
    } catch (const tyoverlay::OverlayError &e) {
        if (e.code() == tyoverlay::ErrorCode::Unmanaged && ov->isInternalPath(path))
            throw tyoverlay::OverlayError(tyoverlay::ErrorCode::PermissionDenied, EACCES,
                                          "overlay internal path");
        throw;
    }
}

void raiseOverlayError(const tyoverlay::OverlayError &e, VALUE pathV) {
    if (e.code() == tyoverlay::ErrorCode::Unmanaged) {
        VALUE overlayMod = rb_const_get(rb_cObject, rb_intern("OverlayFS"));
        VALUE cls = rb_const_get(overlayMod, rb_intern("Unmanaged"));
        rb_exc_raise(rb_exc_new2(cls, "path is outside the overlay-managed roots"));
    }
    if (e.code() == tyoverlay::ErrorCode::RecoveryFailed) {
        rb_raise(rb_eIOError, "overlay recovery failed");
    }
    errno = tyoverlay::errnoForCode(e.code());
    if (!NIL_P(pathV) && RB_TYPE_P(pathV, RUBY_T_STRING))
        rb_sys_fail_str(pathV);
    else
        rb_sys_fail("overlay operation");
}

VALUE gFileClass = Qnil;

static std::string upperBackingForWrite(tyoverlay::Overlay *ov, const std::string &rel) {
    tyoverlay::StatInfo st = ov->stat(rel);
    if (!st.exists)
        throw tyoverlay::OverlayError(tyoverlay::ErrorCode::NotFound, ENOENT, "path missing");
    bool fromUpper = false;
    std::string abs = ov->backingPath(rel, &fromUpper);
    if (!fromUpper)
        throw tyoverlay::OverlayError(tyoverlay::ErrorCode::ReadOnly, EROFS, "lower layer is read-only");
    return abs;
}

// ---- OverlayFS module functions -------------------------------------------

RB_METHOD(ovStat) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        tyoverlay::StatInfo st = overlayOrRaise()->stat(rel);
        if (!st.exists)
            return Qnil;
        VALUE h = rb_hash_new();
        rb_hash_aset(h, ID2SYM(rb_intern("dir")), rb_bool_new(st.isDirectory));
        rb_hash_aset(h, ID2SYM(rb_intern("size")), ULL2NUM((unsigned long long)st.size));
        rb_hash_aset(h, ID2SYM(rb_intern("mtime")), LL2NUM((long long)st.mtimeSec));
        rb_hash_aset(h, ID2SYM(rb_intern("mtime_nsec")), LONG2NUM((long)st.mtimeNsec));
        rb_hash_aset(h, ID2SYM(rb_intern("from_upper")), rb_bool_new(st.fromUpper));
        return h;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovList) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        std::vector<tyoverlay::DirEntry> entries = overlayOrRaise()->listDirectory(rel);
        VALUE arr = rb_ary_new2((long)entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            VALUE pair = rb_assoc_new(
                utf8Str(entries[i].name),
                rb_bool_new(entries[i].isDirectory));
            rb_ary_push(arr, pair);
        }
        return arr;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovLogicalPath) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        std::string abs = overlayOrRaise()->logicalPath(rel);
        return utf8Str(abs);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovDisplayPath) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string rel = resolveOverlayPath(ov, valueToPath(pathV));
        const std::string &lower = ov->lowerRoot();
        if (rel.empty())
            return utf8Str(lower);
        if (!lower.empty() && lower[lower.size() - 1] == '/')
            return utf8Str(lower + rel);
        return utf8Str(lower + "/" + rel);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovLowerRoot) {
    RB_UNUSED_PARAM;
    try {
        const std::string &p = overlayOrRaise()->lowerRoot();
        return utf8Str(p);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovInternalPath) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        return rb_bool_new(overlayOrRaise()->isInternalPath(valueToPath(pathV)));
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qfalse;
}

RB_METHOD(ovRead) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        std::string data = overlayOrRaise()->readFile(rel);
        return rb_str_new(data.data(), (long)data.size());
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovWrite) {
    RB_UNUSED_PARAM;
    VALUE pathV, dataV, appendV = Qnil;
    rb_scan_args(argc, argv, "21", &pathV, &dataV, &appendV);
    bool append = RTEST(appendV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        StringValue(dataV);
        std::string data(RSTRING_PTR(dataV), (size_t)RSTRING_LEN(dataV));
        overlayOrRaise()->writeFile(rel, data, append);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovMkdir) {
    RB_UNUSED_PARAM;
    VALUE pathV, parentsV = Qnil;
    rb_scan_args(argc, argv, "11", &pathV, &parentsV);
    bool parents = RTEST(parentsV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        overlayOrRaise()->makeDirectory(rel, parents);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovRmdir) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        overlayOrRaise()->removeDirectory(rel);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovUnlink) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        overlayOrRaise()->removeFile(rel);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovRmtree) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        overlayOrRaise()->removeAll(rel);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovRename) {
    RB_UNUSED_PARAM;
    VALUE fromV, toV;
    rb_scan_args(argc, argv, "2", &fromV, &toV);
    try {
        std::string fromRel = resolveOverlayPath(overlayOrRaise(), valueToPath(fromV));
        std::string toRel = resolveOverlayPath(overlayOrRaise(), valueToPath(toV));
        overlayOrRaise()->rename(fromRel, toRel);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, fromV);
    }
    return Qnil;
}

RB_METHOD(ovTruncate) {
    RB_UNUSED_PARAM;
    VALUE pathV, sizeV;
    rb_scan_args(argc, argv, "2", &pathV, &sizeV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        overlayOrRaise()->truncateFile(rel, (uint64_t)NUM2ULL(sizeV));
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovFileStat) {
    RB_UNUSED_PARAM;
    VALUE pathV;
    rb_scan_args(argc, argv, "1", &pathV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string rel = resolveOverlayPath(ov, valueToPath(pathV));
        tyoverlay::StatInfo st = ov->stat(rel);
        if (!st.exists)
            throw tyoverlay::OverlayError(tyoverlay::ErrorCode::NotFound, ENOENT, "stat missing");
        std::string abs = ov->backingPath(rel);
        VALUE fileCls = rb_const_get(rb_cObject, rb_intern("File"));
        VALUE statCls = rb_const_get(fileCls, rb_intern("Stat"));
        VALUE arg = utf8Str(abs);
        return rb_class_new_instance(1, &arg, statCls);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovChmodPath) {
    RB_UNUSED_PARAM;
    VALUE pathV, modeV;
    rb_scan_args(argc, argv, "2", &pathV, &modeV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string rel = resolveOverlayPath(ov, valueToPath(pathV));
        std::string abs = upperBackingForWrite(ov, rel);
        int mode = NUM2INT(modeV);
        if (::chmod(abs.c_str(), (mode_t)mode) != 0)
            rb_sys_fail_str(pathV);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovChownPath) {
    RB_UNUSED_PARAM;
    VALUE pathV, ownerV, groupV;
    rb_scan_args(argc, argv, "3", &pathV, &ownerV, &groupV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string rel = resolveOverlayPath(ov, valueToPath(pathV));
        std::string abs = upperBackingForWrite(ov, rel);
        int owner = NUM2INT(ownerV);
        int group = NUM2INT(groupV);
        if (::chown(abs.c_str(), (uid_t)owner, (gid_t)group) != 0)
            rb_sys_fail_str(pathV);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovUtimePath) {
    RB_UNUSED_PARAM;
    VALUE pathV, asecV, ansecV, msecV, mnsecV;
    rb_scan_args(argc, argv, "5", &pathV, &asecV, &ansecV, &msecV, &mnsecV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string rel = resolveOverlayPath(ov, valueToPath(pathV));
        std::string abs = upperBackingForWrite(ov, rel);
        struct timespec times[2];
        times[0].tv_sec = (time_t)NUM2LL(asecV);
        times[0].tv_nsec = (long)NUM2LL(ansecV);
        times[1].tv_sec = (time_t)NUM2LL(msecV);
        times[1].tv_nsec = (long)NUM2LL(mnsecV);
        if (::utimensat(AT_FDCWD, abs.c_str(), times, 0) != 0)
            rb_sys_fail_str(pathV);
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

RB_METHOD(ovIdenticalPaths) {
    RB_UNUSED_PARAM;
    VALUE aV, bV;
    rb_scan_args(argc, argv, "2", &aV, &bV);
    try {
        tyoverlay::Overlay *ov = overlayOrRaise();
        std::string relA = resolveOverlayPath(ov, valueToPath(aV));
        std::string relB = resolveOverlayPath(ov, valueToPath(bV));
        tyoverlay::StatInfo stA = ov->stat(relA);
        tyoverlay::StatInfo stB = ov->stat(relB);
        if (!stA.exists || !stB.exists)
            return Qfalse;
        std::string absA = ov->backingPath(relA);
        std::string absB = ov->backingPath(relB);
        struct stat sa, sb;
        if (::stat(absA.c_str(), &sa) != 0 || ::stat(absB.c_str(), &sb) != 0)
            return Qfalse;
        return rb_bool_new(sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, aV);
    }
    return Qfalse;
}

RB_METHOD(ovProcessLaunchAllowed) {
    RB_UNUSED_PARAM;
    return rb_bool_new(mkxp_host_hooks::allowProcessLaunch());
}

void overlayFileFree(void *ptr) {
    if (!ptr)
        return;
    try {
        delete static_cast<tyoverlay::OverlayFile *>(ptr);
    } catch (...) {
    }
}

tyoverlay::OverlayFile *getOverlayFile(VALUE self) {
    tyoverlay::OverlayFile *fh = NULL;
    Data_Get_Struct(self, tyoverlay::OverlayFile, fh);
    if (!fh)
        rb_raise(rb_eIOError, "uninitialized overlay file");
    return fh;
}

RB_METHOD(ovOpen) {
    RB_UNUSED_PARAM;
    VALUE pathV, flagsV;
    rb_scan_args(argc, argv, "2", &pathV, &flagsV);
    try {
        std::string rel = resolveOverlayPath(overlayOrRaise(), valueToPath(pathV));
        std::unique_ptr<tyoverlay::OverlayFile> fh =
            overlayOrRaise()->openFile(rel, NUM2INT(flagsV));
        tyoverlay::OverlayFile *raw = fh.release();
        VALUE obj = Data_Wrap_Struct(gFileClass, 0, overlayFileFree, raw);
        return obj;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, pathV);
    }
    return Qnil;
}

// ---- OverlayFS::File methods ----------------------------------------------

RB_METHOD(ovFileRead) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    VALUE lenV = Qnil;
    rb_scan_args(argc, argv, "01", &lenV);
    try {
        if (NIL_P(lenV)) {
            uint64_t sz = fh->size();
            uint64_t pos = fh->tell();
            if (pos >= sz)
                return rb_str_new("", 0);
            std::string out((size_t)(sz - pos), '\0');
            size_t got = 0;
            while (got < out.size()) {
                size_t n = fh->read(&out[got], out.size() - got);
                if (n == 0)
                    break;
                got += n;
            }
            out.resize(got);
            return rb_str_new(out.data(), (long)out.size());
        }
        long len = NUM2LONG(lenV);
        if (len < 0)
            rb_raise(rb_eArgError, "negative length %ld given", len);
        if (len == 0)
            return rb_str_new("", 0);
        std::string out((size_t)len, '\0');
        size_t n = fh->read(&out[0], (size_t)len);
        if (n == 0)
            return Qnil;
        out.resize(n);
        return rb_str_new(out.data(), (long)out.size());
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileWrite) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    VALUE dataV;
    rb_scan_args(argc, argv, "1", &dataV);
    StringValue(dataV);
    try {
        fh->write(RSTRING_PTR(dataV), (size_t)RSTRING_LEN(dataV));
        return LONG2NUM((long)RSTRING_LEN(dataV));
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileSeek) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    VALUE offV, whenceV = INT2FIX(SEEK_SET);
    rb_scan_args(argc, argv, "11", &offV, &whenceV);
    try {
        fh->seek(NUM2LL(offV), NUM2INT(whenceV));
        return INT2FIX(0);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFilePos) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    try {
        return LL2NUM((long long)fh->tell());
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFilePosSet) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    VALUE valV;
    rb_scan_args(argc, argv, "1", &valV);
    try {
        fh->seek(NUM2LL(valV), SEEK_SET);
        return valV;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileTruncate) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    VALUE sizeV;
    rb_scan_args(argc, argv, "1", &sizeV);
    try {
        fh->truncate((uint64_t)NUM2ULL(sizeV));
        return INT2FIX(0);
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileFlush) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    try {
        fh->flush();
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileClose) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    try {
        fh->close();
        return Qnil;
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileClosed) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    return rb_bool_new(fh->closed());
}

RB_METHOD(ovFileSize) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    try {
        return LL2NUM((long long)fh->size());
    } catch (const tyoverlay::OverlayError &e) {
        raiseOverlayError(e, Qnil);
    }
    return Qnil;
}

RB_METHOD(ovFileReadable) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    return rb_bool_new(fh->readable());
}

RB_METHOD(ovFileWritable) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    return rb_bool_new(fh->writable());
}

RB_METHOD(ovFilePath) {
    RB_UNUSED_PARAM;
    tyoverlay::OverlayFile *fh = getOverlayFile(self);
    const std::string &p = fh->path();
    return utf8Str(p);
}

// ---- Embedded Ruby adapter -------------------------------------------------

const char overlayRubyAdapter[] = R"MKXP_OVERLAY_RB(# Tyranor overlay Ruby file-access adapter.
# Loaded only when the persistent write overlay is enabled.
module OverlayFS
  READ      = 1
  WRITE     = 2
  APPEND    = 4
  CREATE    = 8
  TRUNCATE  = 16
  EXCLUSIVE = 32

  module Util
    module_function

    def type_error(path)
      name = path.nil? ? "nil" : path.class.to_s
      raise TypeError, "no implicit conversion of #{name} into String"
    end

    def path_string(path)
      return path if path.is_a?(String)
      if path.respond_to?(:to_path)
        p = path.to_path
        return p if p.is_a?(String)
        raise TypeError, "no implicit conversion of #{p.nil? ? 'nil' : p.class} into String"
      end
      type_error(path)
    end

    def path_like?(path)
      return true if path.is_a?(String)
      path.respond_to?(:to_path)
    end

    def classify_string(p)
      return [:empty, nil] if p.empty?
      begin
        st = OverlayFS.stat(p)
        [:managed, st]
      rescue OverlayFS::Unmanaged
        [:unmanaged, nil]
      rescue Errno::EACCES, Errno::EINVAL
        [:denied, nil]
      end
    end

    def classify(path)
      p = path_string(path)
      kind, st = classify_string(p)
      [kind, p, st]
    end

    def write_call
      begin
        yield
      rescue OverlayFS::Unmanaged
        raise Errno::EROFS, "path is outside the overlay-managed game root"
      end
    end

    def stat_time(st)
      sec = st[:mtime].to_i
      nsec = st[:mtime_nsec].to_i
      nsec == 0 ? Time.at(sec) : Time.at(sec, nsec, :nsec)
    end

    def parse_mode(mode)
      if mode.is_a?(Integer)
        flags = 0
        acc = mode & 3
        if acc == ::File::WRONLY
          flags |= WRITE
        elsif acc == ::File::RDWR
          flags |= READ | WRITE
        elsif acc == ::File::RDONLY
          flags |= READ
        else
          raise ArgumentError, "invalid access mode #{mode}"
        end
        flags |= CREATE if (mode & ::File::CREAT) != 0
        flags |= TRUNCATE if (mode & ::File::TRUNC) != 0
        flags |= APPEND if (mode & ::File::APPEND) != 0
        flags |= EXCLUSIVE if (mode & ::File::EXCL) != 0
        read_only = (flags & WRITE) == 0 && (flags & CREATE) == 0 &&
                    (flags & TRUNCATE) == 0 && (flags & APPEND) == 0
        return [flags, read_only, false, "r", mode]
      end
      if mode.nil?
        m = "r"
        orig = "r"
      elsif mode.is_a?(String)
        m = mode
        orig = mode
      elsif mode.respond_to?(:to_str)
        m = mode.to_str
        unless m.is_a?(String)
          raise TypeError, "no implicit conversion of #{m.nil? ? 'nil' : m.class} into String"
        end
        orig = m
      else
        raise TypeError, "no implicit conversion of #{mode.nil? ? 'nil' : mode.class} into String"
      end
      main = m.split(":").first
      main = "r" if main.nil? || main.empty?
      rw = main[0, 1]
      plus = main.include?("+")
      bin = main.include?("b")
      flags = 0
      read_only = false
      case rw
      when "r"
        flags |= READ
        if plus
          flags |= WRITE
        else
          read_only = true
        end
      when "w"
        flags |= WRITE | CREATE | TRUNCATE
        flags |= READ if plus
      when "a"
        flags |= WRITE | CREATE | APPEND
        flags |= READ if plus
      else
        raise ArgumentError, "invalid access mode #{m}"
      end
      flags |= EXCLUSIVE if main.include?("x")
      [flags, read_only, bin, m, orig]
    end

    def time_parts(value)
      t = value.is_a?(Time) ? value : Time.at(value)
      [t.to_i, t.nsec]
    end

    def capture_singleton(klass, name)
      sc = klass.singleton_class
      if sc.method_defined?(name) || sc.private_method_defined?(name) ||
         sc.protected_method_defined?(name)
        sc.instance_method(name)
      else
        nil
      end
    end

    def capture_instance(klass, name)
      if klass.method_defined?(name) || klass.private_method_defined?(name) ||
         klass.protected_method_defined?(name)
        klass.instance_method(name)
      else
        nil
      end
    end

    def process_launch_allowed?
      if OverlayFS.respond_to?(:process_launch_allowed?)
        OverlayFS.process_launch_allowed? ? true : false
      else
        false
      end
    end

    def ensure_process_launch_allowed!
      unless process_launch_allowed?
        raise Errno::EACCES, "process launch is not available on this host"
      end
    end
  end

  module RubyGlob
    module_function

    def list_children(prefix)
      begin
        OverlayFS.list(prefix).map { |e| [e[0], e[1]] }
      rescue Errno::ENOENT, Errno::ENOTDIR, Errno::EACCES, Errno::EINVAL
        []
      rescue OverlayFS::Unmanaged
        []
      end
    end

    def list_dirs(prefix)
      list_children(prefix).select { |e| e[1] }.map { |e| e[0] }
    end

    def brace_expand(pattern)
      start = pattern.index("{")
      return [pattern] if start.nil?
      depth = 0
      finish = nil
      i = start
      while i < pattern.length
        ch = pattern[i]
        if ch == "{"
          depth += 1
        elsif ch == "}"
          depth -= 1
          if depth == 0
            finish = i
            break
          end
        end
        i += 1
      end
      return [pattern] if finish.nil?
      prefix = pattern[0...start]
      body = pattern[(start + 1)...finish]
      suffix = pattern[(finish + 1)..-1] || ""
      parts = []
      d = 0
      cur = +""
      body.each_char do |ch|
        if ch == "{"
          d += 1
          cur << ch
        elsif ch == "}"
          d -= 1
          cur << ch
        elsif ch == "," && d == 0
          parts << cur
          cur = +""
        else
          cur << ch
        end
      end
      parts << cur
      out = []
      parts.each do |part|
        brace_expand(prefix + part + suffix).each { |p| out << p }
      end
      out
    end

    def walk(parts, idx, prefix, out, flags)
      if idx >= parts.size
        unless prefix.empty?
          begin
            st = OverlayFS.stat(prefix)
            out << prefix if st
          rescue OverlayFS::Unmanaged, Errno::ENOENT, Errno::ENOTDIR, Errno::EACCES
          end
        end
        return
      end
      part = parts[idx]
      if part == "**"
        walk(parts, idx + 1, prefix, out, flags)
        list_dirs(prefix).each do |d|
          child = prefix.empty? ? d : "#{prefix}/#{d}"
          walk(parts, idx, child, out, flags)
        end
        return
      end
      if part == "." || part.empty?
        walk(parts, idx + 1, prefix, out, flags)
        return
      end
      names = list_children(prefix)
      fflags = ::File::FNM_PATHNAME
      fflags |= ::File::FNM_DOTMATCH if (flags & ::File::FNM_DOTMATCH) != 0
      names.each do |name, is_dir|
        if name.start_with?(".") && !part.start_with?(".") && (flags & ::File::FNM_DOTMATCH) == 0
          next
        end
        next unless ::File.fnmatch(part, name, fflags)
        child = prefix.empty? ? name : "#{prefix}/#{name}"
        if idx + 1 == parts.size
          out << child
        elsif is_dir
          walk(parts, idx + 1, child, out, flags)
        end
      end
    end

    def glob_one(pattern, flags)
      pat = pattern.to_s.gsub("\\", "/")
      expanded = brace_expand(pat)
      results = []
      expanded.each do |ep|
        parts = ep.split("/").reject { |s| s.empty? || s == "." }
        next if parts.empty?
        walk(parts, 0, "", results, flags)
      end
      results
    end
  end

  def self.__mkxp_parse_mode(mode)
    OverlayFS::Util.parse_mode(mode)
  end

  module Adapter
    module_function

    def call_orig(orig, recv, args, kw = nil, blk = nil)
      raise NoMethodError, "original method is not available" if orig.nil?
      if kw && !kw.empty?
        orig.bind_call(recv, *args, **kw, &blk)
      else
        orig.bind_call(recv, *args, &blk)
      end
    end

    def unmanaged_dir_entries(orig_dir_open, orig_dir_read, p, rest, kw)
      entries = []
      open_args = [p] + rest
      orig_dir_open.bind_call(::Dir, *open_args, **(kw || {})) do |d|
        while (e = orig_dir_read.bind_call(d))
          entries << e
        end
      end
      entries
    end

    # ---- ::File singleton operations --------------------------------------

    def file_open(orig_open, recv, args, kw, blk)
      return call_orig(orig_open, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      mode_arg = rest.empty? ? "r" : rest[0]
      flags, read_only, bin, mode_str, orig_mode = Util.parse_mode(mode_arg)
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        if read_only
          new_args = [p] + rest.dup
          new_args[1] = orig_mode unless rest.empty?
          return call_orig(orig_open, recv, new_args, kw, blk)
        end
        raise Errno::EROFS, "path is outside the overlay-managed game root"
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      bin = true if kw && kw[:binmode]
      io = OverlayIO.new(p, flags, mode_str, bin, kw || {})
      if blk
        begin
          return blk.call(io)
        ensure
          io.close unless io.closed?
        end
      end
      io
    end

    def file_new(orig_new, recv, args, kw, blk)
      file_open(orig_new, recv, args, kw, nil)
    end

    def file_read(orig_read, recv, args, kw, blk)
      return call_orig(orig_read, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      if rest.size > 2
        raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 1..3)"
      end
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_read, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      length = rest[0]
      offset = rest[1]
      unless offset.nil?
        off = offset.respond_to?(:to_int) ? offset.to_int : offset
        if off.is_a?(Integer) && off < 0
          raise ArgumentError, "negative offset #{off} given"
        end
        offset = off
      end
      opts = kw ? kw.dup : {}
      mode = opts.delete(:mode) || "r"
      flags, _read_only, bin, mode_str, _ = Util.parse_mode(mode)
      io = OverlayIO.new(p, flags, mode_str, bin, opts)
      begin
        io.seek(offset, ::IO::SEEK_SET) unless offset.nil? || offset == 0
        if length.nil?
          io.read
        else
          io.read(length)
        end
      ensure
        io.close unless io.closed?
      end
    end

    def file_binread(orig_read, recv, args, kw, blk)
      return call_orig(orig_read, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      if rest.size > 2
        raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 1..3)"
      end
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_read, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      length = rest[0]
      offset = rest[1]
      unless offset.nil?
        off = offset.respond_to?(:to_int) ? offset.to_int : offset
        if off.is_a?(Integer) && off < 0
          raise ArgumentError, "negative offset #{off} given"
        end
        offset = off
      end
      opts = kw ? kw.dup : {}
      opts.delete(:mode)
      flags, _read_only, _bin, mode_str, _ = Util.parse_mode("rb")
      io = OverlayIO.new(p, flags, mode_str, true, opts)
      begin
        io.seek(offset, ::IO::SEEK_SET) unless offset.nil? || offset == 0
        if length.nil?
          io.read
        else
          io.read(length)
        end
      ensure
        io.close unless io.closed?
      end
    end

    def file_readlines(orig_read, recv, args, kw, blk)
      return call_orig(orig_read, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_read, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      opts = kw ? kw.dup : {}
      chomp = opts.delete(:chomp)
      mode = opts.delete(:mode) || "r"
      flags, _read_only, bin, mode_str, _ = Util.parse_mode(mode)
      io = OverlayIO.new(p, flags, mode_str, bin, opts)
      begin
        lines = io.readlines(*rest)
        lines.each(&:chomp!) if chomp
        lines
      ensure
        io.close unless io.closed?
      end
    end

    def file_foreach(orig_read, recv, args, kw, blk)
      return call_orig(orig_read, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_read, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      return enum_for(:foreach, *args, **kw) unless blk
      opts = kw ? kw.dup : {}
      chomp = opts.delete(:chomp)
      mode = opts.delete(:mode) || "r"
      flags, _read_only, bin, mode_str, _ = Util.parse_mode(mode)
      io = OverlayIO.new(p, flags, mode_str, bin, opts)
      begin
        io.each_line(*rest) do |line|
          line = line.chomp if chomp
          blk.call(line)
        end
        nil
      ensure
        io.close unless io.closed?
      end
    end

    def file_query(orig, recv, args, kw, blk, op)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig, recv, [p] + rest, kw, blk)
      end
      if kind == :denied
        case op
        when :exist?, :file?, :directory?, :symlink?, :readable?, :writable?, :executable?, :zero?, :empty?
          return false
        when :size?
          return nil
        else
          raise Errno::EACCES, "path rejected by overlay"
        end
      end
      if kind == :empty || st.nil?
        case op
        when :exist?, :file?, :directory?, :symlink?, :readable?, :writable?, :executable?, :zero?, :empty?
          return false
        when :size?
          return nil
        else
          raise Errno::ENOENT, "No such file or directory"
        end
      end
      case op
      when :exist?
        true
      when :file?
        !st[:dir]
      when :directory?
        st[:dir] ? true : false
      when :symlink?
        false
      when :size
        st[:size]
      when :size?
        st[:dir] ? nil : (st[:size] > 0 ? st[:size] : nil)
      when :zero?, :empty?
        st[:dir] ? false : st[:size] == 0
      when :mtime, :atime, :ctime
        Util.stat_time(st)
      when :stat, :lstat
        OverlayFS.file_stat(p)
      when :ftype
        st[:dir] ? "directory" : "file"
      when :readable?
        true
      when :writable?
        true
      when :executable?
        st[:dir] ? true : false
      end
    end

    def file_identical(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.size < 2
      pa = Util.path_string(args[0])
      pb = Util.path_string(args[1])
      ka, sa = Util.classify_string(pa)
      kb, sb = Util.classify_string(pb)
      if ka == :unmanaged || kb == :unmanaged
        return call_orig(orig, recv, [pa, pb], kw, blk)
      end
      return false if ka == :denied || kb == :denied ||
                      ka == :empty || kb == :empty || sa.nil? || sb.nil?
      begin
        OverlayFS.identical_paths?(pa, pb) ? true : false
      rescue OverlayFS::Unmanaged
        call_orig(orig, recv, [pa, pb], kw, blk)
      end
    end

    def file_realpath(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      return call_orig(orig, recv, [p] + rest, kw, blk) if p.empty?
      OverlayFS.logical_path(p)
    end

    def file_readlink(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, _st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::EINVAL, "not a symlink"
    end

    def file_write(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given 0, expected 2..3)" if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      raise ArgumentError, "wrong number of arguments (given 1, expected 2..3)" if rest.empty?
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        raise Errno::EROFS, "path is outside the overlay-managed game root"
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      data = rest[0]
      offset = nil
      mode = kw ? kw[:mode] : nil
      extra = rest[1..-1] || []
      if extra.size >= 1
        if extra[0].is_a?(Integer)
          offset = extra[0]
        elsif extra[0].is_a?(String)
          mode = extra[0]
        end
      end
      data_str = data.is_a?(String) ? data : data.to_s
      opts = kw ? kw.dup : {}
      if offset.nil? && (mode.nil? || mode.to_s == "w" || mode.to_s == "wb")
        Util.write_call { OverlayFS.write(p, data_str, false) }
        return data_str.bytesize
      end
      flags, _ro, bin, mode_str, _ = Util.parse_mode(mode || (offset ? "r+" : "w"))
      flags |= OverlayFS::READ | OverlayFS::WRITE | OverlayFS::CREATE if offset
      io = OverlayIO.new(p, flags, mode_str, bin || opts[:binmode], opts)
      begin
        io.seek(offset, ::IO::SEEK_SET) if offset
        io.write(data_str)
      ensure
        io.close unless io.closed?
      end
      data_str.bytesize
    end

    def file_binwrite(recv, args, kw, blk)
      opts = kw ? kw.dup : {}
      opts[:binmode] = true
      file_write(recv, args, opts, blk)
    end

    def file_delete(recv, args, kw, blk)
      args.each do |path|
        p = Util.path_string(path)
        raise Errno::ENOENT, "No such file or directory" if p.empty?
        Util.write_call { OverlayFS.unlink(p) }
      end
      args.size
    end

    def file_rename(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 2)" if args.size != 2
      pf = Util.path_string(args[0])
      pt = Util.path_string(args[1])
      raise Errno::ENOENT, "No such file or directory" if pf.empty? || pt.empty?
      Util.write_call { OverlayFS.rename(pf, pt) }
      0
    end

    def file_truncate(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 2)" if args.size != 2
      p = Util.path_string(args[0])
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      len = args[1]
      unless len.respond_to?(:to_int)
        raise TypeError, "no implicit conversion of #{len.nil? ? 'nil' : len.class} into Integer"
      end
      Util.write_call { OverlayFS.truncate(p, len.to_int) }
      0
    end

    def file_chmod(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 2+)" if args.size < 2
      mode = args[0]
      args[1..-1].each do |path|
        p = Util.path_string(path)
        raise Errno::ENOENT, "No such file or directory" if p.empty?
        Util.write_call { OverlayFS.chmod_path(p, mode) }
      end
      args.size - 1
    end

    def file_chown(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 3+)" if args.size < 3
      owner = args[0]
      group = args[1]
      g = group.nil? ? -1 : group
      args[2..-1].each do |path|
        p = Util.path_string(path)
        raise Errno::ENOENT, "No such file or directory" if p.empty?
        Util.write_call { OverlayFS.chown_path(p, owner, g) }
      end
      args.size - 2
    end

    def file_utime(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given #{args.size}, expected 3+)" if args.size < 3
      asec, ansec = Util.time_parts(args[0])
      msec, mnsec = Util.time_parts(args[1])
      args[2..-1].each do |path|
        p = Util.path_string(path)
        raise Errno::ENOENT, "No such file or directory" if p.empty?
        Util.write_call { OverlayFS.utime_path(p, asec, ansec, msec, mnsec) }
      end
      args.size - 2
    end

    def file_sysopen(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given 0, expected 1+)" if args.empty?
      p = Util.path_string(args[0])
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        raise Errno::EROFS, "path is outside the overlay-managed game root"
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty? || st.nil?
      raise Errno::ENOTSUP, "sysopen is not supported by the overlay"
    end

    def file_unsupported(recv, args, kw, blk)
      raise Errno::ENOTSUP, "operation is not supported by the overlay"
    end

    # ---- ::IO singleton operations ---------------------------------------

    def io_open(orig_open, orig_file_open, recv, args, kw, blk)
      return call_orig(orig_open, recv, args, kw, blk) if args.empty?
      path = args[0]
      if Util.path_like?(path)
        return file_open(orig_file_open, ::File, [path] + (args[1..-1] || []), kw, blk)
      end
      if path.is_a?(Integer)
        if path >= 0 && path <= 2
          return call_orig(orig_open, recv, args, kw, blk)
        end
        raise Errno::EACCES, "file descriptor wrapping is not supported by the overlay"
      end
      call_orig(orig_open, recv, args, kw, blk)
    end

    def io_new(orig_new, orig_file_new, recv, args, kw, blk)
      return call_orig(orig_new, recv, args, kw, blk) if args.empty?
      path = args[0]
      if recv == ::File || (recv.is_a?(Class) && recv <= ::File)
        return file_new(orig_file_new, recv, args, kw, blk)
      end
      if path.is_a?(Integer)
        if path >= 0 && path <= 2
          return call_orig(orig_new, recv, args, kw, blk)
        end
        raise Errno::EACCES, "file descriptor wrapping is not supported by the overlay"
      end
      call_orig(orig_new, recv, args, kw, blk)
    end

    def io_copy_stream(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.size < 2
      src = args[0]
      dst = args[1]
      rest = args[2..-1] || []
      src_overlay = src.class.name == "OverlayIO"
      dst_overlay = dst.class.name == "OverlayIO"
      src_path = Util.path_like?(src) && !(src.is_a?(::IO) || src_overlay)
      dst_path = Util.path_like?(dst) && !(dst.is_a?(::IO) || dst_overlay)
      if !src_path && !dst_path && !src_overlay && !dst_overlay
        return call_orig(orig, recv, args, kw, blk)
      end
      src_io = src
      dst_io = dst
      opened = []
      begin
        if src_path
          src_io = ::File.open(src, "rb")
          opened << src_io
        end
        if dst_path
          dst_io = ::File.open(dst, "wb")
          opened << dst_io
        end
        copy_length = rest[0]
        src_offset = rest[1]
        src_io.seek(src_offset) if src_offset
        total = 0
        while copy_length.nil? || total < copy_length
          want = copy_length.nil? ? 65536 : [65536, copy_length - total].min
          break if want <= 0
          chunk = src_io.read(want)
          break if chunk.nil? || chunk.empty?
          dst_io.write(chunk)
          total += chunk.bytesize
        end
        total
      ensure
        opened.each { |io| io.close unless io.closed? }
      end
    end

    def process_gate(orig, recv, args, kw, blk)
      Util.ensure_process_launch_allowed!
      call_orig(orig, recv, args, kw, blk)
    end

    def kernel_open(orig_kernel_open, orig_file_open, recv, args, kw, blk)
      return call_orig(orig_kernel_open, recv, args, kw, blk) if args.empty?
      path = args[0]
      if Util.path_like?(path)
        p = Util.path_string(path)
        if p.start_with?("|")
          raise Errno::EACCES, "pipe open is not supported by the overlay"
        end
        return file_open(orig_file_open, ::File, [p] + (args[1..-1] || []), kw, blk)
      end
      call_orig(orig_kernel_open, recv, args, kw, blk)
    end

    def io_initialize(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      fd = args[0]
      if fd.is_a?(Integer) && fd >= 0 && fd <= 2
        return call_orig(orig, recv, args, kw, blk)
      end
      raise Errno::EACCES, "file descriptor wrapping is not supported by the overlay"
    end

    def file_initialize(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      mode_arg = rest.empty? ? "r" : rest[0]
      _flags, read_only, _bin, _mode_str, orig_mode = Util.parse_mode(mode_arg)
      kind, _st = Util.classify_string(p)
      if kind == :unmanaged && read_only
        new_args = [p] + rest.dup
        new_args[1] = orig_mode unless rest.empty?
        return call_orig(orig, recv, new_args, kw, blk)
      end
      if kind == :unmanaged
        raise Errno::EROFS, "path is outside the overlay-managed game root"
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::EROFS, "managed files must be opened through the overlay"
    end

    def io_reopen(orig, recv, args, kw, blk)
      return call_orig(orig, recv, args, kw, blk) if args.empty?
      first = args[0]
      if first.is_a?(String) || (first.respond_to?(:to_path) && first.class.name != "OverlayIO")
        p = Util.path_string(first)
        rest = args[1..-1] || []
        mode = rest.empty? ? "r" : rest[0]
        _flags, read_only, _bin, _mode_str, orig_mode = Util.parse_mode(mode)
        unless read_only
          raise Errno::EROFS, "reopen for writing is not supported by the overlay; use ::File.open"
        end
        kind, _st = Util.classify_string(p)
        raise Errno::EACCES, "path rejected by overlay" if kind == :denied
        raise Errno::ENOENT, "No such file or directory" if p.empty?
        if kind == :unmanaged
          new_args = [p] + rest.dup
          new_args[1] = orig_mode unless rest.empty?
          return call_orig(orig, recv, new_args, kw, blk)
        end
        raise Errno::EROFS, "reopen to a managed path is not supported on a native handle; use ::File.open"
      end
      raise Errno::EROFS, "reopen with an ::IO object is not supported by the overlay"
    end

    def io_path(orig, recv, args, kw, blk)
      raw = call_orig(orig, recv, [], nil, nil)
      return raw if raw.nil?
      s = raw.is_a?(String) ? raw : raw.to_s
      return s if s.empty?
      if OverlayFS.internal_path?(s)
        raise Errno::EACCES, "path rejected by overlay"
      end
      begin
        OverlayFS.display_path(s)
      rescue OverlayFS::Unmanaged, Errno::EACCES, Errno::EINVAL
        s
      end
    end

    def io_for_fd(orig, recv, args, kw, blk)
      fd = args[0]
      if fd.is_a?(Integer) && fd >= 0 && fd <= 2
        return call_orig(orig, recv, args, kw, blk)
      end
      raise Errno::EACCES, "file descriptor wrapping is not supported by the overlay"
    end

    def stat_new(orig_new, recv, args, kw, blk)
      return call_orig(orig_new, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_new, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if kind == :empty || st.nil?
      OverlayFS.file_stat(p)
    end

    def stat_initialize(orig_init, recv, args, kw, blk)
      return call_orig(orig_init, recv, args, kw, blk) if args.empty?
      p = Util.path_string(args[0])
      rest = args[1..-1] || []
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return call_orig(orig_init, recv, [p] + rest, kw, blk)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if kind == :empty || st.nil?
      unless p.start_with?("/")
        raise Errno::EROFS, "use ::File::Stat.new for overlay-managed paths"
      end
      call_orig(orig_init, recv, [p] + rest, kw, blk)
    end

    # ---- ::Dir operations -------------------------------------------------

    def dir_list_entries(p, args, opts)
      list = OverlayFS.list(p)
      names = [".", ".."] + list.map { |e| e[0] }
      enc = opts[:encoding]
      enc ||= args[0] if args.size >= 1 && args[0].is_a?(Encoding)
      names = names.map { |n| n.dup.force_encoding(enc) } if enc
      names
    end

    def dir_entries(orig_dir_open, orig_dir_read, recv, args, kw, blk)
      path = args.empty? ? "." : args[0]
      p = Util.path_string(path)
      rest = args.empty? ? [] : (args[1..-1] || [])
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        return unmanaged_dir_entries(orig_dir_open, orig_dir_read, p, rest, kw)
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      dir_list_entries(p, rest, kw || {})
    end

    def dir_children(orig_dir_open, orig_dir_read, recv, args, kw, blk)
      path = args.empty? ? "." : args[0]
      p = Util.path_string(path)
      rest = args.empty? ? [] : (args[1..-1] || [])
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        all = unmanaged_dir_entries(orig_dir_open, orig_dir_read, p, rest, kw)
        return all.reject { |e| e == "." || e == ".." }
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      list = OverlayFS.list(p)
      names = list.map { |e| e[0] }
      enc = (kw || {})[:encoding]
      enc ||= rest[0] if rest.size >= 1 && rest[0].is_a?(Encoding)
      names = names.map { |n| n.dup.force_encoding(enc) } if enc
      names
    end

    def dir_exist(orig_dir_open, orig_dir_read, recv, args, kw, blk)
      path = args.empty? ? "." : args[0]
      p = Util.path_string(path)
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        begin
          return ::File.directory?(p)
        rescue SystemCallError, IOError
          return false
        end
      end
      return false if kind == :denied || kind == :empty || st.nil?
      st[:dir] ? true : false
    end

    def dir_empty(orig_dir_open, orig_dir_read, recv, args, kw, blk)
      path = args.empty? ? "." : args[0]
      p = Util.path_string(path)
      rest = args.empty? ? [] : (args[1..-1] || [])
      kind, st = Util.classify_string(p)
      if kind == :unmanaged
        all = unmanaged_dir_entries(orig_dir_open, orig_dir_read, p, rest, kw)
        return all.reject { |e| e == "." || e == ".." }.empty?
      end
      raise Errno::EACCES, "path rejected by overlay" if kind == :denied
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      OverlayFS.list(p).empty?
    end

    def dir_mkdir(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given 0, expected 1..2)" if args.empty?
      p = Util.path_string(args[0])
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      Util.write_call { OverlayFS.mkdir(p, false) }
      0
    end

    def dir_rmdir(recv, args, kw, blk)
      raise ArgumentError, "wrong number of arguments (given 0, expected 1)" if args.empty?
      p = Util.path_string(args[0])
      raise Errno::ENOENT, "No such file or directory" if p.empty?
      Util.write_call { OverlayFS.rmdir(p) }
      0
    end

    def dir_glob(orig_glob, recv, args, kw, blk)
      pattern = args.empty? ? nil : args[0]
      flags = args.size >= 2 ? args[1] : ((kw && kw[:flags]) || 0)
      flags = flags.to_i
      base = kw && kw[:base]
      sort = kw.nil? || !kw.key?(:sort) ? true : kw[:sort]
      patterns = pattern.is_a?(Array) ? pattern : [pattern]
      results = []
      patterns.each do |pat|
        pat_s = pat.nil? ? nil : Util.path_string(pat)
        next if pat_s.nil?
        pat_norm = pat_s.gsub("\\", "/")
        prefix = nil
        rel = pat_norm
        base_s = nil
        if base
          base_s = Util.path_string(base)
          rel = base_s.empty? ? pat_norm : (base_s + "/" + pat_norm)
        end
        if OverlayFS.internal_path?(pat_norm) || (base_s && OverlayFS.internal_path?(base_s))
          raise Errno::EACCES, "path rejected by overlay"
        end
        pwd = OverlayFS.lower_root
        if rel.start_with?(pwd + "/")
          prefix = pwd + "/"
          rel = rel[(pwd.length + 1)..-1]
        elsif rel == pwd
          rel = ""
        elsif rel.start_with?("/")
          if blk
            call_orig(orig_glob, recv, [pat_s, flags], kw, blk)
            return nil
          else
            return call_orig(orig_glob, recv, [pat_s, flags], kw, blk)
          end
        end
        found = RubyGlob.glob_one(rel, flags)
        found = found.map { |r| prefix + r } if prefix
        results.concat(found)
      end
      results.uniq!
      results.sort! if sort
      if blk
        results.each { |r| blk.call(r) }
        return nil
      end
      results
    end
  end

  # Install wrappers inside a method so captured native originals live only in
  # closure scope (no __mkxp_orig_* aliases or accessible constants).
  module Install
    module_function

    def run
      orig_file_open = Util.capture_singleton(::File, :open)
      orig_file_new = Util.capture_singleton(::File, :new)
      orig_file_read = Util.capture_singleton(::File, :read)
      orig_file_binread = Util.capture_singleton(::File, :binread)
      orig_file_readlines = Util.capture_singleton(::File, :readlines)
      orig_file_foreach = Util.capture_singleton(::File, :foreach)
      orig_file_exist = Util.capture_singleton(::File, :exist?)
      orig_file_file = Util.capture_singleton(::File, :file?)
      orig_file_directory = Util.capture_singleton(::File, :directory?)
      orig_file_symlink_p = Util.capture_singleton(::File, :symlink?)
      orig_file_size = Util.capture_singleton(::File, :size)
      orig_file_size_p = Util.capture_singleton(::File, :size?)
      orig_file_zero = Util.capture_singleton(::File, :zero?)
      orig_file_mtime = Util.capture_singleton(::File, :mtime)
      orig_file_atime = Util.capture_singleton(::File, :atime)
      orig_file_ctime = Util.capture_singleton(::File, :ctime)
      orig_file_stat = Util.capture_singleton(::File, :stat)
      orig_file_lstat = Util.capture_singleton(::File, :lstat)
      orig_file_ftype = Util.capture_singleton(::File, :ftype)
      orig_file_realpath = Util.capture_singleton(::File, :realpath)
      orig_file_identical = Util.capture_singleton(::File, :identical?)
      orig_file_readable = Util.capture_singleton(::File, :readable?)
      orig_file_writable = Util.capture_singleton(::File, :writable?)
      orig_file_executable = Util.capture_singleton(::File, :executable?)
      orig_file_readlink = Util.capture_singleton(::File, :readlink)
      orig_file_initialize = Util.capture_instance(::File, :initialize)
      stat_cls = ::File.const_get(:Stat)
      orig_stat_new = Util.capture_singleton(stat_cls, :new)
      orig_stat_initialize = Util.capture_instance(stat_cls, :initialize)

      orig_io_open = Util.capture_singleton(::IO, :open)
      orig_io_new = Util.capture_singleton(::IO, :new)
      orig_io_read = Util.capture_singleton(::IO, :read)
      orig_io_binread = Util.capture_singleton(::IO, :binread)
      orig_io_readlines = Util.capture_singleton(::IO, :readlines)
      orig_io_foreach = Util.capture_singleton(::IO, :foreach)
      orig_io_copy_stream = Util.capture_singleton(::IO, :copy_stream)
      orig_io_popen = Util.capture_singleton(::IO, :popen)
      orig_io_initialize = Util.capture_instance(::IO, :initialize)
      orig_io_reopen = Util.capture_instance(::IO, :reopen)
      orig_io_path = Util.capture_instance(::IO, :path)
      orig_io_to_path = Util.capture_instance(::IO, :to_path)
      orig_io_for_fd = Util.capture_singleton(::IO, :for_fd)

      orig_dir_open = Util.capture_singleton(::Dir, :open)
      orig_dir_read = Util.capture_instance(::Dir, :read)
      orig_dir_glob = Util.capture_singleton(::Dir, :glob)

      orig_kernel_open_s = Util.capture_singleton(::Kernel, :open)
      orig_kernel_open_i = Util.capture_instance(::Kernel, :open)
      orig_kernel_system_s = Util.capture_singleton(::Kernel, :system)
      orig_kernel_system_i = Util.capture_instance(::Kernel, :system)
      orig_kernel_spawn_s = Util.capture_singleton(::Kernel, :spawn)
      orig_kernel_spawn_i = Util.capture_instance(::Kernel, :spawn)
      orig_kernel_exec_s = Util.capture_singleton(::Kernel, :exec)
      orig_kernel_exec_i = Util.capture_instance(::Kernel, :exec)
      backtick_sym = 96.chr.to_sym
      orig_kernel_backtick_s = Util.capture_singleton(::Kernel, backtick_sym)
      orig_kernel_backtick_i = Util.capture_instance(::Kernel, backtick_sym)
      orig_kernel_fork_s = Util.capture_singleton(::Kernel, :fork)
      orig_kernel_fork_i = Util.capture_instance(::Kernel, :fork)

      orig_process_spawn = Util.capture_singleton(::Process, :spawn)
      orig_process_exec = Util.capture_singleton(::Process, :exec)
      orig_process_fork = Util.capture_singleton(::Process, :fork)
      orig_process_daemon = Util.capture_singleton(::Process, :daemon)

      # ---- ::File singleton wrappers --------------------------------------
      fsc = ::File.singleton_class
      fsc.send(:define_method, :open) do |*args, **kw, &blk|
        Adapter.file_open(orig_file_open, self, args, kw, blk)
      end
      fsc.send(:define_method, :new) do |*args, **kw, &blk|
        Adapter.file_new(orig_file_new, self, args, kw, blk)
      end
      fsc.send(:define_method, :read) do |*args, **kw, &blk|
        Adapter.file_read(orig_file_read, self, args, kw, blk)
      end
      fsc.send(:define_method, :binread) do |*args, **kw, &blk|
        Adapter.file_binread(orig_file_binread, self, args, kw, blk)
      end
      fsc.send(:define_method, :readlines) do |*args, **kw, &blk|
        Adapter.file_readlines(orig_file_readlines, self, args, kw, blk)
      end
      fsc.send(:define_method, :foreach) do |*args, **kw, &blk|
        return enum_for(:foreach, *args, **kw) unless blk
        Adapter.file_foreach(orig_file_foreach, self, args, kw, blk)
      end
      fsc.send(:define_method, :write) do |*args, **kw, &blk|
        Adapter.file_write(self, args, kw, blk)
      end
      fsc.send(:define_method, :binwrite) do |*args, **kw, &blk|
        Adapter.file_binwrite(self, args, kw, blk)
      end
      fsc.send(:define_method, :delete) do |*args, **kw, &blk|
        Adapter.file_delete(self, args, kw, blk)
      end
      fsc.send(:define_method, :unlink) do |*args, **kw, &blk|
        Adapter.file_delete(self, args, kw, blk)
      end
      fsc.send(:define_method, :rename) do |*args, **kw, &blk|
        Adapter.file_rename(self, args, kw, blk)
      end
      fsc.send(:define_method, :truncate) do |*args, **kw, &blk|
        Adapter.file_truncate(self, args, kw, blk)
      end
      fsc.send(:define_method, :chmod) do |*args, **kw, &blk|
        Adapter.file_chmod(self, args, kw, blk)
      end
      fsc.send(:define_method, :chown) do |*args, **kw, &blk|
        Adapter.file_chown(self, args, kw, blk)
      end
      fsc.send(:define_method, :utime) do |*args, **kw, &blk|
        Adapter.file_utime(self, args, kw, blk)
      end
      fsc.send(:define_method, :lchmod) do |*args, **kw, &blk|
        Adapter.file_chmod(self, args, kw, blk)
      end
      fsc.send(:define_method, :lchown) do |*args, **kw, &blk|
        Adapter.file_chown(self, args, kw, blk)
      end
      fsc.send(:define_method, :lutime) do |*args, **kw, &blk|
        Adapter.file_utime(self, args, kw, blk)
      end
      fsc.send(:define_method, :sysopen) do |*args, **kw, &blk|
        Adapter.file_sysopen(self, args, kw, blk)
      end
      fsc.send(:define_method, :symlink) do |*args, **kw, &blk|
        raise Errno::ENOTSUP, "symlinks are not supported by the overlay"
      end
      fsc.send(:define_method, :link) do |*args, **kw, &blk|
        raise Errno::ENOTSUP, "hard links are not supported by the overlay"
      end
      fsc.send(:define_method, :readlink) do |*args, **kw, &blk|
        Adapter.file_readlink(orig_file_readlink, self, args, kw, blk)
      end
      fsc.send(:define_method, :realpath) do |*args, **kw, &blk|
        Adapter.file_realpath(orig_file_realpath, self, args, kw, blk)
      end
      fsc.send(:define_method, :identical?) do |*args, **kw, &blk|
        Adapter.file_identical(orig_file_identical, self, args, kw, blk)
      end
      fsc.send(:define_method, :exist?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_exist, self, args, kw, blk, :exist?)
      end
      fsc.send(:define_method, :exists?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_exist, self, args, kw, blk, :exist?)
      end
      fsc.send(:define_method, :file?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_file, self, args, kw, blk, :file?)
      end
      fsc.send(:define_method, :directory?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_directory, self, args, kw, blk, :directory?)
      end
      fsc.send(:define_method, :symlink?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_symlink_p, self, args, kw, blk, :symlink?)
      end
      fsc.send(:define_method, :size) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_size, self, args, kw, blk, :size)
      end
      fsc.send(:define_method, :size?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_size_p, self, args, kw, blk, :size?)
      end
      fsc.send(:define_method, :zero?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_zero, self, args, kw, blk, :zero?)
      end
      fsc.send(:define_method, :empty?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_zero, self, args, kw, blk, :empty?)
      end
      fsc.send(:define_method, :mtime) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_mtime, self, args, kw, blk, :mtime)
      end
      fsc.send(:define_method, :atime) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_atime, self, args, kw, blk, :atime)
      end
      fsc.send(:define_method, :ctime) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_ctime, self, args, kw, blk, :ctime)
      end
      fsc.send(:define_method, :stat) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_stat, self, args, kw, blk, :stat)
      end
      fsc.send(:define_method, :lstat) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_lstat, self, args, kw, blk, :lstat)
      end
      fsc.send(:define_method, :ftype) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_ftype, self, args, kw, blk, :ftype)
      end
      fsc.send(:define_method, :readable?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_readable, self, args, kw, blk, :readable?)
      end
      fsc.send(:define_method, :writable?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_writable, self, args, kw, blk, :writable?)
      end
      fsc.send(:define_method, :executable?) do |*args, **kw, &blk|
        Adapter.file_query(orig_file_executable, self, args, kw, blk, :executable?)
      end

      # ---- ::IO singleton wrappers ----------------------------------------
      isc = ::IO.singleton_class
      isc.send(:define_method, :open) do |*args, **kw, &blk|
        Adapter.io_open(orig_io_open, orig_file_open, self, args, kw, blk)
      end
      isc.send(:define_method, :new) do |*args, **kw, &blk|
        Adapter.io_new(orig_io_new, orig_file_new, self, args, kw, blk)
      end
      isc.send(:define_method, :read) do |*args, **kw, &blk|
        Adapter.file_read(orig_io_read, self, args, kw, blk)
      end
      isc.send(:define_method, :binread) do |*args, **kw, &blk|
        Adapter.file_binread(orig_io_binread, self, args, kw, blk)
      end
      isc.send(:define_method, :readlines) do |*args, **kw, &blk|
        Adapter.file_readlines(orig_io_readlines, self, args, kw, blk)
      end
      isc.send(:define_method, :foreach) do |*args, **kw, &blk|
        return enum_for(:foreach, *args, **kw) unless blk
        Adapter.file_foreach(orig_io_foreach, self, args, kw, blk)
      end
      isc.send(:define_method, :write) do |*args, **kw, &blk|
        Adapter.file_write(self, args, kw, blk)
      end
      isc.send(:define_method, :binwrite) do |*args, **kw, &blk|
        Adapter.file_binwrite(self, args, kw, blk)
      end
      isc.send(:define_method, :sysopen) do |*args, **kw, &blk|
        Adapter.file_sysopen(self, args, kw, blk)
      end
      isc.send(:define_method, :copy_stream) do |*args, **kw, &blk|
        Adapter.io_copy_stream(orig_io_copy_stream, self, args, kw, blk)
      end
      isc.send(:define_method, :popen) do |*args, **kw, &blk|
        Adapter.process_gate(orig_io_popen, self, args, kw, blk)
      end
      isc.send(:define_method, :for_fd) do |*args, **kw, &blk|
        Adapter.io_for_fd(orig_io_for_fd, self, args, kw, blk)
      end

      # ---- ::IO/::File instance wrappers ------------------------------------
      ::IO.send(:define_method, :initialize) do |*args, **kw, &blk|
        Adapter.io_initialize(orig_io_initialize, self, args, kw, blk)
      end
      ::IO.send(:private, :initialize)
      ::File.send(:define_method, :initialize) do |*args, **kw, &blk|
        Adapter.file_initialize(orig_file_initialize, self, args, kw, blk)
      end
      ::File.send(:private, :initialize)
      ::IO.send(:define_method, :reopen) do |*args, **kw, &blk|
        Adapter.io_reopen(orig_io_reopen, self, args, kw, blk)
      end
      ::IO.send(:define_method, :path) do |*args, **kw, &blk|
        Adapter.io_path(orig_io_path, self, args, kw, blk)
      end
      ::IO.send(:define_method, :to_path) do |*args, **kw, &blk|
        Adapter.io_path(orig_io_to_path, self, args, kw, blk)
      end
      ::File.send(:define_method, :chmod) do |*args, **kw, &blk|
        raise Errno::EROFS, "lower layer is read-only"
      end
      ::File.send(:define_method, :chown) do |*args, **kw, &blk|
        raise Errno::EROFS, "lower layer is read-only"
      end
      ::File.send(:define_method, :truncate) do |*args, **kw, &blk|
        raise Errno::EROFS, "cannot truncate a read-only file handle; use ::File.open"
      end
      stat_cls.singleton_class.send(:define_method, :new) do |*args, **kw, &blk|
        Adapter.stat_new(orig_stat_new, self, args, kw, blk)
      end
      stat_cls.send(:define_method, :initialize) do |*args, **kw, &blk|
        Adapter.stat_initialize(orig_stat_initialize, self, args, kw, blk)
      end
      stat_cls.send(:private, :initialize)

      # ---- ::Kernel open / process launch ---------------------------------
      ksc = ::Kernel.singleton_class
      ksc.send(:define_method, :open) do |*args, **kw, &blk|
        Adapter.kernel_open(orig_kernel_open_s, orig_file_open, self, args, kw, blk)
      end
      ::Kernel.send(:define_method, :open) do |*args, **kw, &blk|
        Adapter.kernel_open(orig_kernel_open_i, orig_file_open, self, args, kw, blk)
      end
      ::Kernel.send(:private, :open)
      [[:system, orig_kernel_system_s, orig_kernel_system_i],
       [:spawn, orig_kernel_spawn_s, orig_kernel_spawn_i],
       [:exec, orig_kernel_exec_s, orig_kernel_exec_i]].each do |name, orig_s, orig_i|
        ksc.send(:define_method, name) do |*args, **kw, &blk|
          Adapter.process_gate(orig_s, self, args, kw, blk)
        end
        ::Kernel.send(:define_method, name) do |*args, **kw, &blk|
          Adapter.process_gate(orig_i, self, args, kw, blk)
        end
        ::Kernel.send(:private, name)
      end
      ksc.send(:define_method, backtick_sym) do |*args, **kw, &blk|
        Adapter.process_gate(orig_kernel_backtick_s, self, args, kw, blk)
      end
      ::Kernel.send(:define_method, backtick_sym) do |*args, **kw, &blk|
        Adapter.process_gate(orig_kernel_backtick_i, self, args, kw, blk)
      end
      ::Kernel.send(:private, backtick_sym)
      if orig_kernel_fork_s
        ksc.send(:define_method, :fork) do |*args, **kw, &blk|
          Adapter.process_gate(orig_kernel_fork_s, self, args, kw, blk)
        end
      end
      if orig_kernel_fork_i
        ::Kernel.send(:define_method, :fork) do |*args, **kw, &blk|
          Adapter.process_gate(orig_kernel_fork_i, self, args, kw, blk)
        end
        ::Kernel.send(:private, :fork)
      end

      psc = ::Process.singleton_class
      if orig_process_spawn
        psc.send(:define_method, :spawn) do |*args, **kw, &blk|
          Adapter.process_gate(orig_process_spawn, self, args, kw, blk)
        end
      end
      if orig_process_exec
        psc.send(:define_method, :exec) do |*args, **kw, &blk|
          Adapter.process_gate(orig_process_exec, self, args, kw, blk)
        end
      end
      if orig_process_fork
        psc.send(:define_method, :fork) do |*args, **kw, &blk|
          Adapter.process_gate(orig_process_fork, self, args, kw, blk)
        end
      end
      if orig_process_daemon
        psc.send(:define_method, :daemon) do |*args, **kw, &blk|
          Adapter.process_gate(orig_process_daemon, self, args, kw, blk)
        end
      end

      # ---- ::Dir singleton + instance wrappers ----------------------------
      dsc = ::Dir.singleton_class
      dsc.send(:define_method, :entries) do |*args, **kw, &blk|
        Adapter.dir_entries(orig_dir_open, orig_dir_read, self, args, kw, blk)
      end
      dsc.send(:define_method, :children) do |*args, **kw, &blk|
        Adapter.dir_children(orig_dir_open, orig_dir_read, self, args, kw, blk)
      end
      dsc.send(:define_method, :each_child) do |*args, **kw, &blk|
        return enum_for(:each_child, *args, **kw) unless blk
        Adapter.dir_children(orig_dir_open, orig_dir_read, self, args, kw, nil).each { |n| blk.call(n) }
        nil
      end
      dsc.send(:define_method, :foreach) do |*args, **kw, &blk|
        return enum_for(:foreach, *args, **kw) unless blk
        Adapter.dir_entries(orig_dir_open, orig_dir_read, self, args, kw, nil).each { |n| blk.call(n) }
        nil
      end
      dsc.send(:define_method, :exist?) do |*args, **kw, &blk|
        Adapter.dir_exist(orig_dir_open, orig_dir_read, self, args, kw, blk)
      end
      dsc.send(:define_method, :exists?) do |*args, **kw, &blk|
        Adapter.dir_exist(orig_dir_open, orig_dir_read, self, args, kw, blk)
      end
      dsc.send(:define_method, :empty?) do |*args, **kw, &blk|
        Adapter.dir_empty(orig_dir_open, orig_dir_read, self, args, kw, blk)
      end
      dsc.send(:define_method, :mkdir) do |*args, **kw, &blk|
        Adapter.dir_mkdir(self, args, kw, blk)
      end
      dsc.send(:define_method, :rmdir) do |*args, **kw, &blk|
        Adapter.dir_rmdir(self, args, kw, blk)
      end
      dsc.send(:define_method, :delete) do |*args, **kw, &blk|
        Adapter.dir_rmdir(self, args, kw, blk)
      end
      dsc.send(:define_method, :unlink) do |*args, **kw, &blk|
        Adapter.dir_rmdir(self, args, kw, blk)
      end
      dsc.send(:define_method, :glob) do |*args, **kw, &blk|
        Adapter.dir_glob(orig_dir_glob, self, args, kw, blk)
      end
      dsc.send(:define_method, :[]) do |*args, **kw, &blk|
        Adapter.dir_glob(orig_dir_glob, self, args, kw, blk)
      end
      dsc.send(:define_method, :open) do |*args, **kw, &blk|
        dir = ::Dir.new(*args, **kw)
        unless blk
          next dir
        end
        begin
          blk.call(dir)
        ensure
          dir.close unless dir.closed?
        end
      end

      ::Dir.send(:define_method, :initialize) do |*args, **kw, &blk|
        path = args.empty? ? "." : args[0]
        p = Util.path_string(path)
        rest = args.empty? ? [] : (args[1..-1] || [])
        kind, st = Util.classify_string(p)
        if kind == :unmanaged
          entries = Adapter.unmanaged_dir_entries(orig_dir_open, orig_dir_read, p, rest, kw)
        else
          raise Errno::EACCES, "path rejected by overlay" if kind == :denied
          raise Errno::ENOENT, "No such file or directory" if p.empty?
          entries = Adapter.dir_list_entries(p, rest, kw || {})
        end
        @path = if kind == :unmanaged
                  p
                else
                  begin
                    OverlayFS.display_path(p)
                  rescue OverlayFS::Unmanaged, Errno::EACCES, Errno::EINVAL
                    p
                  end
                end
        @entries = entries
        @pos = 0
        @closed = false
      end
      ::Dir.send(:define_method, :each) do |&blk|
        return enum_for(:each) unless blk
        raise IOError, "closed directory" if @closed
        @entries.each { |e| blk.call(e) }
        self
      end
      ::Dir.send(:define_method, :read) do
        raise IOError, "closed directory" if @closed
        return nil if @pos >= @entries.size
        e = @entries[@pos]
        @pos += 1
        e
      end
      ::Dir.send(:define_method, :rewind) do
        raise IOError, "closed directory" if @closed
        @pos = 0
        self
      end
      ::Dir.send(:define_method, :pos) do
        raise IOError, "closed directory" if @closed
        @pos
      end
      ::Dir.send(:define_method, :tell) do
        raise IOError, "closed directory" if @closed
        @pos
      end
      ::Dir.send(:define_method, :pos=) do |v|
        raise IOError, "closed directory" if @closed
        @pos = v.to_i
        v
      end
      ::Dir.send(:define_method, :seek) do |v|
        raise IOError, "closed directory" if @closed
        @pos = v.to_i
        self
      end
      ::Dir.send(:define_method, :close) do
        @closed = true
        nil
      end
      ::Dir.send(:define_method, :closed?) do
        @closed ? true : false
      end
      ::Dir.send(:define_method, :path) do
        @path
      end
      ::Dir.send(:define_method, :to_path) do
        @path
      end
      ::Dir.send(:define_method, :inspect) do
        "#<::Dir:#{@path}>"
      end
    end
  end
end

# ---------------------------------------------------------------------------
# OverlayIO (duck-typed ::IO for managed read and write handles)
# ---------------------------------------------------------------------------

class OverlayIO
  def initialize(path, flags, mode_str, binmode, opts)
    @path = path
    @flags = flags
    @readable = (flags & OverlayFS::READ) != 0
    @writable = (flags & OverlayFS::WRITE) != 0
    @mode = mode_str
    @display_path = begin
                      OverlayFS.display_path(path)
                    rescue OverlayFS::Unmanaged, Errno::EACCES, Errno::EINVAL
                      path
                    end
    @binmode = binmode ? true : false
    enc = opts[:encoding] || opts[:external_encoding]
    if enc.nil? && !@binmode
      parts = mode_str.to_s.split(":")[1..-1] || []
      parts.each do |part|
        next if part.empty? || part == "b" || part == "t" || part == "x" || part == "+"
        begin
          enc = Encoding.find(part)
          break
        rescue ArgumentError
        end
      end
    end
    @encoding = if @binmode
                  Encoding::ASCII_8BIT
                elsif enc
                  enc.is_a?(Encoding) ? enc : Encoding.find(enc.to_s)
                else
                  Encoding.default_external
                end
    @closed = false
    @sync = false
    begin
      @native = OverlayFS.open(path, flags)
    rescue OverlayFS::Unmanaged
      raise Errno::EROFS, "path is outside the overlay-managed game root"
    end
  end

  def __check_open
    raise IOError, "closed stream" if @closed
  end

  def __check_readable
    __check_open
    raise IOError, "not opened for reading" unless @readable
  end

  def __check_writable
    __check_open
    raise IOError, "not opened for writing" unless @writable
  end

  def read(length = nil, outbuf = nil)
    __check_readable
    if length.nil?
      s = @native.read(nil)
    else
      len = length.to_i
      raise ArgumentError, "negative length #{len} given" if len < 0
      s = @native.read(len)
    end
    if s.nil?
      outbuf.replace("") if outbuf
      return nil
    end
    s.force_encoding(@encoding)
    if outbuf
      outbuf.replace(s)
      return outbuf
    end
    s
  end

  def readpartial(maxlen, outbuf = nil)
    s = read(maxlen, outbuf)
    raise EOFError, "end of file reached" if s.nil?
    s
  end

  def sysread(maxlen, outbuf = nil)
    readpartial(maxlen, outbuf)
  end

  def write(*args)
    __check_writable
    total = 0
    args.each do |arg|
      s = arg.is_a?(String) ? arg : arg.to_s
      total += @native.write(s)
    end
    total
  end

  def syswrite(str)
    __check_writable
    @native.write(str.to_s)
  end

  def <<(obj)
    write(obj)
    self
  end

  def puts(*args)
    if args.empty?
      write("\n")
      return nil
    end
    args.each do |arg|
      if arg.is_a?(Array)
        puts(*arg)
      else
        s = arg.to_s
        s = s + "\n" unless s.end_with?("\n")
        write(s)
      end
    end
    nil
  end

  def print(*args)
    args.each { |a| write(a.to_s) }
    nil
  end

  def printf(fmt, *args)
    write(sprintf(fmt, *args))
    nil
  end

  def getbyte
    __check_readable
    s = @native.read(1)
    return nil if s.nil? || s.empty?
    s.getbyte(0)
  end

  def readbyte
    b = getbyte
    raise EOFError, "end of file reached" if b.nil?
    b
  end

  def getc
    __check_readable
    s = @native.read(1)
    return nil if s.nil? || s.empty?
    s.force_encoding(@encoding)
    s
  end

  def ungetc(_ch)
    raise IOError, "ungetc is not supported by the overlay file adapter"
  end

  def gets(sep = $/, limit = nil)
    __check_readable
    if sep.nil?
      if limit
        lim = limit.to_i
        raise ArgumentError, "negative limit" if lim < 0
        return "" if lim == 0
        s = read(lim)
        return (s.nil? || s.empty?) ? nil : s
      else
        s = read(nil)
        return s.empty? ? nil : s
      end
    end
    sep_s = sep.is_a?(String) ? sep : (sep.respond_to?(:to_str) ? sep.to_str : sep.to_s)
    if sep_s.empty?
      return gets_paragraph(limit)
    end
    lim = limit.nil? ? nil : limit.to_i
    raise ArgumentError, "negative limit" if lim && lim < 0
    return "" if lim == 0
    sep_b = sep_s.b
    buf = +"".b
    while true
      return buf.force_encoding(@encoding) if lim && buf.bytesize >= lim
      b = getbyte
      if b.nil?
        return buf.empty? ? nil : buf.force_encoding(@encoding)
      end
      buf << b
      if buf.bytesize >= sep_b.bytesize &&
         buf.byteslice(buf.bytesize - sep_b.bytesize, sep_b.bytesize) == sep_b
        return buf.force_encoding(@encoding)
      end
      return buf.force_encoding(@encoding) if lim && buf.bytesize >= lim
    end
  end

  def gets_paragraph(limit)
    lim = limit.nil? ? nil : limit.to_i
    raise ArgumentError, "negative limit" if lim && lim < 0
    return "" if lim == 0
    first = nil
    loop do
      b = getbyte
      return nil if b.nil?
      if b == 10
        next
      else
        first = b
        break
      end
    end
    buf = +"".b
    buf << first
    return buf.force_encoding(@encoding) if lim && buf.bytesize >= lim
    newline_run = 0
    while true
      b = getbyte
      if b.nil?
        return buf.empty? ? nil : buf.force_encoding(@encoding)
      end
      buf << b
      if b == 10
        newline_run += 1
        if newline_run >= 2
          return buf.force_encoding(@encoding)
        end
      else
        newline_run = 0
      end
      return buf.force_encoding(@encoding) if lim && buf.bytesize >= lim
    end
  end
  private :gets_paragraph

  def readline(sep = $/, limit = nil)
    s = gets(sep, limit)
    raise EOFError, "end of file reached" if s.nil?
    s
  end

  def each_line(sep = $/, limit = nil, &block)
    return enum_for(:each_line, sep, limit) unless block_given?
    while (line = gets(sep, limit))
      yield line
    end
    self
  end

  alias each each_line

  def readlines(sep = $/, limit = nil)
    out = []
    while (line = gets(sep, limit))
      out << line
    end
    out
  end

  def each_byte
    return enum_for(:each_byte) unless block_given?
    while (b = getbyte)
      yield b
    end
    self
  end

  def seek(offset, whence = ::IO::SEEK_SET)
    __check_open
    @native.seek(offset.to_i, whence)
    0
  end

  def pos
    __check_open
    @native.pos
  end

  alias tell pos

  def pos=(value)
    seek(value.to_i, ::IO::SEEK_SET)
    value
  end

  def rewind
    seek(0, ::IO::SEEK_SET)
    0
  end

  def eof?
    __check_open
    @native.pos >= @native.size
  end

  alias eof eof?

  def size
    __check_open
    @native.size
  end

  alias length size

  def truncate(length)
    __check_open
    unless @writable
      raise Errno::EROFS, "cannot truncate a read-only file handle; use ::File.open"
    end
    @native.truncate(length.to_i)
    0
  end

  def flush
    __check_open
    @native.flush
    self
  end

  def fsync
    __check_open
    @native.flush
    0
  end

  def sync
    @sync
  end

  def sync=(v)
    @sync = v ? true : false
  end

  def binmode
    __check_open
    @binmode = true
    @encoding = Encoding::ASCII_8BIT
    self
  end

  def binmode?
    @binmode
  end

  def external_encoding
    @encoding
  end

  def internal_encoding
    nil
  end

  def set_encoding(ext, _int = nil, *_rest)
    @encoding = ext.is_a?(Encoding) ? ext : Encoding.find(ext.to_s)
    self
  end

  def close
    return nil if @closed
    @closed = true
    @native.close
    nil
  end

  def closed?
    @closed
  end

  def fileno
    raise IOError, "fileno is not supported by the overlay file adapter"
  end

  def isatty
    false
  end

  alias tty? isatty

  def path
    @display_path
  end

  alias to_path path

  def stat
    OverlayFS.file_stat(@path)
  end

  def mtime
    stat.mtime
  end

  def atime
    stat.atime
  end

  def ctime
    stat.ctime
  end

  def size?
    s = size
    s > 0 ? s : nil
  end

  def chmod(mode)
    OverlayFS.chmod_path(@path, mode)
    0
  end

  def chown(owner, group = nil)
    g = group.nil? ? -1 : group
    OverlayFS.chown_path(@path, owner, g)
    0
  end

  def reopen(path = nil, mode = nil)
    if path.nil? || path.is_a?(::IO) || path.class.name == "OverlayIO"
      raise Errno::EROFS, "reopen with an ::IO object is not supported by the overlay"
    end
    p = OverlayFS::Util.path_string(path)
    flags, read_only, bin, mode_str, _ = OverlayFS::Util.parse_mode(mode.nil? ? "r" : mode)
    unless read_only
      raise Errno::EROFS, "reopen for writing is not supported by the overlay; use ::File.open"
    end
    kind, _st = OverlayFS::Util.classify_string(p)
    if kind == :unmanaged
      raise Errno::EROFS, "reopen to unmanaged path is not supported by the overlay"
    end
    raise Errno::EACCES, "path rejected by overlay" if kind == :denied
    raise Errno::ENOENT, "No such file or directory" if p.empty?
    begin
      new_native = OverlayFS.open(p, flags)
    rescue OverlayFS::Unmanaged
      raise Errno::EROFS, "reopen to unmanaged path is not supported by the overlay"
    end
    begin
      @native.close unless @native.closed?
    rescue StandardError
    end
    @native = new_native
    @path = p
    @display_path = begin
                      OverlayFS.display_path(p)
                    rescue OverlayFS::Unmanaged, Errno::EACCES, Errno::EINVAL
                      p
                    end
    @flags = flags
    @readable = (flags & OverlayFS::READ) != 0
    @writable = false
    @mode = mode_str
    @binmode = bin ? true : false
    @encoding = @binmode ? Encoding::ASCII_8BIT : Encoding.default_external
    @closed = false
    self
  end

  def inspect
    "#<OverlayIO path=#{@display_path.inspect} closed=#{@closed}>"
  end
end

# ---------------------------------------------------------------------------
# ::FileTest module methods
# ---------------------------------------------------------------------------

module FileTest
  module_function

  def exist?(p); ::File.exist?(p); end
  def exists?(p); exist?(p); end
  def file?(p); ::File.file?(p); end
  def directory?(p); ::File.directory?(p); end
  def size(p); ::File.size(p); end
  def size?(p); ::File.size?(p); end
  def zero?(p); ::File.zero?(p); end
  def empty?(p); ::File.empty?(p); end
  def mtime(p); ::File.mtime(p); end
  def atime(p); ::File.atime(p); end
  def ctime(p); ::File.ctime(p); end
  def symlink?(p); ::File.symlink?(p); end
  def readable?(p); ::File.readable?(p); end
  def writable?(p); ::File.writable?(p); end
  def executable?(p); ::File.executable?(p); end
  def identical?(a, b); ::File.identical?(a, b); end

  def stat_mode(p)
    ::File.stat(p)
  rescue Errno::ENOENT, Errno::EACCES, Errno::EINVAL
    nil
  end

  def pipe?(p); st = stat_mode(p); st ? st.pipe? : false; end
  def socket?(p); st = stat_mode(p); st ? st.socket? : false; end
  def blockdev?(p); st = stat_mode(p); st ? st.blockdev? : false; end
  def chardev?(p); st = stat_mode(p); st ? st.chardev? : false; end
  def setuid?(p); st = stat_mode(p); st ? st.setuid? : false; end
  def setgid?(p); st = stat_mode(p); st ? st.setgid? : false; end
  def sticky?(p); st = stat_mode(p); st ? st.sticky? : false; end
  def owned?(p); st = stat_mode(p); st ? st.owned? : false; end
  def grpowned?(p); st = stat_mode(p); st ? st.grpowned? : false; end
  def world_readable?(p); st = stat_mode(p); st ? st.world_readable? : nil; end
  def world_writable?(p); st = stat_mode(p); st ? st.world_writable? : nil; end
end

OverlayFS::Install.run
OverlayFS.send(:remove_const, :Install)
)MKXP_OVERLAY_RB";

} // namespace

void overlayBindingInit() {
    if (!shState || !shState->fileSystem().overlay())
        return;
    VALUE mod = rb_define_module("OverlayFS");
    rb_define_class_under(mod, "Unmanaged", rb_eStandardError);
    rb_define_module_function(mod, "stat", RUBY_METHOD_FUNC(ovStat), -1);
    rb_define_module_function(mod, "list", RUBY_METHOD_FUNC(ovList), -1);
    rb_define_module_function(mod, "logical_path", RUBY_METHOD_FUNC(ovLogicalPath), -1);
    rb_define_module_function(mod, "display_path", RUBY_METHOD_FUNC(ovDisplayPath), -1);
    rb_define_module_function(mod, "lower_root", RUBY_METHOD_FUNC(ovLowerRoot), -1);
    rb_define_module_function(mod, "file_stat", RUBY_METHOD_FUNC(ovFileStat), -1);
    rb_define_module_function(mod, "chmod_path", RUBY_METHOD_FUNC(ovChmodPath), -1);
    rb_define_module_function(mod, "chown_path", RUBY_METHOD_FUNC(ovChownPath), -1);
    rb_define_module_function(mod, "utime_path", RUBY_METHOD_FUNC(ovUtimePath), -1);
    rb_define_module_function(mod, "identical_paths?", RUBY_METHOD_FUNC(ovIdenticalPaths), -1);
    rb_define_module_function(mod, "process_launch_allowed?", RUBY_METHOD_FUNC(ovProcessLaunchAllowed), -1);
    rb_define_module_function(mod, "internal_path?", RUBY_METHOD_FUNC(ovInternalPath), -1);
    rb_define_module_function(mod, "read", RUBY_METHOD_FUNC(ovRead), -1);
    rb_define_module_function(mod, "write", RUBY_METHOD_FUNC(ovWrite), -1);
    rb_define_module_function(mod, "mkdir", RUBY_METHOD_FUNC(ovMkdir), -1);
    rb_define_module_function(mod, "rmdir", RUBY_METHOD_FUNC(ovRmdir), -1);
    rb_define_module_function(mod, "unlink", RUBY_METHOD_FUNC(ovUnlink), -1);
    rb_define_module_function(mod, "rmtree", RUBY_METHOD_FUNC(ovRmtree), -1);
    rb_define_module_function(mod, "rename", RUBY_METHOD_FUNC(ovRename), -1);
    rb_define_module_function(mod, "truncate", RUBY_METHOD_FUNC(ovTruncate), -1);
    rb_define_module_function(mod, "open", RUBY_METHOD_FUNC(ovOpen), -1);

    gFileClass = rb_define_class_under(mod, "FileHandle", rb_cObject);
    rb_define_method(gFileClass, "read", RUBY_METHOD_FUNC(ovFileRead), -1);
    rb_define_method(gFileClass, "write", RUBY_METHOD_FUNC(ovFileWrite), -1);
    rb_define_method(gFileClass, "seek", RUBY_METHOD_FUNC(ovFileSeek), -1);
    rb_define_method(gFileClass, "pos", RUBY_METHOD_FUNC(ovFilePos), -1);
    rb_define_method(gFileClass, "pos=", RUBY_METHOD_FUNC(ovFilePosSet), -1);
    rb_define_method(gFileClass, "truncate", RUBY_METHOD_FUNC(ovFileTruncate), -1);
    rb_define_method(gFileClass, "flush", RUBY_METHOD_FUNC(ovFileFlush), -1);
    rb_define_method(gFileClass, "close", RUBY_METHOD_FUNC(ovFileClose), -1);
    rb_define_method(gFileClass, "closed?", RUBY_METHOD_FUNC(ovFileClosed), -1);
    rb_define_method(gFileClass, "size", RUBY_METHOD_FUNC(ovFileSize), -1);
    rb_define_method(gFileClass, "readable?", RUBY_METHOD_FUNC(ovFileReadable), -1);
    rb_define_method(gFileClass, "writable?", RUBY_METHOD_FUNC(ovFileWritable), -1);
    rb_define_method(gFileClass, "path", RUBY_METHOD_FUNC(ovFilePath), -1);

    int state = 0;
    rb_eval_string_protect(overlayRubyAdapter, &state);
    if (state) {
        VALUE exc = rb_errinfo();
        VALUE msg = rb_funcall(exc, rb_intern("message"), 0);
        throw Exception(Exception::MKXPError, "Overlay Ruby adapter failed: %s",
                         RSTRING_PTR(msg));
    }
}
