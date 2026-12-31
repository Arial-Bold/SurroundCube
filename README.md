# SurroundCube


<img width="640" height="480" alt="live_fire" src="https://github.com/user-attachments/assets/8d56560d-5aaa-43b2-ad8f-2e242a46122c" />


5.1 surround from a GameCube. SurroundCube sends DTS from the console's
digital AV port, through an HDMI adapter, to a surround receiver: it plays
DTS music and DTS CD rips, has a speaker test, and mixes and encodes surround
live, the way a game would.

The GameCube can only send stereo PCM. A DTS stream can still travel inside
that PCM, the same way DTS music CDs work: the samples hold DTS frames instead
of sound. If every part of the chain passes the samples through untouched,
the receiver finds the DTS stream and decodes it as 5.1. SurroundCube plays .wav
files like that, bit for bit, and tells you what's inside each one.

> [!WARNING]
> **Protect your speakers and your ears.**
>
> - **Only play SurroundCube through a receiver or decoder that supports DTS.** Without one, a DTS stream plays as loud, harsh static that can damage speakers and hearing. Don't use a TV's own speakers, plain stereo speakers or headphones.
> - **Turn your volume down low the first time you play anything.** If your adapter or receiver isn't compatible, you'll hear full-volume static instead of surround. Once your receiver shows DTS and the sound is clean, raise the volume as normal.

## Screens


<img width="640" height="480" alt="music_playing" src="https://github.com/user-attachments/assets/199605ae-07c2-4c5b-857a-e68f7a21fc92" />


The file screen has two tabs; L or R switches between them.

**Test Files** lists the app's test files (the `dts` folder): the DTS 5.1
speaker test.

**Music** lists your own music (the `music` folder): DTS CD rips (.wav or
.aiff, 44.1 kHz) and .dts files. A DTS CD rip is converted to 48 kHz DTS as it
plays: the GameCube decodes each DTS frame, resamples the 5.1 sound from
44.1 to 48 kHz and encodes it to DTS again, using about 33% of the CPU
(measured on the console; 53% in version 1.0). While one plays, the bar at the bottom shows what
the conversion costs. DTS tracks that are already 48 kHz play bit for bit with
no conversion.

On both tabs a .dts file
(a DTS track from a DVD or Blu-ray, or a DTS test clip) plays as it is, with no
re-encoding: frames padded to fill the PCM go out as they are, and unpadded
ones are wrapped into S/PDIF bursts while they play. For the chosen file it
shows what's hidden inside (DTS in IEC 61937 bursts, raw DTS as on DTS CDs,
Dolby Digital, or plain PCM), the channel layout, bit rate and sample rate,
and how playback is going: position and gaps (times the SD card fell
behind).

**Speaker Test** shows a 5.1 room from above. Pick a speaker and press A: a
voice says the speaker's name from that speaker only ("Front left",
"Center"...), so you can check each one is working and in the right place.
The subwoofer can't carry a voice, so it plays a deep rumble. X goes round all
six in turn, the way a receiver's own test tone does.

**Live DTS** mixes and encodes surround on the GameCube itself, as a game
would. You fly a propeller plane around the room with the control stick (hold
A for throttle, R to fire its guns; leave it alone and it circles the room).
Each shot is heard from where the plane is, with a thump in the subwoofer. Its
sound is mixed into 5.1 according to where it is, encoded to DTS in real
time, and sent to the receiver. The bar at the bottom shows what that costs,
measured on the console: time per 10.7 ms DTS frame and share of the CPU.

| Button | Test Files / Music | Speaker Test | Live DTS |
| --- | --- | --- | --- |
| Stick | Choose | Choose a speaker | Fly the plane |
| A | Play | Play the chosen speaker | Throttle |
| R | Other tab | | Fire |
| L | Other tab | | |
| B | Stop | Stop | Stop / start encoding |
| X | Repeat on/off | Auto (each speaker in turn) | |
| Y | Speaker Test | Live DTS | Test Files |
| START (twice) | Exit to Launcher | Exit to Launcher | Exit to Launcher |

## The live encoder

`source/live.c` is written to be lifted into a game (it's the groundwork for
surround in Propeller Arena):

- The player's thread asks for one DTS frame (512 samples, 10.7 ms) at a time
  and keeps only four ready, so the sound follows the game within about 50 ms.
- The mix is plain float maths, a few dozen operations per sample.
- The encoder is dcaenc (`source/dcaenc`, LGPL 2.1, see `COPYING.LGPL`) built
  with `DCAENC_FAST`: a light masking model worked out from each band's peak
  instead of ten 512-point FFTs a frame; and `DCAENC_FLOAT_QMF`: the filter
  banks in floats, two at a time with the GameCube's paired singles, with a
  fast transform (`tools/dts_gen_dct.py`) in place of a 32x32 matrix. More
  than 3x faster than stock dcaenc, and its 230 KB of psychoacoustic tables are left out.
- `DCAENC_MAX_ABITS 14` keeps the quantization steps where receivers decode
  them cleanly (see below).

## What it needs

- An HDMI adapter that passes the audio **bit-perfect**: no volume change,
  resampling or processing. Set any audio volume option on the adapter to
  100%.
- A receiver that detects DTS inside a PCM signal. Many do, because of DTS
  music CDs, but not all.
- DTS at **48 kHz**, or DTS CD rips at 44.1 kHz in the Music tab. The
  GameCube's output always runs at 48 kHz (anything else goes through its
  sample rate converter, which breaks DTS), so DTS CD rips are converted as
  they play. Other rates (32 kHz, 96 kHz) can't be played.

## How DTS gets through HDMI

DTS is compressed 5.1 sound, sent as a run of small blocks of data called
frames. A digital audio link such as S/PDIF or HDMI can carry those frames in
the space meant for ordinary stereo sound. What changes from one device to the
next is how the receiver finds out that it's getting DTS and not music.

SurroundCube didn't invent its way of doing this, and it isn't a hack. It's how
DTS came home in the 1990s: DTS music CDs and DTS LaserDiscs hold DTS where the
stereo PCM would normally be, and the player sends it out as if it were
ordinary stereo. SurroundCube does the same from a GameCube.

<img src="docs/dts-over-hdmi.svg" width="830" alt="A Blu-ray player or PC labels the HDMI audio as not PCM and puts a header before each DTS frame, so the receiver knows to decode it. SurroundCube works the way DTS CDs and LaserDiscs do: its DTS frames leave through a GCVideo HDMI adapter labelled as PCM stereo, with no header, so the receiver spots the DTS in the PCM.">

*Each bar is one DTS frame's worth of the signal: 512 stereo samples, 2048
bytes, 10.7 ms. Not to scale.*

**A Blu-ray player or PC** sending a DTS track (a "bitstream")
does two things: it labels the audio as "not PCM", and it packs each DTS frame
the way the IEC 61937 standard describes, with a short header in front. The
receiver knows what it has before it decodes anything.

**SurroundCube, DTS CDs and DTS LaserDiscs** put the DTS frames straight into
the stereo samples, and the signal stays labelled as PCM. A CD player thinks
it's playing ordinary stereo, and so do the GameCube and a GCVideo adapter. The
receiver recognises the DTS by the sync word that starts every frame, and many
receivers check for it because of those discs. The main difference is the sample
rate: the discs run at 44.1 kHz and the GameCube at 48 kHz.

That's also why the warning at the top matters. A device that doesn't spot the
DTS believes the label and plays the data as if it were sound, which is loud
static.

| Term | What it means |
| --- | --- |
| **PCM** | Plain uncompressed sound: a list of sample values. The GameCube sends two channels of 16-bit samples at 48 kHz. |
| **DTS frame** | One block of compressed 5.1 sound. Here it holds 512 samples per channel (10.7 ms) in up to 2048 bytes, about 1.5 Mbps. |
| **DTS in PCM** | DTS frames stored where the stereo samples would be, still labelled as PCM. DTS music CDs and DTS LaserDiscs do this, and so does SurroundCube. |
| **Sync word** | The fixed value that starts every DTS frame (`7FFE8001` in 16-bit form). The receiver looks for it, repeating at a steady distance. |
| **IEC 60958** | The standard for the two-channel digital audio signal used by S/PDIF, which HDMI carries too. |
| **Channel status** | Extra bits sent along with IEC 60958 audio. One of them says whether the samples are PCM: the "label" in the picture. |
| **IEC 61937** | The standard for putting compressed audio inside an IEC 60958 signal. Each frame becomes a burst: a header of four 16-bit words, the frame, then zeros. |
| **IEC 61937-5** | The part of that standard for DTS. It sets the burst types for DTS frames of 512, 1024 and 2048 samples. |
| **Burst header** | The four words `Pa Pb Pc Pd`. `Pa` and `Pb` are always `F872 4E1F`, `Pc` says what kind of data follows, and `Pd` how long it is. |
| **Bit-perfect** | Every bit arrives unchanged. Any volume change, mixing or resampling on the way destroys the DTS. |

SurroundCube uses both kinds of packing. The speaker test, Live DTS and
converted CD rips go out as plain DTS frames, as in the picture. A .dts file
without padding is wrapped in IEC 61937 bursts as it plays, so its header is
there, but the adapter still labels it as PCM.

## If the receiver doesn't show DTS

1. Static instead of DTS means something along the way is changing the samples:
   check the adapter's audio settings. On a Carby or other GCVideo adapter,
   turn **Sample Rate Hack off** and set **volume to 255**.
2. If you hear the right sound but the receiver shows PCM, the receiver doesn't
   look for DTS in PCM over HDMI.

## Test files

The release is one self-contained folder for `sd:/apps`:

```
sd:/apps/surroundcube/default.dol
sd:/apps/surroundcube/opening.bnr
sd:/apps/surroundcube/dts/        the DTS 5.1 speaker test
sd:/apps/surroundcube/music/      your DTS CD rips (.wav, .aiff) and .dts files
sd:/apps/surroundcube/speakers/   FL.wav C.wav FR.wav SL.wav SR.wav LFE.wav
```

Make your own with ffmpeg and `dtswav` (`tools/dtswav.c`), a small tool built
on the dcaenc DTS encoder (gitlab.com/patrakov/dcaenc, LGPL) with
`tools/dcaenc-patches.patch` applied. The GitHub build compiles it:

```
git clone https://github.com/darealshinji/dcaenc && cd dcaenc
patch -p1 < ../tools/dcaenc-patches.patch
(see .github/workflows/surroundcube.yml for the two gcc lines)
```

Why the patch: ffmpeg's DTS encoder and plain dcaenc use very fine
quantization steps at high bit rates. Software decoders play their streams
fine, but a Marantz NR1710 decodes them as heavy static. The patch caps the
steps at a level that receiver plays cleanly. DTS's own encoder, a DVD or
Blu-ray track, or any .dts file plays cleanly as it is.

```
DTSWAV=/path/to/dtswav sh tools/make_test_wavs.sh             # the test set, in ./dts
DTSWAV=/path/to/dtswav sh tools/make_test_wavs.sh movie.mkv   # also dts/movie-dts.wav from your file
```

Everything stays in the app's own folder: put your own music in
`sd:/apps/surroundcube/music`.

The conversion of DTS CD rips (`source/transcode.c`) uses dcadec
(github.com/foo86/dcadec, LGPL 2.1, `source/dcadec/COPYING.LGPLv2.1`) to
decode the DTS core, a 160/147 polyphase resampler (24 taps a phase, Kaiser
window, 20 kHz cutoff) for 44.1 to 48 kHz, and the fast dcaenc at 1509 kbps.

The spoken names are in `tools/voice`, made with Piper
(github.com/rhasspy/piper) and its LibriTTS voice by `tools/make_voice.sh`.
LibriTTS (openslr.org/60) is CC BY 4.0.

## Building

GitHub builds it on every push (see `.github/workflows`). To build locally:

```
docker run --rm -v "$PWD:/src" -w /src ghcr.io/extremscorner/libogc2:latest make
```

The PC test build in `pc/` runs the app without a GameCube, for screenshots,
and checks the .wav detection: `cd pc && make`.

## How it plays bit for bit

`source/player.c` streams the file through the audio interface's DMA straight
from memory. The DSP, the sound library and the disc's audio streaming are
never used, so nothing can mix, resample or change the volume. A reader
thread keeps half a second of audio ready.

The look, drawing, controller and SD card code come from Flashcube.

## License

MIT, Copyright 2026 Arial-Bold. Fonts: SIL Open Font License (FONTS-OFL.txt).
