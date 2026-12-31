<p align="center">
  <img src="https://github.com/hydra07/helitone/raw/assets/helitone.webp" width="100%" alt="Helitone, a music player, on a TrimUI Brick: the cover of the song paints the whole screen, and a record turns beside it">
</p>

<h1 align="center">Helitone</h1>

<p align="center">
  <b>Turn your TrimUI into a music player.</b><br>
  Songs, lyrics, radio, podcasts and AirPlay in one small app. Free.
</p>

<p align="center">
  <a href="https://github.com/hydra07/helitone/releases/latest/download/Helitone.pak.zip"><img src="https://img.shields.io/badge/Download-c0602f?style=for-the-badge" alt="Download Helitone"></a>
  &nbsp;
  <a href="https://github.com/hydra07/helitone/releases/download/demo/helitone-demo.mp4"><img src="https://img.shields.io/badge/Watch%20the%20demo-3a3a3a?style=for-the-badge" alt="Watch the demo, 47 seconds with sound"></a>
</p>

<p align="center">
  <sub>For the TrimUI Brick, Brick Pro, Smart Pro and Smart Pro S, with NX Redux or NextUI · <a href="#put-it-on-your-card">How to install it</a></sub>
</p>

<br>

<img src="https://github.com/hydra07/helitone/raw/assets/covers.webp" width="100%" alt="The Helitone player with four songs: each cover art gives the whole screen of the handheld its colours">

**Every cover paints the whole room.** Change the song and the whole screen changes with it. And there is more:

- **Sing along.** Synced lyrics come by themselves, for many songs word by word.
- **Any song.** Type a few letters, press play. Like it? Keep it on your card.
- **Radio, podcasts, channels.** From all over the world, and each show goes on where you stopped.
- **AirPlay.** Your iPhone plays here, and the buttons control it.
- **Screen off, music on.** One button. With NX Redux your music comes along into your games, too.
- **Good to your ears.** FLAC, Apple Lossless, APE and DSD, an equalizer, and USB DACs.
- **No account. No ads. No tracking.**

## Put it on your card

1. Download **[Helitone.pak.zip](https://github.com/hydra07/helitone/releases/latest/download/Helitone.pak.zip)**, one file for every handheld.
2. Unzip it into this folder of the SD card:

   | | NX Redux | NextUI |
   |---|---|---|
   | TrimUI **Brick**, **Brick Pro**, **Smart Pro** | `Tools` | `Tools/tg5040` |
   | TrimUI **Smart Pro S** | `Tools` | `Tools/tg5050` |
   | **Anbernic** with the H700 | | `Tools/h700` |

3. Put your songs into the folder `Music`, and open **Tools > Helitone**.

> **It is a beta.** An early state of this version ran on a TrimUI Brick with NX Redux. Everything since then, NextUI and the other handhelds have been tried on a computer only.
> [Tell me](https://github.com/hydra07/helitone/issues) how it goes on yours.

<details>
<summary><b>Which handhelds, exactly</b></summary>
<br>

- **[NX Redux](https://github.com/nx-redux/nx-handheld) 2.1 or newer:** TrimUI Brick and Brick Hammer (TG3040), Brick Pro (TG4040), Smart Pro (TG5040), Smart Pro S (TG5050).
- **[NextUI](https://github.com/LoveRetro/NextUI) 6.15 or newer:** the same ones, and Anbernic RG28XX, RG34XX, RG34XX SP, RG35XX Plus, RG35XX H, RG35XX SP, RG35XX Pro, RG40XX H, RG40XX V, RG CubeXX and RG SP.
</details>

<details>
<summary><b>The buttons</b></summary>
<br>

| | While a song plays |
|---|---|
| `A` | Play, pause |
| `L1` `R1` | The song before, the next one |
| `LEFT` `RIGHT` | Back and on; hold to go faster |
| `R2` | Lyrics |
| `L2` | Another visualizer |
| `SELECT` | Screen off, the music goes on |
| `MENU` | Up next, sleep timer, and all the other buttons |

`Y` searches in every list, `X` on the first page.
</details>

<details>
<summary><b>Update, remove, and when it does not start</b></summary>
<br>

**Update:** Settings, Update. Helitone looks for a newer version once a day and fetches it when you say so. If the new one does not start, the one before is back by itself. From 0.9.0 do it by
hand: put the new `Helitone.pak` in the place of the old one. Playlists, stations and settings stay.

**Remove:** delete `Helitone.pak`. For its settings and playlists too, delete `.userdata/shared/helitone` (a hidden folder).

**It is not in Tools:** the folder has to be called `Helitone.pak`, with `launch.sh` right in it. A `Helitone.pak` inside another one is one too many.

**It closes at once:** send me the file `helitone.txt` from the card, in `.userdata/tg5040/logs` (`tg5050` on a Smart Pro S, `h700` on an Anbernic). With NX Redux switch on *Debug logging* in
its settings first, and open Helitone once more.
</details>

<details>
<summary><b>Questions</b></summary>
<br>

**Does it need Wi-Fi?** Not for the songs on your card.

**What does it play?** MP3, FLAC, Apple Lossless, APE, DSD, WAV, AIFF, OGG, Opus, M4A and AAC, in stereo or surround, and albums with a cue sheet.

**Which languages?** English, Tiếng Việt and 简体中文. Titles and lyrics show in Japanese and Korean, too.

**How do I keep music on while I play?** Settings > Keep Playing in Games, with NX Redux. It works for songs on your card and for radio.

**I used NX Redux's own music player.** Its stations, podcasts and playlists are here from the first start.

**Can I change it, or translate it?** Yes: [one command builds it](BUILDING.md).
</details>

## Licence

Free for everything but business: [PolyForm Noncommercial 1.0.0](LICENSE.md). Selling it, alone or on a handheld or a memory card, takes the author's consent. The name "Helitone" and its icon stay with
the author, all rights reserved: a version of your own needs its own. What comes from others keeps its licence: [NOTICE.txt](NOTICE.txt).

<p align="center">
  <sub><a href="CHANGES.md">What is new</a> · <a href="BUILDING.md">Build it yourself</a> · <a href="CONTRIBUTING.md">Send a change</a> · Not made by or connected with TrimUI, Anbernic, NX Redux, NextUI, Apple or SoundCloud · Music in the demo: omfgdude, CC0</sub>
</p>
