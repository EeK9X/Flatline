# Flatline for Linux

A first version for testers: a frame limiter for Vulkan games and for Windows games on Proton, with live frame times and a
report after each session. It's a preview: it has been tested with a small test game, and not yet with real games, real
graphics cards or a VRR screen. If something goes wrong, use Send feedback in Settings, under About.

## Try it

1. Download `Flatline-<version>-linux-preview.tar.gz` from the [latest release](https://github.com/EeK9X/Flatline/releases/latest)
   (1.96 or newer) and unpack it in your home folder. Then open the file `flatline` in it. If your file manager doesn't start it, open
   a terminal in the folder and type `./flatline`.
2. The window shows a line for Steam. Copy it, then in Steam right-click a game, choose Properties, and paste it under Launch
   Options. The line is the same for every game.
3. Start the game. It shows up in the window, where you set its cap. A change reaches a running game within a second.

Recommended picks a cap just under your screen's refresh rate (138 fps at 144 Hz), so VRR keeps working.

Flatline stays out of games with anti-cheat that it recognizes, and says so in the window. The check can miss something, so
leave Flatline out of online games.

Without the window:

    "/path/to/Flatline/flatline" --cap 120 %command%      in Launch Options: cap the game at 120 fps
    flatline --game Game.exe --cap 90                     change the cap, also while the game runs
    flatline --help                                       all options

`--allow-anti-cheat` turns the anti-cheat check off and can get you banned. `Data/last-start.txt` says what happened at the
last start.

Keep the folder in your home folder, where Steam's container can see it. To remove Flatline, first take the line out of the Launch
Options of every game, because a game with the line doesn't start without Flatline. Then use Remove Flatline in Settings, or
delete the folder. Flatline writes nothing anywhere else.

Once a day, when you open the window, Flatline asks GitHub whether there is a newer version. It never downloads or installs
one. You can turn this off in Settings, under About.

## What it can't do yet

- The Flatpak version of Steam and native OpenGL games.
- Low latency pacing. Under Proton the frames are presented from a thread of DXVK, so waiting there says nothing about when
  the game starts its next frame.
- Say when the screen showed a frame. The report has the times the game's frames were sent.
- Everything on the G-SYNC, HDR and Motion tabs.

## How it works

`flatline` starts the game with its own `share` folder in front of `XDG_DATA_DIRS`. The Vulkan loader finds the layer there
(`share/vulkan/implicit_layer.d`), and `FLATLINE_LAYER=1` turns it on for that game only. The layer waits before
`vkQueuePresentKHR` with the same frame clock as the Windows limiter (`src/core/frame_pacer.cpp`) and notes the time of each
frame in a file that `flatline` turns into the report. Code: `src/linux`.

## Build and test

    sudo apt-get install $(cat tools/linux/packages.txt)
    bash tools/linux/build-qt.sh ~/flatline-qt
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFLATLINE_LINUX_32=ON -DFLATLINE_QT=$HOME/flatline-qt
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

`tools/linux/build-qt.sh` builds Qt 6.12.1 for the window from qt.io's source, in about 10 minutes. Without `FLATLINE_QT` you
get everything but the window. The result is `build/linux`, and `tools/linux/package.sh build ~/flatline-qt Flatline` makes
the folder to share. Leave out `FLATLINE_LINUX_32` if you have no `g++-multilib`; 32-bit games then run without the
limiter. A build runs on systems with the same glibc or a newer one, so the one to share comes from `tools/linux/release.sh`,
which does all of this in Debian 12 with Docker.

`tests/linux/layer_test.sh` runs the real command, the Vulkan loader, the layer and a small game. It also takes that game
built as a Windows program, to run it under Wine. `tests/linux/window_test.cpp` uses the window as a person would and saves
pictures of every screen in `build/window-pictures`.
