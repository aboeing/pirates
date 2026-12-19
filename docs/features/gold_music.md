# Gold Music

**Status: implemented 2026-12-19 (macOS build).** Checked on macOS: headless runs (`/headlesstest`,
`SDL_AUDIO_DRIVER=disk`) of the title, town, tavern (with the barmaid), merchant, shipwright, governor, divide the
plunder and every one-off tune via the `scene` cheat; played by hand on macOS, including the governor's tunes. With Gold
off no Gold file is opened and nothing is cut or muted. Not checked: the Windows and Linux builds (not compiled), the
marooned and end-game tunes headless, Apple Spatial Audio with the capture.

`[GoldMusic]` in `Config.ini`. With `GoldMusic = 1` the game plays the 1993 Pirates! Gold soundtrack (the player's own
mp3s, one file per tune, in `GoldMusicDir`) in place of the 2004 music cues it stands in for. A tune whose file is missing
keeps the 2004 cue, so an empty or missing folder is the 2004 game. Options, Audio Settings, "Soundtrack": 2004 / Gold.

## From MIDI: rendered in game

Each tune is looked up as `<name>.mp3`, `.ogg`, `.wav` in `GoldMusicDir`, then in the render cache. When none exists
but the folder has `<name>.mid` / `<name>.MID` (the Win16 MIDI files, e.g. from vgmpf) or the DOS game's
`RSOUND.PIR` (Roland arrangement; `ASOUND.PIR`, AdLib, as fallback), the game renders it once to
`<save folder>/GoldMusicCache/<name>.wav` (16-bit stereo 44.1 kHz, ~280 MB for all 24):

- when Gold is on at start-up or switched on in Options (`GoldMusicStartTitleMusic`): TITLE first and at once
  (~0.3 s), the rest on a worker thread (~1.3 s); a slot short of tracks takes each file as it lands;
- synth: TinySoundFont (`third_party/tinysoundfont`, MIT) with `pirates64_assets/gm_subset.sf2` (GeneralUser GS 1.471
  cut to the 22 presets the songs use); a `gm_subset.sf2` in `GoldMusicDir` takes its place;
- drivers: pir2mid (`third_party/pir2mid`, BSD 2-clause; format in `fileformat.txt`) turns the driver's bytecode into MIDI in
  memory;
- level: every tune to −18 dBFS RMS, peaks capped at −1 dBFS (the MIDI files' own levels differ by 20 dB);
- TinySoundFont has no reverb, so these are drier than a fluidsynth render. Files you render yourself (mp3/ogg/wav)
  always win over the cache; delete `GoldMusicCache` to render again. `tools/goldmusic/README.md` has the steps.

## Keys

| Key | Default | Meaning |
|---|---|---|
| `GoldMusic` | 1 | 0: the 2004 music; 1: Gold where a file exists |
| `GoldMusicDir` | `GoldMusic` | folder of the mp3s: absolute, or relative to the folder the game starts in, then to the save folder |
| `GainDb` | 0 | gain on every Gold file, real dB at the output (clamped −40..+12) |
| one key per slot (below) | the table's | space-separated track names without extension; empty = the 2004 cue |
| `Log` | 0 | 1: `music-trace.log` in the save folder (every music play/stop/cut, a snapshot of live streams every 0.5 s) |
| `AudioCapture` | 0 | 1 (macOS/Linux): `audio-capture.wav` + `audio-levels.log` in the save folder (below) |

## Slots

| Slot | Tracks | Plays |
|---|---|---|
| Title | TITLE | splash and menus, until play starts (`PlayCareer`), then fades out in 1 s |
| TownMain | VISTOWN1 VISTOWN2 | town (cycles one track per visit) |
| TownTavern | TAVERN1..4 | tavern (cycles) |
| TownGovMansion | GOVFREND | governor |
| TownMerchant / TownShipwright | MERCHANT / SHIPRITE | merchant / shipwright |
| TavernBarmaid | BARMAID | context: while talking to the barmaid |
| MansionDaughter / MansionReward / MansionEnemy | GOVDAUT / GOVREWRD / GOVENEMY | contexts: the daughter in the room; a promotion, land, letter of marque or praise; a hostile governor (war with your nation or favour < 0) or any refusal |
| PlunderDivide | DIVPLUND | divide the plunder, from the offer screen |
| PlunderTake | PLUNDER | the plunder scenes |
| FindTreasure, Wedding, LostRelative (RELATIV1..3), Marooned (JAILTUNE), FindLostCity (BIGTREAS) | | one-off tunes of those scenes |
| EndGame | ENDGAME | the retirement screen |

The sea, battles, duels and dances keep the 2004 music (Gold has none for them). MRCHDAUT and NIECE have no 2004 cue.

## How it works

- **Redirect, not replacement.** `GoldMusicResolveFilename` hands the loader a full path in place of the cue's file name,
  in `Sound2D::Open` (which picks the track and moves a slot's cycle once per play) and `SharedSoundData::Init` (which
  asks again and must get the same answer). Absolute paths are opened directly as streams; a Gold-claimed cue is always
  streamed (`AudioSystem::AcquireSoundData`).
- **Hard cuts.** The 2004 town cues share a position across venues (`keepPosition`) and cross-fade from a random volume;
  a Gold tune restarts from 0:00 at full volume instead (`MusicPlayer::Play`). A 1 s debounce per slot absorbs the
  arrival's double start of the town cue.
- **Contexts** (barmaid, daughter, reward, enemy) swap the venue's tune while they last; ending one replays the venue's
  tune from the top on the same track. Stopping a venue clears them; a duel or dance restores them after.
- **One-off tunes** play on the prepared-music sound beside the music player. While a Gold file plays there the music
  player is silent (`MusicPlayer::Update`), so the town tune no longer runs underneath.
- **Loudness.** `GainDb` is converted with a 0.6 exponent because the mixer applies volume to the 10/6 power
  (`linux/miles/src/miles.cpp`). Measured at 0 dB, the Gold tunes (normalised to −16 LUFS) are 2 dB (town) to 5 dB
  (tavern) louder than the 2004 music; the sound effects sit 12–19 dB under the music with either soundtrack.

## Debug tooling

- `music-trace.log` (`Log = 1`): labels `open`, `music-play`, `music-cut`, `music-mute`, `hold`, `context`, `prep-*`,
  `s2d-*`, `stream-*`, `title-phase`, and `now` every 0.5 s (each live stream: file, position, volume, `mix=` the volume
  the driver gets, `ch=` its volume channel). `Ctrl+M` writes a marker. The file is opened on the first line, flushed after each, and closed at exit.
- Audio capture (`AudioCapture = 1`, `linux/miles/src/capture.cpp`): the final mix as float32 stereo WAV at the mixer
  rate, header patched every second; and every 50 ms a line `elapsed= frame= rms= peak= silent= voices=` with each voice
  `{name|pos=|vol=|pan=|state}`. `elapsed` is the trace's clock. The mixer thread only copies into lock-free rings; a
  writer thread does the I/O. The driver's reopen continues the same files. Under Apple Spatial Audio only the stereo
  part is captured.
- Cheats: `goldmusic list|<slot>`, `dock <city>` (at sea: enter that port), `scene list|treasure|lostcity|wedding|relative|
  marooned|plunder|surrender|divide|retire` (`marooned` resets the career).
