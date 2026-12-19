#!/bin/sh
# make_voice.sh - speaks the speaker names for the speaker test, with Piper
# (https://github.com/rhasspy/piper) and its LibriTTS voice (speaker 14).
# The results are already in tools/voice; run this only to change them.
#
#   pip install piper-tts
#   (download voice-en-us-libritts-high.tar.gz from the Piper v0.0.2 release)
#   sh tools/make_voice.sh path/to/en-us-libritts-high.onnx
#
# Voice dataset: LibriTTS (openslr.org/60), CC BY 4.0.
set -e
MODEL=${1:?give the path to en-us-libritts-high.onnx}
OUT=$(dirname "$0")/voice
mkdir -p "$OUT"
# each name is levelled so its loudest moment is 3 dB below full scale
say() {
    echo "$2" | python3 -m piper -m "$MODEL" -s 14 -f "$OUT/raw.wav"
    peak=$(ffmpeg -i "$OUT/raw.wav" -af volumedetect -f null - 2>&1 | sed -n 's/.*max_volume: \(-*[0-9.]*\) dB.*/\1/p')
    ffmpeg -v error -y -i "$OUT/raw.wav" -af "volume=$(awk "BEGIN{print -3 - ($peak)}")dB" "$OUT/$1.wav"
    rm "$OUT/raw.wav"
}
say FL "Front left."
say C "Center."
say FR "Front right."
say SR "Surround right."
say SL "Surround left."
say LFE "Subwoofer."
say L "Left."
say R "Right."
