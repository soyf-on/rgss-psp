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

# original: the code as a String, or an Array of pieces that must all be
# present (for code with comment lines in between).
def __rgss_speedup(original, &install)
  pieces = original.is_a?(Array) ? original : [original]
  $__rgss_speedups << [pieces.map { |o| o.gsub("\n", "\r\n") }, pieces, install]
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
     bush_depth transparent animation_id balloon_id].each { |a| __rgss_note_original(Game_CharacterBase, a) }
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

# Sprite_Character#update as a whole, in C: the per-frame work for every
# character on the map. Each step a script changed is still called as a
# method; the rest is done directly (see sc_update in src/rgss/speedups.c).
__rgss_note_original(Sprite, :update, "sprite_update")
%i[x= y= z= opacity= blend_type= bush_depth= visible=].each { |m| __rgss_note_original(Sprite, m) }
__rgss_note_original(Rect, :set, "rect_set")

__rgss_speedup(<<'RUBY') do
  def update
    super
    update_animation
    @@ani_checker.clear
    @@ani_spr_checker.clear
  end
  #--------------------------------------------------------------------------
  # ● アニメーション表示中判定
  #--------------------------------------------------------------------------
  def animation?
    @animation != nil
  end
RUBY
  __rgss_note_original(Sprite_Base, :update, "sb_update")
  __rgss_note_original(Sprite_Base, :animation?)
end

# (Only skipped while there's no animation, which this first line covers.)
__rgss_speedup("  def update_animation\n    return unless animation?\n") do
  __rgss_note_original(Sprite_Base, :update_animation) if defined?(Sprite_Base) && !defined?(Sprite_Character)
end

__rgss_speedup(<<'RUBY') do
  def update_bitmap
    if graphic_changed?
      @tile_id = @character.tile_id
      @character_name = @character.character_name
      @character_index = @character.character_index
      if @tile_id > 0
        set_tile_bitmap
      else
        set_character_bitmap
      end
    end
  end
RUBY
  __rgss_note_original(Sprite_Character, :update_bitmap) if defined?(Sprite_Character)
end

# (Only skipped while @balloon_duration <= 0, which this first line covers.)
__rgss_speedup("  def update_balloon\n    if @balloon_duration > 0\n") do
  __rgss_note_original(Sprite_Character, :update_balloon) if defined?(Sprite_Character)
end

__rgss_speedup(<<'RUBY') do
  def setup_new_effect
    if !animation? && @character.animation_id > 0
      animation = $data_animations[@character.animation_id]
      start_animation(animation)
    end
    if !@balloon_sprite && @character.balloon_id > 0
      @balloon_id = @character.balloon_id
      start_balloon
    end
  end
RUBY
  __rgss_note_original(Sprite_Character, :setup_new_effect) if defined?(Sprite_Character)
end

__rgss_speedup("  def screen_z\n    @priority_type * 100\n  end\n") do
  __rgss_note_original(Game_CharacterBase, :screen_z) if defined?(Game_CharacterBase) && !defined?(Game_Vehicle)
end

__rgss_speedup(<<'RUBY') do
  def screen_z
    return @region_z_pos if @region_z_pos
    return @first_z_pos if @first_z_pos
    return @priority_type * 100
  end
RUBY
  __rgss_note_original(Game_CharacterBase, :screen_z, "screen_z_region")
end

__rgss_speedup(<<'RUBY') do
  def update_position
    self.x = @character.screen_x
    self.y = @character.screen_y
    self.z = @character.screen_z
  end
RUBY
  __rgss_note_original(Sprite_Character, :update_position, "sc_update_position") if defined?(Sprite_Character)
end

__rgss_speedup(<<'RUBY') do
  alias vxace_sp1_update_position update_position
  def update_position
    move_animation(@character.screen_x - x, @character.screen_y - y)
    vxace_sp1_update_position
  end
  #--------------------------------------------------------------------------
  # ● アニメーションの移動
  #--------------------------------------------------------------------------
  def move_animation(dx, dy)
    if @animation && @animation.position != 3
      @ani_ox += dx
      @ani_oy += dy
      @ani_sprites.each do |sprite|
        sprite.x += dx
        sprite.y += dy
      end
    end
  end
RUBY
  __rgss_note_original(Sprite_Character, :update_position, "sp1_update_position")
  __rgss_note_original(Sprite_Character, :move_animation)
end

__rgss_speedup(<<'RUBY') do
  def update
    super
    update_bitmap
    update_src_rect
    update_position
    update_other
    update_balloon
    setup_new_effect
  end
RUBY
  __rgss_install_native(Sprite_Character, :update) if defined?(Sprite_Character)
end

# Game_CharacterBase#update in C (every character, every frame; subclasses
# and scripts reach it through super): walking animation, the jump/move
# checks and the default update_stop chain, calling scripts' methods (self
# movement, routes, ...) as methods. See gcb_update in src/rgss/speedups.c.
{
  "update_animation_c" => [:Game_CharacterBase, :update_animation, <<'RUBY'],
  def update_animation
    update_anime_count
    if @anime_count > 18 - real_move_speed * 2
      update_anime_pattern
      @anime_count = 0
    end
  end
RUBY
  "update_anime_count" => [:Game_CharacterBase, :update_anime_count, <<'RUBY'],
  def update_anime_count
    if moving? && @walk_anime
      @anime_count += 1.5
    elsif @step_anime || @pattern != @original_pattern
      @anime_count += 1
    end
  end
RUBY
  "jumping?" => [:Game_CharacterBase, :jumping?, "  def jumping?\n    @jump_count > 0\n  end\n"],
  "real_move_speed" => [:Game_CharacterBase, :real_move_speed, "  def real_move_speed\n    @move_speed + (dash? ? 1 : 0)\n  end\n"],
  "dash?" => [:Game_CharacterBase, :dash?, "  def dash?\n    return false\n  end\n  #--------------------------------------------------------------------------\n  # ● デバッグすり抜け状態判定\n"],
  "gcb_update_stop" => [:Game_CharacterBase, :update_stop, "  def update_stop\n    @stop_count += 1 unless @locked\n  end\n"],
  "gc_update_stop" => [:Game_Character, :update_stop, "  def update_stop\n    super\n    update_routine_move if @move_route_forcing\n  end\n"],
  "ge_update_stop" => [:Game_Event, :update_stop, "  def update_stop\n    super\n    update_self_movement unless @move_route_forcing\n  end\n"],
  "variables_get" => [:Game_Variables, :[], "  def [](variable_id)\n    @data[variable_id] || 0\n  end\n"],
}.each do |slot, (klass, meth, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), meth, slot) if Object.const_defined?(klass)
  end
end

__rgss_speedup(<<'RUBY') do
  alias real_move_speed_8direction real_move_speed
  def real_move_speed
    if $game_variables[MOVE_CONTROL::DASH_PLUS] > 0
      dash_plus = 1 + ($game_variables[MOVE_CONTROL::DASH_PLUS] * 0.1)
      @move_speed + (dash? ? dash_plus : 0)
    else
      real_move_speed_8direction
    end
  end
RUBY
  __rgss_note_original(Game_CharacterBase, :real_move_speed, "real_move_speed_8dir")
end

__rgss_speedup(<<'RUBY') do
  def moving?
    @real_x != @x || @real_y != @y
  end
RUBY
  if defined?(Game_CharacterBase) && !defined?(Game_Character)
    __rgss_note_original(Game_CharacterBase, :moving?)
    __rgss_install_native(Game_CharacterBase, :moving?)
  end
end

__rgss_speedup(<<'RUBY') do
  def update
    update_animation
    return update_jump if jumping?
    return update_move if moving?
    return update_stop
  end
RUBY
  __rgss_install_native(Game_CharacterBase, :update, "gcb_update") if defined?(Game_CharacterBase) && !defined?(Game_Character)
end

# Game_Pictures#each: no compacted copy of the 100 picture slots each call
# (pictures are only created by event commands, never during these loops).
__rgss_speedup(<<'RUBY') do
  def each
    @data.compact.each {|picture| yield picture } if block_given?
  end
end
RUBY
  Game_Pictures.class_eval do
    def each
      return unless block_given?
      data = @data
      n = data.size
      i = 0
      while i < n
        picture = data[i]
        yield picture unless picture.nil?
        i += 1
      end
    end
  end
end

# Game_Unit#all_dead? (checked every frame for game over): no array of the
# living members, while alive_members is the default.
__rgss_speedup(<<'RUBY') do
  def alive_members
    members.select {|member| member.alive? }
  end
RUBY
  __rgss_note_original(Game_Unit, :alive_members)
end

__rgss_speedup(<<'RUBY') do
  def all_dead?
    alive_members.empty?
  end
RUBY
  Game_Unit.class_eval do
    def all_dead?
      return alive_members.empty? unless __rgss_original?(self, "alive_members")
      members.each {|member| return false if member.alive? }
      true
    end
  end
end

# Creava's parallax floor script: a regexp compiled every frame (mruby
# doesn't keep literal regexps) only to test the name's prefix.
__rgss_speedup([<<'RUBY', <<'RUBY2', <<'RUBY3'.chomp]) do
def update_parallax
if @parallax_name != $game_map.parallax_name
@parallax_name = $game_map.parallax_name
@parallax.bitmap.dispose if @parallax.bitmap
@parallax.bitmap = Cache.parallax(@parallax_name)
Graphics.frame_reset
end
RUBY
if /^yuka/ =~ @parallax_name
@parallax.ox = $game_map.display_x * 32
@parallax.oy = $game_map.display_y * 32
RUBY2
else
@parallax.ox = $game_map.parallax_ox(@parallax.bitmap)
@parallax.oy = $game_map.parallax_oy(@parallax.bitmap)
end
end
end
RUBY3
  Spriteset_Map.class_eval do
    def update_parallax
      if @parallax_name != $game_map.parallax_name
        @parallax_name = $game_map.parallax_name
        @parallax.bitmap.dispose if @parallax.bitmap
        @parallax.bitmap = Cache.parallax(@parallax_name)
        Graphics.frame_reset
      end
      name = @parallax_name
      yuka = name.is_a?(String) ? (name.start_with?("yuka") || name.include?("\nyuka")) : (/^yuka/ =~ name)
      if yuka
        @parallax.ox = $game_map.display_x * 32
        @parallax.oy = $game_map.display_y * 32
      else
        @parallax.ox = $game_map.parallax_ox(@parallax.bitmap)
        @parallax.oy = $game_map.parallax_oy(@parallax.bitmap)
      end
    end
  end
end

# The enemy-symbol script (シンボルエンカウント) and the off-screen movement
# script: up to ~100 symbols per map each work out several times per frame
# how far the player is, whether to chase, how see-through to be and whether
# to move. Natively (src/rgss/speedups.c), with what they use recorded.
{
  "distance_x_from" => [:Game_Character, :distance_x_from, <<'RUBY'],
  def distance_x_from(x)
    result = @x - x
    if $game_map.loop_horizontal? && result.abs > $game_map.width / 2
      if result < 0
        result += $game_map.width
      else
        result -= $game_map.width
      end
    end
    result
  end
RUBY
  "distance_y_from" => [:Game_Character, :distance_y_from, <<'RUBY'],
  def distance_y_from(y)
    result = @y - y
    if $game_map.loop_vertical? && result.abs > $game_map.height / 2
      if result < 0
        result += $game_map.height
      else
        result -= $game_map.height
      end
    end
    result
  end
RUBY
  "x" => [:Game_CharacterBase, :x, "  attr_reader   :x                        # マップ X 座標（論理座標）\n"],
  "y" => [:Game_CharacterBase, :y, "  attr_reader   :y                        # マップ Y 座標（論理座標）\n"],
  "interpreter" => [:Game_Map, :interpreter, "  attr_reader   :interpreter              # マップイベント用インタプリタ\n"],
  "running?" => [:Game_Interpreter, :running?, "  def running?\n    @fiber != nil\n  end\n"],
  "stop_count_threshold" => [:Game_Event, :stop_count_threshold, "  def stop_count_threshold\n    30 * (5 - @move_frequency)\n  end\n"],
  "stealth?" => [:Game_Player, :stealth?, "  def stealth?\n    !@stealth_count.zero?\n  end\n"],
  "reaction_distance" => [:Game_Event, :reaction_distance, <<'RUBY'],
  def reaction_distance
    if @forming
      @reaction_distance_with_dash.next
    elsif $game_player.dash? && $game_player.moving?
      @reaction_distance_with_dash
    else
      @reaction_distance
    end
  end
RUBY
}.each do |slot, (klass, meth, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), meth, slot) if Object.const_defined?(klass)
  end
end

__rgss_speedup([<<'RUBY', <<'RUBY2']) do
  def update_self_movement
    if self_movable?
      case @move_type
      when 1;  move_type_random
      when 2;  move_type_toward_player
      when 3;  move_type_custom
      end
    end
  end
RUBY
  def self_movable?
    return false unless @uninhibited_movement || near_the_screen?
    return false unless @stop_count > stop_count_threshold
    return true
  end
RUBY2
  __rgss_install_native(Game_Event, :self_movable?)
  __rgss_install_native(Game_Event, :update_self_movement, "cao_update_self_movement")
end

{
  [:distance_from_player, nil] => <<'RUBY',
  def distance_from_player
    distance_x_from($game_player.x).abs + distance_y_from($game_player.y).abs
  end
RUBY
  [:reaction?, nil] => <<'RUBY',
  def reaction?
    distance_from_player <= reaction_distance
  end
RUBY
  [:active_symbol_encount?, nil] => <<'RUBY',
  def active_symbol_encount?
    if $game_map.interpreter.running?
      false
    elsif @erased || $game_player.stealth?
      @forming = false
      false
    else
      true
    end
  end
RUBY
  [:update_symbol_reaction, nil] => <<'RUBY',
  def update_symbol_reaction
    if active_symbol_encount?
      if !@forming && reaction?
        start_forming
      elsif @forming && !reaction?
        end_forming
      end
      @forming = reaction?
    end
  end
RUBY
  [:update_symbol_opacity, nil] => <<'RUBY',
  def update_symbol_opacity
    if @visibility_distance.zero?
      @opacity = @origin_opacity
    else
      @opacity = @origin_opacity - 50 * (distance_from_player - @visibility_distance)
    end
  end
RUBY
  [:update_self_movement, "sym_update_self_movement"] => <<'RUBY',
  alias _update_self_movement_with_symbol update_self_movement
  def update_self_movement
    if @symbol_encount
      update_symbol_movement if near_the_screen? && @stop_count > stop_count_threshold
    else
      _update_self_movement_with_symbol
    end
  end
RUBY
  [:update_symbol_movement, nil] => <<'RUBY',
  def update_symbol_movement
    if near_the_screen? && @stop_count > stop_count_threshold
      if active_symbol_encount?
        @forming ? reaction_movement : nonreaction_movement
      else
        nonreaction_movement
      end
    end
  end
RUBY
}.each do |(meth, key), original|
  __rgss_speedup(original) do
    if key
      __rgss_install_native(Game_Event, meth, key)
    else
      __rgss_install_native(Game_Event, meth)
    end
  end
end

# Game_Player#dash? (default, and the 8-direction script's), natively.
{
  "gp_dash" => [:Game_Player, :dash?, " def dash?\n    return false if @move_route_forcing\n    return false if $game_map.disable_dash?\n    return false if vehicle\n    return Input.press?(:A)\n  end\n"],
  "switches_get" => [:Game_Switches, :[], "  def [](switch_id)\n    @data[switch_id] || false\n  end\n"],
  "disable_dash?" => [:Game_Map, :disable_dash?, "  def disable_dash?\n    @map.disable_dashing\n  end\n"],
  "gp_vehicle" => [:Game_Player, :vehicle, "  def vehicle\n    $game_map.vehicle(@vehicle_type)\n  end\n"],
  "gm_vehicle" => [:Game_Map, :vehicle, "  def vehicle(type)\n    return @vehicles[0] if type == :boat\n    return @vehicles[1] if type == :ship\n    return @vehicles[2] if type == :airship\n    return nil\n  end\n"],
}.each do |slot, (klass, meth, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), meth, slot) if Object.const_defined?(klass)
  end
end
__rgss_note_original(RPG::Map, :disable_dashing, "map_disable_dashing")

__rgss_speedup(<<'RUBY') do
  alias dash_rev? dash?
  def dash?
    return false if $game_switches[MOVE_CONTROL::DASH_SEAL] == true
    if $game_switches[MOVE_CONTROL::DASH_REV] == true
      return false if @move_route_forcing
      return false if $game_map.disable_dash?
      return false if vehicle
      return false if Input.press?(:A)
      return true
    else
      dash_rev?
    end
  end
RUBY
  __rgss_note_original(Game_Player, :dash?, "gp_dash_8dir")
  __rgss_install_native(Game_Player, :dash?)
end

# A whole event's update in one native call (__rgss_event_update), with only
# the event's own interpreter (a Fiber) run from Ruby; and the loops over the
# events and the character sprites without the block calls.
{
  "ge_update" => [:Game_Event, :update, "  def update\n    super\n    check_event_trigger_auto\n    return unless @interpreter\n    @interpreter.setup(@list, @event.id) unless @interpreter.running?\n    @interpreter.update\n  end\n"],
  "check_event_trigger_auto" => [:Game_Event, :check_event_trigger_auto, "  def check_event_trigger_auto\n    start if @trigger == 3\n  end\n"],
}.each do |slot, (klass, meth, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), meth, slot) if Object.const_defined?(klass)
  end
end

__rgss_speedup(<<'RUBY') do
  alias _symbol_opacity_update update
  def update
    _symbol_opacity_update
    update_symbol_opacity
  end
RUBY
  __rgss_note_original(Game_Character, :update, "gc_update_sym")
end

__rgss_speedup(<<'RUBY') do
  alias _update_with_symbol update
  def update
    update_symbol_reaction if @symbol_encount && @wait_count <= 0 && !@move_route_forcing
    _update_with_symbol
  end
RUBY
  Game_Event.class_eval do
    alias __rgss_ruby_update update
    def update
      it = __rgss_event_update
      return unless it
      return __rgss_ruby_update if it.equal?(:__rgss_slow)
      it.setup(@list, @event.id) unless it.running?
      it.update
    end

    # the rest of update, after __rgss_event_update returned the interpreter
    def __rgss_run_interpreter
      @interpreter.setup(@list, @event.id) unless @interpreter.running?
      @interpreter.update
    end
  end
  __rgss_note_original(Game_Event, :update, "ev_wrapper")
end

# Game_Map#refresh (every switch/variable/self-switch change asks for one):
# each event's page found natively (__rgss_refresh_events), and the tile
# events (__rgss_tile_events). Black Souls' soul marker sets a switch every
# 3 frames while your souls lie on the ground, so this ran 20 times a second.
{
  "ge_refresh" => [:Game_Event, :refresh, <<'RUBY'],
  def refresh
    new_page = @erased ? nil : find_proper_page
    setup_page(new_page) if !new_page || new_page != @page
  end
RUBY
  "find_proper_page" => [:Game_Event, :find_proper_page, "  def find_proper_page\n    @event.pages.reverse.find {|page| conditions_met?(page) }\n  end\n"],
  "conditions_met?" => [:Game_Event, :conditions_met?, <<'RUBY'],
  def conditions_met?(page)
    c = page.condition
    if c.switch1_valid
      return false unless $game_switches[c.switch1_id]
    end
    if c.switch2_valid
      return false unless $game_switches[c.switch2_id]
    end
    if c.variable_valid
      return false if $game_variables[c.variable_id] < c.variable_value
    end
    if c.self_switch_valid
      key = [@map_id, @event.id, c.self_switch_ch]
      return false if $game_self_switches[key] != true
    end
    if c.item_valid
      item = $data_items[c.item_id]
      return false unless $game_party.has_item?(item)
    end
    if c.actor_valid
      actor = $game_actors[c.actor_id]
      return false unless $game_party.members.include?(actor)
    end
    return true
  end
RUBY
  "self_switches_get" => [:Game_SelfSwitches, :[], "  def [](key)\n    @data[key] == true\n  end\n"],
  "tile?" => [:Game_CharacterBase, :tile?, "  # ● タイル判定\n  #--------------------------------------------------------------------------\n  def tile?\n    @tile_id > 0 && @priority_type == 0\n  end\n"],
  "ge_refresh_region" => [:Game_Event, :refresh, "  alias k_before_refresh refresh\n  def refresh\n    k_before_refresh\n    real_first_z\n  end\n"],
  "real_first_z" => [:Game_Event, :real_first_z, <<'RUBY'],
  def real_first_z
    unless @event.name
      @first_z_pos = 90 + @priority_type * 10 if KURE::RegionPass::PRIORITY_TYPE == 0
      @first_z_pos = @priority_type * 100 if KURE::RegionPass::PRIORITY_TYPE == 1
    end
    @event.name.match(/<Z座標\s?(\d+)\s?>/)
      @first_z_pos = 90 + @priority_type * 10 if KURE::RegionPass::PRIORITY_TYPE == 0
      @first_z_pos = @priority_type * 100 if KURE::RegionPass::PRIORITY_TYPE == 1
    return unless $1
    @first_z_pos = $1.to_i
  end
RUBY
  "tile_c" => [:Game_Character, :tile?, "class Game_Character\n  #--------------------------------------------------------------------------\n  # ○ タイル判定\n  #--------------------------------------------------------------------------\n  def tile?\n    @tile_id > 0 && @priority_type == 0\n  end\n"],
}.each do |slot, (klass, meth, original)|
  __rgss_speedup(original) do
    __rgss_note_original(Object.const_get(klass), meth, slot) if Object.const_defined?(klass)
  end
end

__rgss_speedup(<<'RUBY') do
  def refresh
    @events.each_value {|event| event.refresh }
    @common_events.each {|event| event.refresh }
    refresh_tile_events
    @need_refresh = false
  end
RUBY
  Game_Map.class_eval do
    def refresh
      __rgss_refresh_events(@events)
      @common_events.each {|event| event.refresh }
      refresh_tile_events
      @need_refresh = false
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def refresh_tile_events
    @tile_events = @events.values.select {|event| event.tile? }
  end
RUBY
  Game_Map.class_eval do
    def refresh_tile_events
      @tile_events = __rgss_tile_events(@events)
    end
  end
end

# Game_Interpreter: the command's method by a remembered symbol instead of a
# new "command_N" string per command; command_skip natively; switch and
# variable conditions (command_111) natively, other conditions in Ruby.
__rgss_speedup(<<'RUBY') do
  def execute_command
    command = @list[@index]
    @params = command.parameters
    @indent = command.indent
    method_name = "command_#{command.code}"
    send(method_name) if respond_to?(method_name)
  end
RUBY
  Game_Interpreter.class_eval do
    def execute_command
      command = @list[@index]
      @params = command.parameters
      @indent = command.indent
      method_name = __rgss_command_name(command.code)
      send(method_name) if respond_to?(method_name)
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def rgss3_execute_command
    command = @list[@index]
    @params = command.parameters
    @indent = command.indent
    method_name = "command_#{command.code}"
    send(method_name) if respond_to?(method_name)
  end
RUBY
  Game_Interpreter.class_eval do
    def rgss3_execute_command
      command = @list[@index]
      @params = command.parameters
      @indent = command.indent
      method_name = __rgss_command_name(command.code)
      send(method_name) if respond_to?(method_name)
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def command_skip
    @index += 1 while @list[@index + 1].indent > @indent
  end
RUBY
  __rgss_install_native(Game_Interpreter, :command_skip)
end

__rgss_speedup([<<'RUBY',
  def command_111
    result = false
    case @params[0]
    when 0  # スイッチ
      result = ($game_switches[@params[1]] == (@params[2] == 0))
    when 1  # 変数
      value1 = $game_variables[@params[1]]
      if @params[2] == 0
        value2 = @params[3]
      else
        value2 = $game_variables[@params[3]]
      end
      case @params[4]
      when 0  # と同値
        result = (value1 == value2)
      when 1  # 以上
        result = (value1 >= value2)
      when 2  # 以下
        result = (value1 <= value2)
      when 3  # 超
        result = (value1 > value2)
      when 4  # 未満
        result = (value1 < value2)
      when 5  # 以外
        result = (value1 != value2)
      end
RUBY
  "    when 13  # 乗り物\n      result = ($game_player.vehicle == $game_map.vehicles[@params[1]])\n    end\n    @branch[@indent] = result\n    command_skip if !@branch[@indent]\n  end\n"]) do
  Game_Interpreter.class_eval do
    alias __rgss_ruby_command_111 command_111
    def command_111
      __rgss_command_111_fast || __rgss_ruby_command_111
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def update_events
    @events.each_value {|event| event.update }
    @common_events.each {|event| event.update }
  end
RUBY
  Game_Map.class_eval do
    def update_events
      evs = @events.values
      i = 0
      n = evs.size
      while i < n
        # natively as far as possible (__rgss_update_events), from Ruby where needed
        r = __rgss_update_events(evs, i)
        i = r >> 1
        break if i >= n
        if r & 1 == 1
          evs[i].__rgss_run_interpreter
        else
          evs[i].update
        end
        i += 1
      end
      @common_events.each {|event| event.update }
    end
  end
end

__rgss_speedup(<<'RUBY') do
  def update_characters
    refresh_characters if @map_id != $game_map.map_id
    @character_sprites.each {|sprite| sprite.update }
  end
RUBY
  Spriteset_Map.class_eval do
    def update_characters
      refresh_characters if @map_id != $game_map.map_id
      __rgss_update_sprites(@character_sprites)
    end
  end
end

# Called by boot.rb after each game script.
def __rgss_apply_speedups(code)
  return if __rgss_speedups_off?
  # Quick filter (checked for all entries at once in C): an entry can only
  # match if a whole line from inside its original (not the first or last
  # line, which may be partial) is a line of this script. Entries without
  # such a line are always searched for fully.
  $__rgss_speedup_lines ||= $__rgss_speedups.map do |_crlf, lf, _install|
    inner = lf.first.split("\n", -1)[1...-1] || []
    inner.max_by { |l| l.strip.size } if inner.any? { |l| !l.strip.empty? }
  end
  present = {}
  __rgss_lines_present(code, $__rgss_speedup_lines).each { |i| present[i] = true }
  $__rgss_speedups.each_with_index do |entry, i|
    next unless present[i] || $__rgss_speedup_lines[i].nil?
    crlf, lf, install = entry
    next unless crlf.all? { |piece| code.include?(piece) } || lf.all? { |piece| code.include?(piece) }
    install.call
    puts "[speedup] #{lf.first.strip.split("\n").first}"
  end
end
