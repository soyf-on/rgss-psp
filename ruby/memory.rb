# Frees cached images nothing is showing (see src/rgss/memory.c, which calls
# this when memory use is over budget). VX Ace's Cache keeps bitmaps in
# @cache and reloads one if it's been disposed, so disposing is safe.
def __rgss_free_cache
  return 0 unless defined?(Cache)
  cache = Cache.instance_variable_get(:@cache)
  return 0 unless cache.is_a?(Hash)
  freed = 0
  cache.each_value do |b|
    next unless b.is_a?(Bitmap) && !b.disposed? && !b.__in_use?
    b.dispose
    freed += 1
  end
  cache.delete_if { |_k, b| b.is_a?(Bitmap) && b.disposed? }
  GC.start if freed > 0
  freed
end
