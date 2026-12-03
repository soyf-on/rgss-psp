# Just enough File / Dir / IO for RGSS games (mruby-io isn't built: no PSP
# support). Files are read whole into memory on open and written back on
# close, which suits RPG Maker's small data and save files.

class IOError < StandardError; end
class EOFError < IOError; end

class IO
end

class File < IO
  SEPARATOR = "/"

  attr_accessor :pos
  attr_reader :path

  def self.open(path, mode = "r")
    f = new(path, mode)
    return f unless block_given?
    begin
      yield f
    ensure
      f.close
    end
  end

  def initialize(path, mode = "r")
    @path = path.to_s
    @mode = mode.to_s
    @writing = @mode.include?("w") || @mode.include?("a")
    @pos = 0
    if @mode.include?("w")
      @data = +""
    else
      @data = __fs_read(@path)
      raise Errno::ENOENT, "No such file or directory - #{@path}" if @data.nil? && !@mode.include?("a")
      @data ||= +""
      @pos = @data.bytesize if @mode.include?("a")
    end
    @closed = false
  end

  def read(n = nil)
    rest = @data.byteslice(@pos, @data.bytesize - @pos) || ""
    if n
      return nil if rest.empty? && n > 0
      rest = rest.byteslice(0, n)
    end
    @pos += rest.bytesize
    rest
  end

  def write(*strs)
    raise IOError, "not opened for writing" unless @writing
    n = 0
    strs.each do |s|
      s = s.to_s
      @data = @data.byteslice(0, @pos) + s + (@data.byteslice(@pos + s.bytesize, @data.bytesize) || "")
      @pos += s.bytesize
      n += s.bytesize
    end
    n
  end
  alias << write

  def print(*a) = write(*a.map(&:to_s))
  def puts(*a) = write(*(a.empty? ? ["\n"] : a.flatten.map { |x| x.to_s.end_with?("\n") ? x.to_s : "#{x}\n" }))
  def eof? = @pos >= @data.bytesize
  def size = @data.bytesize
  def rewind = (@pos = 0)
  def closed? = @closed
  def binmode = self

  def each_line(&block)
    return to_enum(:each_line) unless block
    read.to_s.each_line(&block)
  end

  def close
    return if @closed
    @closed = true
    raise IOError, "can't write #{@path}" if @writing && !__fs_write(@path, @data, false)
    nil
  end

  # Used by Marshal.load(file): reads one dump and moves past it.
  def __marshal_load
    obj, used = Marshal.__load_at(@data, @pos)
    @pos += used
    obj
  end

  class << self
    def exist?(path) = !__fs_stat(path.to_s).nil?
    alias exists? exist?
    def file?(path) = (s = __fs_stat(path.to_s)) ? !s[0] : false
    def directory?(path) = (s = __fs_stat(path.to_s)) ? s[0] : false
    def size(path) = (s = __fs_stat(path.to_s)) ? s[1] : raise(Errno::ENOENT, path.to_s)
    def mtime(path) = (s = __fs_stat(path.to_s)) ? Time.at(s[2]) : raise(Errno::ENOENT, path.to_s)

    def read(path)
      d = __fs_read(path.to_s)
      raise Errno::ENOENT, "No such file or directory - #{path}" unless d
      d
    end
    alias binread read

    def write(path, data) = __fs_write(path.to_s, data.to_s, false) ? data.to_s.bytesize : raise(IOError, "can't write #{path}")
    alias binwrite write

    def delete(*paths)
      paths.each { |p| __fs_delete(p.to_s) or raise(Errno::ENOENT, "No such file or directory - #{p}") }
      paths.size
    end
    alias unlink delete

    def basename(path, suffix = nil)
      b = path.to_s.split(%r{[/\\]}).last || ""
      return b.sub(/\.[^.]*\z/, "") if suffix == ".*"
      suffix && b.end_with?(suffix) ? b[0, b.size - suffix.size] : b
    end

    def extname(path) = (m = basename(path).match(/[^.](\.[^.]+)\z/)) ? m[1] : ""
    def dirname(path) = (i = path.to_s.rindex(%r{[/\\]})) ? (i == 0 ? "/" : path.to_s[0, i]) : "."
    def join(*parts) = parts.flatten.map(&:to_s).join("/").gsub(%r{/+}, "/")
    def expand_path(path, _dir = nil) = path.to_s
  end
end

class Dir
  class << self
    def entries(path)
      list = __fs_list(path.to_s)
      raise Errno::ENOENT, "No such file or directory - #{path}" unless list
      [".", ".."] + list
    end

    def exist?(path) = File.directory?(path)
    def mkdir(path, _mode = 0777) = __fs_mkdir(path.to_s) ? 0 : raise(Errno::ENOENT, path.to_s)

    # Supports * and ? in the last path component (e.g. "Save*.rvdata2").
    def glob(pattern)
      pattern = pattern.to_s
      dir, base = pattern.include?("/") ? [File.dirname(pattern), File.basename(pattern)] : [nil, pattern]
      re = Regexp.new("\\A" + base.gsub(/[.+^$(){}\[\]|\\]/) { |c| "\\" + c }.gsub("*", ".*").gsub("?", ".") + "\\z", Regexp::IGNORECASE)
      names = (__fs_list(dir || ".") || []).select { |n| re.match?(n) }.sort
      names = names.map { |n| "#{dir}/#{n}" } if dir
      block_given? ? names.each { |n| yield n } : names
    end
    alias [] glob
  end
end
