# Flatline for Linux

A first version for testers: a frame limiter for Vulkan games and for Windows games on Proton, and a frame-time report
after each session. It has no window yet and isn't part of the releases.

## Try it

Build it (below), then in Steam right-click a game, choose Properties, and put this under Launch Options, with your own
folder:

    "/path/to/Flatline/flatline" --cap 120 %command%

- `--cap 120` holds the game at 120 fps, and `--cap off` takes the cap away. Flatline remembers it for the game.
- `--refresh 144` picks the cap for a 144 Hz screen with VRR (138 fps).
- To change the cap while the game runs: `flatline --game Game.exe --cap 90`. It takes up to a second.

Reports are in `Data/Reports`. `Data/last-start.txt` says what happened at the last start, for example that Flatline stayed
out of a game because it has anti-cheat. The check can
miss something, so leave Flatline out of online games. `--allow-anti-cheat` turns the check off and can get you banned.

Keep the folder in your home folder, where Steam's container can see it. To remove Flatline, take the line out of Launch
Options and delete the folder. It writes nothing anywhere else.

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

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFLATLINE_LINUX_32=ON
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The result is `build/linux`. Leave out `FLATLINE_LINUX_32` if you have no `g++-multilib`; 32-bit games then run without the
limiter. A build runs on systems with the same glibc or a newer one, so build on an old system (Debian 12) to share it.

`tests/linux/layer_test.sh` runs the real command, the Vulkan loader, the layer and a small game. It also takes that game
built as a Windows program, to run it under Wine.
