# Dev script (with the __dev_hook wrapper from build/dev2.rb style): teleports
# to each map in $wt_maps and walks the player a loop (right, down, left, up)
# so characters scroll in and out of view; for on/off screenshot comparisons.
$wt_maps ||= [18, 134]
$wt_fr = 0
__dev_hook("class Scene_Map < Scene_Base") do
  next if $wt_inst
  $wt_inst = true
  Scene_Map.class_eval do
    alias __wt_update update
    def update
      __wt_update
      $wt_fr += 1
      return if $wt_fr < 600
      if $wt_state.nil? || ($wt_state == :walking && !$game_player.move_route_forcing)
        id = $wt_maps.shift
        return($wt_state = :done) unless id
        map = load_data(sprintf("Data/Map%03d.rvdata2", id))
        $game_player.reserve_transfer(id, map.width / 2, map.height / 2, 2)
        $wt_state = :arriving
      elsif $wt_state == :arriving && $game_map.map_id && !$game_player.transfer?
        route = RPG::MoveRoute.new
        route.repeat = false
        route.skippable = true
        cmds = [3] * 14 + [1] * 9 + [2] * 14 + [4] * 9
        route.list = cmds.map { |c| RPG::MoveCommand.new(c) } + [RPG::MoveCommand.new(0)]
        $game_player.force_move_route(route)
        $wt_state = :walking
      end
    end
  end
  Game_Map.class_eval do
    alias __wt_setup_starting_event setup_starting_event
    def setup_starting_event
      return false if $wt_state == :walking
      __wt_setup_starting_event
    end
  end
end
__rgss_boot
