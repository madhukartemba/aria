#!/usr/bin/env python3
"""Tests Bluetooth on a PC: runs the real bluetooth.c, bt_send.c and bt_codec.c with made-up phones, headphones and a made-up
Bluetooth stack (bluetooth_test.c). Run it after any change to these files; a few seconds, needs a C compiler, ESP-IDF
(only its headers) and one build of the firmware before (for the codecs' headers).

    firmware/test/bluetooth_test.py            # everything
    firmware/test/bluetooth_test.py lost -v    # what has "lost" in its name, with the firmware's log
    firmware/test/bluetooth_test.py --radio    # as on hardware/s3-modules: an ESP32 is the radio, and sometimes crashes
"""
import glob, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = os.path.join(HERE, "..", "main")
IDF = os.environ.get("IDF_PATH", os.path.expanduser("~/esp/esp-idf"))
CODEC = os.path.join(HERE, "..", "managed_components", "espressif__esp_audio_codec", "include")
STUBS = """esp_bt.h esp_check.h esp_err.h esp_heap_caps.h esp_log.h esp_timer.h freertos/FreeRTOS.h freertos/idf_additions.h
freertos/queue.h freertos/semphr.h freertos/task.h nvs.h sdkconfig.h""".split()

radio = "--radio" in sys.argv

with tempfile.TemporaryDirectory() as tmp:
    for s in STUBS:
        path = os.path.join(tmp, "stubs", s)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write('#pragma once\n#include "bluetooth_sim.h"\n')
    exe = os.path.join(tmp, "bluetooth_test")
    include = [os.path.join(tmp, "stubs"), HERE, MAIN, os.path.join(IDF, "components/bt/host/bluedroid/api/include/api"), CODEC,
               *(os.path.join(CODEC, d) for d in ("decoder", "decoder/impl", "encoder", "encoder/impl"))]
    subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wno-unknown-warning-option", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=undefined", "-D_GNU_SOURCE", f"-DCONFIG_ARIA_RADIO={radio:d}", *("-I" + i for i in include), os.path.join(HERE, "bluetooth_test.c"),
                    *(os.path.join(MAIN, f) for f in ("bluetooth.c", "bt_send.c", "bt_codec.c", *([] if radio else ["bt_radio.c"]))), "-lm", "-lpthread", "-o", exe], check=True)
    sys.exit(subprocess.run([exe, *(a for a in sys.argv[1:] if a != "--radio")]).returncode)
