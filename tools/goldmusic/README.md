# Gold Music: getting the Pirates! Gold (1993) tunes

The game can play the Pirates! Gold soundtrack in place of the 2004 music (`docs/features/gold_music.md`). None of
the music is included: it is © MicroProse. You need one of these:

| Source | What you put in the Gold folder |
|---|---|
| A. the Win16 MIDI files from [vgmpf](https://www.vgmpf.com/Wiki/index.php?title=Pirates!_Gold_(W16)) | `TITLE.MID`, `TAVERN1.MID` ... |
| B. your own copy of Pirates! Gold (DOS / GOG) | `RSOUND.PIR` |
| C. tunes you rendered yourself | `TITLE.mp3` / `.ogg` / `.wav` ... |

The game renders A and B itself the first time Gold is on and keeps the result in `GoldMusicCache` in your save folder.
Files from C always win.

## Set up

1. Make a folder, e.g. `GoldMusic` next to the game, and put the files in it.
2. In `Config.ini`, group `[GoldMusic]`: `GoldMusic = 1`, `GoldMusicDir = <that folder>` (absolute, or relative to the
   game folder). Or in game: Options, Audio Settings, Soundtrack: Gold.
3. Start the game. The title plays at once; the other tunes are ready about a second later.

To render again (e.g. after changing source), delete `GoldMusicCache`.

## B: RSOUND.PIR from the GOG installer

The DOS game keeps its music inside its sound drivers: `RSOUND.PIR` (Roland MT-32, 26 songs, the full arrangement) and
`ASOUND.PIR` (AdLib, 25 songs). From a DOS install, copy `RSOUND.PIR`. From GOG's macOS installer
(`pirates__gold_enUS_1_0_32867.pkg`, Python 3, no extra packages):

```
python3 unpack_gog.py pirates__gold_enUS_1_0_32867.pkg gog-unpacked
```

`RSOUND.PIR` is then in `gog-unpacked/PIR/`.

## Converting outside the game (optional)

For your own renders, e.g. with reverb, or to check the MIDI:

| Tool | What it does | Build / run |
|---|---|---|
| `pir2mid` | driver → one `.mid` per song | `clang++ -std=c++17 -O2 -DPIR2MID_MAIN -o pir2mid ../../third_party/pir2mid/pir2mid.cpp`, then `./pir2mid RSOUND.PIR mid` |
| `pir2mid.py` | the same in Python (identical output) | `python3 pir2mid.py RSOUND.PIR mid` |
| `tsf2wav` | `.mid` → `.wav`, the renderer the game uses | `cc -O2 -o tsf2wav tsf2wav.c -lm`, then `./tsf2wav TITLE.mid ../../dist/pirates64_assets/gm_subset.sf2 TITLE.wav` |

With fluidsynth and ffmpeg instead (richer sound, any General MIDI SoundFont):

```
fluidsynth -ni -g 0.5 -r 44100 -F TITLE.wav GeneralUser.sf2 TITLE.mid
```

```
ffmpeg -i TITLE.wav -af loudnorm=I=-16 -b:a 192k TITLE.mp3
```

`pir2mid` options: `--passes N` (plays of the songs that loop forever), `--keep-doubles`, `--dos-octaves`,
`--win16-mix`, `--reverb N|off`. The format of the drivers is in `third_party/pir2mid/fileformat.txt`.

## Files

| Path | |
|---|---|
| `third_party/pir2mid/` | the converter (C++, built into the game) and the driver format |
| `third_party/tinysoundfont/` | TinySoundFont, MIT |
| `dist/pirates64_assets/gm_subset.sf2` | GeneralUser GS 1.471 with only the 22 presets the songs use |
| `tools/goldmusic/pir2mid.py`, `unpack_gog.py`, `tsf2wav.c` | the command-line tools above |
