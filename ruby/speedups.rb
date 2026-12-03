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

def __rgss_speedup(original, &install)
  $__rgss_speedups << [original.gsub("\n", "\r\n"), original, install]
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

# Called by boot.rb after each game script.
def __rgss_apply_speedups(code)
  $__rgss_speedups.each do |entry|
    crlf, lf, install = entry
    next unless code.include?(crlf) || code.include?(lf)
    install.call
    puts "[speedup] #{lf.strip.split("\n").first}"
  end
end
