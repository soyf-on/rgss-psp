# Dev script (copy to a game folder as rgss_dev.rb): once the game reaches a
# map, times basic operations on the real hardware and logs microseconds per
# operation ("[micro]" lines), then keeps running normally.
$mi_fr = 0

def __micro(label, n)
  t = Time.now
  yield n
  us = (Time.now - t) * 1_000_000.0 / n
  puts sprintf("[micro] %-34s %8.3f us", label, us)
end

__rgss_speedup("class Scene_Map < Scene_Base") do
  next if $mi_installed
  $mi_installed = true
  Game_Event.class_eval do
    def __mi_iv; @real_x; end
    def __mi_iv5; @real_x; @real_y; @x; @y; @direction; end
    def __mi_empty; end
  end
  Scene_Map.class_eval do
    alias __mi_update update
    def update
      __mi_update
      $mi_fr += 1
      return unless $mi_fr == 400
      ev = $game_map.events.values.first
      sp = @spriteset.instance_variable_get(:@character_sprites).find { |s| s.character == ev }
      puts "[micro] map #{$game_map.map_id}, #{$game_map.events.size} events"
      n = 20000
      __micro("empty loop", n) { |k| i = 0; while i < k; i += 1; end }
      __micro("int add", n) { |k| i = 0; a = 0; while i < k; a += 3; i += 1; end }
      __micro("float add", n) { |k| i = 0; a = 0.5; while i < k; a += 0.25; i += 1; end }
      __micro("float mul+add", n) { |k| i = 0; a = 0.5; while i < k; a = a * 1.0001 + 0.25; i += 1; end }
      __micro("empty method call", n) { |k| i = 0; while i < k; ev.__mi_empty; i += 1; end }
      __micro("attr_reader (ev.x)", n) { |k| i = 0; while i < k; ev.x; i += 1; end }
      __micro("@ivar read (64-ivar obj)", n) { |k| i = 0; while i < k; ev.__mi_iv; i += 1; end }
      __micro("5 @ivar reads", n) { |k| i = 0; while i < k; ev.__mi_iv5; i += 1; end }
      __micro("$global read", n) { |k| i = 0; while i < k; $game_map; i += 1; end }
      __micro("block call (1.times)", n) { |k| i = 0; while i < k; 1.times { }; i += 1; end }
      GC.disable
      __micro("block call, GC off", n) { |k| i = 0; while i < k; 1.times { }; i += 1; end }
      GC.enable
      puts "[micro] GC interval_ratio #{GC.interval_ratio} step_ratio #{GC.step_ratio}"
      [[400, 200], [1000, 200], [200, 400], [200, 1000]].each do |ir, sr|
        GC.interval_ratio = ir; GC.step_ratio = sr
        __micro("block call, GC #{ir}/#{sr}", n) { |k| i = 0; while i < k; 1.times { }; i += 1; end }
      end
      GC.interval_ratio = 200; GC.step_ratio = 200
      if GC.respond_to?(:generational_mode=)
        GC.generational_mode = true
        __micro("block call, generational", n) { |k| i = 0; while i < k; 1.times { }; i += 1; end }
        t = Time.now; GC.start; puts sprintf("[micro] full GC (generational)               %8.1f ms", (Time.now - t) * 1000)
        __micro("ev.update, generational", 2000) { |k| i = 0; while i < k; ev.update; i += 1; end }
        GC.generational_mode = false
      end
      GC.start
      t = Time.now; GC.start; puts sprintf("[micro] full GC                              %8.1f ms", (Time.now - t) * 1000)
      if defined?(ObjectSpace) && ObjectSpace.respond_to?(:count_objects)
        c = ObjectSpace.count_objects
        puts "[micro] live objects: #{c[:TOTAL].to_i - c[:FREE].to_i} (#{c.select { |k, v| v > 2000 }.inspect})"
      end
      __micro("array each 10", n / 10) { |k| a = (1..10).to_a; i = 0; while i < k; a.each { |x| }; i += 1; end }
      __micro("ev.screen_x (native)", n) { |k| i = 0; while i < k; ev.screen_x; i += 1; end }
      if ev.respond_to?(:__rgss_ruby_screen_x)
        __micro("ev.screen_x (Ruby original)", n) { |k| i = 0; while i < k; ev.__rgss_ruby_screen_x; i += 1; end }
      end
      __micro("ev.near_the_screen? (native)", n) { |k| i = 0; while i < k; ev.near_the_screen?; i += 1; end }
      if ev.respond_to?(:__rgss_ruby_near_the_screen?)
        __micro("ev.near_the_screen? (Ruby orig)", n) { |k| i = 0; while i < k; ev.__rgss_ruby_near_the_screen?; i += 1; end }
      end
      __micro("ev.moving? (native)", n) { |k| i = 0; while i < k; ev.moving?; i += 1; end }
      __micro("ev.update (whole event)", 2000) { |k| i = 0; while i < k; ev.update; i += 1; end }
      __micro("sprite.update (whole sprite)", 2000) { |k| i = 0; while i < k; sp.update; i += 1; end } if sp
      __micro("Bitmap.new 32x32 + dispose", 500) { |k| i = 0; while i < k; Bitmap.new(32, 32).dispose; i += 1; end }
      __micro("Cache.face (reload) ", 20) { |k| i = 0; while i < k; b = Cache.face("alice"); b.dispose; i += 1; end } rescue nil
      puts "[micro] done"
    end
  end
end
__rgss_boot
