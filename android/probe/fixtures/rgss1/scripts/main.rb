# Tyranor mkxp-z RGSS1 probe fixture (original work, no RTP assets).
# Packed into Data/Scripts.rxdata by android/probe/tools/build_rgss_fixtures.py.
# Controls: arrows move the square, C/Z cycles color and plays the test tone,
# B/Esc exits. Milestones go through System.puts (mkxp-z Debug log on Android).

module TyranorRgssProbe
  VERSION = 1
  TONE = "Audio/SE/probe_tone.wav"
  COLORS = [
    [255, 96, 96],
    [255, 200, 72],
    [96, 220, 144],
    [96, 168, 255],
  ]

  def self.log(message)
    System.puts("RGSS1_PROBE " + message)
  end

  def self.text(bitmap, x, y, w, h, str, size = 20, rgb = [235, 240, 255], bold = false)
    bitmap.font.size = size
    bitmap.font.bold = bold
    bitmap.font.color.set(rgb[0], rgb[1], rgb[2], 255)
    bitmap.draw_text(x, y, w, h, str)
  end

  def self.check_version
    raise "rgss1 marker" unless defined?(RPG::Cache)
    raise "rgss1 marker" unless defined?(RPG::Weather)
    raise "rgss1 marker" if defined?(RPG::Area)
    raise "rgss1 marker" if defined?(RGSS_VERSION)
    raise "rgss1 marker" unless defined?(Reset)
    raise "rgss1 marker" if defined?(RGSSReset)
    raise "rgss1 marker" unless Input::C.is_a?(Integer)
    raise "rgss1 marker" unless Graphics.width == 640 && Graphics.height == 480
    log("version_check=ok ruby=#{RUBY_VERSION} size=#{Graphics.width}x#{Graphics.height}")
  end

  def self.draw(bitmap, width, height, sq_x, sq_y, color_index, frames, confirms)
    bitmap.fill_rect(0, 0, width, height, Color.new(14, 18, 30, 255))
    bitmap.fill_rect(0, 0, width, 64, Color.new(28, 42, 74, 255))
    bitmap.fill_rect(0, 64, width, 3, Color.new(80, 120, 200, 255))
    bitmap.fill_rect(0, height - 40, width, 40, Color.new(20, 28, 48, 255))

    i = 0
    while i < 8
      bitmap.fill_rect(32 + i * 72, 96, 2, height - 160, Color.new(24, 32, 54, 255))
      i += 1
    end

    c = COLORS[color_index]
    bitmap.fill_rect(sq_x, sq_y, 48, 48, Color.new(c[0], c[1], c[2], 255))
    bitmap.fill_rect(sq_x, sq_y, 48, 4, Color.new(255, 255, 255, 220))
    bitmap.fill_rect(sq_x, sq_y + 44, 48, 4, Color.new(0, 0, 0, 120))

    text(bitmap, 24, 10, width - 48, 34, "RGSS1 PROBE", 28, [245, 248, 255], true)
    text(bitmap, 24, 42, width - 48, 20,
         "Ruby #{RUBY_VERSION} (#{RUBY_ENGINE}) | #{width}x#{height} | mkxp-z #{System::VERSION}",
         14, [160, 190, 235])
    text(bitmap, 24, 78, width - 48, 20,
         "Arrows: move square    C/Z: color + tone    B/Esc: quit",
         16, [210, 224, 245])
    text(bitmap, 24, 102, width - 48, 20,
         "x=#{sq_x} y=#{sq_y} color=#{color_index} frames=#{frames} confirms=#{confirms}",
         16, [235, 240, 255])
    text(bitmap, 24, height - 32, width - 48, 20,
         "RGSS1 | RPG::Cache=#{defined?(RPG::Cache) ? 'yes' : 'no'} | RGSS_VERSION=#{defined?(RGSS_VERSION) ? 'yes' : 'no'} | Input::C=#{Input::C.class}",
         14, [160, 190, 235])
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
    sq_y = 150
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
      sq_y = 96 if sq_y < 96
      sq_y = height - 112 if sq_y > height - 112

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

TyranorRgssProbe.run
