# Marshal check, runs in both real Ruby (MRI) and our engine:
#   ruby tests/marshal_check.rb DATA_DIR > a.txt
#   RGSS_RUN=$PWD/tests/marshal_check.rb build/desktop/rgss_psp DATA_DIR > b.txt
# Prints a round-trip self-test, then a fingerprint of every .rvdata2 file in
# DATA_DIR. Identical output from both means our Marshal matches MRI's.

ENGINE = defined?(Bitmap) ? "rgss-psp" : "mri"
DIR = ENGINE == "mri" ? ARGV[0] : "Data" # the engine is started in the game folder

if ENGINE == "mri"
  # Minimal stand-ins for the RGSS classes, decoding the same binary forms.
  class Table
    attr_reader :xsize, :ysize, :zsize, :data
    def self._load(s)
      t = allocate
      _, x, y, z, n = s.unpack("l<5")
      t.instance_variable_set(:@xsize, x); t.instance_variable_set(:@ysize, y)
      t.instance_variable_set(:@zsize, z); t.instance_variable_set(:@raw, s)
      t
    end
    def _dump(_) = @raw
  end
  class Color
    def self._load(s) = allocate.tap { |c| c.instance_variable_set(:@v, s.unpack("E4")) }
    def red = @v[0]; def green = @v[1]; def blue = @v[2]; def alpha = @v[3]
  end
  class Tone
    def self._load(s) = allocate.tap { |c| c.instance_variable_set(:@v, s.unpack("E4")) }
    def red = @v[0]; def green = @v[1]; def blue = @v[2]; def gray = @v[3]
  end
end

# Loads a file, creating any class the data mentions that doesn't exist yet.
def load_file(path)
  load_data(path)
rescue ArgumentError => e
  name = e.message[/undefined class\/module (\S+)/, 1] or raise
  parent = Object
  name.split("::").each do |n|
    parent = parent.const_defined?(n, false) ? parent.const_get(n) : parent.const_set(n, Class.new)
  end
  retry
end

def load_data(path) = Marshal.load(File.binread(path)) if ENGINE == "mri"

def num(f) = !f.is_a?(Float) ? f.to_s : f.infinite? ? "f#{f > 0 ? "inf" : "-inf"}" : f.nan? ? "fnan" : "f#{(f * 1000).round}"

# A text fingerprint of an object graph (cycles and shared objects are
# printed as back-references).
def fp(o, seen, out)
  case o
  when nil, true, false, Integer, Symbol then out << o.inspect
  when Float then out << num(o)
  when String then out << "s#{o.bytesize}:#{o.bytes.sum}"
  else
    if (i = seen[o.object_id])
      out << "@#{i}"
      return
    end
    seen[o.object_id] = seen.size
    case o
    when Array
      out << "["
      o.each { |e| fp(e, seen, out); out << "," }
      out << "]"
    when Hash
      out << "{"
      o.keys.sort_by(&:to_s).each { |k| fp(k, seen, out); out << "=>"; fp(o[k], seen, out); out << "," }
      out << "}"
    when Table
      raw = o._dump(-1)
      out << "T#{o.xsize}x#{o.ysize}x#{o.zsize}:#{raw.unpack("s<*").drop(10).sum}:#{raw.bytesize}"
    when Color then out << "C(#{num(o.red)},#{num(o.green)},#{num(o.blue)},#{num(o.alpha)})"
    when Tone then out << "N(#{num(o.red)},#{num(o.green)},#{num(o.blue)},#{num(o.gray)})"
    else
      out << o.class.name << "("
      o.instance_variables.sort.each { |iv| out << iv.to_s << "="; fp(o.instance_variable_get(iv), seen, out); out << ";" }
      out << ")"
    end
  end
end

# Round trip: shared references, cycles, defaults, bignums, special floats.
shared = "shared"
cyc = [1]
cyc << cyc
h = Hash.new(7)
h[:a] = [shared, shared]
sample = [nil, true, false, 0, -1, 122, 123, -123, -124, 255, 256, -256, 65_536, 2**30 - 1, 2**30,
          -(2**30), 2**31, 2**62, -(2**64), 1.5, -0.25, 1e100, 1.0 / 0, -1.0 / 0,
          "héllo", :sym, :sym, h, cyc, shared]
back = Marshal.load(Marshal.dump(sample))
a = +""; fp(sample, {}, a)
b = +""; fp(back, {}, b)
puts "roundtrip: #{a == b ? "ok" : "MISMATCH\n#{a}\n#{b}"}"
puts "shared kept: #{back[27][:a][0].equal?(back[27][:a][1]) && back[29].equal?(back[27][:a][0])}"
puts "cycle kept: #{back[28][1].equal?(back[28])}"
puts "hash default: #{back[27][:missing]}"

Dir.entries(DIR).select { |f| f.end_with?(".rvdata2") && f != "Scripts.rvdata2" }.sort.each do |f|
  out = +""
  fp(load_file("#{DIR}/#{f}"), {}, out)
  sum = 0
  out.each_byte { |b| sum += b }
  puts "#{f}: #{out.size} chars, sum #{sum}"
end
