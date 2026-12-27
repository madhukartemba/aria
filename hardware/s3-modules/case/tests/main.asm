partdown 3
assembly "Aria test prints" {
  use piece = part("piece.part")
  // One display is enough: lay it into one half from behind, then turned over into the other
  use left_display = part("display_s31.part")
  use right_display = part("display_s3.part")
  frame s31_place = place(origin: [-10.55 mm, 29.7 mm, 5.1 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint left_seat = fixed(s31_place, left_display.origin_point, same_way: true)
  frame s3_place = place(origin: [45.1 mm, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint right_seat = fixed(s3_place, right_display.origin_point, same_way: true)

  // Pieces of the compact case for the board with the S3-PRO: back wall, front corner and what goes into them
  use s3_back = part("s3_back.part")
  use s3_plug = part("s3_plug.part")
  use s3_screw_seat = part("s3_screw_seat.part")
  use s3_corner = part("s3_corner.part")
  use s3_light = part("s3_light_insert.part")
  use s3_tab = part("s3_tab.part")
  frame s3_back_place = place(origin: [11 mm, -45 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s3_back_seat = fixed(s3_back_place, s3_back.origin_point, same_way: true)
  joint s3_plug_seat = fixed(s3_back.origin_point, s3_plug.origin_point, same_way: true)
  joint s3_screw_seat_seat = fixed(s3_back.origin_point, s3_screw_seat.origin_point, same_way: true)
  frame s3_corner_place = place(origin: [22 mm, 12 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s3_corner_seat = fixed(s3_corner_place, s3_corner.origin_point, same_way: true)
  joint s3_light_seat = fixed(s3_corner.origin_point, s3_light.origin_point, same_way: true)
  joint s3_tab_seat = fixed(s3_corner.origin_point, s3_tab.origin_point, same_way: true)

  // The S31 case's own test print, unchanged: a piece of its back wall, its dust plug and one spring clip
  use s31_back = part("s31_back.part")
  use s31_plug = part("s31_dust_plug.part")
  use s31_clip = part("s31_spring_clip.part")
  frame s31_back_place = place(origin: [-14 mm, 50 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_back_seat = fixed(s31_back_place, s31_back.origin_point, same_way: true)
  joint s31_plug_seat = fixed(s31_back.origin_point, s31_plug.origin_point, same_way: true)
  frame s31_clip_place = place(origin: [-14 mm, 64.6 mm, 14.6 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_clip_seat = fixed(s31_clip_place, s31_clip.lid_top, same_way: true)

  // Its lights: the front with three white inserts, and the rear corner with the one of the power light
  use s31_front = part("s31_front.part")
  use s31_rear = part("s31_rear.part")
  use s31_inserts = part("s31_front_insert.part", copies: 3)
  use s31_power = part("s31_back_insert.part")
  frame s31_front_place = place(origin: [-82 mm, 34 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_front_seat = fixed(s31_front_place, s31_front.origin_point, same_way: true)
  joint s31_insert_0 = fixed(s31_front.seat_0, s31_inserts[0].face_seat, same_way: true)
  joint s31_insert_1 = fixed(s31_front.seat_1, s31_inserts[1].face_seat, same_way: true)
  joint s31_insert_2 = fixed(s31_front.seat_2, s31_inserts[2].face_seat, same_way: true)
  frame s31_rear_place = place(origin: [-88 mm, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_rear_seat = fixed(s31_rear_place, s31_rear.origin_point, same_way: true)
  joint s31_power_seat = fixed(s31_rear.back_seat, s31_power.face_seat, same_way: true)
}
