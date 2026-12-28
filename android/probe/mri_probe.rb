# Tyranor mkxp-z MRI probe (original work).
#
# Run either inside mkxp-z as "customScript" (mkxp.json) or directly with a
# standalone MRI Ruby for logic validation.  It never logs source text,
# exception messages, backtraces, or Marshal payloads: only stable stage IDs,
# stable error codes and a whitelisted exception class name.
#
# Result protocol (one line per stage, one final RESULT line):
#   TYRANOR_PROBE_INFO version=1 ruby=... engine=... platform=... mkxp=yes|no ...
#   TYRANOR_PROBE_STAGE id=<STAGE> code=<CODE> result=ok
#   TYRANOR_PROBE_STAGE id=<STAGE> code=<CODE> result=error err=<Class>
#   TYRANOR_PROBE_RESULT status=ok code=OK stage=ALL checks=<n>/<total>
#   TYRANOR_PROBE_RESULT status=error code=<CODE> stage=<STAGE> checks=<n>/<total> err=<Class>
#
# Exit status: 0 on success, 1 on failure (standalone Ruby).  Under mkxp-z
# SystemExit is swallowed by binding-mri.cpp's SystemExit check, so the host
# must read the RESULT line from the Debug log (Android logcat tag "mkxp")
# or the probe harness must capture stdout; no raw script is ever emitted.
#
# Optional self-test hook: set TYRANOR_PROBE_SELFTEST=<STAGE> to force a
# controlled failure in that stage and verify the error line format.

module TyranorMriProbe
  VERSION = 1

  STAGES = [
    ["S01_ZLIB_REQUIRE", "E_ZLIB_REQUIRE"],
    ["S02_ENCODING_DEFAULTS", "E_ENCODING_DEFAULTS"],
    ["S03_TRANSCODE", "E_TRANSCODE"],
    ["S04_MARSHAL_ROUNDTRIP", "E_MARSHAL_ROUNDTRIP"],
    ["S05_MARSHAL_TYPES", "E_MARSHAL_TYPES"],
    ["S06_STRINGIO", "E_STRINGIO"],
    ["S07_DIGEST", "E_DIGEST"],
    ["S08_OBJSPACE", "E_OBJSPACE"],
    ["S09_JSON", "E_JSON"],
  ].freeze

  @passed = 0

  def self.emit(line)
    if defined?(System) && System.respond_to?(:puts)
      System.puts(line)
    else
      $stdout.puts(line)
      $stdout.flush
    end
  end

  def self.safe_error_class(exc)
    name = exc.class.name.to_s
    name =~ /\A[A-Z][A-Za-z0-9_:]*\z/ ? name : "Exception"
  end

  def self.stage(id, code)
    raise "selftest" if ENV["TYRANOR_PROBE_SELFTEST"] == id
    yield
    @passed += 1
    emit("TYRANOR_PROBE_STAGE id=#{id} code=#{code} result=ok")
  rescue SystemExit
    raise
  rescue Exception => exc
    safe = safe_error_class(exc)
    emit("TYRANOR_PROBE_STAGE id=#{id} code=#{code} result=error err=#{safe}")
    emit("TYRANOR_PROBE_RESULT status=error code=#{code} stage=#{id} checks=#{@passed}/#{STAGES.size} err=#{safe}")
    exit 1
  end

  def self.info_line
    mkxp = defined?(MKXP) ? "yes" : "no"
    mkxp_version = defined?(System::VERSION) ? System::VERSION : "none"
    external = Encoding.default_external.to_s
    internal = Encoding.default_internal.nil? ? "nil" : Encoding.default_internal.to_s
    load_path_entries = $LOAD_PATH.respond_to?(:size) ? $LOAD_PATH.size : -1
    emit(
      "TYRANOR_PROBE_INFO version=#{VERSION} ruby=#{RUBY_VERSION} engine=#{RUBY_ENGINE} " \
      "platform=#{RUBY_PLATFORM} mkxp=#{mkxp} mkxp_version=#{mkxp_version} " \
      "default_external=#{external} default_internal=#{internal} load_path_entries=#{load_path_entries}"
    )
  end

  def self.run
    info_line

    stage("S01_ZLIB_REQUIRE", "E_ZLIB_REQUIRE") do
      require "zlib"
      raise "zlib" unless defined?(Zlib::Deflate) && defined?(Zlib::Inflate)
      raise "zlib" unless Zlib::Deflate.respond_to?(:deflate)
      raise "zlib" unless Zlib::Inflate.respond_to?(:inflate)
      emit("TYRANOR_PROBE_INFO zlib=#{Zlib::VERSION}")
    end

    stage("S02_ENCODING_DEFAULTS", "E_ENCODING_DEFAULTS") do
      raise "encoding" unless Encoding.find("UTF-8") == Encoding::UTF_8
      raise "encoding" unless Encoding.default_external == Encoding::UTF_8
      if defined?(MKXP)
        raise "encoding" unless Encoding.default_internal == Encoding::UTF_8
      else
        raise "encoding" unless Encoding.default_internal.nil? || Encoding.default_internal == Encoding::UTF_8
      end
      raise "encoding" unless __ENCODING__ == Encoding::UTF_8

      zh = "中文"
      ja = "日本語"
      raise "encoding" unless zh.encoding == Encoding::UTF_8 && zh.valid_encoding?
      raise "encoding" unless ja.encoding == Encoding::UTF_8 && ja.valid_encoding?
      raise "encoding" unless zh.bytesize == 6 && ja.bytesize == 9
      raise "encoding" unless "\u4e2d\u6587" == zh
      raise "encoding" unless "\u65e5\u672c\u8a9e" == ja
    end

    stage("S03_TRANSCODE", "E_TRANSCODE") do
      sjis = "日本語".encode("Shift_JIS")
      raise "transcode" unless sjis.bytes == [0x93, 0xFA, 0x96, 0x7B, 0x8C, 0xEA]
      raise "transcode" unless sjis.encode("UTF-8") == "日本語"
      utf16 = "中文".encode("UTF-16LE")
      raise "transcode" unless utf16.bytesize == 4 && utf16.encoding == Encoding::UTF_16LE
      raise "transcode" unless utf16.encode("UTF-8") == "中文"
    end

    stage("S04_MARSHAL_ROUNDTRIP", "E_MARSHAL_ROUNDTRIP") do
      # Required roundtrip from the mkxp-z port plan (keep this form intact).
      require 'zlib'
      value = ['中文', '日本語', 42]
      blob = Zlib::Deflate.deflate(Marshal.dump(value))
      raise 'roundtrip' unless Marshal.load(Zlib::Inflate.inflate(blob)) == value

      dumped = Marshal.dump(value)
      raise "roundtrip" unless dumped.byteslice(0, 2) == "\x04\x08".b
      raise "roundtrip" unless Zlib::Inflate.inflate(blob) == dumped
      loaded = Marshal.load(Zlib::Inflate.inflate(blob))
      raise "roundtrip" unless loaded.is_a?(Array) && loaded.length == 3
      raise "roundtrip" unless loaded[0].encoding == Encoding::UTF_8
      raise "roundtrip" unless loaded[1].encoding == Encoding::UTF_8
      raise "roundtrip" unless loaded[0].bytesize == 6 && loaded[1].bytesize == 9
      raise "roundtrip" unless loaded[2] == 42 && loaded[2].is_a?(Integer)
    end

    stage("S05_MARSHAL_TYPES", "E_MARSHAL_TYPES") do
      sample = {
        "nil" => nil,
        "true" => true,
        "false" => false,
        "ints" => [0, 1, -1, 42, 122, 123, 255, 256, 65536, 2**40],
        "float" => 3.5,
        "sym" => :probe_utf8,
        "text" => "中文日本語",
        "nested" => [[1, "日本語"], {"k" => "中文"}],
      }
      round = Marshal.load(Marshal.dump(sample))
      raise "types" unless round == sample
      raise "types" unless round["text"].encoding == Encoding::UTF_8
      raise "types" unless round["nested"][0][1].encoding == Encoding::UTF_8
      raise "types" unless round["nested"][1]["k"].encoding == Encoding::UTF_8
      raise "types" unless round["float"].is_a?(Float) && round["ints"].last == 2**40
      raise "types" unless round["sym"] == :probe_utf8
    end

    stage("S06_STRINGIO", "E_STRINGIO") do
      require "stringio"
      io = StringIO.new
      io.write("中文")
      io.write("日本語")
      io.write(42.to_s)
      raise "stringio" unless io.string == "中文日本語42"
      raise "stringio" unless io.string.encoding == Encoding::UTF_8
      io.rewind
      raise "stringio" unless io.read == "中文日本語42"
      bin = StringIO.new("\x00\xff".b)
      raise "stringio" unless bin.read == "\x00\xff".b
    end

    stage("S07_DIGEST", "E_DIGEST") do
      require "digest"
      require "digest/sha2"
      raise "digest" unless defined?(Digest::SHA256)
      expected = "7a21ce8ebfbc650ed6f01c4aed338c21df0d784db8aa7b77c34e75807f074bb5"
      actual = Digest::SHA256.hexdigest("中文日本語42")
      raise "digest" unless actual == expected
    end

    stage("S08_OBJSPACE", "E_OBJSPACE") do
      require "objspace"
      raise "objspace" unless ObjectSpace.respond_to?(:_id2ref)
      obj = "中文"
      raise "objspace" unless ObjectSpace._id2ref(obj.object_id).equal?(obj)
    end

    stage("S09_JSON", "E_JSON") do
      require "json"
      payload = {"lang" => "日本語", "word" => "中文", "n" => 42, "arr" => [1, "x"]}
      text = JSON.generate(payload)
      round = JSON.parse(text)
      raise "json" unless round == payload
      raise "json" unless round["lang"].encoding == Encoding::UTF_8
      raise "json" unless round["word"].encoding == Encoding::UTF_8
    end

    emit("TYRANOR_PROBE_RESULT status=ok code=OK stage=ALL checks=#{@passed}/#{STAGES.size}")
  end
end

TyranorMriProbe.run
