# usb_device_uac (vendored for Aria)

Copy of [espressif/usb_device_uac](https://components.espressif.com/components/espressif/usb_device_uac)
1.3.2 from esp-iot-solution, Apache-2.0 (see `license.txt`). Aria's changes, all marked
`Aria:` in the code:

- The speaker offers 44.1 kHz as well as `CONFIG_UAC_SAMPLE_RATE` and follows the
  host's choice (`uac_device_get_sample_rate()`).
- Each received batch hands over every whole frame instead of a fixed 1 ms, which
  lost audio at 44.1 kHz.
- Feedback is set by the application (`uac_device_set_feedback()`), so the host follows
  the DAC clock; the format (10.14 for macOS, 16.16 otherwise) follows a guess of the
  host OS made from its descriptor requests (`uac_host_guess()`).
- High Speed (ESP32-S31): feedback in frames per microframe, descriptors for both speeds.
- What the FIFO loses because the application is too late is counted (`uac_device_lost_frames()`), and the speaker task's
  priority may be up to 24.
- A HID interface with media keys (`uac_device_press_key()`).
- No dependency on `cmake_utilities`.

The original README follows.

---

[![Component Registry](https://components.espressif.com/components/espressif/usb_device_uac/badge.svg)](https://components.espressif.com/components/espressif/usb_device_uac)

## USB Device UAC Component

`usb_device_uac` is a USB `UAC` device driver for ESP32-S2/ESP32-S3/ESP32-P4. Support for transmitting/receiving audio from the host side, with a maximum of 8 speaker channels, 4 microphone channels, and configurable sampling rates.

Features:

1. Supports audio transmission/reception via the UAC interface.
2. Supports setting the interval for receiving/sending audio.
3. Supports adjusting volume and setting mute.
4. Support for synchronous transfer feedback endpoints.

Currently not supported:

1. Dynamic configuration of MIC/SPK sampling rates.
2. Cannot be compatible with both Windows and Linux simultaneously. If you need to use it on macOS, please enable the macro `UAC_SUPPORT_MACOS`.

### Add component to your project

Please use the component manager command `add-dependency` to add the `usb_device_uac` to your project's dependency, during the `CMake` step the component will be downloaded automatically

```
idf.py add-dependency "espressif/usb_device_uac=*"
```

### Docs

* [USB Device UAC](https://docs.espressif.com/projects/esp-iot-solution/en/latest/usb/usb_device/usb_device_uac.html)

### Examples

* [USB UAC](https://github.com/espressif/esp-iot-solution/tree/master/examples/usb/device/usb_uac)
