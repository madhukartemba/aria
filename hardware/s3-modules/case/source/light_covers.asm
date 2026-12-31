partdown 3
assembly "White parts, for printing" {
  // Not part of the case: the white parts side by side, the comb as a snug one and as one with more air
  use snug = part("light_insert.part")
  use loose = part("light_insert.part", fit: 0.3 mm)
  use slope = part("light_slope.part")
  frame snug_place = place(origin: [0, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint snug_seat = fixed(snug_place, snug.origin_point, same_way: true)
  frame loose_place = place(origin: [0, 30 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint loose_seat = fixed(loose_place, loose.origin_point, same_way: true)
  frame slope_place = place(origin: [0, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint slope_seat = fixed(slope_place, slope.origin_point, same_way: true)
}
