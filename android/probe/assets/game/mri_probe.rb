# MRI standard library / encoding / Marshal round-trip probe from the M0 plan.
# Reports a stable stage code only; never writes the script source to logs.
stage = 'init'
begin
  stage = 'require'
  require 'zlib'
  stage = 'marshal'
  value = ['中文', '日本語', 42]
  blob = Zlib::Deflate.deflate(Marshal.dump(value))
  raise 'roundtrip' unless Marshal.load(Zlib::Inflate.inflate(blob)) == value
  stage = 'encoding'
  raise 'encoding' unless '中文'.encoding.name == 'UTF-8'
  stage = 'write'
  File.open('mri_probe_result.txt', 'wb') { |f| f.write("MRI_OK\n") }
rescue Exception => e
  begin
    File.open('mri_probe_result.txt', 'wb') { |f| f.write("MRI_FAIL stage=#{stage} error=#{e.class}\n") }
  rescue Exception
  end
  raise
end
