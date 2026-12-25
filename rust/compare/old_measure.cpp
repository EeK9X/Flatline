// The C++ version's answers for core/tests/compare_measure.rs.
#include "old.h"

#include "core/driver_pacing.h"
#include "core/frame_analysis.h"
#include "core/frame_gen.h"
#include "core/hdr.h"
#include "core/hdr_fix.h"
#include "core/other_gpu.h"
#include "core/overlays.h"
#include "core/presentation.h"
#include "core/reshade_preset.h"
#include "core/sdr_hdr.h"
#include "core/trace_loss.h"

#include <algorithm>
#include <sstream>

using namespace spikebuster::core;

// The fields of a list item: "1,2.5,3".
Args Split(const std::wstring& s) {
    Args out(1);
    for (wchar_t c : s) if (c == L',') out.emplace_back(); else out.back() += c;
    return out;
}
uint64_t U(const std::wstring& s) { return std::stoull(s); }

std::vector<FrameRecord> Frames(const std::wstring& list) {
    std::vector<FrameRecord> out;
    for (const auto& item : L(list)) {
        const auto v = Split(item);
        FrameRecord f;
        f.presentQpc = U(v[0]);
        f.swapChain = U(v[1]);
        f.msBetweenPresents = std::stof(v[2]);
        f.msBetweenDisplayChange = std::stof(v[3]);
        f.msUntilDisplayed = std::stof(v[4]);
        out.push_back(f);
    }
    return out;
}

FrameGenHistory History(const std::wstring& list) {
    FrameGenHistory out;
    for (const auto& item : L(list)) {
        const auto v = Split(item);
        FrameGenRates rates;
        if (!v[2].empty()) rates = {true, D(v[2]), D(v[3])};
        out.Add(U(v[0]), rates, static_cast<uint32_t>(I(v[1])));
    }
    return out;
}

void Add(Out& o, const FrameGenSummary& s) {
    o << s.samples << s.found << s.known << s.generatingPct << s.realFps << s.shownFps << FrameGenSummaryText(s);
}

void Add(Out& o, const FrameStats& s) {
    o << s.swapChain << s.frames << s.dropped << s.seconds << s.presentIntervals << s.avgFrameTimeMs << s.avgFps << s.p50FrameTimeMs
      << s.p99FrameTimeMs << s.maxFrameTimeMs << s.low1Fps << s.low01Fps << s.displayIntervals << s.avgDisplayFps
      << s.medianDisplayIntervalMs << s.p99DisplayIntervalMs << s.stdDevDisplayMs << s.rated << s.flatnessPct << s.spikes << s.swings
      << s.lfcCrossings << s.unevenEpisodes << s.lfcTimePct << s.lowRateTimePct << s.flickerScore << std::wstring(FlickerRiskName(s.flickerRisk))
      << s.pauses << s.pauseSeconds;
}

std::wstring ModsText(const std::vector<HdrMod>& mods) {
    Out o;
    for (const auto& m : mods) o << m.source << m.name << m.group << m.link << m.inProgress << m.warning;
    return o.text;
}

std::wstring PresetText(const PresetImport& p, GameRule& r) {
    Out o;
    o << std::wstring(PresetEffectName(p.effect)) << p.effectOn << p.changes << p.note;
    for (const auto& line : p.applied) o << line;
    o << std::wstring(L"skipped");
    for (const auto& line : p.skipped) o << line;
    ApplyPresetImport(p, r);
    o << r.hdrFix << r.hdrBlackFloor << r.hdrTonemap << r.hdrPeakNits << r.hdrBrightness << r.hdrGamePeakNits << r.sdrHdr << r.sdrHdrPeakNits
      << r.sdrHdrLimit << r.sdrHdrSrgb << r.sdrHdrHighlights;
    return o.text;
}

const Ops kOps{
    {"loss", [](const Args& a) {
        TraceLossCounter counter;
        TraceLoss total;
        Out o;
        for (const auto& item : L(a[0])) {
            if (item == L"restart") { counter.Restart(); continue; }
            const auto v = Split(item);
            const auto more = counter.Update(static_cast<uint32_t>(U(v[0])), static_cast<uint32_t>(U(v[1])));
            total.Add(more);
            o << more.events << more.buffers;
        }
        o << TraceLossWarning(total) << TraceLossReport(total);
        return o.text; }},
    {"tools", [](const Args& a) { Out o; o << FrameGenToolsFromModules(L(a[0])); return o.text; }},
    {"rates", [](const Args& a) {
        FrameGenMeter meter;
        meter.SetQpcFrequency(U(a[0]));
        for (const auto& item : L(a[2])) {
            const auto v = Split(item);
            if (I(v[2]) == 6) meter.AddPresent(U(v[0]), U(v[1]));
            else meter.AddEvent({U(v[0]), U(v[1]), static_cast<FrameGenEventKind>(I(v[2]))});
        }
        const auto r = meter.Rates(static_cast<uint32_t>(I(a[1])));
        Out o;
        o << meter.NewestPresent() << r.known << r.realFps << r.shownFps << r.GeneratedFps() << GeneratedFpsText(r);
        return o.text; }},
    {"readings", [](const Args& a) {
        const auto history = History(a[1]);
        Out o;
        Add(o, history.Summary());
        Add(o, history.Recent(D(a[2]), U(a[0])));
        for (const auto& qpc : L(a[3])) {
            const auto* s = FrameGenSampleAt(history.Samples(), U(qpc), U(a[0]));
            o << (s ? s->qpc : 0);
        }
        return o.text; }},
    // Once the oldest frames were dropped, only the recent numbers are compared.
    {"frames", [](const Args& a) {
        AnalyzerConfig config;
        config.vrrMinHz = D(a[1]);
        FrameAnalyzer analyzer(config);
        analyzer.SetQpcFrequency(U(a[0]));
        analyzer.SetLfcModel(D(a[2]), static_cast<uint32_t>(U(a[3])));
        analyzer.SetMaxFrames(U(a[4]));
        for (const auto& f : Frames(a[5])) analyzer.Add(f);
        const auto history = History(a[6]);
        Out o;
        o << analyzer.Truncated() << analyzer.Frames().size();
        std::ostringstream csv;
        WriteFramesCsv(csv, analyzer.Frames(), analyzer.QpcFrequency(), Narrow(a[7]), 42, history.Samples());
        o << Wide(csv.str());
        for (const double seconds : {0.5, 10.0, D(a[8])}) {
            const auto s = analyzer.RecentStats(seconds);
            Add(o, s);
            o << analyzer.RecentFrames(seconds).size() << FrameStatsReport(s, L"Last seconds", history.Recent(seconds, analyzer.QpcFrequency()));
        }
        if (analyzer.Truncated()) return o.text;
        const auto s = analyzer.Stats();
        const auto gen = history.Summary();
        Add(o, s);
        o << analyzer.SessionSeconds() << FrameStatsReport(s, L"Whole session", gen);
        for (const auto& row : FrameStatsRows(s, gen)) o << std::wstring(row.label) << row.value;
        SessionInfo info;
        info.startedLocal = "2026-11-05 21:14:03";
        info.application = Narrow(a[7]);
        info.processId = 42;
        o << Wide(SessionLogHeader()) << Wide(SessionLogRow(info, s, gen));
        return o.text; }},
    {"csv", [](const Args& a) {
        std::istringstream in(Narrow(a[0]));
        std::vector<FrameRecord> frames;
        std::string error;
        Out o;
        if (!ParsePresentMonCsv(in, frames, error)) { o << Wide(error); return o.text; }
        for (const auto& f : frames) o << f.presentQpc << f.swapChain << f.msBetweenPresents << f.msBetweenDisplayChange << f.msUntilDisplayed;
        return o.text; }},
    {"check", [](const Args& a) {
        AnalyzerConfig config;
        config.vrrMinHz = D(a[1]);
        FrameAnalyzer analyzer(config);
        analyzer.SetQpcFrequency(U(a[0]));
        for (const auto& f : Frames(a[2])) analyzer.Add(f);
        const auto result = CompareWithPresentMon(analyzer, Frames(a[3]));
        Out o;
        o << (result.usable && result.match) << ComparisonReport(result);
        return o.text; }},
    {"path", [](const Args& a) {
        PresentationInfo info;
        info.valid = I(a[0]);
        info.presentationModel = a[1];
        info.likelyExclusive = I(a[2]);
        info.mpoReported = I(a[3]) >= 0;
        info.mpoActive = I(a[3]) == 1;
        const auto value = [](const std::wstring& s) { return s.empty() ? std::nullopt : std::optional<uint32_t>(static_cast<uint32_t>(U(s))); };
        info.mpoOffSetting = MpoOffSetting(value(a[4]), value(a[5]));
        info.presentRuntime = a[6];
        info.collector = a[7];
        Out o;
        o << std::wstring(PresentationGradeName(GradePresentation(a[1], info.likelyExclusive))) << PresentationModelDisplay(a[1], info.likelyExclusive)
          << PresentationHeading(info) << PresentationSummary(info) << PresentationPathText(info) << MpoPolicyText(info.mpoOffSetting, info.mpoActive);
        return o.text; }},
    {"api", [](const Args& a) { return GraphicsApiLabel(L(a[0]), a[1], static_cast<uint32_t>(I(a[2])), a[3]); }},
    {"scale", [](const Args& a) { Out o; o << DeriveScaledDimension(I(a[0]), I(a[1])); return o.text; }},
    {"file", [](const Args& a) {
        Out o;
        const auto name = [&](const std::optional<OverlayId>& id) { o << (id ? OverlayName(*id) : L"-"); };
        name(OverlayFromProcess(a[0]));
        name(OverlayFromWindowProcess(a[0]));
        name(OverlayFromModulePath(a[1] + a[0], a[2]));
        o << SensorAppFromProcess(a[0]).value_or(L"-") << IsProxyDllName(a[0]) << IsWatchedModuleName(a[0]) << IsPhosphorModuleName(a[0])
          << IsReshadeAddonName(a[0]);
        const auto tool = HdrToolFromModule(a[0]);
        o << (tool ? static_cast<int>(*tool) : -1);
        return o.text; }},
    {"environment", [](const Args& a) { Out o; o << FossilizeEveryFrame(a[0]); return o.text; }},
    {"heap", [](const Args& a) { Out o; o << FthListsGame(L(a[0]), a[1]); return o.text; }},
    {"rtss", [](const Args& a) { Out o; o << RtssLimitFps(I(a[0]), I(a[1])); return o.text; }},
    {"assess", [](const Args& a) {
        OverlayState s;
        const auto ids = [&](const std::wstring& list) { std::set<OverlayId> out; for (const auto& id : L(list)) out.insert(static_cast<OverlayId>(I(id))); return out; };
        s.processes = ids(a[0]);
        s.modules = ids(a[1]);
        s.windowsOverGame = ids(a[2]);
        for (const auto& name : L(a[3])) s.sensorApps.insert(name);
        s.modulesReadable = I(a[4]);
        s.composed = I(a[5]);
        s.rtssLimitFps = I(a[6]);
        s.fossilizeEveryFrame = I(a[7]);
        s.fthActive = I(a[8]);
        s.gameModeListed = I(a[9]);
        s.phosphorFilter = I(a[10]);
        s.phosphorGpuMs = std::stof(a[11]);
        auto findings = AssessOverlays(s);
        std::stable_sort(findings.begin(), findings.end(), [](const auto& x, const auto& y) { return x.kind < y.kind; });
        Out o;
        for (const auto& f : findings) o << f.id << f.kind << f.summary << f.steps << f.closable;
        o << ConflictNames(findings) << OverlayReportText(findings, s.modulesReadable);
        return o.text; }},
    {"card", [](const Args& a) {
        OtherGpu gpu;
        gpu.vendor = static_cast<OtherVendor>(I(a[0]));
        gpu.name = a[1];
        for (const auto& item : L(a[2])) {
            const auto v = Split(item);
            OtherDisplay d;
            d.supported = I(v[0]);
            d.on = I(v[1]);
            d.minHz = D(v[2]);
            d.maxHz = D(v[3]);
            d.arcProfile = I(v[4]);
            gpu.displays.push_back(d);
        }
        gpu.chillOn = I(a[3]);
        gpu.chillMin = I(a[4]);
        gpu.chillMax = I(a[5]);
        Out o;
        o << std::wstring(VrrTabLabel(gpu.vendor)) << OtherGpuHint(gpu.vendor) << OtherGpuStatus(gpu, I(a[6])) << OtherGpuReport(gpu);
        return o.text; }},
    {"auto", [](const Args& a) { Out o; o << AutoHdrGlobalOn(a[0]) << AutoHdrForcedFor(a[0]); return o.text; }},
    {"hdr", [](const Args& a) {
        HdrDisplayFacts d;
        d.known = I(a[0]);
        d.hdrOn = I(a[1]);
        d.peakNits = I(a[2]);
        d.fullFrameNits = I(a[3]);
        d.sdrWhiteNits = I(a[4]);
        d.calibrated = I(a[5]);
        HdrGameFacts g;
        g.running = I(a[6]);
        g.name = a[7];
        g.signal = static_cast<HdrSignal>(I(a[8]));
        g.signalGuessed = I(a[9]);
        g.madeBy = static_cast<HdrMadeBy>(I(a[10]));
        for (const auto& tool : L(a[11])) g.tools.insert(static_cast<HdrTool>(I(tool)));
        g.reshade = I(a[12]);
        g.rtxHdr = I(a[13]);
        g.autoHdrGlobal = I(a[14]);
        g.autoHdrForced = I(a[15]);
        Out o;
        o << HdrDisplaySummary(d) << HdrGameSummary(g) << HdrFixIdleText(g);
        for (const auto& note : HdrNotes(d, g)) o << note.warning << note.game << note.text;
        return o.text; }},
    {"mods", [](const Args& a) {
        const auto mods = ParseHdrModList(Narrow(a[0]), HdrModSource::Luma, a[1]);
        return ModsText(mods) + L" / " + ModsText(MatchHdrMods(mods, L(a[2]))); }},
    {"key", [](const Args& a) { return HdrModKey(a[0]); }},
    {"link", [](const Args& a) { Out o; o << IsAllowedModLink(a[0]) << IsDownloadLink(a[0]); return o.text; }},
    {"names", [](const Args& a) { Out o; for (const auto& name : HdrGameNamesFromPath(a[0])) o << name; return o.text; }},
    {"engine", [](const Args& a) { const auto engine = DetectGameEngine(a[0], L(a[1])); return std::to_wstring(static_cast<int>(engine)) + ModsText(EngineHdrMods(engine)); }},
    {"fit", [](const Args& a) { Out o; const double source = HdrFixSourceNits(I(a[0]), D(a[1])); o << source << HdrFixNeedsFit(source, D(a[2])); return o.text; }},
    {"stretch", [](const Args& a) { Out o; o << SdrHdrBudgetNits(I(a[0]), D(a[1]), D(a[2]), D(a[3])) << SdrHdrPeakFor(I(a[4]), I(a[5])); return o.text; }},
    {"preset", [](const Args& a) {
        GameRule rule;
        rule.hdrPeakNits = rule.sdrHdrPeakNits = 777;
        rule.hdrGamePeakNits = 888;
        rule.sdrHdrLimit = I(a[1]);
        return PresetText(ImportReShadePreset(Narrow(a[0])), rule); }},
    {"driver", [](const Args& a) {
        const auto reflex = static_cast<ReflexSupport>(I(a[7]));
        DriverPacingSituation s;
        s.settingOn = I(a[0]);
        s.flatlinePaces = I(a[1]);
        s.lowLatency = I(a[2]);
        s.nvidia = I(a[3]);
        s.game64 = I(a[4]);
        s.presentApi = static_cast<uint32_t>(I(a[5]));
        s.reflex = reflex;
        const auto* text = DriverPacingText(static_cast<DriverPacingState>(I(a[8])));
        Out o;
        o << DriverPacingFor(s.settingOn, s.lowLatency, D(a[6]), reflex) << DriverPacingOffered(s) << std::wstring(text ? text : L"");
        return o.text; }},
};

int main() { return Answer(kOps); }
