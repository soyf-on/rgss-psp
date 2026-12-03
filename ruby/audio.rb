# Audio: silent stand-in until real audio is implemented (TODO). Keeps the
# same API so scripts run; positions read back as 0.

module Audio
  class << self
    def setup_midi; end
    def bgm_play(_name, _volume = 100, _pitch = 100, _pos = 0); end
    def bgm_stop; end
    def bgm_fade(_time); end
    def bgm_pos = 0
    def bgs_play(_name, _volume = 80, _pitch = 100, _pos = 0); end
    def bgs_stop; end
    def bgs_fade(_time); end
    def bgs_pos = 0
    def me_play(_name, _volume = 100, _pitch = 100); end
    def me_stop; end
    def me_fade(_time); end
    def se_play(_name, _volume = 80, _pitch = 100); end
    def se_stop; end
  end
end
