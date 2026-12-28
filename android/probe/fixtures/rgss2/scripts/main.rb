# Tyranor mkxp-z RGSS2 probe fixture (original work, no RTP assets).
# Packed into Data/Scripts.rvdata by android/probe/tools/build_rgss_fixtures.py.
# Controls: arrows move the square, C/Z cycles color and plays the test tone,
# B/Esc exits. Milestones go through System.puts (mkxp-z Debug log on Android).

module TyranorRgssProbe
  VERSION = 2
  TONE = "Audio/SE/probe_tone.wav"
  COLORS = [
    [255, 96, 96],
    [255, 200, 72],
    [96, 220, 144],
    [96, 168, 255],
  ]

  def self.log(message)
    System.puts("RGSS2_PROBE " + message)
  end

  def self.text(bitmap, x, y, w, h, str, size = 20, rgb = [235, 240, 255], bold = false)
    bitmap.font.size = size
    bitmap.font.bold = bold
    bitmap.font.color.set(rgb[0], rgb[1], rgb[2], 255)
    bitmap.draw_text(x, y, w, h, str)
  end

  def self.check_version
    raise "rgss2 marker" unless defined?(RPG::Area)
    raise "rgss2 marker" if defined?(RPG::Cache)
    raise "rgss2 marker" if defined?(RPG::BaseItem::Feature)
    raise "rgss2 marker" if defined?(RPG::EquipItem)
    raise "rgss2 marker" if defined?(RGSS_VERSION)
    raise "rgss2 marker" unless defined?(Reset)
    raise "rgss2 marker" if defined?(RGSSReset)
    raise "rgss2 marker" unless Input::C.is_a?(Integer)
    raise "rgss2 marker" unless Graphics.width == 544 && Graphics.height == 416
    log("version_check=ok ruby=#{RUBY_VERSION} size=#{Graphics.width}x#{Graphics.height}")
  end

  def self.draw(bitmap, width, height, sq_x, sq_y, color_index, frames, confirms)
    bitmap.fill_rect(0, 0, width, height, Color.new(16, 16, 28, 255))
    bitmap.fill_rect(0, 0, width, 60, Color.new(44, 32, 72, 255))
    bitmap.fill_rect(0, 60, width, 3, Color.new(150, 110, 220, 255))
    bitmap.fill_rect(0, height - 40, width, 40, Color.new(22, 20, 40, 255))

    i = 0
    while i < 7
      bitmap.fill_rect(28 + i * 78, 92, 2, height - 152, Color.new(30, 26, 52, 255))
      i += 1
    end

    c = COLORS[color_index]
    bitmap.fill_rect(sq_x, sq_y, 48, 48, Color.new(c[0], c[1], c[2], 255))
    bitmap.fill_rect(sq_x, sq_y, 48, 4, Color.new(255, 255, 255, 220))
    bitmap.fill_rect(sq_x, sq_y + 44, 48, 4, Color.new(0, 0, 0, 120))

    text(bitmap, 20, 8, width - 40, 34, "RGSS2 PROBE", 28, [245, 248, 255], true)
    text(bitmap, 20, 40, width - 40, 20,
         "Ruby #{RUBY_VERSION} (#{RUBY_ENGINE}) | #{width}x#{height} | mkxp-z #{System::VERSION}",
         14, [180, 170, 230])
    text(bitmap, 20, 74, width - 40, 20,
         "Arrows: move square   C/Z: color + tone   B/Esc: quit",
         16, [215, 210, 240])
    text(bitmap, 20, 98, width - 40, 20,
         "x=#{sq_x} y=#{sq_y} color=#{color_index} frames=#{frames} confirms=#{confirms}",
         16, [235, 240, 255])
    text(bitmap, 20, height - 32, width - 40, 20,
         "RGSS2 | RPG::Area=#{defined?(RPG::Area) ? 'yes' : 'no'} | RGSS_VERSION=#{defined?(RGSS_VERSION) ? 'yes' : 'no'} | Input::C=#{Input::C.class}",
         14, [180, 170, 230])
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

TyranorRgssProbe.run
