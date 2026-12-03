# Engine test scene (temporary, until we run real game scripts). Exercises
# Bitmap loading and drawing, Sprite options, Graphics and Input.
#   d-pad: move   L/R: scroll backdrop   ○: toggle zoom   ✕: fade out/in

puts "rgss-psp test scene, mruby #{MRUBY_VERSION}"

backdrop = Sprite.new
backdrop.bitmap = Bitmap.new("Graphics/Pictures/test_backdrop")
backdrop.z = 0

# A bitmap drawn entirely by code: gradient, fills, pixels, blt with opacity.
panel_bmp = Bitmap.new(120, 72)
panel_bmp.gradient_fill_rect(panel_bmp.rect, Color.new(20, 20, 60, 230), Color.new(80, 20, 90, 230), true)
panel_bmp.fill_rect(0, 0, 120, 2, Color.new(255, 255, 255))
panel_bmp.fill_rect(Rect.new(0, 70, 120, 2), Color.new(255, 255, 255))
hero_bmp = Bitmap.new("Graphics/Pictures/test_hero.png")
panel_bmp.blt(8, 12, hero_bmp, hero_bmp.rect)
panel_bmp.blt(44, 12, hero_bmp, hero_bmp.rect, 128)
panel_bmp.stretch_blt(Rect.new(80, 6, 32, 64), hero_bmp, Rect.new(0, 0, 32, 32))
(0...120).step(3) { |x| panel_bmp.set_pixel(x, 66, Color.new(255, 255, 0)) }
c = panel_bmp.get_pixel(16, 24)
puts "pixel check: #{c}"
panel = Sprite.new
panel.bitmap = panel_bmp
panel.x, panel.y, panel.z = 352, 8, 50

hero = Sprite.new
hero.bitmap = hero_bmp
hero.ox, hero.oy = 16, 48 # feet at (x, y), like RPG Maker characters
hero.x, hero.y, hero.z = 240, 200, 10
hero.bush_depth = 12      # bottom 12 px half transparent

glow = Sprite.new
glow.bitmap = Bitmap.new("Graphics/Pictures/test_glow")
glow.ox = glow.oy = 32
glow.blend_type = 1       # additive
glow.z = 20

# Same z as hero but created later: must draw on top of hero.
marker = Sprite.new
marker.bitmap = Bitmap.new(6, 6)
marker.bitmap.fill_rect(marker.bitmap.rect, Color.new(255, 0, 0))
marker.z = 10

loop do
  Graphics.update
  Input.update

  case Input.dir8
  when 4, 7, 1 then hero.mirror = true
  when 6, 9, 3 then hero.mirror = false
  end
  dx = { 1 => -1, 4 => -1, 7 => -1, 3 => 1, 6 => 1, 9 => 1 }[Input.dir8] || 0
  dy = { 7 => -1, 8 => -1, 9 => -1, 1 => 1, 2 => 1, 3 => 1 }[Input.dir8] || 0
  hero.x += dx * 2
  hero.y += dy * 2

  backdrop.ox = [backdrop.ox - 4, 0].max if Input.press?(:L)
  backdrop.ox = [backdrop.ox + 4, 640 - Graphics.width].min if Input.press?(Input::R)

  if Input.trigger?(:C)
    z = hero.zoom_x == 1.0 ? 2.0 : 1.0
    hero.zoom_x = hero.zoom_y = z
  end

  if Input.trigger?(:B)
    Graphics.fadeout(20)
    Graphics.fadein(20)
  end

  t = Graphics.frame_count
  glow.x = hero.x + (Math.cos(t * 0.05) * 40).to_i
  glow.y = hero.y - 24 + (Math.sin(t * 0.05) * 20).to_i
  glow.opacity = 160 + (Math.sin(t * 0.1) * 90).to_i
  marker.x, marker.y = hero.x - 3, hero.y - 30
end
