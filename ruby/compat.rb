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
