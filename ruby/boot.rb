# Starting an RGSS3 game the way RPG Maker's player does: load
# Data/Scripts.rvdata2 (an array of [id, name, zlib-compressed code]) and run
# each script in order at the top level. The last one ("Main") calls
# rgss_main, which runs the game.

class RGSSReset < Exception; end

# Runs the game's main block. RGSS restarts it when the player presses F12
# (raises RGSSReset); we keep the same structure.
def rgss_main
  begin
    yield
  rescue RGSSReset
    GC.start
    retry
  end
end

def rgss_stop
  loop { Graphics.update }
end

# RGSS shows a Windows message box; we log it.
def msgbox(*args)
  puts "[msgbox] #{args.map(&:to_s).join}"
  nil
end

def msgbox_p(*args)
  puts "[msgbox] #{args.map(&:inspect).join("\n")}"
  args.size <= 1 ? args.first : args
end

# Startup timing goes to the log: total, slowest scripts, data loading.
$__rgss_load_time = 0.0
alias __rgss_load_data load_data
def load_data(path)
  t = Time.now
  r = __rgss_load_data(path)
  $__rgss_load_time += Time.now - t
  r
end

# Garbage collection in small steps spread over the frames (see
# patches/mruby-x1-gc-incremental-pace.patch): 8 units of work per allocated
# object, at most ~2000 per step (about 1 ms on a PSP), a new cycle after the
# heap grows by 20%. The defaults let the heap run out of free slots between
# cycles, and the fallback full collection froze the game for ~160 ms every
# ~40 frames on busy maps.
GC.interval_ratio = 120
GC.step_ratio = 800
GC.step_limit = 2000

def __rgss_boot
  t0 = Time.now
  $RGSS_SCRIPTS = load_data("Data/Scripts.rvdata2")
  times = []
  $RGSS_SCRIPTS.each do |script|
    _id, name, data = script
    code = Zlib::Inflate.inflate(data) # not kept afterwards: saves ~1.6 MB
    if name.to_s == "Main" # the game starts here: report startup first
      __rgss_script_cache_save
      __rgss_install_psp_layout
      slow = times.sort_by { |t, _| -t }.first(8).map { |t, n| "#{n} #{(t * 1000).round}ms" }
      puts "[boot] scripts loaded in #{((Time.now - t0) * 1000).round} ms; slowest: #{slow.join(", ")}"
    end
    t = Time.now
    __rgss_eval_script(code, name.to_s)
    __rgss_apply_speedups(code)
    times << [Time.now - t, name.to_s]
  end
end
