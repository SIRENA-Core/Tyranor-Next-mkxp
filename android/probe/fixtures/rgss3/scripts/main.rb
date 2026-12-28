# Tyranor mkxp-z RGSS3 probe fixture (original work, no RTP assets).
# Packed into Data/Scripts.rvdata2 by android/probe/tools/build_rgss_fixtures.py.
# Controls: arrows move the square, C/Z cycles color and plays the test tone,
# B/Esc exits. Milestones go through System.puts (mkxp-z Debug log on Android).

module TyranorRgssProbe
  VERSION = 3
  TONE = "Audio/SE/probe_tone.wav"
  COLORS = [
    [255, 96, 96],
    [255, 200, 72],
    [96, 220, 144],
    [96, 168, 255],
  ]

  def self.log(message)
    System.puts("RGSS3_PROBE " + message)
  end

  def self.text(bitmap, x, y, w, h, str, size = 20, rgb = [235, 240, 255], bold = false)
    bitmap.font.size = size
    bitmap.font.bold = bold
    bitmap.font.color.set(rgb[0], rgb[1], rgb[2], 255)
    bitmap.draw_text(x, y, w, h, str)
  end

  def self.check_version
    raise "rgss3 marker" unless defined?(RGSS_VERSION)
    raise "rgss3 marker" unless RGSS_VERSION == "3.0.1"
    raise "rgss3 marker" unless defined?(rgss_main)
    raise "rgss3 marker" unless defined?(RPG::BaseItem::Feature)
    raise "rgss3 marker" unless defined?(RPG::Map::Encounter)
    raise "rgss3 marker" if defined?(RPG::Area)
    raise "rgss3 marker" unless defined?(RGSSReset)
    raise "rgss3 marker" if defined?(Reset)
    raise "rgss3 marker" unless Input::C == :C
    raise "rgss3 marker" unless Graphics.width == 544 && Graphics.height == 416
    raise "rgss3 marker" unless $TEST == true || $TEST == false
    log("version_check=ok ruby=#{RUBY_VERSION} size=#{Graphics.width}x#{Graphics.height}")
  end

  def self.draw(bitmap, width, height, sq_x, sq_y, color_index, frames, confirms)
    bitmap.fill_rect(0, 0, width, height, Color.new(10, 22, 22, 255))
    bitmap.fill_rect(0, 0, width, 60, Color.new(20, 64, 60, 255))
    bitmap.fill_rect(0, 60, width, 3, Color.new(80, 210, 190, 255))
    bitmap.fill_rect(0, height - 40, width, 40, Color.new(14, 34, 34, 255))

    i = 0
    while i < 7
      bitmap.fill_rect(28 + i * 78, 92, 2, height - 152, Color.new(18, 42, 42, 255))
      i += 1
    end

    c = COLORS[color_index]
    bitmap.fill_rect(sq_x, sq_y, 48, 48, Color.new(c[0], c[1], c[2], 255))
    bitmap.fill_rect(sq_x, sq_y, 48, 4, Color.new(255, 255, 255, 220))
    bitmap.fill_rect(sq_x, sq_y + 44, 48, 4, Color.new(0, 0, 0, 120))

    text(bitmap, 20, 8, width - 40, 34, "RGSS3 PROBE", 28, [240, 255, 252], true)
    text(bitmap, 20, 40, width - 40, 20,
         "Ruby #{RUBY_VERSION} (#{RUBY_ENGINE}) | #{width}x#{height} | mkxp-z #{System::VERSION}",
         14, [150, 220, 210])
    text(bitmap, 20, 74, width - 40, 20,
         "Arrows: move square   C/Z: color + tone   B/Esc: quit",
         16, [205, 240, 235])
    text(bitmap, 20, 98, width - 40, 20,
         "x=#{sq_x} y=#{sq_y} color=#{color_index} frames=#{frames} confirms=#{confirms}",
         16, [235, 250, 248])
    text(bitmap, 20, height - 32, width - 40, 20,
         "RGSS3 | RGSS_VERSION=#{defined?(RGSS_VERSION) ? RGSS_VERSION : 'no'} | Input::C=#{Input::C.inspect} | $TEST=#{$TEST.inspect}",
         14, [150, 220, 210])
  end

  def self.run
    check_version
    raise "tone missing" unless System.file_exist?(TONE)
    log("start")

    width = Graphics.width
    height = Graphics.height
    bitmap = Bitmap.new(width, height)
    sprite = Sprite.new
    sprite.bitmap = bitmap

    Audio.se_play(TONE, 80, 100)
    log("tone_play=ok")

    frames = 0
    confirms = 0
    color_index = 0
    sq_x = (width - 48) / 2
    sq_y = 146
    first_frame = true
    running = true

    while running
      Input.update

      dx = 0
      dy = 0
      dx -= 4 if Input.press?(Input::LEFT)
      dx += 4 if Input.press?(Input::RIGHT)
      dy -= 4 if Input.press?(Input::UP)
      dy += 4 if Input.press?(Input::DOWN)

      sq_x += dx
      sq_y += dy
      sq_x = 16 if sq_x < 16
      sq_x = width - 64 if sq_x > width - 64
      sq_y = 92 if sq_y < 92
      sq_y = height - 108 if sq_y > height - 108

      if Input.trigger?(Input::C)
        color_index = (color_index + 1) % COLORS.size
        confirms += 1
        Audio.se_play(TONE, 80, 100)
        log("confirm count=#{confirms} color=#{color_index}")
      end

      if Input.trigger?(Input::B)
        log("exit frames=#{frames} confirms=#{confirms}")
        running = false
      end

      draw(bitmap, width, height, sq_x, sq_y, color_index, frames, confirms)
      Graphics.update
      frames += 1

      if first_frame
        first_frame = false
        log("first_frame=ok")
      end
    end
  end
end

rgss_main do
  TyranorRgssProbe.run
end
