partdown 3
assembly "Aria second test prints" {
  // Only what changed after the first print: the display's place, and every light with its insert
  use piece = part("piece.part")
  use left_display = part("display_s31.part")
  use right_display = part("display_s3.part")
  frame s31_place = place(origin: [-10.55 mm, 29.7 mm, 5.1 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint left_seat = fixed(s31_place, left_display.origin_point, same_way: true)
  frame s3_place = place(origin: [45.1 mm, 0, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint right_seat = fixed(s3_place, right_display.origin_point, same_way: true)
  use s3_corner = part("s3_corner.part")
  use s3_light = part("s3_light_insert.part")
  frame s3_corner_place = place(origin: [22 mm, 12 mm, 0], z: [0, 0, 1], x: [1, 0, 0])
  joint s3_corner_seat = fixed(s3_corner_place, s3_corner.origin_point, same_way: true)
  joint s3_light_seat = fixed(s3_corner.origin_point, s3_light.origin_point, same_way: true)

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

  // The covers of the optical opening, each once as drawn and once tighter (+), to try in the back walls of the first print
  use s31_plug = part("s31_plug.part")
  frame s31_plug_place = place(origin: [-33.75 mm, 9.20 mm, -5.05 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_plug_seat = fixed(s31_plug_place, s31_plug.origin_point, same_way: true)
  use s31_plug_tight = part("s31_plug_tight.part")
  frame s31_plug_tight_place = place(origin: [-13.75 mm, 9.20 mm, -5.05 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint s31_plug_tight_seat = fixed(s31_plug_tight_place, s31_plug_tight.origin_point, same_way: true)
  use s3_plug = part("s3_plug.part")
  frame s3_plug_place = place(origin: [12.22 mm, -46.50 mm, -6.60 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint s3_plug_seat = fixed(s3_plug_place, s3_plug.origin_point, same_way: true)
  use s3_plug_tight = part("s3_plug_tight.part")
  frame s3_plug_tight_place = place(origin: [32.22 mm, -46.50 mm, -6.60 mm], z: [0, 0, 1], x: [1, 0, 0])
  joint s3_plug_tight_seat = fixed(s3_plug_tight_place, s3_plug_tight.origin_point, same_way: true)
}
