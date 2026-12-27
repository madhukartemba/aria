partdown 3
assembly "Aria case" {
  // Looks straight up from the table: z = 0 is the lower rim of the top, the front is at -Y
  use top = part("cup.part")
  use base = part("base.part")
  use board = part("board.part")
  use sockets = part("sockets.part")
  use springs = part("spring.part", copies: 6)
  use washers = part("washer.part", copies: 6)
  use spring_clips = part("spring_clip.part", copies: 6)
  use display = part("display.part")
  use screws = part("screw.part", copies: 4)
  use feet = part("foot.part", copies: 4)

  // Sends the light for the optical output
  use led = part("led.part")

  // Closes the opening for the optical cable while none is plugged in
  use dust_plug = part("dust_plug.part")

  // White inserts for the four lights
  use front_inserts = part("front_insert.part", copies: 3)
  use power_insert = part("back_insert.part")

  joint base_seat = fixed(top.origin_point, base.origin_point, same_way: true)
  joint board_seat = fixed(top.origin_point, board.origin_point, same_way: true)
  joint sockets_seat = fixed(board.origin_point, sockets.origin_point, same_way: true)
  joint led_seat = fixed(board.origin_point, led.origin_point, same_way: true)
  joint spring_seats = fixed(board.spring_spots, springs.foot, same_way: true)
  joint washer_seats = fixed(top.touch_spots, washers.lid_top, same_way: true)
  joint clip_seats = fixed(top.touch_spots, spring_clips.lid_top, same_way: true)
  joint display_seat = fixed(top.origin_point, display.origin_point, same_way: true)
  joint dust_plug_seat = fixed(top.origin_point, dust_plug.origin_point, same_way: true)
  joint screw_seats = fixed(base.screw_seats, screws.head)
  joint foot_seats = fixed(base.foot_seats, feet.glue)
  joint front_insert_seats = fixed(top.front_light_seats, front_inserts.face_seat, same_way: true)
  joint power_insert_seat = fixed(top.power_light_seat, power_insert.face_seat, same_way: true)
  fit threads = threaded(screws, top)

  // The two ribs of the dust plug press into the sides of its opening
  fit cover_grip = pinched(dust_plug, top, by: 0.26 mm)
  check no_collisions(sweep: [])
}
