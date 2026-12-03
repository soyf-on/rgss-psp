# Font: text settings used by Bitmap#draw_text. Pure data, so it lives in
# Ruby; the drawing code (src/rgss/text.c) reads these instance variables.
# Defaults are RGSS3's.

class Font
  class << self
    attr_accessor :default_name, :default_size, :default_bold, :default_italic,
                  :default_shadow, :default_outline
    attr_reader :default_color, :default_out_color

    def default_color=(c)
      @default_color.set(c)
    end

    def default_out_color=(c)
      @default_out_color.set(c)
    end
  end

  self.default_name = ["VL Gothic", "Verdana", "Arial", "Courier New"]
  self.default_size = 24
  self.default_bold = false
  self.default_italic = false
  self.default_shadow = false
  self.default_outline = true
  @default_color = Color.new(255, 255, 255, 255)
  @default_out_color = Color.new(0, 0, 0, 128)

  attr_accessor :name, :size, :bold, :italic, :shadow, :outline
  attr_reader :color, :out_color

  def initialize(name = Font.default_name, size = Font.default_size)
    @name = name.is_a?(Array) ? name.dup : name
    @size = size
    @bold = Font.default_bold
    @italic = Font.default_italic
    @shadow = Font.default_shadow
    @outline = Font.default_outline
    @color = Color.new(Font.default_color)
    @out_color = Color.new(Font.default_out_color)
  end

  def initialize_copy(other)
    super
    @name = other.name.is_a?(Array) ? other.name.dup : other.name
    @color = Color.new(other.color)
    @out_color = Color.new(other.out_color)
  end

  # Assigning keeps this Font's own Color objects (scripts often hold onto them).
  def color=(c)
    @color.set(c)
  end

  def out_color=(c)
    @out_color.set(c)
  end
end

class Bitmap
  def font
    @font ||= Font.new
  end

  def font=(f)
    @font = f
  end

  # dup/clone: the copy gets its own Font (the pixels are copied in C).
  alias __initialize_copy_px initialize_copy
  def initialize_copy(orig)
    __initialize_copy_px(orig)
    @font = orig.font.dup
  end
end
