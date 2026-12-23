// The window of Flatline for Linux, used as a person would: clicks, drags and typed keys on the real controls, with a
// made-up Data folder and a stand-in for GitHub. Usage: linux_window_test [<folder for pictures of each screen>]
#include "../check.h"

#include "core/text_size.h"
#include "linux/profile.h"
#include "linux/window.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStyleHints>

#include <clocale>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "fake_start.h"

using namespace flatline::linux_app;
namespace core = spikebuster::core;
namespace fs = std::filesystem;

namespace {

QString g_pictures;

struct App {
    std::string root, folder;
    int64_t now = time(nullptr);
    double hz = 144;
    std::vector<QUrl> opened, asked;
    std::function<std::pair<int, QByteArray>(const QUrl&)> github = [](const QUrl&) { return std::pair<int, QByteArray>{0, ""}; };
    std::unique_ptr<Window> window;

    App() {
        char name[] = "/tmp/flatline-window-XXXXXX";
        root = mkdtemp(name);
        folder = root + "/My Flatline";
        for (const char* file : {"/flatline", "/window/flatline-window", "/share/x"}) { fs::create_directories(fs::path(folder + file).parent_path()); std::ofstream(folder + file) << "x"; }
        std::ofstream(folder + "/window/files.txt") << "flatline\nwindow/flatline-window\nshare/x\n";
    }
    ~App() { window.reset(); fs::remove_all(root); }
    std::string Data() const { return folder + "/Data"; }
    void Games() {
        RememberGame(Data(), {"Arena.exe", now - 5 * 86400, "Easy Anti-Cheat"});
        RememberGame(Data(), {"Racer.exe", now - 86400, ""});
        RememberGame(Data(), {"Game.exe", now, ""});
        SaveCap("Game.exe", core::LimiterMode::Recommended, 138);
        SaveCap("Racer.exe", core::LimiterMode::Manual, 90);
    }
    void SaveCap(const std::string& game, core::LimiterMode mode, int fps) {
        core::GameRule rule;
        rule.mode = mode;
        rule.manualFps = fps;
        SaveProfile(ProfilePath(Data(), game), game, rule);
    }
    core::GameRule Rule(const std::string& game) { core::GameRule rule; LoadProfile(ProfilePath(Data(), game), rule); return rule; }
    void Report(const std::string& when, const std::string& game) {
        Session session;
        session.game = game;
        session.capFps = 138;
        session.paced = 9000;
        session.late = 37;
        int64_t t = 1;
        for (int i = 0; i < 9000; ++i) session.releasedNs.push_back(t += i % 2500 == 1200 ? 24'100'000 : 7'150'000 + (i * 7919 % 200) * 1000);
        fs::create_directories(Data() + "/Reports");
        std::ofstream(Data() + "/Reports/" + when + " " + game + ".txt") << SessionReport(session);
    }
    void Open() {
        Host host;
        host.folder = folder;
        host.refreshHz = [this] { return hz; };
        host.open = [this](const QUrl& url) { opened.push_back(url); };
        host.now = [this] { return now; };
        host.get = [this](const QUrl& url, auto done) { asked.push_back(url); const auto [status, text] = github(url); done(status, text); };
        window = std::make_unique<Window>(host);
        window->show();
        Settle();
    }
    static void Settle(int ms = 0) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
        QApplication::processEvents();
    }
    template <class T = QWidget> T* Find(const char* name) {
        T* found = nullptr;
        for (auto* w : QApplication::allWidgets()) if (auto* t = dynamic_cast<T*>(w); t && w->objectName() == name && w->isVisible()) found = t;
        if (!found) std::cerr << "    not on screen: " << name << "\n";
        CHECK(found != nullptr);
        return found;
    }
    // On screen right now. Hidden is an answer, not a failure.
    static bool Shown(const char* name) {
        for (auto* w : QApplication::allWidgets()) if (w->objectName() == name && w->isVisible()) return true;
        return false;
    }
    static void Mouse(QWidget* widget, QEvent::Type type, QPointF at) {
        QMouseEvent event(type, at, widget->mapToGlobal(at), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    }
    static void Click(QWidget* widget, QPointF at) {
        if (!widget) return;
        Mouse(widget, QEvent::MouseButtonPress, at);
        Mouse(widget, QEvent::MouseButtonRelease, at);
        Settle();
    }
    static void Click(QWidget* widget) { if (widget) Click(widget, QRectF(widget->rect()).center()); }
    void Click(const char* name) { Click(Find(name)); }
    void Pick(const char* segments, int index) {
        const auto buttons = Find(segments)->findChildren<QPushButton*>();
        Click(buttons[index]);
    }
    QString TextOf(const char* name) { auto* label = Find<QLabel>(name); return label ? label->text() : QString(); }
    void Picture(const QString& name) { if (!g_pictures.isEmpty()) window->grab().save(g_pictures + "/" + name + ".png"); }
};

// Text or a control that is cut off, or that sticks out of the page at the right.
QString CutOff(QWidget* page) {
    for (auto* w : page->findChildren<QWidget*>()) {
        if (!w->isVisible() || w->width() == 0) continue;
        const QString what = w->objectName() + " " + (dynamic_cast<QLabel*>(w) ? static_cast<QLabel*>(w)->text() : QString()).left(40);
        if (w->mapTo(page, QPoint(w->width(), 0)).x() > page->width()) return "sticks out: " + what;
        if (const auto* label = dynamic_cast<QLabel*>(w)) {
            const int need = label->wordWrap() ? label->heightForWidth(label->width()) : label->sizeHint().height();
            if (label->height() < need - 1 || (!label->wordWrap() && label->width() < label->sizeHint().width() - 1)) return "cut off: " + what;
        }
        if (const auto* button = dynamic_cast<QPushButton*>(w); button && !button->text().isEmpty() && w->objectName() != "picker" && button->width() < button->sizeHint().width() - 1) return "cut off: " + button->text();
        if (const auto* check = dynamic_cast<CheckRow*>(w); check && check->height() < check->heightForWidth(check->width())) return "cut off: " + check->text();
    }
    return {};
}

// A chosen tab or segment is bold, which is wider than its own size hint says.
QString BoldCutOff(const QWidget& window) {
    for (const auto* button : window.findChildren<QPushButton*>()) {
        const auto kind = button->property("kind").toString();
        if (!button->isVisible() || (kind != "tab" && kind != "segment")) continue;
        QFont bold = button->font();
        bold.setWeight(QFont::DemiBold);
        if (button->width() < QFontMetrics(bold).horizontalAdvance(button->text()) + 2 * TheLook().Px(kind == "tab" ? 10 : 7)) return "cut off when bold: " + button->text();
    }
    return {};
}

} // namespace

TEST(WindowFirstStartGivesTheLineForSteam) {
    App app;
    app.Open();
    CHECK(App::Shown("firstGame") && !App::Shown("picker"));
    CHECK(app.window->size() == QSize(420, 560));
    app.Click("copyLine");
    CHECK(QGuiApplication::clipboard()->text().toStdString() == "\"" + app.folder + "/flatline\" %command%");
    CHECK(App::Shown("toast"));
    app.Click("tabReports");
    CHECK(!App::Shown("report"));
    // A first game that starts replaces the steps.
    app.Click("tabOverview");
    app.Games();
    app.window->Refresh();
    App::Settle();
    CHECK(!App::Shown("firstGame"));
    CHECK(app.Find<ArrowButton>("picker")->text() == "Game.exe");
}

TEST(WindowLimiterIsSavedForTheGameShown) {
    App app;
    app.Games();
    app.Open();
    CHECK(app.TextOf("capText") == "138 fps");
    CHECK(app.TextOf("status") == "138 fps the next time it starts");
    app.Pick("limiter", 0);
    CHECK(app.Rule("Game.exe").mode == core::LimiterMode::Off);
    CHECK(app.TextOf("capText") == "No cap" && app.TextOf("status") == "Not limited");
    CHECK(!app.Find("cap")->isEnabled());
    app.hz = 120;
    app.Pick("limiter", 1);
    CHECK(app.Rule("Game.exe").mode == core::LimiterMode::Recommended && app.Rule("Game.exe").manualFps == 116);
    // Moving the slider means Manual. Its left end is the lowest cap.
    App::Click(app.Find("cap"), QPointF(1, 5));
    CHECK(app.Find<Segments>("limiter")->Choice() == 2);
    CHECK(app.TextOf("capText") == "30 fps");
    App::Settle(250);
    CHECK(app.Rule("Game.exe").mode == core::LimiterMode::Manual && app.Rule("Game.exe").manualFps == 30);
    CHECK(app.Rule("Racer.exe").manualFps == 90);
}

TEST(WindowFollowsACapChangedElsewhereAndANewScreen) {
    App app;
    app.Games();
    app.Open();
    app.hz = 60;   // Recommended stays under the screen that is there now.
    app.window->Refresh();
    CHECK(app.TextOf("capText") == "59 fps" && app.Rule("Game.exe").manualFps == 59);
    app.SaveCap("Game.exe", core::LimiterMode::Manual, 90);   // As `flatline --game Game.exe --cap 90` does.
    app.window->Refresh();
    CHECK(app.TextOf("capText") == "90 fps" && app.Find<Segments>("limiter")->Choice() == 2);
}

TEST(WindowShowsAReportThatComesLateAndItsDecimalsInAnyLanguage) {
    App app;
    app.Games();
    app.Open();
    CHECK(app.TextOf("fps") == "–");
    app.Report("2026-12-23 20.14.05", "Game.exe");   // Written by `flatline`, always with a decimal point.
    const std::string old = std::setlocale(LC_ALL, nullptr);
    if (!std::setlocale(LC_ALL, "de_DE.UTF-8")) std::cout << "    no German here: the decimals are checked with the system's own language\n";
    app.window->Refresh();
    CHECK(app.TextOf("fps") == "138");
    std::setlocale(LC_ALL, old.c_str());
}

TEST(WindowSaysWhenAGameCouldNotBeChecked) {
    App app;
    RememberGame(app.Data(), {"Game.exe", app.now, "", true});
    app.Open();
    CHECK(app.TextOf("warningText").contains("couldn't find the game's folder") && !App::Shown("limiter"));
}

TEST(WindowRecommendedWithoutARefreshRateChangesNothing) {
    App app;
    app.Games();
    app.hz = 0;
    app.Open();
    app.Pick("limiter", 0);
    app.Pick("limiter", 1);
    CHECK(app.Rule("Game.exe").mode == core::LimiterMode::Off);
    CHECK(app.Find<Segments>("limiter")->Choice() == 0);
}

TEST(WindowShowsACapAboveTheSlidersUsualEnd) {
    App app;
    app.Games();
    app.hz = 480;
    app.Open();
    app.Pick("limiter", 1);
    CHECK(app.TextOf("capText") == "416 fps");
    CHECK_EQ(app.Find<QSlider>("cap")->value(), 416);
}

TEST(WindowPicksAGameFromTheList) {
    App app;
    app.Games();
    app.Open();
    app.Click("picker");
    auto* menu = app.Find<QMenu>("games");
    CHECK_EQ(menu->actions().size(), 3);
    CHECK(menu->actions()[1]->text() == "Racer.exe\tYesterday");
    menu->actions()[1]->trigger();
    menu->close();
    App::Settle();
    CHECK(app.Find<ArrowButton>("picker")->text() == "Racer.exe" && app.TextOf("capText") == "90 fps");
    app.Click("picker");
    menu = app.Find<QMenu>("games");
    menu->actions()[2]->trigger();
    menu->close();
    App::Settle();
    CHECK(app.TextOf("warningText").contains("Easy Anti-Cheat"));
    CHECK(!App::Shown("limiter"));
}

TEST(WindowShowsTheRunningGame) {
    App app;
    app.Games();
    app.Open();
    const int lock = FakeStart(app.Data(), "Racer.exe", 400);
    App::Settle(700);   // The window looks twice a second.
    CHECK(app.Find<ArrowButton>("picker")->text() == "Racer.exe");
    CHECK(app.TextOf("state").contains("Live"));
    CHECK(app.TextOf("fps") == "100");
    CHECK(app.TextOf("status") == "Capped at 90 fps");
    close(lock);
    App::Settle(700);
    CHECK(app.TextOf("state").contains("Not running"));
}

TEST(WindowOpensAndCopiesAReport) {
    App app;
    app.Games();
    app.Report("2026-12-19 18.40.00", "Racer.exe");
    app.Report("2026-12-23 20.14.05", "Game.exe");
    app.Open();
    CHECK(app.TextOf("fps") == "138");   // Of the last session.
    app.Click("tabReports");
    CHECK(App::Shown("detail"));
    app.Click("copyReport");
    const auto text = QGuiApplication::clipboard()->text();
    CHECK(text.startsWith("Game.exe\n") && text.contains("Average") && !text.contains("equal parts"));
    app.Click(app.Find("detail")->parentWidget()->findChildren<QPushButton*>("report")[0]);
    CHECK(!App::Shown("detail"));
    app.Click("reportsFolder");
    CHECK(app.opened.size() == 1 && app.opened[0] == QUrl::fromLocalFile(QString::fromStdString(app.Data() + "/Reports")));
}

TEST(WindowSettingsAreKept) {
    App app;
    app.Open();
    app.Click("tabSettings");
    app.Pick("theme", 1);
    CHECK(TheLook().light);
    app.Click(app.Find("reports"), QPointF(8, 8));
    CHECK(LoadValues(app.Data() + "/settings.ini")["reports"] == "off");
    auto* slider = app.Find("textSize");
    App::Click(slider, QPointF(slider->width() - 1, 5));
    CHECK_EQ(TheLook().percent, 150);
    app.Open();
    CHECK(TheLook().light && TheLook().percent == 150);
    app.Click("tabSettings");
    CHECK(!app.Find<CheckRow>("reports")->isChecked());
    app.Pick("theme", 0);
    CHECK(!TheLook().light);
}

TEST(WindowTextSizeSnapsToItsFiveSizesOnAPlainLine) {
    App app;
    app.Open();
    app.Click("tabSettings");
    auto* slider = app.Find<Slider>("textSize");
    CHECK_EQ(slider->value(), 2);
    for (int stop = 0; stop < 5; ++stop) {
        App::Click(slider, QPointF(10 + (slider->width() - 20) * stop / 4.0, 5));
        CHECK_EQ(TheLook().percent, core::kTextSizeStops[static_cast<size_t>(stop)]);
    }
    slider->setValue(0);
    // No dots: beside the handle, every column of the slider looks like the next one.
    const auto picture = slider->grab().toImage();
    for (int x = 40; x + 2 < picture.width(); ++x)
        for (int y = 0; y < picture.height(); ++y) CHECK(picture.pixel(x, y) == picture.pixel(x + 1, y));
}

TEST(WindowUpdateCheckSaysWhatGitHubSaid) {
    App app;
    app.Open();
    app.Click("tabSettings");
    app.Click("sectionAbout");
    app.Click("check");
    CHECK(app.TextOf("updateText").contains("Couldn't reach GitHub"));
    app.github = [](const QUrl&) { return std::pair<int, QByteArray>{404, ""}; };
    app.Click("check");
    CHECK(app.TextOf("updateText").contains("no release for Linux yet"));
    CHECK(!App::Shown("newVersion") && !App::Shown("dot"));
    app.asked.clear();   // At GitHub's hourly limit the plain address answers.
    app.github = [](const QUrl& url) { return url.host() == "api.github.com" ? std::pair<int, QByteArray>{403, ""} : std::pair<int, QByteArray>{200, "{\"version\": \"99.1.2\"}"}; };
    app.Click("check");
    CHECK(app.asked.size() == 2 && app.asked[0].path().endsWith("/latest-linux.json"));
    CHECK(app.TextOf("newVersion").contains("99.1.2") && App::Shown("dot"));
    CHECK(app.TextOf("updateText") == "Version 99.1.2 is out.");
    app.github = [](const QUrl&) { return std::pair<int, QByteArray>{200, "{\"version\": \"0.1.0\"}"}; };
    app.Click("check");
    CHECK(app.TextOf("updateText") == "You have the latest version." && !App::Shown("dot"));
}

TEST(WindowChecksByItselfAtMostOnceADay) {
    App app;
    app.github = [](const QUrl&) { return std::pair<int, QByteArray>{404, ""}; };
    app.Open();
    app.window->AutoCheck();
    CHECK_EQ(app.asked.size(), size_t{1});
    app.now += 3600;
    app.window->AutoCheck();
    CHECK_EQ(app.asked.size(), size_t{1});
    app.now += 24 * 3600;
    app.window->AutoCheck();
    CHECK_EQ(app.asked.size(), size_t{2});
    app.Click("tabSettings");
    app.Click("sectionAbout");
    app.Click(app.Find("startup"), QPointF(8, 8));
    app.now += 48 * 3600;
    app.window->AutoCheck();
    CHECK_EQ(app.asked.size(), size_t{2});
}

TEST(WindowRemoveAsksFirstAndNamesTheGames) {
    App app;
    app.Games();
    app.Open();
    app.Click("tabSettings");
    app.Click("remove");
    CHECK(app.TextOf("removeGames").contains("Game.exe, Racer.exe, Arena.exe"));
    app.Click("cancel");
    CHECK(fs::exists(app.folder + "/flatline") && !app.window->Removed());
    app.Click("remove");
    app.Click("removeNow");
    CHECK(app.window->Removed() && !app.window->isVisible());
    CHECK(!fs::exists(app.folder + "/flatline") && !fs::exists(app.folder + "/window"));
    CHECK(fs::exists(app.Data() + "/Games"));   // "Keep my caps and reports" is on unless the user turns it off.
}

TEST(WindowNothingIsCutOffAtAnyTextSize) {
    for (const bool games : {false, true}) {
        App app;
        if (games) { app.Games(); app.Report("2026-12-23 20.14.05", "Game.exe"); app.Report("2026-12-19 18.40.00", "A game with quite a long name that goes on.exe"); }
        for (const char* theme : {"dark", "light"}) for (const int size : core::kTextSizeStops) for (const int width : {320, 420, 900}) {
            SaveValues(app.Data() + "/settings.ini", {{"theme", theme}, {"text-size", std::to_string(size)}, {"new-version", games ? "99.1.2" : ""}, {"channel", "experimental"}});
            app.Open();
            app.window->resize(width, 560);
            const auto pages = app.window->findChildren<QScrollArea*>();
            const char* names[]{"tabOverview", "tabReports", "tabSettings"};
            for (int i = 0; i < 3; ++i) {
                app.Click(names[i]);
                if (i == 2) app.Click("sectionAbout");
                App::Settle();
                const auto wrong = CutOff(pages[i]->widget()) + BoldCutOff(*app.window);
                if (!wrong.isEmpty()) std::cerr << "    " << names[i] << " " << theme << " " << size << "% width " << width << ": " << wrong.toStdString() << "\n";
                CHECK(wrong.isEmpty());
                const int wide = pages[i]->widget()->width() - pages[i]->viewport()->width();
                if (wide > 0) std::cerr << "    " << names[i] << " " << size << "% width " << width << ": " << wide << " too wide\n";
                CHECK(wide <= 0);
                if (width == 420) app.Picture(QString("%1-%2-%3-%4").arg(names[i] + 3, theme).arg(size).arg(games ? "games" : "first"));
            }
        }
    }
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    app.setQuitOnLastWindowClosed(false);
    if (argc > 1) { g_pictures = argv[1]; QDir().mkpath(g_pictures); }
    const char* only = std::getenv("FLATLINE_TEST_ONLY");
    for (const auto& test : sbtest::Registry()) {
        if (only && !std::string(test.name).starts_with(only)) continue;
        const int before = sbtest::FailureCount();
        test.body();
        std::cout << (sbtest::FailureCount() == before ? "ok: " : "FAIL: ") << test.name << std::endl;
    }
    return sbtest::FailureCount() ? 1 : 0;
}
