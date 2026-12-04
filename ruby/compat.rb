# Methods that MRI Ruby (which RGSS3 uses) has but mruby lacks. Game scripts
# expect these. Each is only added if mruby doesn't already provide it.

class Range
  unless method_defined?(:step)
    def step(n = 1, &block)
      return to_enum(:step, n) unless block
      raise ArgumentError, "step can't be negative" if n < 0
      raise ArgumentError, "step can't be 0" if n == 0
      v = self.begin
      last = self.end
      while exclude_end? ? v < last : v <= last
        block.call(v)
        v += n
      end
      self
    end
  end
end

class Module
  unless method_defined?(:public_method_defined?)
    def public_method_defined?(name)
      public_instance_methods(true).include?(name.to_sym)
    end
  end

  unless method_defined?(:private_method_defined?)
    def private_method_defined?(name)
      private_instance_methods(true).include?(name.to_sym)
    end
  end

  unless method_defined?(:protected_method_defined?)
    def protected_method_defined?(name)
      respond_to?(:protected_instance_methods) && protected_instance_methods(true).include?(name.to_sym)
    end
  end

  unless method_defined?(:private_class_method)
    def private_class_method(*names)
      singleton_class.send(:private, *names.flatten)
      nil
    end
  end

  unless method_defined?(:public_class_method)
    def public_class_method(*names)
      singleton_class.send(:public, *names.flatten)
      nil
    end
  end
end

# RGSS3 is Ruby 1.9 on 32-bit Windows; some scripts check this (e.g. to pick
# a 32- or 64-bit DLL name).
RUBY_PLATFORM = "i386-mswin32" unless defined?(RUBY_PLATFORM)

# Win32API: scripts call Windows DLLs with it (Steam achievements, reading
# Game.ini, keyboard state...). There are none on the PSP: every function
# returns 0, which such scripts treat as "not available" (SteamAPI_Init
# failing, for example, turns achievements off). Each function used is
# logged once, to notice games that depend on one.
class Win32API
  @__logged = {}
  class << self
    attr_reader :__logged
  end

  def initialize(dll, func, import = nil, export = nil)
    @dll = dll.to_s
    @func = func.to_s
    @export = export.to_s.upcase
  end

  def call(*args)
    key = "#{@dll}!#{@func}"
    unless Win32API.__logged[key]
      Win32API.__logged[key] = true
      puts "[win32api] #{key} isn't available (returns 0)"
    end
    @export == "V" ? nil : 0
  end
  alias Call call
end
