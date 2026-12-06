# PSP screen layout hooks, installed just before the game's Main script runs.
# The map is shown at full size around the player while windows are shrunk
# (see src/rgss/drawable.c): this marks the map's viewport and reports the
# player's position each frame. Works with games that use the default
# Spriteset_Map structure.

def __rgss_install_psp_layout
  if defined?(Scene_Base)
    Scene_Base.class_eval do
      alias_method :__psp_trace_start, :start
      def start
        Graphics.__trace("scene #{self.class} (map #{$game_map ? $game_map.map_id : '-'})") # trace mode
        # On the map and in battle, small windows and popups are shown bigger
        # (full menus keep the evenly shrunk layout).
        Graphics.__popup_mode = (defined?(Scene_Map) && is_a?(Scene_Map)) ||
                                (defined?(Scene_Battle) && is_a?(Scene_Battle))
        __psp_trace_start
      end
    end
  end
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
  __rgss_install_message_layout
  __rgss_install_field_layout
  __rgss_install_picture_layout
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

# Message box on the PSP: the message window and the windows that belong to
# it are shown bigger (full device width); text starts at the left edge when
# the "face" graphic is invisible (some games use blank faces as name tags).
$__rgss_blank_faces = {}

def __rgss_blank_face?(name)
  return false if name.nil? || name.empty?
  unless $__rgss_blank_faces.key?(name)
    b = Cache.face(name) rescue nil
    $__rgss_blank_faces[name] = b ? b.__blank? : false
  end
  $__rgss_blank_faces[name]
end

def __rgss_install_message_layout
  message_classes = %w[Window_Message Window_ChoiceList Window_NumberInput Window_KeyItem Window_FaceName]
  message_classes.each do |name|
    next unless Object.const_defined?(name)
    Object.const_get(name).class_eval do
      alias_method :__psp_msg_initialize, :initialize
      def initialize(*args)
        __psp_msg_initialize(*args)
        self.__message_layer = true
      end
    end
  end
  # A1's name window draws the name with a sprite: keep it with its window.
  if defined?(Window_FaceName) && Window_FaceName.method_defined?(:create_name_sprite)
    Window_FaceName.class_eval do
      alias_method :__psp_create_name_sprite, :create_name_sprite
      def create_name_sprite(*args)
        r = __psp_create_name_sprite(*args)
        @name_sprite.__message_layer = true if @name_sprite
        r
      end
    end
  end
  return unless defined?(Window_Message)
  Window_Message.class_eval do
    alias_method :__psp_new_line_x, :new_line_x
    def new_line_x
      __rgss_blank_face?($game_message.face_name) ? 0 : __psp_new_line_x
    end

    # The dimmed-background style is a separate sprite: keep it with the box.
    alias_method :__psp_create_back_sprite, :create_back_sprite
    def create_back_sprite
      __psp_create_back_sprite
      @back_sprite.__message_layer = true if @back_sprite
    end

    alias_method :__psp_update_placement, :update_placement
    def update_placement
      __psp_update_placement
      Graphics.__message_position($game_message.position)
    end
  end
end

# Battlefield (background, enemies, their animations) and menu backgrounds
# cover the whole PSP screen instead of being shrunk with black bars at the
# sides; the windows on top keep their own layout.
def __rgss_install_field_layout
  if defined?(Spriteset_Battle)
    Spriteset_Battle.class_eval do
      alias_method :__psp_battle_create_viewports, :create_viewports
      def create_viewports
        __psp_battle_create_viewports
        @viewport1.__field_layer = true if @viewport1
      end
    end
  end
  if defined?(Scene_Title)
    # Title screen: background and title text cover the screen too (the
    # command window keeps the normal layout).
    Scene_Title.class_eval do
      alias_method :__psp_title_start, :start
      def start
        __psp_title_start
        [@sprite1, @sprite2, @foreground_sprite].each do |sp|
          sp.__field_layer = true if sp.is_a?(Sprite) && !sp.disposed?
        end
      end
    end
  end
  if defined?(Scene_MenuBase)
    Scene_MenuBase.class_eval do
      alias_method :__psp_create_background, :create_background
      def create_background
        __psp_create_background
        @background_sprite.__field_layer = true if @background_sprite && !@background_sprite.disposed?
      end
    end
  end
end

# Pictures (viewport2 in the default spritesets, on the map and in battle):
# while one covers the whole game screen (a CG), the pictures are shown at the
# device width instead of shrunk, and the analog stick scrolls them up and
# down (see src/rgss/drawable.c).
def __rgss_install_picture_layout
  [defined?(Spriteset_Map) && Spriteset_Map, defined?(Spriteset_Battle) && Spriteset_Battle].each do |klass|
    next unless klass
    klass.class_eval do
      alias_method :__psp_picture_create_viewports, :create_viewports
      def create_viewports
        __psp_picture_create_viewports
        @viewport2.__picture_layer = true if @viewport2.is_a?(Viewport)
      end
    end
  end
end
