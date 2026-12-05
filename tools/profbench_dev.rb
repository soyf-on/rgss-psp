# Hardware profile: 4 maps, 600 frames each, a profiler report per map
# (needs rgss_profile.txt next to the EBOOT).
$mb_only = [7, 18, 112, 134]
$mb_frames = 600
$mb_profile = true
# Dev script (copy to a game folder as rgss_dev.rb): after the game reaches
# its first map, teleports the player to every map in turn and logs script /
# draw time per frame on each ("[mapbench]" lines). Event starts, other
# transfers and scene changes are blocked during the run, so each map's
# per-frame cost (events, sprites, parallel processes) is what gets measured.
$mb_fr = 0
$mb_state = nil
__rgss_speedup("class Scene_Map < Scene_Base") do
  next if $mb_done_install
  $mb_done_install = true
  Scene_Map.class_eval do
    alias __mb_update update
    def update
      __mb_update
      __mapbench_step
    end

    def __mapbench_step
      $mb_fr += 1
      if $mb_state.nil?
        return if $mb_fr < 600
        $mb_maps = $mb_only || $data_mapinfos.keys.sort
        $mb_state = :next
        $mb_active = true
        puts "[mapbench] start, #{$mb_maps.size} maps"
      end
      case $mb_state
      when :next
        id = $mb_maps.shift
        unless id
          puts "[mapbench] done"
          $mb_state = :done
          $mb_active = false
          return
        end
        $mb_id = id
        map = load_data(sprintf("Data/Map%03d.rvdata2", id))
        $mb_allow = true
        $game_player.reserve_transfer(id, map.width / 2, map.height / 2, 2)
        $mb_allow = false
        $mb_state = :arriving
      when :arriving
        if $game_map.map_id == $mb_id && !$game_player.transfer?
          $mb_wait = 60
          $mb_state = :settling
        end
      when :settling
        $mb_wait -= 1
        if $mb_wait <= 0
          $mb_p0 = Graphics.__perf
          Graphics.__profile(:reset) if $mb_profile
          $mb_state = :measuring
        end
      when :measuring
        p1 = Graphics.__perf
        n = p1[0] - $mb_p0[0]
        if n >= ($mb_frames || 300)
          info = $data_mapinfos[$mb_id]
          puts sprintf("[mapbench] map %3d %-24s events %3d  script %6.2f ms  draw %5.2f ms",
                 $mb_id, info ? info.name : "?", $game_map.events.size,
                 (p1[1] - $mb_p0[1]) / n, (p1[2] - $mb_p0[2]) / n)
          Graphics.__profile(:report, "map #{$mb_id}") if $mb_profile
          $mb_state = :next
        end
      end
    end
  end
end

# While measuring: no event starts, no transfers but ours, no scene changes.
__rgss_speedup("class Game_Map") do
  next if $mb_done_map
  $mb_done_map = true
  Game_Map.class_eval do
    alias __mb_setup_starting_event setup_starting_event
    def setup_starting_event
      return false if $mb_active
      __mb_setup_starting_event
    end
  end
end
__rgss_speedup("class Game_Player < Game_Character") do
  next if $mb_done_player
  $mb_done_player = true
  Game_Player.class_eval do
    alias __mb_reserve_transfer reserve_transfer
    def reserve_transfer(*a)
      return if $mb_active && !$mb_allow
      __mb_reserve_transfer(*a)
    end
  end
end
__rgss_speedup("module SceneManager") do
  next if $mb_done_sm
  $mb_done_sm = true
  class << SceneManager
    alias __mb_call call
    alias __mb_goto goto
    def call(c) ; return if $mb_active; __mb_call(c); end
    def goto(c) ; return if $mb_active && c != Scene_Map; __mb_goto(c); end
  end
end
__rgss_boot
