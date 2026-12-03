# Entry point: boots the game in the current folder if there is one,
# otherwise shows the engine test scene.
#
# Test scene (until real games run fully): windows, text, viewports, plus
# the sprite features from before.
#   up/down: move cursor   ○: open/close the side window   ✕: fade out/in
#   L/R: scroll the viewport's backdrop

if File.exist?("Data/Scripts.rvdata2")
  __rgss_boot
  return
end
# (data loading time is printed by DataManager hooks; see ruby/boot.rb)

puts "rgss-psp test scene, mruby #{MRUBY_VERSION}"
puts "font found: #{Font.exist?("DejaVu Sans")}"

skin = Bitmap.new("Graphics/System/Window")

# Backdrop inside a viewport: only the top part of the screen shows it.
view = Viewport.new(0, 0, Graphics.width, 150)
backdrop = Sprite.new(view)
backdrop.bitmap = Bitmap.new("Graphics/Pictures/test_backdrop")

hero = Sprite.new(view)
hero.bitmap = Bitmap.new("Graphics/Pictures/test_hero")
hero.ox, hero.oy = 16, 48
hero.x, hero.y, hero.z = 60, 170, 10   # feet below the viewport edge get clipped

# Command window, like a title menu.
commands = ["New Game", "Continue", "Options", "Shutdown"]
cmd = Window.new(16, 160, 160, 24 * commands.size + 24)
cmd.windowskin = skin
cmd.contents = Bitmap.new(cmd.width - 24, cmd.height - 24)
commands.each_with_index do |c, i|
  cmd.contents.font.color = skin.get_pixel(64 + (i == 2 ? 2 : 0) * 8, 96) # swatch colours
  cmd.contents.draw_text(4, i * 24, cmd.contents.width - 8, 24, c)
end
index = 0

# Message window with the pause sign, text styles and alignment.
msg = Window.new(192, 160, 272, 96)
msg.windowskin = skin
msg.contents = Bitmap.new(msg.width - 24, msg.height - 24)
msg.contents.font.size = 18
msg.contents.draw_text(0, 0, 248, 20, "Left aligned, outlined")
msg.contents.font.bold = true
msg.contents.font.color = Color.new(255, 220, 120)
msg.contents.draw_text(0, 20, 248, 20, "Centered bold", 1)
msg.contents.font.bold = false
msg.contents.font.italic = true
msg.contents.font.outline = false
msg.contents.font.shadow = true
msg.contents.draw_text(0, 40, 248, 20, "Right, italic + shadow", 2)
msg.contents.font.italic = false
msg.contents.font.shadow = false
msg.contents.font.outline = true
msg.contents.font.color = Color.new(153, 204, 255)
msg.contents.draw_text(0, 56, 120, 20, "This line is too long and gets squeezed")
msg.pause = true
puts "text_size: #{msg.contents.text_size("Hello")}"

# Side window that animates open/closed; scrollable contents (shows arrows).
side = Window.new(320, 8, 150, 120)
side.windowskin = skin
side.contents = Bitmap.new(126, 200)
10.times { |i| side.contents.draw_text(0, i * 20, 126, 20, "Item #{i + 1}") }
side.oy = 20
side.openness = 0
opening = true

loop do
  Graphics.update
  Input.update
  cmd.update
  msg.update
  side.update

  index = (index + 1) % commands.size if Input.repeat?(:DOWN)
  index = (index - 1) % commands.size if Input.repeat?(:UP)
  cmd.cursor_rect.set(0, index * 24, cmd.contents.width, 24)

  opening = !opening if Input.trigger?(:C)
  side.openness += opening ? 24 : -24

  if Input.trigger?(:B)
    Graphics.fadeout(20)
    Graphics.fadein(20)
  end

  view.ox = [view.ox - 4, 0].max if Input.press?(:L)
  view.ox = [view.ox + 4, 640 - Graphics.width].min if Input.press?(:R)
  hero.x = 60 + view.ox # stays in place on screen while the backdrop scrolls
end
