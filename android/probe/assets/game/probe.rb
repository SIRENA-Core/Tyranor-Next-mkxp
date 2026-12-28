# Original M0 probe script for Tyranor mkxp-z Android porting.
# Not a game asset; draws text/shapes with the RGSS API and verifies that
# frames advance, input changes the picture, and the script can exit cleanly.

def probe_write(name, text)
  File.open(name, 'wb') { |f| f.write(text) }
end

begin
  require 'zlib'
  value = ['中文', '日本語', 42]
  blob = Zlib::Deflate.deflate(Marshal.dump(value))
  raise 'roundtrip' unless Marshal.load(Zlib::Inflate.inflate(blob)) == value
  probe_write('mri_probe_result.txt', "MRI_OK\n")
rescue Exception => e
  begin
    probe_write('mri_probe_result.txt', "MRI_FAIL stage=probe error=#{e.class}\n")
  rescue Exception
  end
  raise
end

probe_write('frame_probe_result.txt', "START\n")

width = 640
height = 480
Graphics.resize_screen(width, height)

background = Sprite.new
background.bitmap = Bitmap.new(width, height)
background.bitmap.fill_rect(0, 0, width, height, Color.new(16, 24, 48))

label = Sprite.new
label.bitmap = Bitmap.new(width, 96)
label.bitmap.draw_text(0, 0, width, 48, 'mkxp-z Android M0 probe', 1)
label.bitmap.draw_text(0, 48, width, 48, 'Press C / B to change color', 1)
label.x = 0
label.y = 200

frames = 0
changed = false
input_ok = false
max_frames = 600

loop do
  Graphics.update
  Input.update
  frames += 1
  if Input.trigger?(Input::C) || Input.trigger?(Input::B)
    input_ok = true
    changed = !changed
    color = changed ? Color.new(120, 32, 32) : Color.new(16, 24, 48)
    background.bitmap.fill_rect(0, 0, width, height, color)
    label.bitmap.clear
    label.bitmap.draw_text(0, 0, width, 48, "mkxp-z Android M0 probe", 1)
    label.bitmap.draw_text(0, 48, width, 48, "Input OK: #{frames} frames", 1)
    probe_write('input_probe_result.txt', "INPUT_OK frame=#{frames}\n")
    break
  end
  break if frames >= max_frames
end

probe_write('frame_probe_result.txt', "FRAME_OK frames=#{frames} input=#{input_ok}\n")
probe_write('input_probe_result.txt', "INPUT_TIMEOUT frames=#{frames}\n") unless input_ok
