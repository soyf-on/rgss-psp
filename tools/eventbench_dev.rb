# Dev script (copy to a game folder as rgss_dev.rb, after mapbench settings):
# on the first measured frame of a map, times single calls of the per-event
# methods ("[micro]" lines, microseconds per call), then lets mapbench go on.
#   { echo '$mb_only = [134]'; echo '$mb_frames = 120'; cat tools/eventbench_dev.rb tools/mapbench_dev.rb; } > GAME/rgss_dev.rb
def __mt(label, n)
  t = Time.now; yield n; us = (Time.now - t) * 1_000_000.0 / n
  puts sprintf("[micro] %-36s %8.2f us", label, us)
end
__rgss_speedup("class Scene_Map < Scene_Base") do
  next if $mt_inst
  $mt_inst = true
  Game_Event.class_eval { def __mt_e; end }
  Scene_Map.class_eval do
    alias __mt_update update
    def update
      __mt_update
      return unless $mb_state == :measuring && !$mt_done
      $mt_done = true
      evs = $game_map.events.values
      sym = evs.find { |e| e.instance_variable_get(:@symbol_encount) } || evs[0]
      plain = evs.find { |e| !e.instance_variable_get(:@symbol_encount) && !e.instance_variable_get(:@interpreter) } || evs[0]
      n = 2000
      __mt("empty loop", n) { |k| i = 0; while i < k; i += 1; end }
      __mt("ruby empty method", n) { |k| i = 0; while i < k; sym.__mt_e; i += 1; end }
      __mt("sym.__rgss_event_update", n) { |k| i = 0; while i < k; sym.__rgss_event_update; i += 1; end }
      __mt("plain.__rgss_event_update", n) { |k| i = 0; while i < k; plain.__rgss_event_update; i += 1; end }
      __mt("sym.update_self_movement", n) { |k| i = 0; while i < k; sym.update_self_movement; i += 1; end }
      __mt("plain.update_self_movement", n) { |k| i = 0; while i < k; plain.update_self_movement; i += 1; end }
      __mt("sym.near_the_screen?", n) { |k| i = 0; while i < k; sym.near_the_screen?; i += 1; end }
      __mt("sym.distance_from_player", n) { |k| i = 0; while i < k; sym.distance_from_player; i += 1; end }
      __mt("sym.update_symbol_opacity", n) { |k| i = 0; while i < k; sym.update_symbol_opacity; i += 1; end }
      __mt("sym.moving?", n) { |k| i = 0; while i < k; sym.moving?; i += 1; end }
      __mt("sym.screen_x", n) { |k| i = 0; while i < k; sym.screen_x; i += 1; end }
      __mt("$game_player.dash?", n) { |k| i = 0; while i < k; $game_player.dash?; i += 1; end }
      __mt("sym.reaction?", n) { |k| i = 0; while i < k; sym.reaction?; i += 1; end }
      sp = SceneManager.scene.instance_variable_get(:@spriteset).instance_variable_get(:@character_sprites).find { |s| s.character == sym }
      __mt("sprite.update (symbol's)", n) { |k| i = 0; while i < k; sp.update; i += 1; end } if sp
      puts "[micro] events #{evs.size}, symbols #{evs.count { |e| e.instance_variable_get(:@symbol_encount) }}"
    end
  end
end
