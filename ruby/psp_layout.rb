# PSP screen layout hooks, installed just before the game's Main script runs.
# The map is shown at full size around the player while windows are shrunk
# (see src/rgss/drawable.c): this marks the map's viewport and reports the
# player's position each frame. Works with games that use the default
# Spriteset_Map structure.

def __rgss_install_psp_layout
  # Report how long data loading took, once, on the first frame.
  Graphics.singleton_class.class_eval do
    alias_method :__psp_boot_update, :update
    def update
      unless $__rgss_boot_reported
        $__rgss_boot_reported = true
        puts "[boot] load_data total so far: #{($__rgss_load_time * 1000).round} ms"
      end
      __psp_boot_update
    end
  end
  return unless defined?(Spriteset_Map) && defined?(Game_Player)

  Spriteset_Map.class_eval do
    alias_method :__psp_create_viewports, :create_viewports
    def create_viewports
      __psp_create_viewports
      @viewport1.__map_layer = true
    end

    alias_method :__psp_update, :update
    def update
      __psp_update
      # Aim a bit above the feet: screen_y is the bottom of the sprite.
      Graphics.__camera($game_player.screen_x, $game_player.screen_y - 16)
    end
  end
end
