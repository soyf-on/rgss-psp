# Basic printing (normally from mruby-io, which we don't build: the PSP has no
# console). Everything goes through Kernel#__log_write, implemented in C.

module Kernel
  def print(*args)
    args.each { |a| __log_write(a.to_s) }
    nil
  end

  def puts(*args)
    return __log_write("\n") && nil if args.empty?
    args.flatten.each do |a|
      s = a.nil? ? "" : a.to_s
      __log_write(s.end_with?("\n") ? s : s + "\n")
    end
    nil
  end

  def p(*args)
    args.each { |a| __log_write(a.inspect + "\n") }
    args.size <= 1 ? args.first : args
  end

  private :print, :puts, :p
end
