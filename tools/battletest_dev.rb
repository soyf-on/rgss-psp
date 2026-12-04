# Dev script (copy to a game folder as rgss_dev.rb): once the game reaches
# its first map, starts battles against a few troops in turn (300 frames
# each, escaping/ending them by force) and logs memory, to test battle
# scenes on a PSP's memory.
$bt_fr = 0
$bt_troops = nil
__rgss_speedup("class Scene_Map < Scene_Base") do
  next if $bt_installed
  $bt_installed = true
  Scene_Map.class_eval do
    alias __bt_update update
    def update
      __bt_update
      $bt_fr += 1
      return if $bt_fr < 400 || $bt_done
      $bt_troops ||= (1...$data_troops.size).select { |i| $data_troops[i] && !$data_troops[i].members.empty? }.first(6)
      id = $bt_troops.shift
      unless id
        puts "[battletest] done"
        $bt_done = true
        return
      end
      puts "[battletest] troop #{id} #{$data_troops[id].name}"
      BattleManager.setup(id, true, true)
      BattleManager.save_bgm_and_bgs rescue nil
      SceneManager.call(Scene_Battle)
    end
  end
end
__rgss_speedup("class Scene_Battle < Scene_Base") do
  next if $bt_installed2
  $bt_installed2 = true
  Scene_Battle.class_eval do
    alias __bt_update_basic update_basic
    def update_basic
      __bt_update_basic
      @bt_n = (@bt_n || 0) + 1
      puts "[battletest] battle frame 150 = engine frame #{Graphics.__perf[0]}" if @bt_n == 150
      if @bt_n == 300
        puts "[battletest] in battle 300 frames, enemies #{$game_troop.members.size}"
        BattleManager.abort
      end
    end
  end
end
__rgss_boot
