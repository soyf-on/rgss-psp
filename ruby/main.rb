# Step 2 test: proves Ruby runs on the PSP. C calls `update` once per frame;
# all the logic here is Ruby, drawing goes through the tiny PSP module in C.

puts "Hello from mruby #{MRUBY_VERSION} on the PSP!"

class Box
  attr_accessor :x, :y

  def initialize(x, y, w, h, color)
    @x, @y, @w, @h, @color = x, y, w, h, color
  end

  def draw
    PSP.fill_rect(@x, @y, @w, @h, @color)
  end
end

$player = Box.new(208, 104, 64, 64, 0xFFE0C040)
$orbit = (0...8).map { |i| Box.new(0, 0, 12, 12, 0xFF000000 | (0x203040 * (i + 1) & 0xFFFFFF)) }
$frame = 0

def update
  b = PSP.buttons
  $player.x -= 3 if b & PSP::LEFT != 0
  $player.x += 3 if b & PSP::RIGHT != 0
  $player.y -= 3 if b & PSP::UP != 0
  $player.y += 3 if b & PSP::DOWN != 0

  $orbit.each_with_index do |o, i|
    a = $frame * 0.05 + i * Math::PI / 4
    o.x = ($player.x + 26 + Math.cos(a) * 60).to_i
    o.y = ($player.y + 26 + Math.sin(a) * 60).to_i
  end

  $player.draw
  $orbit.each(&:draw)
  $frame += 1
end
