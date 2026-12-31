<p align="center">
  <img src="https://github.com/hydra07/helitone/raw/assets/helitone.webp" width="100%" alt="Helitone, a music player, on a TrimUI Brick: the cover of the song paints the whole screen, and a record turns beside it">
</p>

<h1 align="center">Helitone</h1>

<p align="center">
  <b>Turn your TrimUI into a music player.</b><br>
  Your songs, lyrics, podcasts, radio and AirPlay in one app, for the TrimUI Brick, Brick Pro, Smart Pro and Smart Pro S with NX Redux or NextUI, and for Anbernic's H700 handhelds with NextUI. Free, and under 5 MB.
</p>

<p align="center">
  <a href="https://github.com/hydra07/helitone/releases/latest"><img src="https://img.shields.io/github/v/release/hydra07/helitone?label=release&color=c0602f" alt="The newest version"></a>
  <a href="https://github.com/hydra07/helitone/releases"><img src="https://img.shields.io/github/downloads/hydra07/helitone/total?color=c0602f" alt="Downloads"></a>
  <a href="LICENSE.md"><img src="https://img.shields.io/badge/licence-PolyForm%20Noncommercial-c0602f" alt="Licence: PolyForm Noncommercial 1.0.0"></a>
</p>

<p align="center">
  <a href="https://github.com/hydra07/helitone/releases/latest"><b>Download</b></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/hydra07/helitone/releases/download/demo/helitone-demo.mp4">Watch the demo</a> (47 seconds, sound on)
</p>

<br>

## Every cover paints the whole room

<img src="https://github.com/hydra07/helitone/raw/assets/covers.webp" width="100%" alt="The Helitone player with four songs: each cover art gives the whole screen of the handheld its colours">

Change the song and the whole screen changes with it. The record slides out of its sleeve and starts to spin, and nine
visualizers move to what you hear.

## Sing along, word by word

<img src="https://github.com/hydra07/helitone/raw/assets/lyrics.webp" width="100%" alt="Synced lyrics in Helitone, word by word: the word being sung lights up">

Lyrics come by themselves. Many songs light up word by word, right as they are sung; the others go line by line.

## Two songs, one beat

<img src="https://github.com/hydra07/helitone/raw/assets/beat.webp" width="100%" alt="Beat matching in Helitone: two records turn together while one song mixes into the next">

Turn on **Beat match** and one song rolls into the next like in a DJ set. Or leave it off, and albums play without a gap.

## Everything else you listen to

| | |
|:---:|:---:|
| <img src="https://github.com/hydra07/helitone/raw/assets/search.webp" alt="Searching for songs on the card and online"> | <img src="https://github.com/hydra07/helitone/raw/assets/podcasts.webp" alt="Podcasts and YouTube channels on the handheld"> |
| **Any song.** Type a few letters, press play.<br>Like it? Keep it on your card. | **Podcasts and channels.** Each one goes on<br>right where you stopped. |
| <img src="https://github.com/hydra07/helitone/raw/assets/radio.webp" alt="Internet radio stations from all over the world"> | <img src="https://github.com/hydra07/helitone/raw/assets/airplay.webp" alt="Music from an iPhone by AirPlay on a TrimUI handheld"> |
| **Radio.** Live stations from all over the world,<br>country by country. | **AirPlay.** Your iPhone plays here,<br>and the buttons control it. |

## And it knows it lives on a handheld

- **Keep playing in games.** Leave the app, start a game, and your music comes along (with NX Redux).
- **Screen off, music on.** One button.
- **Fall asleep to it.** The sleep timer fades the music out, then the handheld sleeps too.
- **Plug in a USB DAC** and hear your FLACs in 24 bits.
- **Easy on your SD card.** A song you only stream is never saved to it.
- **No account. No ads. No tracking.**

Plays MP3, FLAC, Apple Lossless, APE, DSD, WAV, AIFF, OGG, Opus, M4A and AAC, in stereo or surround, and albums with a cue sheet. Speaks English, Tiếng Việt and
简体中文, and shows titles and lyrics in Japanese and Korean, too.

## Get it

One file for all of them. Only the folder it goes into is another one:

| Handheld | With [NX Redux](https://github.com/nx-redux/nx-handheld) 2.1 or newer | With [NextUI](https://github.com/LoveRetro/NextUI) 6.15 or newer (Helitone 0.9.1 and later) |
|---|---|---|
| **TrimUI Brick**, Brick Hammer (TG3040) | `Tools` | `Tools/tg5040` |
| **TrimUI Brick Pro** (TG4040) | `Tools` | `Tools/tg5040` |
| **TrimUI Smart Pro** (TG5040) | `Tools` | `Tools/tg5040` |
| **TrimUI Smart Pro S** (TG5050) | `Tools` | `Tools/tg5050` |
| **Anbernic** with the H700: RG28XX, RG34XX (SP), RG35XX (Plus, H, SP, Pro), RG40XX (H, V), RG CubeXX, RG SP | | `Tools/h700` |

1. Download **[Helitone.pak.zip](https://github.com/hydra07/helitone/releases/latest/download/Helitone.pak.zip)**.
2. Switch the handheld off and put its SD card into your computer.
3. Unzip the file into the folder that the table names. With NX Redux it has to look like this:

   ```
   SD card
   └─ Tools
      └─ Helitone.pak
         ├─ launch.sh
         ├─ helitone.elf
         └─ ...
   ```

   A `Helitone.pak` inside another `Helitone.pak` is one too many.
4. Your songs go into the folder **`Music`** of the card, in folders as you like.
5. Card back in, switch on, and open **Tools > Helitone**.

> **This is a beta.** An early 0.9.1 was gone through on a TrimUI Brick; everything after that, NextUI and all the other handhelds have been tried on a computer only.
> If something is wrong on yours, please [tell me](https://github.com/hydra07/helitone/issues), with the name of the device. To be rid of it, delete `Helitone.pak`.

<details>
<summary><b>Update, remove, and when it does not start</b></summary>
<br>

**Update:** Settings, Update. Helitone looks for a newer version once a day, tells you what is new in it, and fetches it when you say so. If the new
one does not start, the one before is back by itself. Or do it by hand: delete the old `Helitone.pak` and put the new one there. Playlists, stations and
settings stay: they are in another folder.

**Remove:** delete `Helitone.pak`. For its settings and playlists too, delete `.userdata/shared/helitone` (a hidden folder).

**It is not in Tools:** the folder has to be called `Helitone.pak`, not `Helitone.pak-1` or `Helitone`, and lie right in the folder of the table above.

**It closes at once:** switch on *Debug logging* in the settings of NX Redux, open Helitone once more, and send me the file
`.userdata/tg5040/logs/helitone.txt` from the card (`tg5050` on a Smart Pro S). With NextUI that file is always there, on an Anbernic in
`.userdata/h700/logs`.
</details>

Stations, podcasts and playlists from NX Redux's own music player are there from the first start.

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

`Y` searches in every list.
</details>

<details>
<summary><b>Questions</b></summary>
<br>

**Does it need Wi-Fi?** Not for the songs on your card.

**How do I keep music on while I play?** Settings > Keep Playing in Games. It works for songs on your card and for radio, with NX Redux.

**Can I change it, or translate it?** Yes. The app's code is here, and [one command builds it](BUILDING.md). It is free on as many handhelds as you like. A version of your own is welcome too, under another name and with another icon ([licence](#licence)).
</details>

## Licence

Helitone is under the [PolyForm Noncommercial License 1.0.0](LICENSE.md): use it, change it and give it on for free, for anything but business. Selling it,
or a handheld or a memory card with it on it, takes the author's consent.

**The name "Helitone" and its icon are not part of that.** They stay with the author, all rights reserved. A version of your own needs another name and another
icon, and may not look as if it came from here. To say that yours is made from Helitone is fine.

What is of others in it or beside it keeps its own licence: [NOTICE.txt](NOTICE.txt).

<br>

<p align="center">
  <sub><a href="CHANGES.md">What is new</a> · <a href="BUILDING.md">Build it yourself</a> · <a href="CONTRIBUTING.md">Send a change</a> · <a href="NOTICE.txt">Made with</a> · Not made by or connected with TrimUI, Anbernic, NX Redux, NextUI or Apple · Music in the demo: omfgdude, CC0</sub>
</p>
