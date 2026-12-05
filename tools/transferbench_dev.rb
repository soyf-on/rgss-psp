# Dev script (copy as rgss_dev.rb): times map transfers and splits the time
# into image loading, data loading (load_data) and the rest ("[transfer]").
$tb_fr = 0
__rgss_speedup("class Scene_Map < Scene_Base") do
  next if $tb_installed
  $tb_installed = true
  Scene_Map.class_eval do
    alias __tb_perform_transfer perform_transfer
    def perform_transfer
      t = Time.now; i0 = Graphics.__load_stats; d0 = $__rgss_load_time
      __tb_perform_transfer
      i1 = Graphics.__load_stats
      total = (Time.now - t) * 1000
      img = i1[1] - i0[1]; dat = ($__rgss_load_time - d0) * 1000
      puts sprintf("[transfer] map %3d: %6.0f ms total, fade out %4.0f, fade in %4.0f, images %5.0f ms (%d loads, %d KB), load_data %5.0f ms, rest %5.0f ms",
                   $game_map.map_id, total, $tb_pre.to_f, $tb_post.to_f, img, i1[0] - i0[0], i1[2] - i0[2], dat, total - img - dat - $tb_pre.to_f - $tb_post.to_f)
    end
    alias __tb_pre_transfer pre_transfer
    def pre_transfer
      t = Time.now; __tb_pre_transfer; $tb_pre = (Time.now - t) * 1000
    end
    alias __tb_post_transfer post_transfer
    def post_transfer
      t = Time.now; __tb_post_transfer; $tb_post = (Time.now - t) * 1000
    end
    alias __tb_update update
    def update
      __tb_update
      $tb_fr += 1
      return if $tb_fr < 400 || $tb_done
      $tb_maps ||= [18, 25, 49, 112, 134, 36]
      if $tb_wait.to_i > 0
        $tb_wait -= 1
        return
      end
      id = $tb_maps.shift
      unless id
        puts "[transfer] done"; $tb_done = true; return
      end
      map = load_data(sprintf("Data/Map%03d.rvdata2", id))
      $game_player.reserve_transfer(id, map.width / 2, map.height / 2, 2)
      $tb_wait = 120
    end
  end
end
__rgss_boot
