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

def __rgss_boot
  $RGSS_SCRIPTS = load_data("Data/Scripts.rvdata2")
  $RGSS_SCRIPTS.each do |script|
    _id, name, data = script
    code = Zlib::Inflate.inflate(data)
    script[3] = code
    __rgss_install_psp_layout if name.to_s == "Main" # just before the game starts
    __rgss_eval_script(code, name.to_s)
  end
end
