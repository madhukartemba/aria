# WiFi Audio

Stream audio over Wi-Fi to an ESP32-S3 (Edgehax S3-PRO, N16R8) driving a PCM5102 I2S DAC.

- `receiver/`: ESP-IDF v6.1 firmware. Raw PCM (s16le, 44.1 kHz, stereo) over TCP port 7777, played through I2S on GPIO 4/5/6. HTTP control on port 80.
- `sender/send.sh`: streams any file, URL or test tone using ffmpeg and nc.
- `docs/wiring.md`: wiring and DAC jumper settings.

## Build and flash

```bash
. ~/esp/esp-idf/export.sh
cd receiver
printf 'CONFIG_WA_WIFI_SSID="..."\nCONFIG_WA_WIFI_PASSWORD="..."\n' > sdkconfig.secrets   # git-ignored
idf.py build
idf.py -p /dev/ttyACM0 flash monitor          # over USB
curl --data-binary @build/wifi_audio_receiver.bin http://<speaker-ip>/ota   # or over Wi-Fi
```

After changing `sdkconfig.secrets`, delete `sdkconfig` so the new values are picked up.

## Use

```bash
sender/send.sh song.mp3 <speaker-ip>
sender/send.sh --tone 440 <speaker-ip>
curl "http://<speaker-ip>/volume?level=40"
curl http://<speaker-ip>/status
```

Open `http://<speaker-ip>/` for a volume slider and live status.
