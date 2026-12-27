partdown 3
assembly "Display test piece" {
  use piece = part("piece.part")
  // One display is enough: lay it into one half from behind, then turned over into the other
  use left_display = part("display_s31.part")
  use right_display = part("display_s3.part")
  frame s31_place = place(origin: [-10.55 mm, 29.7 mm, 5.1 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint left_seat = fixed(s31_place, left_display.origin_point, same_way: true)
  frame s3_place = place(origin: [45.1 mm, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint right_seat = fixed(s3_place, right_display.origin_point, same_way: true)
}
