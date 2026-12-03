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
