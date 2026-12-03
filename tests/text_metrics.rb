# Text metrics probe: runs in the real RGSS (e.g. under Wine, injected as the
# first script) and in our engine (rgss_dev.rb / RGSS_RUN); writes
# rgss_metrics.txt (text_size results + draw_text alpha dump) to compare.
out = []
b = Bitmap.new(640, 480)
[14, 16, 18, 20, 22, 24, 28].each do |sz|
  b.font.size = sz
  ["Quit Game", "New Game", "「Hello.」", "AAAAAAAAAA", "Wg", "i"].each do |s|
    r = b.text_size(s)
    out << "size #{sz} #{s.inspect}: #{r.width}x#{r.height}"
  end
end
c = Bitmap.new(320, 120)
c.font.size = 24
c.draw_text(0, 0, 320, 24, "Quit Game")
c.draw_text(0, 30, 320, 24, "Quit Game", 1)
c.font.size = 20
c.draw_text(0, 60, 320, 24, "「Hello.」")
c.font.size = 24
c.draw_text(0, 90, 60, 24, "Quit Game")
File.open("rgss_metrics.txt", "w") do |f|
  f.puts out
  120.times do |y|
    f.puts((0...320).map { |x| p = c.get_pixel(x, y); format("%02x", p.alpha.to_i) }.join)
  end
end
exit
