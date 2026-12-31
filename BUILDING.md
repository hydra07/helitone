# Building Helitone, and changing it

All of the app is in `src/`: its pages, the player, what it keeps on the card. The libraries under it (sound, net, drawing) come as a **kit**: compiled, with
headers. Their source is not published. One command makes the pak:

```sh
git clone https://github.com/hydra07/helitone && cd helitone
mise install        # zig and python, once (https://mise.jdx.dev); or have zig 0.14 and python on the path
mise run build      # dist/Helitone.pak and dist/Helitone.pak.zip
```

No toolchain of a handheld and no firmware is needed. The first time it fetches the kit, some 6 MB. Copy `dist/Helitone.pak` to
`Tools/tg5040` on the card (`tg5050` for a Smart Pro S, `h700` for an Anbernic). An editor with clangd finds its way once it was built.

| Where | What |
|---|---|
| `src/core` | The player, the queue, what is kept on the card |
| `src/features` | A folder for each part, with its pages |
| `src/common` | What all pages share: a pass of the loop (`page.h` explains it), the dark, sleep |
| `src/ui` | Home, the player's page over the others, what is drawn in several places |
| `src/platform` | What it wants of the handheld, asked of [nx-bridge](https://github.com/hydra07/nx-bridge) |
| `pak/lang` | Translations: a line in English, and below it, after a tab, yours |
| `build/libs-*/include` | The libraries' headers. Each says what its functions do and what has to be freed |

**A new language** is a file in `pak/lang`; `vi.txt` shows how it goes. **A new handheld** is a row in a table of
[nx-bridge](https://github.com/hydra07/nx-bridge), which is open source; the app needs no change.

## Newer libraries

`libs.json` names the kit this code goes with, so it builds the same for ever, whatever comes later. All of them are among the
[releases](https://github.com/hydra07/helitone/releases), called "Kit". A kit may be used for Helitone and for apps made from its code, for anything but
business: its `LICENSE.md` says it in full.

## Sending a change

```sh
mise run format     # lays the code out as .clang-format says
mise run check      # what GitHub looks at: layout, scripts, translations, and that it builds without a warning
```

Fork it, change it, try it on a handheld, and open a pull request that says what is different and on which device you saw it. GitHub builds every pull request, and
the pak is there to be tried for a week. What is taken in comes with the next version. [CONTRIBUTING.md](CONTRIBUTING.md) says whose a change is,
and [LICENSE.md](LICENSE.md) what may be done with the code.

Something is missing in the libraries, or wrong? Open an [issue](https://github.com/hydra07/helitone/issues): they are changed by their author, and come with the
next kit.
