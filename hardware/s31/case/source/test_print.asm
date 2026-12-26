partdown 3
assembly "Test print" {
  // Print this first: a piece of the top, one spring clip and the dust plug
  use piece = part("test_piece.part")
  use plug = part("dust_plug.part")
  use clip = part("spring_clip.part")
  joint plug_seat = fixed(piece.origin_point, plug.origin_point, same_way: true)
  frame clip_spot = place(origin: [0, 14.6 mm, 14.6 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint clip_seat = fixed(clip_spot, clip.lid_top, same_way: true)
}
