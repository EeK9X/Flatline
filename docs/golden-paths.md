# Golden paths

What "Flatline works" means. Every line names the test that proves it, and the whole list passes on every
pull request. A pull request that adds a feature or fixes a bug adds its line here. EeK approves new lines.

Where the tests are: unit tests in `tests/*.cpp` (Linux and Windows), UI tests in `tests/ui/flatline_ui_test.cpp`
(sections named after the `// ---` comments there; Windows CI, and under Wine with `tools/wine-ui.sh`),
self-tests run by CI (`Flatline.exe --osd-preview`, `--motion-selftest`, `--latency-selftest`,
`--probe-selftest`), and the release checks in `.github/workflows/build.yml`.

## Always

1. Unzipped into a new folder, Flatline asks once about a settings copy and writes nothing outside its folder
   unless you choose a copy. It then says once that its limiter loads into games, with the driver cap as the other choice (2.01). UI: First start.
2. The title bar and About show the same version as the zip name. UI: First start, About.
3. Every tab opens, and every control fits inside the window, at the default size and at every text size.
   UI: Every tab, Text size; `--osd-preview` resize-check.txt and dialog-check.txt (100 to 525%).
   Buttons, check boxes and switches don't flicker as the pointer comes and goes, on any tab (bug fixed in 2.24).
   `--osd-preview` hover-check.txt.
   A list of choices (Keep overlays out of games, Stop RGB and sensor apps) shows each choice's note on one line, has even
   margins and is never taller than a 4K TV at 300% (bug fixed in 2.15). `--osd-preview` dialog-check.txt and
   dialog-overlays pictures. Unit: DialogWrapEvensOnlyShortLastLines.
   The keyboard follows to the new tab, also when something other than a click on the tab opens it (bug fixed in 2.25).
   UI: Overlay ("Opening another tab moves the keyboard to it").
4. Dark theme is the default, and Light switches every page. UI: First start (dark title bar), Settings.
5. The text size slider has 5 stops with 100% in the middle, and Reset window size goes back to the default
   size. Unit: text_size_tests. UI: Text size.
86. Settings > General > View switches between Compact, the default, and Expanded, a 720 x 604 window with two columns. Both
   have the same settings, and the choice is kept. Expanded keeps the layout rules on every tab and in every section at
   every text size, shrinks to 80% on a narrower screen, and opens compact where even that doesn't fit (2.25).
   Unit: TheExpandedViewNeedsFourFifthsOfItsWidth. UI: Expanded view; `--osd-preview` resize-check.txt and app-expanded pictures.
6. A window size dragged by hand is not kept after a restart. UI: Close, drag-size not kept.
7. Settings and per-game caps read back exactly what was saved, and a damaged file never crashes it.
   Unit: PropertyGameRulesReadBackWhatWasSaved, PropertyDamagedRuleFilesStayInRange. UI: Close (settings saved).
8. Frame stats (FPS, lows, spikes) match a NumPy-style reference, and pauses are left out.
   Unit: GoldenSixtyFpsWithStutters, PercentileInterpolatesLikeNumpy, PausesAreLeftOutOfTheStatistics.
9. The frame limiter holds an exact interval, makes no catch-up frames after a stall, and never slows a game
   that caps itself lower. Unit: PacerHoldsAnExactInterval, PacerMakesNoCatchUpFramesAfterAStall,
   PacerNeverSlowsAGameThatCapsItselfBelowTheCap.
10. The recommended cap follows the Reflex formula and stays below the refresh rate.
    Unit: RecommendedCapMatchesTheReflexFormula, PropertyRecommendedCapStaysBelowRefreshAndRisesWithIt.
11. Desktop apps are never treated as games, and your own allow and block lists always win.
    Unit: ClassifyFollowsAllowThenBlockThenBuiltInThenWindowsFolder, EmulatorsAreBuiltInGamesButUserListsWin.
12. Find conflicts: RivaTuner with its own limit is a conflict; ReShade and Steam never are.
    Unit: RtssWithLimitIsConflictClosableOnlyWithoutAfterburner, ReshadeAndSteamAreNeverConflicts.
13. The overlay's default set is the short one and lists every item once. Unit: OsdDefaultsAreTheShortSet,
    OsdGroupsListEveryItemOnce. Self-test: `--osd-preview` pictures.
14. Shortcuts: Alt+F and Alt+M stay free for other apps while no game is in front; the report shortcut
    (Ctrl+Alt+D) works everywhere. UI: Experimental section (shortcut checks). Unit: shortcut_tests.
15. Flicker fix: apps you set stay on after a restart, and Remove takes one off the list
    (bugs EeK hit in 1.65 and 1.66). UI: Close, drag-size not kept.
16. When ReShade or another tool wraps a game's swap chains, Flatline makes no test swap chain of its own and
    joins the game's next one (the Luma crash, 1.81). Unit: game_join_tests. Self-test: `--probe-selftest`.
17. A minute of random clicks, keys, scrolls and resizes never crashes or freezes Flatline (seeds 2 and 3
    froze it before 1.86, through the shared C++ runtime). CI: Random-click run. Wine: `tools/wine-ui.sh -- --random <seed> 60`.

32. When Windows drops frame events, the Analyzer says that spikes may be gaps in the data, and the report has the
    count (1.87). Unit: trace_loss_tests.
33. A registry setting that turns MPO off is named, whichever of the two it is, with where to remove it when frames
    are being copied; Flatline only reads it (1.87). Unit: MpoOffSettingFindsBothRegistrySettings,
    SummaryNamesTheMpoSettingOnlyWhenFramesAreCopied.

48. Motion clarity, the HDR fix and SDR to HDR load into the game. Where no anti-cheat was found they turn on without a question; in a game that
    is closed, and so can't be checked, turning one on says so once (2.19). With anti-cheat a pop-up says why it can't be used and it stays off, and "Flatline anyway" covers the limiter only: each of them asks
    on its own (2.01). Unit: FeaturesThatLoadIntoAGameAskFirst, AllowingTheLimiterDespiteAntiCheatTurnsTheOtherFeaturesOff,
    RulesFromBeforeTheLoadQuestion. UI: `--other-gpu` and `--sdr-hdr` runs (Load question); `--osd-preview` dialog-load pictures.
49. A page that fits shows no scroll bar, and nothing changes width when one appears (bug fixed in 2.01). UI: Every tab.
50. The sample line beside "Target" has whole, even dashes at every scale (bug fixed in 2.01).
    The overlay's sample beside TARGET too, and the target line shows over the frame times in every overlay theme.
    Unit: SampleLineHasWholeEvenDashesAtEveryScale, OverlaySampleLineHasWholeEvenDashesAtEverySize. Pictures: --osd-preview.
51. Real and generated FPS on the overlay (off by default) counts the game's own frames and the generated ones apart, shows
    a dash instead of a guess when a game gives no way to tell, and is gray in games with nothing that generates frames
    (2.02). Unit: frame_gen_tests. Through a real trace session with a stand-in game: frame_gen_etw_test (Windows).
    UI: Every tab (Overlay checks); `--osd-preview` real-fps pictures. Real frame generation: reports from users.
    The Analyzer, the report, the session log and Export CSV have the numbers too, with the overlay on or off (2.03).
    Unit: SessionAveragesCountOnlyTheTimeFramesWereGenerated, RealAndGeneratedFpsReachTheTableTheReportAndTheLog,
    FrameCsvGivesTheReadingOfTheFramesSecond, APauseAddsNoReadings. `--osd-preview` Analyzer pictures.
    TOTAL FPS shows only while Fluid Motion Frames or Lossless Scaling add frames (2.07).
    Unit: TheTotalRowShowsOnlyWhenFramesAreAddedOutsideTheGame. `--osd-preview` total-fps pictures.

52. Settings are never lost to a restart, an empty file, a full disk or Start fresh: the file is replaced only by a whole one, an
    empty one comes back from the settings copy, earlier settings in a copy folder are set aside, and the game lists keep
    every line and every letter (bugs fixed in 2.05). Unit: settings_file_tests, AnEmptySettingsFileComesBackFromTheCopy,
    EarlierSettingsAreSetAsideNotWrittenOver. UI: Settings that come back after a restart.
53. When Flatline closes, every game it capped runs free again, also the ones in the background; until then those keep their
    cap (bug fixed in 2.05). Test: pacer_host_test (Windows, or under Wine).
54. Going back to Stable turns motion clarity off and takes its fixed refresh out of every game, and leaves the apps the user
    turned on in Flicker fix (bug fixed in 2.05). Unit: MotionClarityKeepsGsyncOffByFixedRefreshInTheGamesProfile.
    UI: Settings that come back after a restart (Stable build). The driver change itself: EeK's PC (no NVIDIA card on CI).

55. Starting Flatline again from the same folder shows the one that is open and ends, so two never write over each other's
    settings (bug fixed in 2.06). UI: Settings that come back after a restart.
56. When Windows shuts down, the last change and the running session's log entry are saved; a canceled shutdown changes nothing
    (bug fixed in 2.06). UI: Settings that come back after a restart (the settings).

57. Flatline's icon next to the clock comes back when Explorer restarts (bug fixed in 2.06). UI: Settings that come back after a
    restart.
58. Stable takes Alt+M as a shortcut, Experimental keeps it for motion clarity, and only whole key names count (bugs fixed in
    2.06). Unit: OnlyWholeFunctionKeyNamesAreShortcuts. UI: Settings (Shortcuts).

60. The GPU power safeguard closes the game being measured, never another app picked by hand for the limiter (bug fixed in
    2.08). Unit: PowerSafeguardClosesOnlyTheMeasuredGame.

61. A game Flatline's limiter can't run in (anti-cheat) keeps its driver cap after it closes (bug fixed in 2.08). Unit:
    ADriverCapOutlivesAGameTheLimiterCantRunIn. The driver change itself: no NVIDIA card on CI.
62. Remove all caps also frees games in the background, and leaves their other features on (bug fixed in 2.08). Test:
    pacer_host_test (Windows, or under Wine).

63. The CPU clock shows only once it covers a full reading, never a sample taken twice in a row (bug fixed in 2.09). Lint:
    the CPU clock is sampled in one place.

64. The Analyzer's whole-session numbers stay quick however long the game runs, and match a pass over every frame (2.10).
    Unit: SessionStatsMatchAPassOverEveryFrame, SessionStatsStayQuickInALongSession.
    A session mostly under the motion clarity window has no display rate or flicker risk (bug fixed in 2.16). Unit:
    AFewFramesAroundTheMotionWindowDontRateTheSession.

65. Windows HDR on the HDR tab turns HDR on or off for the display, and leaves it that way when Flatline closes. While Phosphor
    shows the game in HDR it is gray and says so (2.11). Unit: hdr_tests. UI: Every tab (HDR switch, on a test display). A
    real HDR display: EeK's PC.
    After it goes off, "Automatically manage color for apps" is switched off and on again if it was on, and is never left
    off (bug fixed in 2.16). Unit: color_management_tests. UI: Every tab (HDR switch).
    "Make this game HDR" keeps its request while a game starts, and is in the game before it sets up its picture, however
    fast it is (bugs fixed in 2.16, Experimental only). The screen shows the HDR picture and the report says so, and Steady Motion runs with it. UI:
    SDR to HDR (small DirectX 11 and 12 games, on a test display). A real HDR display: EeK's PC.
    Turned on while a DirectX 11 or 12 game runs, it asks for a restart (bug fixed in 2.19). Windows HDR then goes on with the
    game and off when it closes, after a crash of Flatline too; HDR that was on before stays on (2.19, Experimental only).
    Unit: windows_hdr_tests. UI: SDR to HDR (Windows HDR).
    It goes on too where the display takes longer to answer than the game takes to start (bug fixed in 2.24). UI: SDR to HDR (`--sdr-hdr switch`).
    Vulkan games too (2.21, Experimental only): the picture on the screen, and a new one asked from a game that started before
    Windows HDR was on. UI: SDR to HDR (`--sdr-hdr vulkan`), where there is a Vulkan driver.
    DirectX 10 games too (2.21, Experimental only), and DirectX 11 games made for one thread (bug fixed in 2.21). UI: SDR to HDR
    (`--sdr-hdr dx10`, `--sdr-hdr one-thread`).
    DirectX 9 and OpenGL games too (2.21, Experimental only), in a window of Flatline's right above the game's; the game's own
    OpenGL state stays as it was. A DirectX 9 game in fullscreen is told to go borderless, and Windows HDR stays off. UI: SDR to HDR (`--sdr-hdr dx9`, `--sdr-hdr opengl`), where there is an OpenGL driver.
    A graphics driver's own swap chain, under a Vulkan or OpenGL game, is left alone. Unit: SdrHdrLeavesTheDriversOwnSwapChainAlone.
    In APIs it doesn't work in, it says so instead of "Starting…" (bug fixed in 2.21). Unit: SdrHdrSaysWhichApisItWorksIn.
    Its Colors slider keeps brightness and grays (2.19). Unit: SdrHdrColorsMoveAwayFromGrayAndKeepTheRest.
    Fix this game's HDR is gray where there is no HDR to fix (2.19). Unit: HdrFixIsOfferedWhereThereIsHdrToFix. UI:
    `--other-gpu` run.
66. Each Learn more link, and the Guide link in About, opens its own section of docs/GUIDE.md, and the section exists (2.11). UI: Every tab (Learn more links). Lint:
    every link has its section.
67. The download's THIRD-PARTY-NOTICES.txt has the license of everything Flatline includes, and an update removes the seven
    files it replaces (2.11). Lint: THIRD-PARTY-NOTICES.txt names every vendored license.
68. With a mod that turns FSR into DLSS (OptiScaler), the quality shown is the one that fits the resolution, "Latest" shows as a
    preset, and the report says what the game and the driver ask for (2.12). Unit:
    DlssModeFollowsTheSizeWhenAModTurnsFsrIntoDlss. The driver's per-game preset, read by the game's full path: no NVIDIA
    card on CI.
86. Ignored apps and Never ignored (Settings > Detection) have a row with a check box per app; an unchecked one is off the list at
    once and can be put back until the section closes (2.25). Unit: game_filter_tests. UI: Settings that come back after a restart.
87. "Learn more" starts 12 DIP after its text and is centered on its capitals at every size (2.25). UI: Every tab (Learn more).
69. Ignore, the check box beside the game's name, stops measuring the app and saves it. The app stays on the Overview until
    a game is measured, so another click undoes it (2.13). UI: `--other-gpu` run (Ignore).
70. The overlay's switch is the first setting on the Overlay tab, Export report is in Settings > Reports, and the Overview ends in two
    equal buttons (2.13). UI: Overview and Overlay rows.
72. On every tab and in every Settings section, buttons, lists and fields are 32 px tall and at least 8 px apart, rows start at the same left
    edges, columns of check boxes are even, and no text is over 15 words. A pop-up has at most 35 words before its choices and its way out at the bottom, and
    no button has an ellipsis, and a row of buttons fills the page (2.15, bugs EeK found on the Overlay tab). UI: Every tab (layout), Experimental section (Motion).
    `--osd-preview` dialog-check.txt. Lint: no ellipsis on buttons and menu items.
    The arrow after the game's name is never cut off, and every slider sits level with its label (2.15). `--osd-preview`
    textsize-check.txt. UI: every slider has the same circle.
73. The Overlay tab has three groups, On-Screen Display, Look and Items, that close with their title and stay closed after a
    restart. The items are in groups that open with a click, a setting shows only while the item or style it belongs to is on,
    and the rest is under More options (2.15). UI: Overview and Overlay rows.
74. On/off settings of their own are switches: the overlay, Windows HDR, the two HDR features of a game, motion clarity, the
    in-game shortcuts, the two features that stop other apps, input lag, and the ones in More options, General, Limiter and About (2.15). No word says "On" or "Off" beside them; a screen reader gets it in the name (2.24).
    UI: each one's own clicks, Every tab (switches).
75. The HDR and G-SYNC tabs' groups close with their title too, a list or field starts right after its column's longest name,
    and Choose overlays shows only while its feature is on (2.15). UI: Every tab (layout), Experimental section.
71. The overlay's graph marks a frame yellow, or red past its top, by the Analyzer's spike rule, against the frames before it: a
    game running steadily below its cap has none (bug fixed in 2.14). The Stutter line has a check box, on in Tiles and off in
    Classic. Unit: SteadyFramesBelowTheCapAreNoStutters, GraphStuttersFollowTheAnalyzersSpikeRule,
    GraphMakesRoomForAGameBelowItsCap. UI: Overview and Overlay rows. Pictures: `--osd-preview`.
77. No text on the overlay is cut off, off its edge or over other text, in any style and size: while it waits for a game's
    frames, with the longest values, and with warnings and errors (bug fixed in 2.18). CI: Overlay text check (`--osd-preview`).

## Updates

59. The update button at the bottom of the Overview says whether Flatline is checking or downloading (bug fixed in 2.06), and
    names a newer version when there is one (2.11). Unit: UpdateButtonSaysWhatFlatlineIsDoing. UI: Check at start, on a test clock.
18. Check for updates offers only a newer build on your own channel, never an older one or the wrong kind of
    zip. Unit: update_tests, PropertyStableUpdateOffersExactlyNewerVersions, PropertyVersionOrderIsATotalOrder.
19. Check at startup is on by default, runs at most once a day, never downloads, and off is saved.
    Unit: StartUpCheckRunsOncePerDayAndOnlyWhenOn. UI: Check at startup; Check at start, on a test clock
    (finds a newer build, not again within a day, again after a day, downloads nothing).
20. Choosing Experimental warns first, and Stay on Stable keeps Stable. An empty Experimental channel gives
    Stable. UI: Update channel. Unit: EmptyExperimentalChannelFallsBackToStable.

37. When GitHub's hourly limit is reached, a check still finds the newer build, and an offer whose zip has since been
    replaced says to check again in 5 minutes (1.92). Unit: PlainAddressIsAskedOnlyWhenGitHubsLimitIsReached,
    GitHubsLimitIsNamedWhenThePlainAddressGivesNoAnswer, BuildsFileAddresses,
    OldExperimentalFileFromThePlainAddressIsNotAnEmptyChannel. UI: Check for updates at GitHub's limit.

38. An update whose published information has no SHA-256, or whose download doesn't match it, is never installed (1.92).
    Unit: OnlyADownloadWithItsPublishedChecksumIsInstalled. UI: an update without a checksum is refused.

41. Start with Windows in a folder outside Program Files offers to move Flatline there first. Cancel changes nothing;
    the move takes settings and reports along, starts the new copy and leaves nothing behind; a second copy never
    takes the startup task over (1.94). Unit: StartWithWindowsStaysWithTheProtectedCopy, TaskCommandReadsTheProgram,
    PathInsideNeedsTheWholeFolderName, PathInsideRefusesStepsUpAndPartPaths. UI: Start with Windows.
42. Restored settings and undo notes change only what Flatline itself changes, and name no folder on another computer
    (1.94). Unit: RestoredSettingsLeaveOutNetworkFolders, OnlyDriveLettersAreLocalPaths,
    UndoTouchesOnlyAppsFlatlineStops, GsyncBackupHoldsOnlyFlatlinesValues.

21. Settings > About > Send feedback opens a new GitHub issue that names only the Flatline version and edition
    and the Windows version; Flatline itself sends nothing. Unit: FeedbackUrlHoldsTheAppVersionAndWindowsOnly.
    UI: About, Send feedback.

## Experimental and release builds

22. The Stable build shows no Experimental section and no motion clarity line. UI: Experimental section.
23. Each Experimental feature is off by default, and turning it off puts back what it changed.
    Unit: experimental_tests, overlay_block_tests. UI: Experimental section (Experimental build).
24. Motion clarity (Experimental) shows every strobed cycle whole and in order, one picture per refresh.
    Self-test: `--motion-selftest` (fails the build).
    Strobing at any game frame rate (1.97, behind the same check) keeps its own time and never holds the game.
    Unit: StrobingKeepsItsOwnTimeAtAnyFrameRate, StrobedPicturesAreMovedOnToo. Self-test: the any-rate runs.
45. Steady Motion (Experimental, off until picked for a game) shows a new picture on every refresh, moved on to where things
    are by then, whatever the game's frame rate. It never darkens or pulses, shows still pictures, cuts and a frame's own
    refresh exactly as the game drew them, holds no frame back, and stops with a message when the graphics card has no
    time for it (1.97). A frame whose motion is unclear after a hitch is shown as the game drew it (1.99).
    It keeps the full rate where G-SYNC or VRR waits for pictures, also after a late one, and moves every frame of a pan
    over pixel art on (2.00). Unit: steady_pace_tests, SteadyMotionKeepsUpWithPansOverPixelArt, SteadyMotionTellsAHitchByTheClock.
    Single steps of pixel art (a menu's highlight, a sprite's arm, scrolling text) stay where the game drew them, and text
    stays inside its box (2.24). Unit: SteadyMotionLeavesStepsWhereTheyAre, SteadyMotionKeepsScrollingTextInItsBox,
    SteadyMotionFollowsACameraThatStartsToMove.
    Self-test: the `waits` runs.
    Unit: steady_motion_tests, SteadyMotionRunsAtTheDisplaysOwnRate. The shaders against the same math
    on the processor: steady_gpu_test (Windows). Self-test: `--motion-selftest` (mode 4 runs, from the pictures on the
    screen). UI: Experimental section (Motion checks). A real graphics card and game: reports from users.
25. Motion clarity on for a game sets fixed refresh in its NVIDIA profile, and off takes it out (1.80).
    Unit: MotionClarityKeepsGsyncOffByFixedRefreshInTheGamesProfile. UI: Close, drag-size not kept
    (motionFixedApps saved). The driver change itself: EeK's report (no NVIDIA card on CI).
    A game motion clarity can't run in keeps G-SYNC (bug fixed in 2.23). Unit: GsyncStaysOnWhereMotionClarityCantRun.
79. Motion clarity and the fixes for HDR games run in games that present without waiting (DO_NOT_WAIT), and a DirectX 10
    game is named as one (bugs fixed in 2.23). Self-test: `--motion-selftest` (no-wait and d3d10 runs).
83. Motion clarity runs in Vulkan games (2.24): the frames come over whole and in order, straight or through the PC's memory.
    Unit: VulkanGamesGetOnlyTheExtensionsTheyMiss. Self-test: `--motion-selftest` (vulkan runs, through memory).
    Straight on the graphics card: reports from users.
26. In-game shortcuts (off by default): on, they show 4 free keys, are saved, and stay free while
    no game is in front (1.81). Unit: ingame_keys_tests. UI: Experimental section (Shortcuts checks).
27. The Motion tab starts with the running game, its switch and one short status line; the rest is in tooltips (2.25).
    Unit: MotionStatusLineAndItsTooltip. UI: MotionGamesRun.
85. Motion clarity is on or off per game only. Every game it was on in stays in a list, sorted and filtered as chosen, with a
    switch each; off keeps its mode, and games stay off where the old switch for all games was off (2.25).
    Unit: motion_list_tests. UI: MotionGamesRun.
28. The overlay never costs motion clarity a refresh: it is raised only when something covers it, and drawn inside
    motion clarity's picture when it fits (1.84, 1.85). Unit: OsdIsRaisedOnlyWhenSomethingCoversIt,
    OsdIsDrawnInsideMotionClarityOnlyWhenItFits, OsdShareHandsOverWholePicturesOnly.
    Nothing strobes without the display's own proof, and one miss ends it with the next picture (1.89). A frozen PC
    shows a steady picture, and strobing starts gently.
    Unit: strobe_guard_tests. Self-test: `--motion-selftest` (freeze and ease runs).
46. Black Frames and CRT Beam can strobe in the Experimental build only, after their flicker warning is accepted. The game keeps
    its own brightness until the display has passed the check; then the picture dims over two seconds and the strobing starts by
    itself. It also stops when Flatline is gone (1.98). Unit: OnlyTheExperimentalBuildMayStrobeAndOnlyAfterTheWarning,
    ThePictureStaysAsBrightAsTheGameUntilTheProofStands, MotionSaysHowFarTheCheckIs, StrobingStopsWhenFlatlineIsGone. Self-test: `--motion-selftest` (game and
    ease runs). UI: `--other-gpu`, Experimental build (Motion checks). The check passing: only on a real display.
84. Split screen (Motion tab, Experimental) shows a line and what each half shows; during the display check the time left. The left
    half keeps the game's own frames while the right half strobes or is moved on (2.24). Unit: SplitScreenSaysWhatItsRightHalfShows,
    steady_gpu_test (Windows). Self-test: `--motion-selftest` (split and flat-split runs).
76. The check of Black Frames and CRT Beam never slows the game, and ends within half a minute with a reason where it can't
    pass (bugs fixed in 2.17, Experimental only). The stumble after picking a mode in a running game doesn't end it. Unit: TheSteadyPictureInWaitingNeverTakesARefreshOfItsOwn,
    CheckingTheDisplayNeverSlowsTheGame, ACheckThatCantPassEndsInHalfAMinute,
    PickingAModeInARunningGameDoesntEndTheCheck,
    MissesInTheFirstTwoMinutesDontEndTheCheck. Self-test: `--motion-selftest` (game runs).
47. A display that strobes by itself (Experimental): its mode is in the list only after the test picture showed that it
    flashes, saved for that display model. The game then gets a picture of its own for every flash, never a dark one; with
    G-SYNC Pulsar it is left alone and the tab says when it is out of Pulsar's range (1.99). Unit: display_strobe_tests,
    EveryFlashOfAStrobingDisplayShowsAPictureOfItsOwn. UI: OtherGpuRun, Experimental part. A real flashing display:
    reports from users.
29. A release exe asks for administrator rights, holds no build paths and no screenshot mode.
    CI: Check embedded manifest, Check builds for build paths, Check release builds have no screenshot mode.
    Flatline.exe and both limiter DLLs name their maker and version.
    CI: Check every Flatline file names its maker and version.
43. Flatline.exe loads Windows' DLLs from System32 only, also the ones those DLLs load (1.96), and a release holds the exact PresentMon file named in the
    build (1.94). CI: Check FlatlinePacer.dll imports, Package Flatline with PresentMon console. UI: Windows' own DLLs.

80. Alt+O opens Flatline over the game on the Overview and goes back, with the window as it was: open, minimized or in
    the tray. The keys stay free without a game, and aren't taken from another Flatline shortcut (2.24).
    UI: the AMD run ("Open shortcut" checks), Experimental section. Unit: OpenShortcutIsNotTakenFromAnotherShortcut.
81. Experimental: the overlay's CPU temperature comes from the monitoring tool that runs (HWiNFO, Core Temp, MSI
    Afterburner, AIDA64, Libre Hardware Monitor, GPU-Z), or from Windows' sensor when none runs or "Windows only" is picked, and
    the Overlay tab says which (2.24).
    Unit: `tests/cpu_temp_tests.cpp`. UI: Overlay (a stand-in for Core Temp). The real tools: on a PC only.
34. Features that moved to Stable in 1.88 (in-game shortcuts, NVIDIA driver low latency, Prefer layered) are off by
    default and keep the settings they had in the Experimental build; after going back to Stable they stay off.
    Unit: moved_settings_tests. UI: Experimental section (Shortcuts and Overview checks);
    Close (saved settings carry over); Uninstall: Cancel (lists the present method). The present method in a real
    driver: EeK's PC (no NVIDIA card on CI).
35. The load-based cap (Experimental, off by default) goes down in heavy scenes, comes back after 15 seconds with
    room, stays between the user's two limits, and turned off gives the normal cap back at once (1.90).
    It waits 8 seconds after a loading screen before it steps down, and tries a step that is close when the GPU may
    have lowered its clock.
    Unit: load_cap_tests (steps, excluded games, loading screens, tries, whole play sessions). Self-test: `--latency-selftest`
    (DirectX 9 to 12, also its cost per frame). UI: tab Overview (only in Experimental, labeled, off).
    In Vulkan and OpenGL it does the same (1.95). A Vulkan game Flatline joins late asks for a restart, and OpenGL
    without sync objects keeps the normal cap. A Direct3D 9 Reset still works, and the game's device is freed.
    Self-test: `--latency-selftest` (Direct3D 9, old OpenGL), `tools/wine-loadcap.sh` (Vulkan, OpenGL; in the session,
    the runner has no driver for them): run it when `src/pacer/gpu_fence.cpp` or the load-based cap changes.
36. NVIDIA is the third choice under Pacing, saved for each game, and shown only where it can work: Flatline's limiter, an
    NVIDIA card, and a DirectX or Vulkan game (32-bit too) without its own Reflex. A Vulkan game Flatline joined late is
    asked to restart, and joined as it starts from then on (2.22). A driver that refuses the game or doesn't
    hold the cap hands it back to Flatline. It never moves another row. The check box from
    before 2.11 carries over (2.11). Unit: driver_pacing_tests, moved_settings_tests. UI: Experimental section (Overview
    checks); Close (saved settings carry over). Vulkan, with a stand-in driver: `tools/wine-vulkan-pacing.sh`, in the
    session. The lag saved on a real NVIDIA card: EeK's PC.
78. Auto pacing is a switch above the Pacing buttons, on by default. It uses Smooth, goes to Low latency when a game
    stays below its cap because the graphics card is maxed out, remembers that game, and never picks NVIDIA. The button in
    use is highlighted, under Method too when anti-cheat moves the cap away from Flatline. Clicking a button turns Auto off
    for the game; turning Auto off keeps the pacing in use. The overlay's Pacing item names what paces. The app-wide choice
    from before moves to the games Flatline already knew. Unit: auto_pacing_tests, driver_pacing_tests, osd_tests. UI:
    Experimental section (Overview checks); Close (saved settings carry over).
    A real game that maxes out the card: EeK's PC.

82. Hide tearing (Experimental, off by default) hands each frame over just before the display's refresh and has every
    API swap whole frames; the game gets every refresh, or the highest even share of them below a manual cap. The tear line
    way swaps in the blank instead, and so do a Vulkan game or a fullscreen DirectX 9 game that set up before it was turned
    on, until a new swap chain (Vulkan games are asked for one), a device reset or the game's next start (2.26). On a display that follows the game (G-SYNC,
    FreeSync), with motion clarity, NVIDIA pacing, frame generation or the load-based cap, and when turned off, the normal
    cap is back (2.24), and a Vulkan game has its own present mode again. A Vulkan game's new swap chain keeps the cap from its
    first frame (bug fixed in 2.26). Unit: tear_hide_tests, present_mode_tests. Self-test: `--latency-selftest` (-tearhide runs; on a made-up display),
    `tools/wine-loadcap.sh vulkan,opengl,d3d11,d3d10,d3d9,d3d9ex <folder> tearhide` in the session, and again with `32` at the
    end for 32-bit games: run it when `src/pacer/display_clock.cpp`, `whole_frames.cpp`, `present_mode.cpp` or
    `src/core/tear_hide.cpp` changes. UI: tab Overview, Settings > Limiter. A real fixed-refresh display: reports from users.

38. On an AMD or Intel card the G-SYNC tab (named FreeSync or VRR there) shows what the driver says, with nothing
    that needs NVIDIA, the report has the same values, and the Stable build writes nothing to the driver (1.93).
    Unit: other_gpu_tests. UI: `--other-gpu` run (stand-in driver).
39. The AMD switches (Experimental, off by default) hold the cap with Radeon Chill and turn FreeSync off for the
    checked apps, and always put the user's values back: when the game or app closes, when Flatline closes, after
    a crash, in the Stable build and on uninstall (1.93). Unit: other_gpu_tests (amd_*). UI: `--other-gpu` run.
    A real AMD card: reports from users.
44. A DirectX 10 game is told apart from a DirectX 11 one: the overlay names it, and Low latency pacing doesn't wait for
    a signal it never gives (bug fixed in 1.95). Self-test: `--latency-selftest` (d3d10-cut, d3d10-loadcap).

## Publishing

40. Merging a new version into main puts its zips on the `builds` branch and makes the GitHub release with the same zips
    and their checksums. The Linux preview goes with Stable. An Experimental-only version leaves both alone. Script tests: `tests/publish_test.sh`,
    `tests/release_files_test.sh` (Linux CI).

## Linux (docs/LINUX.md, a preview)

41. `flatline --cap 100 <game>` holds a Vulkan game at 100 fps, remembers the cap, takes a new one while the game runs,
    stays out of games with anti-cheat, writes a report even when the game is killed, and nothing outside its folder.
    Test: `tests/linux/layer_test.sh` (Linux CI; a Windows game under Wine in the session). Unit: `tests/linux/launch_tests.cpp`.
42. The Linux window gives the line for Steam, saves the cap of the game shown, shows the running game live, opens reports,
    keeps its settings, checks for updates at most once a day, removes only Flatline's own files after naming the games that
    still have the line, and cuts nothing off at any text size, Dark or Light. Test: `tests/linux/window_test.cpp`. Unit:
    `tests/linux/store_tests.cpp`.

## Uninstall

30. Uninstall asks first; Cancel removes nothing. UI: Uninstall: Cancel.
31. "Delete everything" removes the settings, the Data folder and Flatline.exe, leaves nothing outside the
    folder, and shows no console window (bug fixed in 1.74). UI: Uninstall and delete everything.
    Files that aren't Flatline's survive a start, the settings copy and both uninstall choices, wherever Flatline was
    unzipped (2.04). UI: Uninstall in a folder with other files. Unit: `tests/own_files_tests.cpp`.
    A driver backup that couldn't be put back stays, and the summary says where (bug fixed in 2.06). Unit:
    UninstallKeepsABackupItCouldntPutBack. UI: Uninstall in a folder with other files.
    A driver cap set after a driver installation replaced the game's profile is noted anew, so it can be undone (bug fixed
    in 2.08). Unit: ACapInANewDriverProfileGetsItsOwnNote. The driver change itself: no NVIDIA card on CI.
    Every license file in the zip is on the uninstall lists (1.90). Lint: uninstall removes every license file.
