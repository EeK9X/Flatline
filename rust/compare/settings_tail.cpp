}  // namespace
// What a settings file ends up as, in the order core/tests/compare.rs prints its own.
std::wstring SettingsAnswer(const std::string& text) {
    { std::ofstream f(SettingsPath(), std::ios::binary); f << text; }
    g_settings = Settings{};
    LoadSettings();
    const auto& s = g_settings;
    std::wostringstream o;
    o << static_cast<int>(s.corner) << L' ' << s.overlayMargin << L' ' << (s.overlayItems & ~core::OsdBit(core::OsdItem::Motion)) << L' ';
    for (const auto& st : s.overlayStyles) o << st.pt << L',' << st.opacityPct << L',' << st.layout << L' ';
    o << s.compactOne << s.compactTwo << s.fpsLarge << s.fpsOnlyLarge << L' ' << core::FormatOsdGroupOrder(s.overlayOrder) << L' ';
    for (int g : s.groupScale) o << g << L' ';
    o << s.graphSpan << L' ' << s.overlayShown << L' ' << s.overlayDesign << L' ' << s.overlayTheme << L' ' << s.classicTheme << L' '
      << s.cardsOnly << L' ' << s.hwTitle << L' ' << s.brandColors << L' ' << s.latencyShow << L' ' << s.overlayRate << L' ' << s.oledShift
      << L' ' << s.latencyInput << L' ' << s.themeMode << L' ' << s.textSize << L' ' << s.closeToTray << L' ' << s.powerYellowW << L' '
      << s.powerRedW << L' ' << s.powerAlertW << L' ' << s.powerSound << s.powerOverlayAlert << L' ' << s.powerAlertDelay << L' '
      << s.powerCapGuard << L' ' << s.powerCapFps << L' ' << s.powerCapDelay << L' ' << s.powerCloseGuard << L' ' << s.powerCloseDelay
      << L' ' << s.powerCountdown << L' ' << s.trayReminderShown << L' ' << s.knownRenderScalePercent << L' ' << s.vrrMinHz << L' ';
    if (s.gsyncKnown) { for (int c : s.gsyncChoice) o << std::max(-1, c) << L' '; o << s.gsyncPending << L' ' << s.gsyncChangedAt << L' '; }
    o << s.liveConsent << L' ' << s.defaultEngine << L' ' << s.antiCheatEngine << L' ' << s.capNewGames << s.gpuCut << s.pacingPoint << L' ';
    if (s.windowSaved && s.windowW > 0 && s.windowH > 0) o << s.windowX << L' ' << s.windowY << L' ' << s.windowW << L' ' << s.windowH << L' ';
    for (const auto* t : {&s.hotkey, &s.reportHotkey, &s.notGameHotkey, &s.hintedGames, &s.reportFolder, &s.exclusions, &s.alwaysGames, &s.flickerApps, &s.flickerHidden})
        o << L'[' << *t << L"] ";
    o << s.reportGameAction << L' ' << s.reportLastChoice << L' ' << s.autoUpdateCheck << L' ' << s.lastUpdateCheck;
    return o.str();
}
