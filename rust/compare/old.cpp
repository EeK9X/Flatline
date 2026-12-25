// The C++ version's answers for core/tests/compare.rs.
#include "old.h"

#include "core/anticheat.h"
#include "core/feedback.h"
#include "core/game_filter.h"
#include "core/game_join.h"
#include "core/gsync.h"
#include "core/ingame_keys.h"
#include "core/latency.h"
#include "core/limiter_store.h"
#include "core/osd.h"
#include "core/reflex.h"
#include "core/safe_paths.h"
#include "core/test_switches.h"
#include "core/text.h"
#include "core/text_size.h"
#include "core/dashes.h"
#include "core/upscaler.h"

#include <sstream>

using namespace spikebuster::core;

std::wstring RuleText(const GameRule& r) {
    Out o;
    o << r.mode << r.manualFps << r.engine << r.pacing << r.antiCheatOverride << r.hdrFix << r.hdrBlackFloor << r.hdrTonemap
      << r.hdrPeakNits << r.hdrBrightness << r.hdrGamePeakNits << r.sdrHdr << r.sdrHdrPeakNits << r.sdrHdrLimit << r.sdrHdrSrgb
      << r.sdrHdrHighlights << r.joinAtStart;
    // Motion clarity isn't in the new version, so it can't be what made the old one say "told".
    if (r.motionMode == 0) o << r.loadTold;
    return o.text;
}
GameRule RuleOf(const std::wstring& text) { std::wstring exe; GameRule r; ReadAppProfile(text, exe, r); return r; }

std::wstring SettingsAnswer(const std::string& text);   // settings.cpp, made by build.sh from main.cpp.

const Ops kOps{
    {"lower", [](const Args& a) { return Lower(a[0]); }},
    {"list", [](const Args& a) { Out o; for (auto& i : SplitList(a[0])) o << i; return o.text; }},
    {"unlist", [](const Args& a) { return RemoveFromList(a[0], a[1]); }},
    {"toggle", [](const Args& a) { auto l = a[0]; Out o; o << ToggleListItem(l, a[1]) << l; return o.text; }},
    {"flicker", [](const Args& a) { const auto f = L(a[3]); Out o; for (auto& i : FlickerAppList(L(a[0]), a[1], a[2], {f.begin(), f.end()}, static_cast<size_t>(I(a[4])))) o << i; return o.text; }},
    {"size", [](const Args& a) { int w = 0, h = 0; Out o; if (ParseDimensions(a[0], w, h)) o << w << h; return o.text; }},
    {"sentences", [](const Args& a) { return EndSentences(a[0]); }},
    {"wrap", [](const Args& a) {
        return BalanceWrap(a[0], I(a[1]), [](const std::wstring& s) { int w = 0; for (wchar_t c : s) w += c == L' ' ? 4 : c == L'i' || c == L'.' ? 3 : c == L'W' ? 11 : 7; return w; }, D(a[2])); }},
    {"textsize", [](const Args& a) { Out o; o << kTextSizeStops[static_cast<size_t>(TextSizeStopFor(I(a[0])))]; return o.text; }},
    {"dashes", [](const Args& a) { Out o; for (auto& b : DashBars(I(a[0]), I(a[1]), I(a[2]), I(a[3]))) o << b.first << b.second; return o.text; }},
    {"inside", [](const Args& a) { Out o; o << PathInside(a[0], a[1]); return o.text; }},
    {"local", [](const Args& a) { Out o; o << IsLocalPath(a[0]); return o.text; }},
    {"task", [](const Args& a) { return TaskCommand(a[0]); }},
    {"follows", [](const Args& a) { Out o; o << TaskFollowsThisCopy(I(a[0]), I(a[1]), I(a[2])); return o.text; }},
    {"windows", [](const Args& a) { return Wide(WindowsName(Narrow(a[0]))); }},
    {"feedback", [](const Args& a) { return Wide(FeedbackUrl("EeK9X/Flatline", Narrow(a[0]), false, Narrow(a[1]))); }},
    {"open", [](const Args& a) { Out o; if (const auto t = ParseTestOpen(a[0])) o << t->tab << t->section; return o.text; }},
    {"clock", [](const Args& a) { Out o; if (const auto t = ParseTestClock(a[0])) o << *t; return o.text; }},
    {"verdict", [](const Args& a) {
        const auto v = ClassifyApp(a[0], a[1], SplitList(a[2]), SplitList(a[3]));
        Out o; o << IsBlocked(v) << VerdictText(v, a[0]); return o.text; }},
    {"nobuiltins", [](const Args& a) { return WithoutBuiltIns(a[0]); }},
    {"builtins", [](const Args&) { return BuiltInListText(); }},
    {"signals", [](const Args& a) {
        const auto m = L(a[1]); const auto s = FindGameSignals(a[0], m);
        Out o; o << s.evidence << s.weak << s.sign << HasGraphicsRuntime(m) << LooksLikeWindowedGame(a[0], m); return o.text; }},
    {"profile", [](const Args& a) { std::wstring exe; GameRule r; if (!ReadAppProfile(a[0], exe, r)) return std::wstring(L"none"); Out o; o << exe; return o.text + L" " + RuleText(r); }},
    {"profilename", [](const Args& a) { return AppProfileFileName(a[0]); }},
    {"cap", [](const Args& a) { Out o; o << RecommendedCapFps(D(a[0])); return o.text; }},
    {"fit", [](const Args& a) {
        TargetWatch w; Out o; uint64_t now = 0;
        for (size_t i = 1; i + 1 < a.size(); i += 2) { now += static_cast<uint64_t>(I(a[i + 1])); o << w.Update(D(a[i]), I(a[0]), now); }
        return o.text; }},
    {"backup", [](const Args& a) {
        std::wistringstream in(a[0]); DriverBackup b; b.Read(in); std::wostringstream out; b.Write(out);
        const auto t = out.str(); return t.substr(t.find(L'\n') + 1); }},
    {"step", [](const Args& a) { const auto c = StepCap(I(a[0]), I(a[1]), I(a[2])); Out o; o << c.mode << c.manualFps; return o.text; }},
    {"togglecap", [](const Args& a) { const auto c = ToggleCap(RuleOf(a[0])); Out o; o << c.mode << c.manualFps; return o.text; }},
    {"captext", [](const Args& a) { return CapShortcutText(static_cast<LimiterMode>(I(a[0])), I(a[1]), I(a[2])); }},
    {"pacingtext", [](const Args& a) { return PacingShortcutText(I(a[0]), I(a[1])); }},
    {"joins", [](const Args& a) { Out o; o << JoinsLiveAtStart(RuleOf(a[0]), static_cast<LimiterEngine>(I(a[1]))); return o.text; }},
    {"wait", [](const Args& a) { return WrapperWaitText(a[0]); }},
    {"joined", [](const Args& a) { return DxgiJoinText(I(a[0]), a[1]); }},
    {"anticheat", [](const Args& a) { return DetectAntiCheat(a[0], L(a[1]), L(a[2])); }},
    {"loadask", [](const Args& a) { Out o; o << LoadAskFor(I(a[0]), I(a[1]), I(a[2])); return o.text; }},
    {"upscaler", [](const Args& a) { const auto u = DetectUpscaler(L(a[0])); Out o; o << u.name << u.modulePath << u.frameGeneration << u.rayReconstruction << u.superResolution << u.driverModulePath; return o.text; }},
    {"driverdlss", [](const Args& a) { Out o; o << DriverDlssFeature(a[0]) << DriverDlssFolderVersion(a[0]) << DriverDlssFolderNumber(a[0]); return o.text; }},
    {"quality", [](const Args& a) { return UpscalerQualityName(I(a[0]), I(a[1])); }},
    {"preset", [](const Args& a) {
        auto part = [&](size_t i) { return DlssPresetSource{I(a[i]) != 0, I(a[i + 1]), I(a[i + 2]), I(a[i + 3])}; };
        const auto text = DlssPresetSummary(part(0), part(4), part(8)); return UpscalerDetail(L"Quality", text, L""); }},
    {"reflex", [](const Args& a) {
        const auto m = L(a[0]); ReflexState s; s.moduleSign = ReflexSignFromModules(m); s.filesRead = I(a[1]) != 0; s.fileSign = I(a[1]) == 2 ? ReflexSign::GameFiles : ReflexSign::None; s.markers = I(a[2]);
        Out o; o << s.Support(); if (s.Sign() != ReflexSign::None) o << ReflexSignText(s.Sign()); return o.text; }},
    {"reflexfile", [](const Args& a) { const auto b = Narrow(a[0]); Out o; o << ContainsReflexStats(reinterpret_cast<const uint8_t*>(b.data()), b.size()); return o.text; }},
    {"folder", [](const Args& a) { return GameInstallFolder(a[0]); }},
    {"ownmodule", [](const Args& a) { Out o; o << IsGameOwnModule(a[0], a[1], a[2]); return o.text; }},
    {"osditems", [](const Args&) {
        Out o;
        for (int i = 0; i < kOsdItemCount; ++i) if (static_cast<OsdItem>(i) != OsdItem::Motion) o << i << OsdItemName(static_cast<OsdItem>(i)) << OsdItemLabel(static_cast<OsdItem>(i));
        for (int g = 0; g < kOsdGroupCount; ++g) { o << OsdGroupName(static_cast<OsdGroup>(g)) << OsdGroupAllMask(static_cast<OsdGroup>(g), false); for (auto i : OsdGroupItems(static_cast<OsdGroup>(g), false)) o << i; }
        for (int p = 0; p < kOsdPresetCount; ++p) o << OsdPresetName(static_cast<OsdPreset>(p)) << (OsdPresetMask(static_cast<OsdPreset>(p)) & ~OsdBit(OsdItem::Motion));
        for (int t = 0; t < kOsdThemeCount; ++t) o << OsdThemeName(static_cast<OsdTheme>(t)) << OsdThemeAccent(static_cast<OsdTheme>(t));
        for (int r = 0; r < kOsdRateCount; ++r) o << OsdRateName(r) << OsdRateTicks(r);
        for (int h = 0; h < kOsdHwTitleCount; ++h) o << OsdHwTitleName(static_cast<OsdHwTitle>(h));
        return o.text; }},
    {"order", [](const Args& a) { return FormatOsdGroupOrder(ParseOsdGroupOrder(a[0])); }},
    {"raise", [](const Args& a) { Out o; o << OsdNeedsRaise(I(a[0]), I(a[1]), I(a[2]), static_cast<uint64_t>(I(a[3]))); return o.text; }},
    {"columns", [](const Args& a) {
        std::vector<GraphSample> s; for (size_t i = 2; i + 1 < a.size(); i += 2) s.push_back({D(a[i]), D(a[i + 1])});
        Out o; for (double v : MaxPerColumn(s, D(a[0]), I(a[1]))) o << v; return o.text; }},
    {"graphtop", [](const Args& a) { Out o; o << GraphTopMs(I(a[0]), D(a[1])); return o.text; }},
    {"hardware", [](const Args& a) { Out o; o << ShortGpuName(a[0]) << ShortCpuName(a[0]) << HwVendorColor(HwVendorOf(a[0])); return o.text; }},
    {"hwtitle", [](const Args& a) { return OsdHwTitleText(static_cast<OsdHwTitle>(I(a[0])), a[1], a[2], I(a[3]), I(a[4])); }},
    {"blend", [](const Args& a) { Out o; o << BlendRgb(static_cast<uint32_t>(I(a[0])), static_cast<uint32_t>(I(a[1])), I(a[2])); return o.text; }},
    {"orbit", [](const Args& a) { const auto p = PixelOrbitOffset(I(a[0]), I(a[1]), std::stoull(a[2])); Out o; o << p.x << p.y; return o.text; }},
    {"tweaks", [](const Args&) {
        Out o;
        for (const auto& t : GsyncTweaks()) { o << t.valueName << t.driverDefault << t.label << t.tip; for (const auto& c : t.choices) o << c.label << (c.value ? static_cast<long long>(*c.value) : -1LL); }
        for (const auto& w : GsyncWatchedValues()) o << w.valueName << w.driverDefault << w.meaning;
        o << PresentMethodTip();
        for (int v = -1; v < 4; ++v) o << PresentMethodStatus(v);
        return o.text; }},
    {"choice", [](const Args& a) {
        const auto& t = GsyncTweaks()[static_cast<size_t>(I(a[0]))]; const long long v = std::stoll(a[1]);
        const auto r = v < 0 ? std::nullopt : std::optional<uint32_t>(static_cast<uint32_t>(v));
        Out o; o << GsyncChoiceFor(t, r) << GsyncEffective(t, r); return o.text; }},
    {"split", [](const Args& a) { Out o; o << LfcChoose(D(a[0]), I(a[1]), D(a[2]), D(a[3]), static_cast<uint32_t>(std::stoul(a[4]))); return o.text; }},
    {"doubling", [](const Args& a) {
        const auto s = static_cast<uint32_t>(std::stoul(a[3])); const auto t = LfcDoubling(D(a[1]), D(a[2]), s);
        Out o; o << t.onFps << t.offFps << LfcMultiplierAt(D(a[0]), D(a[1]), D(a[2]), s) << LfcCapAdvice(D(a[0]), D(a[1]), D(a[2]), s) << FormatFps(D(a[0])); return o.text; }},
    {"latency", [](const Args& a) {
        // Pairs of samples: time step, frame ms, then the five readings.
        LatencyWindow w; LatencyAccumulator acc, second; uint64_t t = 1'000'000'000; Out o; auto choice = LatencyMetric::Count;
        size_t n = 0;
        for (size_t i = 0; i + 6 < a.size(); i += 7, ++n) {
            LatencySample s; t = static_cast<uint64_t>(static_cast<long long>(t) + I(a[i])); s.qpc = t; s.frameMs = std::stof(a[i + 1]);
            for (int m = 0; m < kLatencyMetricCount; ++m) s.Set(static_cast<LatencyMetric>(m), D(a[i + 2 + static_cast<size_t>(m)]));
            w.Add(s); (n % 2 ? second : acc).Add(s); acc.AddFilterGpu(D(a[i + 2]));
            choice = OsdLatencyChoice(w.Summary(), choice);
        }
        const auto x = acc.Summary(), y = second.Summary();
        for (const auto& s : {w.Summary(), x, y}) {
            o << s.frames << s.avgFps;
            for (int m = 0; m < kLatencyMetricCount; ++m) o << s.count[static_cast<size_t>(m)] << FormatLatencyMs(s.Value(static_cast<LatencyMetric>(m)));
        }
        o << x.filterGpuMs << (choice == LatencyMetric::Count ? -1 : static_cast<int>(choice)) << LatencyFairnessNote(x, y);
        for (int m = 0; m < kLatencyMetricCount; ++m) { const double b = x.Value(static_cast<LatencyMetric>(m)), c = y.Value(static_cast<LatencyMetric>(m)); o << FormatLatencyDelta(b, c) << LatencyChangeMatters(b, c); }
        return o.text; }},
    {"metrics", [](const Args&) { Out o; for (int i = 0; i < kLatencyMetricCount; ++i) { const auto m = static_cast<LatencyMetric>(i); o << LatencyMetricName(m) << LatencyMetricTip(m) << LatencyMetricOsdLabel(m) << LatencyMinSamples(m) << LatencyNeedsInputTracking(m); } return o.text; }},
    {"settings", [](const Args& a) { return SettingsAnswer(Narrow(a[0])); }},
};

int main() { return Answer(kOps); }
