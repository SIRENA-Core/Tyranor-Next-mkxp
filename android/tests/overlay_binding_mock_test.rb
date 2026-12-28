require 'fileutils'
require 'tmpdir'
require 'pathname'
require 'rbconfig'

ROOT = ::Dir.mktmpdir('tyoverlay-rb-')
UNMANAGED_DIR = ::Dir.mktmpdir('tyoverlay-unmanaged-')
LOWER = ::File.join(ROOT, 'lower')
UPPER = ::File.join(ROOT, 'upper')
META = ::File.join(ROOT, 'meta')
TMP = ::File.join(META, 'tmp')
FileUtils.mkdir_p([LOWER, UPPER, META, TMP])
::File.write(::File.join(LOWER, 'hello.txt'), 'hello')
::File.write(::File.join(LOWER, 'lazy.txt'), 'lazy')

ORIG = {
  exist: ::File.method(:exist?),
  directory: ::File.method(:directory?),
  stat: ::File.method(:stat),
  lstat: ::File.method(:lstat),
  binread: ::File.method(:binread),
  binwrite: ::File.method(:binwrite),
  size: ::File.method(:size),
  unlink: ::File.method(:unlink),
  rename: ::File.method(:rename),
  mkdir: ::Dir.method(:mkdir),
  rmdir: ::Dir.method(:rmdir),
  children: ::Dir.method(:children),
  dir_open: ::Dir.singleton_class.instance_method(:open),
  dir_read: ::Dir.instance_method(:read),
  chmod: ::File.method(:chmod),
  chown: ::File.method(:chown),
  utime: ::File.method(:utime),
  identical: ::File.method(:identical?),
  symlink: ::File.method(:symlink),
}
def mock_exist?(p); ORIG[:exist].call(p); end
def mock_dir?(p); ORIG[:directory].call(p); end
def mock_stat(p); ORIG[:stat].call(p); end
def mock_binread(p); ORIG[:binread].call(p); end
def mock_binwrite(p, d); ORIG[:binwrite].call(p, d); end
def mock_size(p); ORIG[:size].call(p); end
def mock_raw_children(base)
  out = []
  ORIG[:dir_open].bind_call(::Dir, base) do |d|
    while (e = ORIG[:dir_read].bind_call(d))
      out << e unless e == '.' || e == '..'
    end
  end
  out
end
def mock_mkdir_p(path)
  cur = path.start_with?('/') ? '' : '.'
  path.split('/').each do |part|
    next if part.empty?
    cur = cur + '/' + part
    begin
      ORIG[:mkdir].call(cur)
    rescue Errno::EEXIST
    end
  end
end

module OverlayFS
  class Unmanaged < StandardError; end

  module_function
  def rel_for(path)
    p = path.to_s
    if p.start_with?(LOWER + '/')
      return p[(LOWER.length + 1)..-1]
    elsif p.start_with?(UPPER + '/')
      return p[(UPPER.length + 1)..-1]
    elsif p.start_with?(META) || p == META || p == ROOT || p.start_with?(ROOT + '/')
      raise Errno::EACCES, 'overlay internal path'
    elsif p.start_with?('/')
      raise Unmanaged, 'unmanaged'
    else
      p.sub(%r{\A/+}, '')
    end
  end
  def internal_path?(path)
    p = path.to_s
    return false if p.empty?
    p = ::File.expand_path(p) if p.start_with?('/')
    return false if p.start_with?(LOWER + '/') || p.start_with?(UPPER + '/')
    p == META || p.start_with?(META + '/') || p == ROOT || p.start_with?(ROOT + '/')
  end
  WHITEOUTS = {}
  OPAQUE = {}
  def test_reset_meta; WHITEOUTS.clear; OPAQUE.clear; end
  def test_whiteout(path)
    rel = rel_for(path)
    WHITEOUTS[rel] = true
    up = ::File.join(UPPER, rel)
    ORIG[:unlink].call(up) if mock_exist?(up) && !mock_dir?(up)
    nil
  end
  def test_opaque(path)
    rel = rel_for(path)
    OPAQUE[rel] = true
    nil
  end
  def test_set_process_launch(v)
    @process_launch_allowed = v ? true : false
  end
  def process_launch_allowed?
    @process_launch_allowed == true
  end
  def whiteout_self_or_ancestor?(rel)
    return false if rel.empty? || rel == '.'
    cur = ''
    rel.split('/').each do |part|
      cur = cur.empty? ? part : cur + '/' + part
      return true if WHITEOUTS[cur]
    end
    false
  end
  def opaque_self_or_ancestor?(rel)
    return false if rel.empty? || rel == '.'
    cur = ''
    rel.split('/').each do |part|
      cur = cur.empty? ? part : cur + '/' + part
      return true if OPAQUE[cur]
    end
    false
  end
  def hidden_lower?(rel)
    whiteout_self_or_ancestor?(rel) || opaque_self_or_ancestor?(rel)
  end
  def visible_upper?(rel)
    return false if whiteout_self_or_ancestor?(rel)
    mock_exist?(::File.join(UPPER, rel))
  end
  def visible_lower?(rel)
    return false if hidden_lower?(rel)
    mock_exist?(::File.join(LOWER, rel))
  end
  def backing_path(rel)
    return [::File.join(UPPER, rel), true] if visible_upper?(rel)
    return [::File.join(LOWER, rel), false] if visible_lower?(rel)
    nil
  end
  def stat(path)
    rel = rel_for(path)
    raise Errno::ENOENT if rel.empty?
    b = backing_path(rel)
    return nil unless b
    st = mock_stat(b[0])
    { dir: st.directory?, size: st.size, mtime: st.mtime.to_i, mtime_nsec: st.mtime.nsec, from_upper: b[1] }
  end
  def list(path)
    rel = rel_for(path)
    dir = rel.empty? ? '' : rel
    up = ::File.join(UPPER, dir); lo = ::File.join(LOWER, dir)
    up_visible = mock_dir?(up) && !whiteout_self_or_ancestor?(dir)
    lo_visible = mock_dir?(lo) && !(dir != '' && dir != '.' && hidden_lower?(dir))
    raise Errno::ENOENT unless up_visible || lo_visible
    names = {}
    if lo_visible
      mock_raw_children(lo).sort.each do |n|
        child_rel = (dir.empty? || dir == '.') ? n : dir + '/' + n
        next if hidden_lower?(child_rel)
        names[n] = mock_dir?(::File.join(lo, n))
      end
    end
    if up_visible
      mock_raw_children(up).sort.each do |n|
        child_rel = (dir.empty? || dir == '.') ? n : dir + '/' + n
        next if whiteout_self_or_ancestor?(child_rel)
        names[n] = mock_dir?(::File.join(up, n))
      end
    end
    names.to_a
  end
  def logical_path(path)
    rel = rel_for(path)
    return LOWER if rel.empty? || rel == '.'
    raise Errno::ENOENT unless backing_path(rel)
    ::File.join(LOWER, rel)
  end
  def display_path(path)
    rel = rel_for(path)
    rel = rel.sub(%r{\A\./}, '')
    return LOWER if rel.empty? || rel == '.'
    ::File.join(LOWER, rel)
  end
  def lower_root; LOWER; end
  def read(path)
    rel = rel_for(path)
    b = backing_path(rel)
    raise Errno::ENOENT unless b
    mock_binread(b[0])
  end
  def write(path, data, append)
    rel = rel_for(path)
    WHITEOUTS.delete(rel)
    dest = ::File.join(UPPER, rel)
    mock_mkdir_p(::File.dirname(dest))
    old = append && mock_exist?(dest) ? mock_binread(dest) : ''
    mock_binwrite(dest, old + data)
  end
  def mkdir(path, parents)
    rel = rel_for(path)
    WHITEOUTS.delete(rel)
    mock_mkdir_p(::File.join(UPPER, rel))
  end
  def rmdir(path)
    rel = rel_for(path)
    up = ::File.join(UPPER, rel)
    if mock_dir?(up)
      ORIG[:rmdir].call(up)
    elsif visible_lower?(rel)
      WHITEOUTS[rel] = true
    else
      raise Errno::ENOENT
    end
  end
  def unlink(path)
    rel = rel_for(path)
    up = ::File.join(UPPER, rel)
    had_upper = mock_exist?(up) && !mock_dir?(up)
    had_lower = visible_lower?(rel)
    raise Errno::ENOENT unless had_upper || had_lower
    ORIG[:unlink].call(up) if had_upper
    WHITEOUTS[rel] = true if had_lower
  end
  def rmtree(path); system('rm', '-rf', ::File.join(UPPER, rel_for(path))); end
  def rename(a, b)
    rel_a = rel_for(a); rel_b = rel_for(b)
    fa = backing_path(rel_a); fb = ::File.join(UPPER, rel_b)
    raise Errno::ENOENT unless fa
    mock_mkdir_p(::File.dirname(fb)); ORIG[:rename].call(fa[0], fb)
    WHITEOUTS[rel_a] = true unless fa[1]
    WHITEOUTS.delete(rel_b)
  end
  def truncate(path, size)
    rel = rel_for(path); b = backing_path(rel)
    raise Errno::ENOENT unless b
    WHITEOUTS.delete(rel)
    dest = ::File.join(UPPER, rel); mock_mkdir_p(::File.dirname(dest))
    data = mock_binread(b[0])
    data = data.byteslice(0, size) || ''
    data += "\0" * (size - data.bytesize) if data.bytesize < size
    mock_binwrite(dest, data)
  end
  def file_stat(path)
    rel = rel_for(path)
    raise Errno::ENOENT if rel.empty? || rel == '.'
    b = backing_path(rel)
    raise Errno::ENOENT unless b
    ORIG[:stat].call(b[0])
  end
  def chmod_path(path, mode)
    rel = rel_for(path)
    raise Errno::ENOENT if rel.empty?
    b = backing_path(rel)
    raise Errno::ENOENT unless b
    raise Errno::EROFS unless b[1]
    ORIG[:chmod].call(mode, b[0])
    nil
  end
  def chown_path(path, owner, group)
    rel = rel_for(path)
    raise Errno::ENOENT if rel.empty?
    b = backing_path(rel)
    raise Errno::ENOENT unless b
    raise Errno::EROFS unless b[1]
    ORIG[:chown].call(owner, group, b[0])
    nil
  end
  def utime_path(path, asec, ansec, msec, mnsec)
    rel = rel_for(path)
    raise Errno::ENOENT if rel.empty?
    b = backing_path(rel)
    raise Errno::ENOENT unless b
    raise Errno::EROFS unless b[1]
    ORIG[:utime].call(Time.at(asec, ansec, :nsec), Time.at(msec, mnsec, :nsec), b[0])
    nil
  end
  def identical_paths?(a, b)
    ba = backing_path(rel_for(a)); bb = backing_path(rel_for(b))
    return false unless ba && bb
    ORIG[:identical].call(ba[0], bb[0])
  end
  def open(path, flags)
    rel = rel_for(path)
    FileClass.new(rel, flags)
  end
  class FileClass
    attr_reader :path
    def initialize(rel, flags)
      @path = rel
      @flags = flags
      @closed = false
      @pos = 0
      @dirty = false
      @temp = ::File.join(TMP, "h-#{rand(1_000_000_000)}")
      mock_binwrite(@temp, '')
      b = OverlayFS.backing_path(rel)
      if b && (flags & OverlayFS::TRUNCATE) == 0
        mock_binwrite(@temp, mock_binread(b[0]))
      elsif !b && (flags & OverlayFS::CREATE) == 0
        raise Errno::ENOENT
      end
      @pos = mock_size(@temp) if (flags & OverlayFS::APPEND) != 0
      @dirty = true if !b || (flags & OverlayFS::TRUNCATE) != 0
    end
    def check; raise IOError, 'closed' if @closed; end
    def read(len = nil)
      check
      data = mock_binread(@temp)
      return nil if @pos >= data.bytesize && !len.nil?
      if len.nil?
        out = data.byteslice(@pos, data.bytesize - @pos) || ''
        @pos = data.bytesize; out
      else
        return '' if len == 0
        out = data.byteslice(@pos, len)
        if out.nil? || out.empty?
          return nil
        end
        @pos += out.bytesize; out
      end
    end
    def write(str)
      check
      data = mock_binread(@temp)
      @pos = data.bytesize if (@flags & OverlayFS::APPEND) != 0
      data = data.byteslice(0, @pos).to_s
      data << str.b
      mock_binwrite(@temp, data)
      @pos = data.bytesize
      @dirty = true
      str.bytesize
    end
    def seek(off, whence = ::IO::SEEK_SET)
      check
      base = whence == ::IO::SEEK_SET ? 0 : (whence == ::IO::SEEK_CUR ? @pos : mock_size(@temp))
      @pos = base + off
      0
    end
    def pos; check; @pos; end
    def pos=(v); seek(v, ::IO::SEEK_SET); end
    def size; check; mock_size(@temp); end
    def truncate(n); check; d = mock_binread(@temp); d = d.byteslice(0, n).to_s; d += "\0" * (n - d.bytesize) if d.bytesize < n; mock_binwrite(@temp, d); @dirty = true; end
    def flush; check; nil; end
    def close
      return if @closed
      @closed = true
      if @dirty
        OverlayFS::WHITEOUTS.delete(@path)
        dest = ::File.join(UPPER, @path)
        mock_mkdir_p(::File.dirname(dest))
        ORIG[:rename].call(@temp, dest)
      else
        ORIG[:unlink].call(@temp) if mock_exist?(@temp)
      end
    end
    def closed?; @closed; end
    def readable?; (@flags & OverlayFS::READ) != 0; end
    def writable?; (@flags & OverlayFS::WRITE) != 0; end
  end
end

# Regression guard: the native binding defines OverlayFS::FileHandle (not
# OverlayFS::File) so the adapter's top-level ::File references cannot be
# shadowed by a nested OverlayFS constant. Simulate the old shadowing class
# here and require the adapter to use ::File / ::IO / ::Dir explicitly.
module OverlayFS
  class File
    def self.const_missing(name)
      raise NameError, "overlay adapter resolved ::#{name} through shadowed OverlayFS::File"
    end
  end
end

cpp = File.read(File.expand_path('../../binding/overlay-binding.cpp', __dir__), encoding: 'UTF-8')
marker_start = 'R"MKXP_OVERLAY_RB('
marker_end = ')MKXP_OVERLAY_RB";'
a = cpp.index(marker_start) + marker_start.length
b = cpp.index(marker_end, a)
adapter_src = cpp[a...b].gsub("\r\n", "\n")
eval(adapter_src, TOPLEVEL_BINDING, 'overlay_adapter.rb')

def check(cond, msg)
  raise "CHECK FAILED: #{msg}" unless cond
end

# Basic managed wrapper routing.
check(File.binread('hello.txt') == 'hello', 'read lower')
check(File.exist?('hello.txt'), 'exists lower')
check(Dir.children('.') .include?('hello.txt'), 'dir children')
File.open('out.txt', 'wb') { |f| f.write('abc') }
check(File.binread('out.txt') == 'abc', 'write upper')
check(File.binread(File.join(OverlayFS.lower_root, 'hello.txt')) == 'hello', 'absolute lower read')
File.open('lazy.txt', 'r+') { |f| check(f.read(2) == 'la', 'r+ read') }
check(!ORIG[:exist].call(File.join(UPPER, 'lazy.txt')), 'r+ no copy on read')
File.open('lazy.txt', 'a+') { |f| f.write('!') }
check(File.binread('lazy.txt') == 'lazy!', 'a+ append')
File.delete('out.txt')
check(!File.exist?('out.txt'), 'delete')
File.write('ren.tmp', 'new')
File.rename('ren.tmp', 'final.txt')
check(File.binread('final.txt') == 'new', 'rename')
Dir.mkdir('sub'); File.write('sub/x', 'x')
check(Dir.glob('sub/*') == ['sub/x'], 'glob')

# Security: meta/internal absolute paths must not fall back to native reads.
meta_state = File.join(META, 'state')
ORIG[:binwrite].call(meta_state, 'SECRET')
check(OverlayFS.internal_path?(meta_state), 'internal_path true')
begin
  File.read(meta_state)
  raise 'meta read should fail'
rescue Errno::EACCES
end
begin
  File.open(meta_state, 'rb')
  raise 'meta open should fail'
rescue Errno::EACCES
end
check(File.exist?(meta_state) == false, 'meta exist false')
begin
  Dir.glob(meta_state + '*')
  raise 'meta glob should fail'
rescue Errno::EACCES
end

# Security: sysopen rejected; instance reopen/chmod/truncate cannot write through lower.
begin
  File.sysopen('hello.txt', 'wb')
  raise 'File.sysopen should fail'
rescue Errno::ENOTSUP, Errno::EROFS, Errno::EACCES
end
begin
  IO.sysopen('hello.txt', 'wb')
  raise 'IO.sysopen should fail'
rescue Errno::ENOTSUP, Errno::EROFS, Errno::EACCES
end
f = File.open('hello.txt', 'rb')
begin
  f.reopen(File.join(LOWER, 'hello.txt'), 'wb')
  raise 'reopen write should fail'
rescue Errno::EROFS
end
begin
  f.chmod(0600)
  raise 'lower chmod should fail'
rescue Errno::EROFS
end
begin
  f.chown(0, 0)
  raise 'lower chown should fail'
rescue Errno::EROFS
end
begin
  f.truncate(0)
  raise 'read-only truncate should fail'
rescue Errno::EROFS
end
f.close
check(File.binread('hello.txt') == 'hello', 'lower unchanged after write-through attempts')
# Reopen read-only with managed path is still allowed.
f = File.open('hello.txt', 'rb')
f.reopen('final.txt', 'rb')
check(f.read == 'new', 'read-only reopen')
f.close
# File.chmod class method still rejects lower and unmanaged, allows upper.
begin
  File.chmod(0600, 'hello.txt')
  raise 'File.chmod lower should fail'
rescue Errno::EROFS
end
File.chmod(0600, 'final.txt')

# File#path stays logical instead of exposing upper backing paths.
File.write('pathcheck.txt', 'p')
f = File.open('pathcheck.txt', 'rb')
check(f.path == File.join(OverlayFS.lower_root, 'pathcheck.txt'), 'logical path')
check(f.to_path == f.path, 'logical to_path')
f.close
# Kernel#open for a String path routes through File.open.
open('kopen.txt', 'wb') { |io| io.write('k') }
check(File.binread('kopen.txt') == 'k', 'kernel open')
begin
  open('|echo hi')
  raise 'pipe open should fail'
rescue Errno::EACCES
end
# IO.copy_stream String path form routes through the overlay.
IO.copy_stream('hello.txt', 'copied.txt')
check(File.binread('copied.txt') == 'hello', 'copy_stream paths')
begin
  File.lchmod(0600, 'hello.txt')
  raise 'lchmod lower should fail'
rescue Errno::EROFS
end


# ---------------------------------------------------------------------------
# Extended regression coverage for the independent review findings.
# ---------------------------------------------------------------------------

# No __mkxp_orig_* aliases or reflection super_method bypasses.
%i[__mkxp_orig_open __mkxp_orig_new __mkxp_orig_read __mkxp_orig_write
   __mkxp_orig_exist? __mkxp_orig_stat __mkxp_orig_chmod __mkxp_orig_path
   __mkxp_orig_kernel_open].each do |m|
  check(!File.respond_to?(m), "File singleton must not expose #{m}")
  check(!File.private_method_defined?(m), "File must not define #{m}")
  check(!File.instance_methods.include?(m), "File instance must not define #{m}")
  check(!IO.respond_to?(m), "IO singleton must not expose #{m}")
  check(!IO.private_instance_methods.include?(m), "IO must not define #{m}")
  check(!Kernel.respond_to?(m), "Kernel singleton must not expose #{m}")
  check(!Kernel.private_instance_methods.include?(m), "Kernel must not define #{m}")
end
begin
  sm = File.method(:open).super_method
  sm.call(meta_state, 'wb') if sm
  raise 'File.open super_method should reject meta'
rescue Errno::EACCES, Errno::EROFS, NoMethodError
end
check(ORIG[:binread].call(meta_state) == 'SECRET', 'meta intact after super_method open')
begin
  sm = File.method(:read).super_method
  sm.call(meta_state) if sm
  raise 'File.read super_method should reject meta'
rescue Errno::EACCES, Errno::EROFS, NoMethodError
end
begin
  f = File.allocate
  f.send(:initialize, meta_state, 'wb')
  raise 'File.allocate meta should fail'
rescue Errno::EACCES, Errno::EROFS
end
begin
  f = File.allocate
  f.send(:initialize, 'hello.txt', 'rb')
  raise 'File.allocate managed should fail'
rescue Errno::EROFS, Errno::EACCES
end
begin
  d = Dir.allocate
  d.send(:initialize, META)
  raise 'Dir.allocate meta should fail'
rescue Errno::EACCES
end
begin
  f = IO.allocate
  f.send(:initialize, 42)
  raise 'IO.allocate fd should fail'
rescue Errno::EACCES
end

# Native TypeError for non String/to_path arguments; Kernel.open singleton.
[123, nil, :sym, Object.new].each do |v|
  begin
    File.exist?(v)
    raise "File.exist?(#{v.inspect}) should TypeError"
  rescue TypeError
  end
  begin
    File.open(v)
    raise "File.open(#{v.inspect}) should TypeError"
  rescue TypeError
  end
  begin
    open(v)
    raise "open(#{v.inspect}) should TypeError"
  rescue TypeError
  end
  begin
    Kernel.open(v)
    raise "Kernel.open(#{v.inspect}) should TypeError"
  rescue TypeError
  end
  begin
    File.read(v)
    raise "File.read(#{v.inspect}) should TypeError"
  rescue TypeError
  end
end
check(Kernel.respond_to?(:open), 'Kernel.open singleton exists')
check(Kernel.respond_to?(:open, true), 'Kernel.open respond_to true')
check(Kernel.private_method_defined?(:open), 'Kernel#open private')
begin
  Kernel.open('|echo hi')
  raise 'Kernel.open pipe should fail'
rescue Errno::EACCES
end
begin
  Kernel.open(Pathname.new('|echo hi'))
  raise 'Kernel.open Pathname pipe should fail'
rescue Errno::EACCES
end
Kernel.open('ksing.txt', 'wb') { |io| io.write('ks') }
check(File.binread('ksing.txt') == 'ks', 'Kernel.open singleton routes overlay')

# IO.open / File.open accept to_path objects and never fall into native writes.
pn = Pathname.new('pn.txt')
IO.open(pn, 'wb') { |io| io.write('pndata') }
check(File.binread('pn.txt') == 'pndata', 'IO.open Pathname write')
check(!ORIG[:exist].call(File.join(LOWER, 'pn.txt')), 'IO.open Pathname did not write lower')
check(File.binread(Pathname.new('pn.txt')) == 'pndata', 'File.binread Pathname')
check(IO.read(Pathname.new('pn.txt')) == 'pndata', 'IO.read Pathname')
check(File.open(Pathname.new('pn.txt'), 'rb') { |io| io.read } == 'pndata', 'File.open Pathname')
begin
  IO.open(Pathname.new(meta_state), 'wb')
  raise 'IO.open meta Pathname should fail'
rescue Errno::EACCES
end
check(ORIG[:binread].call(meta_state) == 'SECRET', 'meta intact after IO.open Pathname')
evil_cls = Class.new do
  attr_reader :calls
  def initialize(first, second)
    @first = first
    @second = second
    @calls = 0
  end
  def to_path
    @calls += 1
    @calls == 1 ? @first : @second
  end
end
evil = evil_cls.new('hello.txt', meta_state)
check(File.exist?(evil) == true, 'evil to_path uses first path')
check(evil.calls == 1, 'to_path called exactly once')
evil_write = evil_cls.new('evilw.txt', meta_state)
File.write(evil_write, 'ew')
check(File.binread('evilw.txt') == 'ew', 'evil write used first path')
check(ORIG[:binread].call(meta_state) == 'SECRET', 'meta intact after evil write')

# Dir.open / Dir.new / Dir#each / Dir#read use overlay enumeration.
File.write('dtest/a.txt', 'a')
File.write('dtest/b.txt', 'b')
check(Dir.children('dtest').sort == %w[a.txt b.txt], 'Dir.children managed')
d = Dir.new('dtest')
check(d.class == Dir, 'Dir.new class')
check(d.path == File.join(LOWER, 'dtest'), 'Dir#path logical')
check(!d.path.include?(UPPER) && !d.path.include?(META), 'Dir#path no leak')
check(d.to_path == d.path, 'Dir#to_path logical')
r1 = d.read
r2 = d.read
r3 = d.read
r4 = d.read
r5 = d.read
check([r1, r2] == ['.', '..'], 'Dir#read dot entries')
check([r3, r4].sort == %w[a.txt b.txt], 'Dir#read children')
check(r5.nil?, 'Dir#read EOF nil')
d.rewind
check(d.each.to_a.sort == ['.', '..', 'a.txt', 'b.txt'], 'Dir#each entries')
d.close
begin
  d.read
  raise 'closed Dir#read should fail'
rescue IOError
end
begin
  d.each {}
  raise 'closed Dir#each should fail'
rescue IOError
end
block_result = Dir.open('dtest') do |dd|
  check(dd.class == Dir, 'Dir.open class')
  dd.read
end
check(block_result == '.', 'Dir.open block result')
d2 = Dir.new(Pathname.new('dtest'))
check(d2.path == File.join(LOWER, 'dtest'), 'Dir.new Pathname logical path')
d2.close
begin
  Dir.new(meta_state)
  raise 'Dir.new meta should fail'
rescue Errno::EACCES
end
begin
  Dir.open(meta_state)
  raise 'Dir.open meta should fail'
rescue Errno::EACCES
end
begin
  Dir.new('no_such_dir_xyz')
  raise 'Dir.new missing should fail'
rescue Errno::ENOENT
end

# Whiteout / opaque semantics for Dir enumeration and File queries.
OverlayFS.test_reset_meta
File.write('wfile.txt', 'w')
check(File.exist?('wfile.txt'), 'wfile exists before whiteout')
OverlayFS.test_whiteout('wfile.txt')
check(!File.exist?('wfile.txt'), 'whiteout File.exist? false')
check(!Dir.children('.').include?('wfile.txt'), 'whiteout Dir.children hides')
dw = Dir.new('.')
all_entries = dw.each.to_a
dw.close
check(!all_entries.include?('wfile.txt'), 'whiteout Dir#each hides')
begin
  File.read('wfile.txt')
  raise 'whiteout read should fail'
rescue Errno::ENOENT
end
ORIG[:mkdir].call(File.join(LOWER, 'opq'))
ORIG[:binwrite].call(File.join(LOWER, 'opq', 'low.txt'), 'low')
OverlayFS.mkdir('opq', false)
File.write('opq/up.txt', 'up')
OverlayFS.test_opaque('opq')
check(!File.exist?('opq/low.txt'), 'opaque hides lower')
check(File.exist?('opq/up.txt'), 'opaque keeps upper')
check(Dir.children('opq') == ['up.txt'], 'opaque Dir.children')
doq = Dir.new('opq')
opq_entries = doq.each.to_a
doq.close
check(opq_entries.sort == ['.', '..', 'up.txt'], 'opaque Dir#each')
OverlayFS.test_reset_meta

# OverlayIO#gets(nil) EOF and paragraph mode.
File.write('lines.txt', "a\nb\n\nc\n\n\nd\n")
File.open('lines.txt', 'rb') do |f|
  check(f.gets(nil) == "a\nb\n\nc\n\n\nd\n", 'gets(nil) full content')
  check(f.gets(nil).nil?, 'gets(nil) returns nil at EOF')
end
File.open('lines.txt', 'rb') do |f|
  check(f.each_line(nil).to_a == ["a\nb\n\nc\n\n\nd\n"], 'each_line(nil) terminates')
end
File.open('lines.txt', 'rb') do |f|
  check(f.readlines(nil) == ["a\nb\n\nc\n\n\nd\n"], 'readlines(nil) terminates')
end
File.write('empty.txt', '')
File.open('empty.txt', 'rb') do |f|
  check(f.gets(nil).nil?, 'gets(nil) empty file nil')
end
File.open('lines.txt', 'rb') do |f|
  check(f.gets(nil, 2) == "a\n", 'gets(nil, 2) first')
  check(f.gets(nil, 2) == "b\n", 'gets(nil, 2) second')
end
File.open('lines.txt', 'rb') do |f|
  out = []
  loop do
    s = f.gets('')
    break if s.nil?
    out << s
  end
  check(out == ["a\nb\n\n", "c\n\n", "d\n"], "gets('') paragraph mode #{out.inspect}")
end
File.open('lines.txt', 'rb') do |f|
  check(f.gets('', 2) == "a\n", 'paragraph limit 1')
  check(f.gets('', 2) == "b\n", 'paragraph limit 2')
  check(f.gets('', 2) == "c\n", 'paragraph limit 3')
  check(f.gets('', 2) == "d\n", 'paragraph limit 4')
end
File.write('para.txt', "\n\na\nb\n\nc")
File.open('para.txt', 'rb') do |f|
  out = []
  loop do
    s = f.gets('')
    break if s.nil?
    out << s
  end
  check(out == ["a\nb\n\n", "c"], "paragraph leading newlines #{out.inspect}")
end

# File.lstat / FileTest unmanaged behavior and managed queries.
unmanaged_dir = UNMANAGED_DIR
unmanaged_target = File.join(unmanaged_dir, 'target.txt')
unmanaged_link = File.join(unmanaged_dir, 'link.txt')
ORIG[:binwrite].call(unmanaged_target, 'u')
ORIG[:symlink].call(unmanaged_target, unmanaged_link)
check(File.lstat(unmanaged_link).symlink?, 'unmanaged lstat reports symlink')
check(!File.lstat(unmanaged_link).file?, 'unmanaged lstat not file')
check(File.stat(unmanaged_link).file?, 'unmanaged stat follows symlink')
check(File.symlink?(unmanaged_link), 'unmanaged File.symlink?')
check(File.read(unmanaged_target) == 'u', 'unmanaged File.read')
check(File.binread(unmanaged_link) == 'u', 'unmanaged File.binread symlink')
fu = File.open(unmanaged_target, 'rb')
check(fu.path == unmanaged_target, 'unmanaged File#path')
fu.close
check(FileTest.exist?(unmanaged_target), 'FileTest unmanaged exist')
check(File.lstat('hello.txt').file?, 'managed lstat file')
check(!File.lstat('hello.txt').symlink?, 'managed lstat no symlink')
check(FileTest.exist?('hello.txt'), 'FileTest exist managed')
check(FileTest.exists?('hello.txt'), 'FileTest exists? managed')
check(FileTest.file?('hello.txt'), 'FileTest file managed')
check(FileTest.directory?('dtest'), 'FileTest directory managed')
check(FileTest.size('hello.txt') == 5, 'FileTest size managed')
check(FileTest.readable?('hello.txt'), 'FileTest readable managed')
check(!FileTest.symlink?('hello.txt'), 'FileTest symlink managed false')
check(!FileTest.pipe?('hello.txt'), 'FileTest pipe managed false')
File.write('ft_white.txt', 'fw')
OverlayFS.test_whiteout('ft_white.txt')
check(!FileTest.exist?('ft_white.txt'), 'FileTest whiteout exist false')
check(!FileTest.exists?('ft_white.txt'), 'FileTest whiteout exists? false')
OverlayFS.test_reset_meta
include_cls = Class.new do
  include FileTest
  def go(p)
    exist?(p)
  end
end
check(include_cls.new.go('hello.txt'), 'FileTest instance include uses overlay')
ub = File.open(unmanaged_target, 'rb') { |io| io.read }
check(ub == 'u', 'unmanaged File.open block')
brk = File.open('hello.txt', 'rb') { |io| break 42 }
check(brk == 42, 'managed File.open break value')
ORIG[:unlink].call(unmanaged_link)
ORIG[:unlink].call(unmanaged_target)
ORIG[:rmdir].call(unmanaged_dir)

# File.stat / File.realpath / File.identical? / File.utime / path leaks.
check(File.stat('hello.txt').is_a?(File::Stat), 'managed File.stat returns File::Stat')
check(File.stat('hello.txt').size == 5, 'managed File.stat size')
check(File.realpath('hello.txt') == File.join(LOWER, 'hello.txt'), 'realpath lower logical')
check(File.realpath(File.join(UPPER, 'final.txt')) == File.join(LOWER, 'final.txt'), 'realpath upper maps logical')
begin
  File.realpath('missing_realpath_xyz')
  raise 'realpath missing should fail'
rescue Errno::ENOENT
end
check(File.identical?('hello.txt', File.join(LOWER, 'hello.txt')), 'identical managed paths')
check(!File.identical?('hello.txt', 'final.txt'), 'identical different paths')
File.write('utime.txt', 'u')
t0 = Time.at(1_600_000_000, 123_456_789, :nsec)
File.utime(t0, t0, 'utime.txt')
check(File.stat('utime.txt').mtime.to_i == 1_600_000_000, 'utime upper file')
check(OverlayFS.logical_path('hello.txt') == File.join(LOWER, 'hello.txt'), 'logical_path safe')
check(OverlayFS.display_path('new_missing.txt') == File.join(LOWER, 'new_missing.txt'), 'display_path missing logical')
check(OverlayFS.display_path(File.join(UPPER, 'final.txt')) == File.join(LOWER, 'final.txt'), 'display_path upper maps logical')
check(OverlayFS.lower_root == LOWER, 'lower_root is lower root')
check(!OverlayFS.respond_to?(:backing), 'OverlayFS.backing is not exposed')
begin
  OverlayFS.display_path(meta_state)
  raise 'display_path meta should fail'
rescue Errno::EACCES
end
begin
  OverlayFS.logical_path(meta_state)
  raise 'logical_path meta should fail'
rescue Errno::EACCES
end
File.write('pathleak.txt', 'p')
fp = File.open('pathleak.txt', 'rb')
lp = fp.path
check(lp == File.join(LOWER, 'pathleak.txt'), 'File#path logical managed')
check(!lp.include?(UPPER) && !lp.include?(META), 'File#path no upper/meta leak')
check(fp.to_path == lp, 'File#to_path logical managed')
check(!fp.inspect.include?(UPPER) && !fp.inspect.include?(META), 'OverlayIO#inspect no leak')
File.delete('pathleak.txt')
check(!File.exist?('pathleak.txt'), 'pathleak deleted')
check(fp.path == File.join(LOWER, 'pathleak.txt'), 'File#path after delete remains logical')
check(!fp.path.include?(UPPER), 'File#path after delete no upper leak')
fp.close

# Process launch gating and allowed delegation.
OverlayFS.test_set_process_launch(false)
begin
  system('true')
  raise 'system should be gated'
rescue Errno::EACCES
end
begin
  Kernel.system('true')
  raise 'Kernel.system should be gated'
rescue Errno::EACCES
end
begin
  eval('`echo hi`')
  raise 'backtick should be gated'
rescue Errno::EACCES
end
begin
  Kernel.send(96.chr.to_sym, 'echo hi')
  raise 'Kernel backtick should be gated'
rescue Errno::EACCES
end
begin
  IO.popen('echo hi')
  raise 'IO.popen should be gated'
rescue Errno::EACCES
end
begin
  Process.spawn('true')
  raise 'Process.spawn should be gated'
rescue Errno::EACCES
end
begin
  Process.exec('true')
  raise 'Process.exec should be gated'
rescue Errno::EACCES
end
begin
  sm = Kernel.method(:system).super_method
  if sm
    sm.call('true')
    raise 'system super_method should be gated'
  end
rescue Errno::EACCES, NoMethodError
end
OverlayFS.test_set_process_launch(true)
check(system(RbConfig.ruby, '-e', 'exit 0') == true, 'system allowed when host permits')
out = IO.popen([RbConfig.ruby, '-e', 'print "ok"'], 'rb') { |io| io.read }
check(out == 'ok', 'IO.popen allowed when host permits')
bt = Kernel.send(96.chr.to_sym, "#{RbConfig.ruby} -e 'print \"bt\"'")
check(bt == 'bt', 'backtick allowed when host permits')


# Additional reflection, File::Stat, Dir/IO edge coverage.
[[:open, [meta_state, 'wb']], [:read, [meta_state]], [:binread, [meta_state]],
 [:write, [meta_state, 'x']], [:binwrite, [meta_state, 'x']]].each do |name, call_args|
  sm = File.method(name).super_method
  next unless sm
  begin
    sm.call(*call_args)
    raise "File.#{name} super_method should reject meta"
  rescue Errno::EACCES, Errno::EROFS, NoMethodError
  end
end
[[:open, [meta_state, 'wb']], [:read, [meta_state]], [:write, [meta_state, 'x']]].each do |name, call_args|
  sm = IO.method(name).super_method
  next unless sm
  begin
    sm.call(*call_args)
    raise "IO.#{name} super_method should reject meta"
  rescue Errno::EACCES, Errno::EROFS, NoMethodError
  end
end
sm = Kernel.method(:open).super_method
if sm
  begin
    sm.call(meta_state)
    raise 'Kernel.open super_method should reject meta'
  rescue Errno::EACCES, Errno::EROFS, NoMethodError
  end
end
check(File::Stat.new('hello.txt').size == 5, 'File::Stat.new managed')
check(File::Stat.new(File.join(UPPER, 'final.txt')).size == 3, 'File::Stat.new upper managed')
begin
  File::Stat.new(meta_state)
  raise 'File::Stat.new meta should fail'
rescue Errno::EACCES
end
begin
  st = File::Stat.allocate
  st.send(:initialize, meta_state)
  raise 'File::Stat.allocate meta should fail'
rescue Errno::EACCES
end
sm = File::Stat.method(:new).super_method
if sm
  begin
    sm.call(meta_state)
    raise 'File::Stat.new super_method should reject meta'
  rescue Errno::EACCES, Errno::EROFS, NoMethodError
  end
end
check(File.foreach('lines.txt').to_a == ["a\n", "b\n", "\n", "c\n", "\n", "\n", "d\n"], 'File.foreach enumerator')
check(File.foreach('lines.txt', '').to_a == ["a\nb\n\n", "c\n\n", "d\n"], 'File.foreach paragraph enumerator')
seen = []
File.foreach('lines.txt') { |line| seen << line }
check(seen == ["a\n", "b\n", "\n", "c\n", "\n", "\n", "d\n"], 'File.foreach block')
check(File.readlines('lines.txt', chomp: true) == ["a", "b", "", "c", "", "", "d"], 'readlines chomp')
File.open('lines.txt', 'rb') do |f|
  check(f.gets == "a\n", 'default gets line 1')
  check(f.gets == "b\n", 'default gets line 2')
  check(f.gets == "\n", 'default gets blank line')
  check(f.gets == "c\n", 'default gets line 4')
  check(f.readline == "\n", 'readline')
  check(f.gets == "\n", 'gets extra newline')
  check(f.gets == "d\n", 'gets last')
  check(f.gets.nil?, 'gets EOF nil')
end
check(Dir.foreach('dtest').to_a.sort == ['.', '..', 'a.txt', 'b.txt'], 'Dir.foreach entries')
check(Dir.each_child('dtest').to_a.sort == %w[a.txt b.txt], 'Dir.each_child entries')
d_enc = Dir.new('dtest', encoding: Encoding::UTF_8)
check(d_enc.read.encoding == Encoding::UTF_8, 'Dir.new encoding')
d_enc.close
check(Dir.entries('dtest', encoding: Encoding::UTF_8).first.encoding == Encoding::UTF_8, 'Dir.entries encoding')
check(Dir.glob(File.join(LOWER, 'dtest', '*')).sort == [File.join(LOWER, 'dtest', 'a.txt'), File.join(LOWER, 'dtest', 'b.txt')], 'Dir.glob absolute lower')
IO.open(Pathname.new('hello.txt'), 'rb') { |io| check(io.read == 'hello', 'IO.open Pathname read') }
begin
  File.write(File.join(UNMANAGED_DIR, 'nope.txt'), 'x')
  raise 'unmanaged write should fail'
rescue Errno::EROFS
end
check(!ORIG[:exist].call(File.join(UNMANAGED_DIR, 'nope.txt')), 'unmanaged write did not create file')
[[:chmod, [0600, File.join(UNMANAGED_DIR, 'nope.txt')]],
 [:chown, [0, 0, File.join(UNMANAGED_DIR, 'nope.txt')]],
 [:utime, [Time.now, Time.now, File.join(UNMANAGED_DIR, 'nope.txt')]]].each do |m, call_args|
  begin
    File.send(m, *call_args)
    raise "File.#{m} unmanaged should fail"
  rescue Errno::EROFS
  end
end
fp2 = File.open('final.txt', 'rb')
check(fp2.chmod(0600) == 0, 'OverlayIO#chmod upper')
fp2.close
check(OverlayFS.logical_path(File.join(UPPER, 'final.txt')) == File.join(LOWER, 'final.txt'), 'logical_path upper maps logical')
OverlayFS.test_set_process_launch(false)
if Kernel.respond_to?(:fork, true)
  begin
    fork { }
    raise 'Kernel#fork should be gated'
  rescue Errno::EACCES
  end
end


# FileUtils and Marshal compatibility through the overlay adapter.
FileUtils.mkdir_p('fudir/sub')
File.write('fudir/sub/a.txt', 'fa')
FileUtils.cp('fudir/sub/a.txt', 'fudir/sub/b.txt')
check(File.binread('fudir/sub/b.txt') == 'fa', 'FileUtils.cp')
FileUtils.mv('fudir/sub/b.txt', 'fudir/sub/c.txt')
check(File.binread('fudir/sub/c.txt') == 'fa', 'FileUtils.mv')
FileUtils.rm_rf('fudir')
check(!File.exist?('fudir'), 'FileUtils.rm_rf')
obj = { 'k' => [1, 2, 3], 's' => 'text' }
File.open('marshal.bin', 'wb') { |io| Marshal.dump(obj, io) }
loaded = File.open('marshal.bin', 'rb') { |io| Marshal.load(io) }
check(loaded == obj, 'Marshal dump/load via OverlayIO')
check(!ORIG[:exist].call(File.join(LOWER, 'marshal.bin')), 'Marshal write in overlay only')


# Kernel.open / IO.open with an OverlayIO to_path object must stay in overlay.
ORIG[:binwrite].call(File.join(LOWER, 'openobj.txt'), 'orig')
fo = File.open('openobj.txt', 'rb')
check(open(fo, 'wb') { |io| io.write('changed') } == 7, 'Kernel.open OverlayIO write returns bytes')
check(ORIG[:binread].call(File.join(LOWER, 'openobj.txt')) == 'orig', 'Kernel.open OverlayIO did not write lower')
check(File.binread('openobj.txt') == 'changed', 'Kernel.open OverlayIO wrote upper')
fo.close
fo2 = File.open('openobj.txt', 'rb')
check(IO.open(fo2, 'rb') { |io| io.read } == 'changed', 'IO.open OverlayIO reads overlay')
fo2.close

OverlayFS.test_set_process_launch(true)
system('rm', '-rf', ROOT)
puts 'MOCK WRAPPER TESTS OK'
