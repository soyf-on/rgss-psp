# Faster versions of a few hot methods from RPG Maker's default scripts.
#
# The PSP runs Ruby ~20x slower than a PC, so a handful of methods that the
# map calls hundreds of times per frame matter. Each entry below is the
# original method's exact code plus a replacement that does the same thing.
# Right after a game script is run, if its code contains the original word
# for word, the replacement is installed. Games that changed the method (or
# scripts loaded later that redefine it) are left alone, since the text then
# doesn't match (or the later definition wins).

$__rgss_speedups = []

def __rgss_speedup(original, &install)
  $__rgss_speedups << [original.gsub("\n", "\r\n"), original, install]
end

# Game_CharacterBase: `@character_name[0, 1]` makes a new string on every
# call (several times per character per frame, via screen_y).
__rgss_speedup(<<'RUBY') do
  def object_character?
    @tile_id > 0 || @character_name[0, 1] == '!'
  end
RUBY
  Game_CharacterBase.class_eval do
    def object_character?
      @tile_id > 0 || @character_name.getbyte(0) == 33 # '!'
    end
  end
  __rgss_note_original(Game_CharacterBase, :object_character?)
end

# Game_Map: looks through every common event (hundreds in some games) each
# frame for an autorun one whose switch is on. The common events never
# change during play, so the autorun ones are listed once.
__rgss_speedup(<<'RUBY') do
  def setup_autorun_common_event
    event = $data_common_events.find do |event|
      event && event.autorun? && $game_switches[event.switch_id]
    end
    @interpreter.setup(event.list) if event
    event
  end
RUBY
  Game_Map.class_eval do
    def setup_autorun_common_event
      data = $data_common_events
      unless $__rgss_autorun_src.equal?(data)
        $__rgss_autorun_src = data
        $__rgss_autorun = data.select { |ev| ev && ev.autorun? }
      end
      event = $__rgss_autorun.find { |ev| $game_switches[ev.switch_id] }
      @interpreter.setup(event.list) if event
      event
    end
  end
end

# Game_Map: one scroll_type read instead of two (called for every character
# on screen, several times per frame).
__rgss_speedup(<<'RUBY') do
  def loop_horizontal?
    @map.scroll_type == 2 || @map.scroll_type == 3
  end
RUBY
  Game_Map.class_eval do
    def loop_horizontal?
      t = @map.scroll_type
      t == 2 || t == 3
    end
  end
  __rgss_note_original(Game_Map, :loop_horizontal?)
end

__rgss_speedup(<<'RUBY') do
  def loop_vertical?
    @map.scroll_type == 1 || @map.scroll_type == 3
  end
RUBY
  Game_Map.class_eval do
    def loop_vertical?
      t = @map.scroll_type
      t == 1 || t == 3
    end
  end
  __rgss_note_original(Game_Map, :loop_vertical?)
end

# Game_CharacterBase: x ** 2 and abs are method calls; d * d is one opcode.
__rgss_speedup(<<'RUBY') do
  def jump_height
    (@jump_peak * @jump_peak - (@jump_count - @jump_peak).abs ** 2) / 2
  end
RUBY
  Game_CharacterBase.class_eval do
    def jump_height
      d = @jump_count - @jump_peak
      (@jump_peak * @jump_peak - d * d) / 2
    end
  end
  __rgss_note_original(Game_CharacterBase, :jump_height)
end

# Game_Followers: hands the block straight to the array instead of wrapping
# it in a second block.
__rgss_speedup(<<'RUBY') do
  def each
    @data.each {|follower| yield follower } if block_given?
  end
RUBY
  Game_Followers.class_eval do
    def each(&block)
      @data.each(&block) if block
    end
  end
end

# Spriteset_Weather: called every frame; adds/removes sprites only when the
# count changes, without running two empty `times` loops.
__rgss_speedup(<<'RUBY') do
  def power=(power)
    @power = power
    (sprite_max - @sprites.size).times { add_sprite }
    (@sprites.size - sprite_max).times { remove_sprite }
  end
RUBY
  Spriteset_Weather.class_eval do
    def power=(power)
      @power = power
      n = sprite_max - @sprites.size
      n.times { add_sprite } if n > 0
      n = @sprites.size - sprite_max
      n.times { remove_sprite } if n > 0
    end
  end
end

# Scene_Base: the same loop in C (src/rgss/script.c).
__rgss_speedup(<<'RUBY') do
  def update_all_windows
    instance_variables.each do |varname|
      ivar = instance_variable_get(varname)
      ivar.update if ivar.is_a?(Window)
    end
  end
RUBY
  Scene_Base.class_eval do
    def update_all_windows
      __rgss_update_all_windows
    end
  end
end

# Game_Map's event searches (passability checks run them for every moving
# character): native loops in src/rgss/speedups.c. They read @x/@y/@through/
# @starting directly only while pos?, pos_nt? and starting are still these
# originals, recorded here when their scripts run.
__rgss_speedup(<<'RUBY') do
  def pos?(x, y)
    @x == x && @y == y
  end
RUBY
  __rgss_note_original(Game_CharacterBase, :pos?)
end

__rgss_speedup(<<'RUBY') do
  def pos_nt?(x, y)
    pos?(x, y) && !@through
  end
RUBY
  __rgss_note_original(Game_CharacterBase, :pos_nt?)
end

__rgss_speedup("  attr_reader   :starting                 # 起動中フラグ\n") do
  __rgss_note_original(Game_Event, :starting) if defined?(Game_Event)
end

__rgss_speedup(<<'RUBY') do
  def events_xy(x, y)
    @events.values.select {|event| event.pos?(x, y) }
  end
RUBY
  Game_Map.class_eval do
    def events_xy(x, y)
      __rgss_events_at(@events, x, y, false)
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def events_xy_nt(x, y)
    @events.values.select {|event| event.pos_nt?(x, y) }
  end
RUBY
  Game_Map.class_eval do
    def events_xy_nt(x, y)
      __rgss_events_at(@events, x, y, true)
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def any_event_starting?
    @events.values.any? {|event| event.starting }
  end
RUBY
  Game_Map.class_eval do
    def any_event_starting?
      !__rgss_events_starting(@events).nil?
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def setup_starting_map_event
    event = @events.values.find {|event| event.starting }
    event.clear_starting_flag if event
    @interpreter.setup(event.list, event.id) if event
    event
  end
RUBY
  Game_Map.class_eval do
    def setup_starting_map_event
      event = __rgss_events_starting(@events)
      event.clear_starting_flag if event
      @interpreter.setup(event.list, event.id) if event
      event
    end
  end
end

# A1's name window script (common in Japanese VX Ace games): every window
# runs this each frame, nearly always with no name windows.
__rgss_speedup(<<'RUBY') do
  def update_name_window
    @name_windows.values.each {|window| window.update }
  end
RUBY
  Window_Base.class_eval do
    def update_name_window
      return if @name_windows.empty?
      @name_windows.values.each {|window| window.update }
    end
  end
end

# Character screen positions, in C (src/rgss/speedups.c): screen_x/screen_y
# run for every character two or three times a frame, each going through
# $game_map.adjust_x/y and a few more small methods. The native versions are
# used only while all of these are still the originals recorded here.
__rgss_note_original(RPG::Map, :width, "map_width")
__rgss_note_original(RPG::Map, :height, "map_height")
__rgss_note_original(RPG::Map, :scroll_type, "map_scroll_type")
__rgss_note_original(Graphics.singleton_class, :width, "gfx_width")
__rgss_note_original(Graphics.singleton_class, :height, "gfx_height")

{
  "shift_y" => [:Game_CharacterBase, "  def shift_y\n    object_character? ? 0 : 4\n  end\n"],
  "width" => [:Game_Map, "  def width\n    @map.width\n  end\n"],
  "height" => [:Game_Map, "  def height\n    @map.height\n  end\n"],
  "screen_tile_x" => [:Game_Map, "  def screen_tile_x\n    Graphics.width / 32\n  end\n"],
  "screen_tile_y" => [:Game_Map, "  def screen_tile_y\n    Graphics.height / 32\n  end\n"],
  "adjust_x" => [:Game_Map, <<'RUBY'],
  def adjust_x(x)
    if loop_horizontal? && x < @display_x - (width - screen_tile_x) / 2
      x - @display_x + @map.width
    else
      x - @display_x
    end
  end
RUBY
  "adjust_y" => [:Game_Map, <<'RUBY'],
  def adjust_y(y)
    if loop_vertical? && y < @display_y - (height - screen_tile_y) / 2
      y - @display_y + @map.height
    else
      y - @display_y
    end
  end
RUBY
}.each do |name, (klass, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), name.to_sym)
  end
end

__rgss_speedup(<<'RUBY') do
  def screen_x
    $game_map.adjust_x(@real_x) * 32 + 16
  end
RUBY
  __rgss_install_native(Game_CharacterBase, :screen_x)
end

__rgss_speedup(<<'RUBY') do
  def screen_y
    $game_map.adjust_y(@real_y) * 32 + 32 - shift_y - jump_height
  end
RUBY
  __rgss_install_native(Game_CharacterBase, :screen_y)
end

__rgss_speedup(<<'RUBY') do
  def near_the_screen?(dx = 12, dy = 8)
    ax = $game_map.adjust_x(@real_x) - Graphics.width / 2 / 32
    ay = $game_map.adjust_y(@real_y) - Graphics.height / 2 / 32
    ax >= -dx && ax <= dx && ay >= -dy && ay <= dy
  end
RUBY
  __rgss_install_native(Game_Event, :near_the_screen?)
end

# Sprite_Character's per-frame copying from its character, in C. The
# character's attribute readers are recorded here (the default script's
# attr_readers); the native code reads the instance variables only while a
# character's reader is still that one.
__rgss_note_original(Sprite, :src_rect)
__rgss_speedup("  attr_reader   :bush_depth               # 茂み深さ\n") do
  %i[tile_id character_name character_index pattern direction opacity blend_type
     bush_depth transparent].each { |a| __rgss_note_original(Game_CharacterBase, a) }
end

__rgss_speedup(<<'RUBY') do
  def update_src_rect
    if @tile_id == 0
      index = @character.character_index
      pattern = @character.pattern < 3 ? @character.pattern : 1
      sx = (index % 4 * 3 + pattern) * @cw
      sy = (index / 4 * 4 + (@character.direction - 2) / 2) * @ch
      self.src_rect.set(sx, sy, @cw, @ch)
    end
  end
RUBY
  __rgss_install_native(Sprite_Character, :update_src_rect)
end

__rgss_speedup(<<'RUBY') do
  def update_other
    self.opacity = @character.opacity
    self.blend_type = @character.blend_type
    self.bush_depth = @character.bush_depth
    self.visible = !@character.transparent
  end
RUBY
  __rgss_install_native(Sprite_Character, :update_other)
end

__rgss_speedup(<<'RUBY') do
  def graphic_changed?
    @tile_id != @character.tile_id ||
    @character_name != @character.character_name ||
    @character_index != @character.character_index
  end
RUBY
  __rgss_install_native(Sprite_Character, :graphic_changed?)
end

# Called by boot.rb after each game script.
def __rgss_apply_speedups(code)
  return if __rgss_speedups_off?
  $__rgss_speedups.each do |entry|
    crlf, lf, install = entry
    next unless code.include?(crlf) || code.include?(lf)
    install.call
    puts "[speedup] #{lf.strip.split("\n").first}"
  end
end
