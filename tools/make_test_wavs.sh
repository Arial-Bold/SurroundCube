#!/bin/sh
# make_test_wavs.sh - makes the test files for SurroundCube, with ffmpeg and
# dtswav (tools/dtswav.c: the dcaenc DTS encoder, gitlab.com/patrakov/dcaenc,
# with tools/dcaenc-patches.patch applied; give its path in DTSWAV if it
# isn't on the PATH).
#
#   sh tools/make_test_wavs.sh            -> the test set in ./dts
#   sh tools/make_test_wavs.sh movie.mkv  -> also dts/movie-dts.wav from your
#                                            own file (first audio track). A
#                                            48 kHz DTS track (DVD, Blu-ray,
#                                            .mkv) is copied as it is, not
#                                            re-encoded.
#
# On the SD card, dts/*.wav go in sd:/apps/surroundcube/dts and dts/speakers
# becomes sd:/apps/surroundcube/speakers (the release is already laid out so).
#
# Each DTS file is a .wav that looks like ordinary 48 kHz stereo PCM, but its
# samples are one continuous DTS stream at 1509.75 kbps: every frame followed
# by zeros up to exactly 512 stereo samples, the way DTS's own encoder writes
# .dts files. Played back bit-perfect, a receiver finds the DTS and decodes it.
#
# Why dtswav and not ffmpeg's DTS encoder or plain dcaenc: their streams use
# very fine quantization steps that at least one receiver (a Marantz NR1710)
# decodes as heavy static; the patch keeps the steps where it plays cleanly.
set -e
USER_FILE=$1
TOOLS=$(cd "$(dirname "$0")" && pwd)
DTSWAV=${DTSWAV:-dtswav}
command -v ffmpeg >/dev/null || { echo "ffmpeg is needed (https://ffmpeg.org)"; exit 1; }
command -v "$DTSWAV" >/dev/null || { echo "dtswav is needed: build it (see README.md) and set DTSWAV=/path/to/dtswav"; exit 1; }
OUT=dts
mkdir -p "$OUT"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# <input> <output.wav> [channels]
dts_wav() {
    ffmpeg -v error -y -i "$1" -vn -ac "${3:-6}" -af "aresample=48000:resampler=soxr" -c:a pcm_s32le "$TMP/in.wav"
    "$DTSWAV" "$TMP/in.wav" "$2" 16 1509750
}

# the speaker names, spoken (tools/voice, made by tools/make_voice.sh)
VOICE=$TOOLS/voice
[ -f "$VOICE/FL.wav" ] || { echo "tools/voice is missing"; exit 1; }

# one channel's 4 second clip: 0.6 s of quiet first (a receiver takes a
# moment to lock onto a new DTS stream), then the speaker saying its name
clip() {   # clip <name> <channel> <out.wav>
    PAN="FL=0*c0|FR=0*c0|FC=0*c0|LFE=0*c0|SL=0*c0|SR=0*c0"
    PAN=$(echo "$PAN" | sed "s/$2=0\\*c0/$2=c0/")
    ffmpeg -v error -y -i "$VOICE/$1.wav" -af "aresample=48000,highpass=f=100,adelay=600,apad,atrim=0:4,pan=5.1(side)|$PAN" -ar 48000 "$3"
}
# the subwoofer can't carry a voice: it gets a deep rumble instead
sub_clip() {   # sub_clip <out.wav>
    ffmpeg -v error -y -f lavfi -i "anoisesrc=d=4:c=pink:r=48000:a=0.8" \
        -af "lowpass=f=90,lowpass=f=90,volume=1.2,volume='if(between(t\,0.6\,2.1)\,1\,0)':eval=frame,pan=5.1(side)|FL=0*c0|FR=0*c0|FC=0*c0|LFE=c0|SL=0*c0|SR=0*c0" "$1"
}

# the speaker test: one looping file per speaker
mkdir -p "$OUT/speakers"
for sp in "FL FL" "C FC" "FR FR" "SR SR" "SL SL"; do
    set -- $sp
    clip "$1" "$2" "$TMP/sp.wav"
    dts_wav "$TMP/sp.wav" "$OUT/speakers/$1.wav"
done
sub_clip "$TMP/sp.wav"
dts_wav "$TMP/sp.wav" "$OUT/speakers/LFE.wav"

# all six in one file, round and round (front left, center, front right,
# surround right, surround left, subwoofer), each 4 seconds
for sp in "FL FL" "C FC" "FR FR" "SR SR" "SL SL"; do set -- $sp; clip "$1" "$2" "$TMP/r_$1.wav"; done
sub_clip "$TMP/r_LFE.wav"
printf "file '%s'\n" "$TMP/r_FL.wav" "$TMP/r_C.wav" "$TMP/r_FR.wav" "$TMP/r_SR.wav" "$TMP/r_SL.wav" "$TMP/r_LFE.wav" > "$TMP/round.txt"
ffmpeg -v error -y -f concat -safe 0 -i "$TMP/round.txt" -c copy "$TMP/round1.wav"
ffmpeg -v error -y -stream_loop 1 -i "$TMP/round1.wav" -c copy "$TMP/round.wav"
dts_wav "$TMP/round.wav" "$OUT/DTS 5.1 speaker test.wav"

if [ -n "$USER_FILE" ]; then
    name=$(basename "$USER_FILE"); name=${name%.*}
    codec=$(ffprobe -v error -select_streams a:0 -show_entries stream=codec_name,sample_rate -of csv=p=0 "$USER_FILE")
    if [ "$codec" = "dts,48000" ]; then
        # already 48 kHz DTS (a DVD or Blu-ray track): wrap it as it is, with
        # no re-encoding, so what plays is exactly what the disc's encoder made
        ffmpeg -v error -y -i "$USER_FILE" -map 0:a:0 -c:a copy -f spdif "$TMP/burst.spdif"
        ffmpeg -v error -y -f s16le -ar 48000 -ac 2 -i "$TMP/burst.spdif" -c:a pcm_s16le "$OUT/$name-dts.wav"
        echo "Made $OUT/$name-dts.wav (the original DTS, not re-encoded)"
    else
        dts_wav "$USER_FILE" "$OUT/$name-dts.wav"
        echo "Made $OUT/$name-dts.wav"
    fi
fi
echo "Done. Copy $OUT/*.wav to sd:/apps/surroundcube/dts and $OUT/speakers to sd:/apps/surroundcube/speakers."
