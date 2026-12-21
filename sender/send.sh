#!/usr/bin/env bash
# Stream any audio file or URL to the WiFi speaker.
#
#   ./send.sh song.mp3                  # to wifi-speaker.local:7777
#   ./send.sh https://.../radio.mp3 192.168.0.50
#   ./send.sh --tone 440                # 5 s test sine, no file needed
#
# ffmpeg decodes to raw s16le / 44.1 kHz / stereo; nc sends it over TCP.
# The speaker's buffer applies TCP back-pressure, so no -re is needed:
# the DAC clock paces the whole pipeline.
set -euo pipefail

usage() { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
[[ $# -ge 1 ]] || usage

if [[ $1 == --tone ]]; then
    input=(-f lavfi -i "sine=frequency=${2:-440}:duration=5")
    shift 2 || shift 1
else
    input=(-i "$1")
    shift
fi

HOST=${1:-wifi-speaker.local}
PORT=${2:-7777}

if [[ $HOST == *.local ]] && ! getent hosts "$HOST" >/dev/null; then
    echo "Cannot resolve $HOST (no mDNS here?). Pass the speaker's IP instead." >&2
    exit 1
fi

ffmpeg -hide_banner -loglevel error -nostdin "${input[@]}" \
    -vn -f s16le -acodec pcm_s16le -ar 44100 -ac 2 - \
  | nc -N "$HOST" "$PORT"
