#include "linux/window.h"

#include "core/feedback.h"
#include "core/limiter_store.h"
#include "core/text_size.h"
#include "core/update.h"
#include "linux/profile.h"

#include <QClipboard>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMenu>
#include <QPalette>
#include <QStyleHints>
#include <QSysInfo>

#include <algorithm>
#include <cmath>

namespace flatline::linux_app {

namespace core = spikebuster::core;

namespace {

constexpr char kRepo[] = "EeK9X/Flatline";
constexpr char kKofi[] = "https://ko-fi.com/eek9x";
constexpr int kLowestCap = 30, kHighestCap = 240, kDefaultCap = 60;

QString Q(const std::string& text) { return QString::fromStdString(text); }

// "Today", "Yesterday" or "Dec 19".
QString Day(const QDate& day, const QDate& today) {
    if (day == today) return "Today";
    if (day == today.addDays(-1)) return "Yesterday";
    return QLocale(QLocale::English).toString(day, day.year() == today.year() ? "MMM d" : "MMM d, yyyy");
}

// "399 in 2880 s" as "48 min".
QString Length(const std::string& frames) {
    const int seconds = Q(frames).section(" in ", 1).section(' ', 0, 0).toInt();
    if (seconds < 60) return QString("%1 s").arg(seconds);
    if (seconds < 3600) return QString("%1 min").arg(seconds / 60);
    return QString("%1 h %2 min").arg(seconds / 3600).arg(seconds / 60 % 60);
}

// The number a row of a report starts with. Reports have a decimal point in every language.
double Number(const std::string& row) { return Q(row).section(' ', 0, 0).toDouble(); }

void SetKind(QLabel* label, const char* kind) {
    if (label->property("kind").toString() == kind) return;
    label->setProperty("kind", kind);
    label->setStyleSheet(" ");   // Makes Qt look the style up again.
    label->setStyleSheet("");
}

} // namespace

Window::Window(Host host) : m_host(std::move(host)) {
    setWindowTitle("Flatline " FLATLINE_LINUX_VERSION);
    setFocusPolicy(Qt::ClickFocus);
    setFocus();   // No control has the keyboard's outline until Tab is pressed.
    m_settings = LoadValues(SettingsFile());

    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    auto* tabs = new QWidget(this);
    auto* tabRow = new WrapLayout(tabs, WrapLayout::Fill::None, 4);
    for (const char* name : {"Overview", "Reports", "Settings"}) {
        auto* tab = Button(QString("tab%1").arg(name), name, tabs);
        tab->setProperty("kind", "tab");
        tab->setCheckable(true);
        tab->setAutoExclusive(true);
        const int index = static_cast<int>(m_tabs.size());
        connect(tab, &QPushButton::clicked, this, [this, index] { ShowTab(index); });
        tabRow->addWidget(tab);
        m_tabs.push_back(tab);
    }
    m_dot = new QWidget(m_tabs[2]);
    m_dot->setObjectName("dot");
    m_dot->setAttribute(Qt::WA_TransparentForMouseEvents);
    all->addWidget(tabs);
    m_onLook.push_back([tabRow] { const Look& l = TheLook(); tabRow->setContentsMargins(l.Px(14), l.Px(12), l.Px(14), 0); });
    BuildOverview();
    BuildReports();
    BuildSettings();
    for (auto* page : m_pages) all->addWidget(page);
    m_toast = Text("", "toast", this);
    m_toast->setObjectName("toast");
    m_toast->setAlignment(Qt::AlignCenter);
    m_toast->hide();

    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] { if (Setting("theme", "dark") == "system") ApplyLook(); });
    ApplyLook();
    ShowTab(0);
    ShowUpdate();
    Refresh();

    resize(sizeHint());
    m_tick.setInterval(500);
    connect(&m_tick, &QTimer::timeout, this, [this] { if (!isMinimized()) Refresh(); });
    m_saveCap.setSingleShot(true);
    m_saveCap.setInterval(150);    // A drag saves a few times a second, not at every step.
    connect(&m_saveCap, &QTimer::timeout, this, [this] { SaveCap(); });
}

// The window reads the game's numbers only while it is open.
void Window::showEvent(QShowEvent*) { m_tick.start(); }
void Window::hideEvent(QHideEvent*) {
    m_tick.stop();
    if (m_saveCap.isActive()) { m_saveCap.stop(); SaveCap(); }
}
void Window::resizeEvent(QResizeEvent*) {
    m_toast->move((width() - m_toast->width()) / 2, height() - m_toast->height() - 14);
}

std::string Window::Setting(const char* key, const char* fallback) const {
    const auto found = m_settings.find(key);
    return found == m_settings.end() ? fallback : found->second;
}
void Window::SetSetting(const char* key, const std::string& value) {
    m_settings[key] = value;
    if (!SaveValues(SettingsFile(), m_settings)) Toast("Couldn't save. Is Flatline in a folder you can write to?");
}

// ---- Building blocks -----------------------------------------------------------------------------------------------

QLabel* Window::Text(const QString& text, const char* kind, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setProperty("kind", kind);
    label->setWordWrap(true);
    label->setMinimumWidth(1);
    return label;
}
QPushButton* Window::Button(const QString& name, const QString& text, QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setFocusPolicy(Qt::TabFocus);
    button->setAutoDefault(false);
    return button;
}
QWidget* Window::Row(const QString& label, QWidget* control, double labelWidth, QWidget* parent) {
    auto* row = new QWidget(parent);
    auto* line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    auto* name = new QLabel(label, row);
    line->addWidget(name);
    line->addWidget(control, 1);
    control->setAccessibleName(label);
    m_onLook.push_back([line, name, labelWidth] { line->setSpacing(TheLook().Px(8)); name->setFixedWidth(TheLook().Px(labelWidth)); });
    return row;
}
QVBoxLayout* Window::AddPage() {
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* page = new QWidget(scroll);
    auto* column = new QVBoxLayout(page);
    m_onLook.push_back([column] { const int m = TheLook().Px(14); column->setContentsMargins(m, m, m, m); column->setSpacing(TheLook().Px(10)); });
    scroll->setWidget(page);
    m_pages.push_back(scroll);
    return column;
}

void Window::ApplyLook() {
    const auto theme = Setting("theme", "dark");
    auto* hints = QGuiApplication::styleHints();
    hints->setColorScheme(theme == "system" ? Qt::ColorScheme::Unknown : theme == "light" ? Qt::ColorScheme::Light : Qt::ColorScheme::Dark);
    const bool light = theme == "light" || (theme == "system" && hints->colorScheme() == Qt::ColorScheme::Light);
    const int stop = core::TextSizeStopFor(std::atoi(Setting("text-size", "100").c_str()));
    TheLook().Set(light, core::TextSizeAtStop(stop));
    QPalette palette;   // For the frame around the window where Qt draws it (GNOME).
    palette.setColor(QPalette::Window, TheLook().surface);
    palette.setColor(QPalette::WindowText, TheLook().text);
    QGuiApplication::setPalette(palette);
    setStyleSheet(TheLook().StyleSheet());
    for (const auto& apply : m_onLook) apply();
    setMinimumSize(std::clamp(TheLook().Px(280), 320, sizeHint().width()), 360);   // Larger text needs more room.
    const int dot = TheLook().Px(3) * 2;
    m_dot->setStyleSheet(QString("background: %1; border-radius: %2px;").arg(TheLook().accent.name()).arg(dot / 2));
    m_dot->setFixedSize(dot, dot);
    ShowReports();
    ShowNumbers();
}

void Window::ShowTab(int index) {
    for (size_t i = 0; i < m_pages.size(); ++i) m_pages[i]->setVisible(static_cast<int>(i) == index);
    m_tabs[static_cast<size_t>(index)]->setChecked(true);
    if (index == 1) {
        ReadReports();
        if (!m_reports.empty()) m_openReport = m_reports.front().file;
        ShowReports();
    }
}

void Window::Toast(const QString& text) {
    m_toast->setText(text);
    m_toast->setMaximumWidth(width() - 24);
    m_toast->setWordWrap(QFontMetrics(m_toast->font()).horizontalAdvance(text) > width() - 24 - TheLook().Px(28));
    m_toast->adjustSize();
    m_toast->move((width() - m_toast->width()) / 2, height() - m_toast->height() - 14);
    m_toast->show();
    m_toast->raise();
    QTimer::singleShot(2600, m_toast, [this, text] { if (m_toast->text() == text) m_toast->hide(); });
}
void Window::Copy(const QString& text, const QString& said) {
    QGuiApplication::clipboard()->setText(text);
    Toast(said);
}

QDialog* Window::Dialog(const QString& name) {
    auto* dialog = new QDialog(this, Qt::Dialog | Qt::FramelessWindowHint);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("dialog");
    dialog->setAccessibleName(name);
    dialog->setWindowTitle(name);
    dialog->setModal(true);
    auto* column = new QVBoxLayout(dialog);
    const int m = TheLook().Px(16);
    column->setContentsMargins(m, m, m, m);
    column->setSpacing(TheLook().Px(10));
    column->addWidget(Text(name, "bold", dialog));
    dialog->setFixedWidth(std::min(width() - 24, TheLook().Px(380)));
    return dialog;
}

// ---- Overview ------------------------------------------------------------------------------------------------------

QWidget* Window::BuildSteps(QWidget* parent) {
    auto* steps = new QWidget(parent);
    auto* column = new QVBoxLayout(steps);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(TheLook().Px(8));
    const QString line = Q(SteamLine(m_host.folder + "/flatline"));
    column->addWidget(Text("1. In Steam, right-click the game and choose Properties.", "", steps));
    column->addWidget(Text("2. Paste this line under Launch Options:", "", steps));
    // Folders have no spaces to wrap at, so the line may break after any slash.
    auto* shown = Text(QString(line).replace('/', QString("/") + QChar(0x200B)), "line", steps);
    shown->setTextFormat(Qt::PlainText);
    shown->setObjectName("steamLine");
    column->addWidget(shown);
    auto* copy = Button("copyLine", "Copy the line", steps);
    copy->setProperty("kind", "main");
    connect(copy, &QPushButton::clicked, copy, [this, copy, line] {
        Copy(line, "Copied. Paste it under Launch Options in Steam.");
        copy->setText("Copied");   // The note at the bottom may be behind a dialog.
        QTimer::singleShot(2600, copy, [copy] { copy->setText("Copy the line"); });
    });
    column->addWidget(copy, 0, Qt::AlignLeft);
    column->addWidget(Text("3. Start the game. It shows up here by itself.", "", steps));
    column->addWidget(Text("The line is the same for every game. Put it only in single-player games.", "note", steps));
    return steps;
}

void Window::BuildOverview() {
    auto* column = AddPage();
    auto* page = m_pages.back()->widget();

    m_first = new QWidget(page);
    m_first->setObjectName("firstGame");
    auto* first = new QVBoxLayout(m_first);
    first->setContentsMargins(0, 0, 0, 0);
    first->addWidget(Text("Add your first game", "bold", m_first));
    first->addWidget(BuildSteps(m_first));
    column->addWidget(m_first);

    m_shown = new QWidget(page);
    auto* shown = new QVBoxLayout(m_shown);
    shown->setContentsMargins(0, 0, 0, 0);
    m_onLook.push_back([shown] { shown->setSpacing(TheLook().Px(10)); });
    column->addWidget(m_shown);
    column->addStretch(1);

    auto* head = new QWidget(m_shown);
    auto* headRow = new WrapLayout(head, WrapLayout::Fill::Ends, 8);
    m_picker = new ArrowButton(false, head);
    m_picker->setObjectName("picker");
    connect(m_picker, &QPushButton::clicked, this, [this] { PickGame(); });
    headRow->addWidget(m_picker);
    auto* right = new QWidget(head);
    auto* rightRow = new QHBoxLayout(right);
    rightRow->setContentsMargins(0, 0, 0, 0);
    m_state = new QLabel(right);
    m_state->setObjectName("state");
    m_state->setProperty("kind", "muted");
    m_state->setTextFormat(Qt::RichText);
    rightRow->addWidget(m_state);
    auto* add = Button("addGame", "Add a game", right);
    connect(add, &QPushButton::clicked, this, [this] { AddGame(); });
    rightRow->addWidget(add);
    m_onLook.push_back([rightRow] { rightRow->setSpacing(TheLook().Px(10)); });
    headRow->addWidget(right);
    shown->addWidget(head);

    m_warning = new QWidget(m_shown);
    m_warning->setObjectName("warning");
    m_warning->setAttribute(Qt::WA_StyledBackground);
    auto* warning = new QVBoxLayout(m_warning);
    m_onLook.push_back([warning] { const Look& l = TheLook(); warning->setContentsMargins(l.Px(14), l.Px(10), l.Px(12), l.Px(10)); warning->setSpacing(l.Px(2)); });
    warning->addWidget(Text("Flatline stays out of this game", "bold", m_warning));
    m_warningText = Text("", "", m_warning);
    m_warningText->setObjectName("warningText");
    warning->addWidget(m_warningText);
    shown->addWidget(m_warning);

    m_controls = new QWidget(m_shown);
    auto* controls = new QVBoxLayout(m_controls);
    controls->setContentsMargins(0, 0, 0, 0);
    m_onLook.push_back([controls] { controls->setSpacing(TheLook().Px(10)); });
    shown->addWidget(m_controls);

    auto* tiles = new QWidget(m_controls);
    auto* tileRow = new WrapLayout(tiles, WrapLayout::Fill::Equal, 6);
    const std::pair<const char*, QLabel**> numbers[]{{"FPS", &m_fps}, {"1% LOW", &m_low}, {"FRAME TIME", &m_time}};
    for (const auto& [name, value] : numbers) {
        auto* tile = new QWidget(tiles);
        tile->setObjectName("panel");
        tile->setAttribute(Qt::WA_StyledBackground);
        auto* inside = new QVBoxLayout(tile);
        m_onLook.push_back([inside] { const Look& l = TheLook(); inside->setContentsMargins(l.Px(11), l.Px(8), l.Px(11), l.Px(8)); inside->setSpacing(0); });
        auto* title = new QLabel(name, tile);
        title->setProperty("kind", "note");
        inside->addWidget(title);
        *value = new QLabel(tile);
        (*value)->setProperty("kind", "number");
        (*value)->setAccessibleName(name);
        inside->addWidget(*value);
        tileRow->addWidget(tile);
        // The widest number it may show, so the tiles don't move while a game runs.
        m_onLook.push_back([label = *value] {
            QFont font = label->font();
            font.setPixelSize(TheLook().Px(20));
            font.setWeight(QFont::DemiBold);
            label->setMinimumWidth(QFontMetrics(font).horizontalAdvance("88.8 ms"));
        });
    }
    m_fps->setObjectName("fps");
    controls->addWidget(tiles);

    auto* panel = new QWidget(m_controls);
    panel->setObjectName("panel");
    panel->setAttribute(Qt::WA_StyledBackground);
    auto* graph = new QVBoxLayout(panel);
    m_onLook.push_back([graph] { const Look& l = TheLook(); graph->setContentsMargins(l.Px(11), l.Px(7), l.Px(11), l.Px(7)); graph->setSpacing(l.Px(4)); });
    auto* titles = new QWidget(panel);
    titles->setObjectName("clear");
    auto* titleRow = new WrapLayout(titles, WrapLayout::Fill::Ends, 8);
    for (auto** label : {&m_graphTitle, &m_target}) {
        *label = new QLabel(titles);
        (*label)->setProperty("kind", "note");
        titleRow->addWidget(*label);
    }
    graph->addWidget(titles);
    m_graph = new Graph(panel);
    m_graph->setObjectName("clear");
    m_graph->setAccessibleName("Frame time graph");
    graph->addWidget(m_graph);
    controls->addWidget(panel);

    m_limiterRow = new Segments("limiter", {"Off", "Recommended", "Manual"}, m_controls);
    m_limiterRow->chosen = [this](int choice) { SetLimiter(choice); };
    controls->addWidget(Row("Limiter", m_limiterRow, 70, m_controls));

    auto* cap = new QWidget(m_controls);
    auto* capRow = new QHBoxLayout(cap);
    capRow->setContentsMargins(0, 0, 0, 0);
    m_capSlider = new Slider("cap", cap);
    m_capSlider->setAccessibleName("Cap in frames per second");
    m_capSlider->setPageStep(10);
    connect(m_capSlider, &QSlider::valueChanged, this, [this](int fps) { SetCap(fps); });
    capRow->addWidget(m_capSlider, 1);
    m_capText = new QLabel(cap);
    m_capText->setObjectName("capText");
    m_capText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    capRow->addWidget(m_capText);
    m_onLook.push_back([this, capRow] { capRow->setSpacing(TheLook().Px(10)); m_capText->setMinimumWidth(TheLook().Px(56)); });
    controls->addWidget(Row("Cap", cap, 70, m_controls));

    m_status = Text("", "good", m_controls);
    m_status->setObjectName("status");
    controls->addWidget(m_status);
    m_hint = Text("", "note", m_controls);
    controls->addWidget(m_hint);
}

const KnownGame* Window::Game() const {
    for (const auto& game : m_games) if (game.name == m_game) return &game;
    return nullptr;
}

// True when the folder changed since the last time.
bool Window::ReadReports() {
    const auto changed = QFileInfo(Q(Data() + "/Reports")).lastModified().toMSecsSinceEpoch();
    if (changed == m_reportsChanged) return false;
    m_reportsChanged = changed;
    m_reports = Reports(Data());
    return true;
}

void Window::Refresh() {
    const auto last = m_live.game;
    m_live = ReadLive(Data(), 5);
    auto games = KnownGames(Data());
    const bool changed = games != m_games || last != m_live.game;
    m_games = std::move(games);
    // A game that starts is the one to show, until the user picks another.
    if (!m_live.game.empty() && m_live.game != last && !m_saveCap.isActive()) m_game = m_live.game;
    if (!Game()) m_game = m_games.empty() ? "" : m_games.front().name;
    if (ReadReports()) ShowReports();
    ReadCap();   // `flatline --game` can change it too.
    if (changed || !m_ready) ShowOverview();
    else ShowNumbers();
    m_ready = true;
}

void Window::ReadCap() {
    if (m_saveCap.isActive() || m_game.empty()) return;
    core::GameRule rule;
    LoadProfile(ProfilePath(Data(), m_game), rule);
    m_limiter = rule.mode == core::LimiterMode::Recommended ? 1 : rule.mode == core::LimiterMode::Manual ? 2 : 0;
    m_cap = rule.manualFps;
    // Recommended follows the screen.
    const int recommended = core::RecommendedCapFps(std::round(m_host.refreshHz()));
    if (m_limiter == 1 && recommended >= 10 && recommended != m_cap) { m_cap = recommended; SaveCap(); }
}

void Window::ShowOverview() {
    const auto* game = Game();
    m_first->setVisible(!game);
    m_shown->setVisible(game != nullptr);
    if (!game) return;
    m_picker->setText(Q(game->name));
    m_picker->setAccessibleName("Game: " + Q(game->name));
    m_picker->updateGeometry();
    const bool out = game->notChecked || !game->antiCheat.empty();
    m_warning->setVisible(out);
    m_controls->setVisible(!out);
    m_warningText->setText(game->antiCheat.empty() ?
                           "It couldn't find the game's folder, so it couldn't look for anti-cheat, and a limiter running inside a game with anti-cheat could get you banned. Use the frame limit in the game's own settings." :
                           "It uses " + Q(game->antiCheat) + ", and a limiter running inside the game could get you banned. Use the frame limit in the game's own settings.\n\n"
                           "Take Flatline's line out of this game's Launch Options in Steam. It does nothing here.");
    ShowNumbers();
}

void Window::ShowNumbers() {
    if (!Game() || !m_capSlider) return;
    const bool live = m_live.game == m_game;
    m_state->setText(QString("<span style=\"color:%1\">&#9679;</span> %2").arg((live ? TheLook().good : TheLook().off).name(), live ? "Live" : "Not running"));

    std::vector<float> frames;
    double fps = 0, low = 0;
    if (live) {
        frames = m_live.frameMs;
        double sum = 0;
        for (const float ms : frames) sum += static_cast<double>(ms);
        if (sum > 0) fps = 1000.0 * static_cast<double>(frames.size()) / sum;
        if (frames.size() >= 100) {   // The slowest 1% of them, on average.
            auto sorted = frames;
            std::sort(sorted.begin(), sorted.end(), std::greater<>());
            const size_t n = sorted.size() / 100;
            double slow = 0;
            for (size_t i = 0; i < n; ++i) slow += static_cast<double>(sorted[i]);
            low = 1000.0 * static_cast<double>(n) / slow;
        }
    } else {
        for (const auto& report : m_reports) {
            if (report.game != m_game) continue;
            frames = report.graph;
            fps = Number(report.Row("Average"));
            low = Number(report.Row("1% low"));
            break;
        }
    }
    const bool capped = m_limiter && m_cap > 0;
    m_fps->setText(fps > 0 ? QString::number(std::lround(fps)) : "–");
    m_low->setText(low > 0 ? QString::number(std::lround(low)) : "–");
    m_time->setText(fps > 0 ? QString::number(1000.0 / fps, 'f', 1) + " ms" : "–");
    m_graphTitle->setText(live ? "Frame time" : frames.empty() ? "Frame time: shows once the game runs" : "Frame time, last session");
    m_target->setText(capped ? "- - -  Target " + QString::number(1000.0 / m_cap, 'f', 1) + " ms" : "No target");
    m_graph->Set(std::move(frames), capped ? 1000.0 / m_cap : 0);

    m_limiterRow->SetChoice(m_limiter);
    {
        const QSignalBlocker quiet(m_capSlider);
        m_capSlider->setRange(kLowestCap, std::max({kHighestCap, m_cap, static_cast<int>(std::lround(m_host.refreshHz()))}));
        m_capSlider->setValue(m_cap > 0 ? m_cap : kDefaultCap);
    }
    m_capSlider->setEnabled(m_limiter != 0);
    m_capText->setText(capped ? QString("%1 fps").arg(m_cap) : "No cap");
    SetKind(m_status, capped ? "good" : "muted");
    m_status->setText(!capped ? "Not limited" : live ? QString("Capped at %1 fps").arg(m_cap) : QString("%1 fps the next time it starts").arg(m_cap));
    const int hz = static_cast<int>(std::lround(m_host.refreshHz()));
    m_hint->setText(hz > 0 ? QString("Recommended stays just under your %1 %2 Hz, so VRR keeps working.").arg(m_host.severalScreens ? "fastest screen's" : "screen's").arg(hz)
                           : "Recommended needs your screen's refresh rate, and Flatline couldn't read it.");
}

void Window::PickGame() {
    m_games = KnownGames(Data());
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName("games");
    const auto today = QDateTime::fromSecsSinceEpoch(m_host.now()).date();
    for (const auto& game : m_games) {
        const auto when = game.name == m_live.game ? QString("Playing now") : Day(QDateTime::fromSecsSinceEpoch(game.started).date(), today);
        // "&" would underline the next letter, and a tab puts the date at the right.
        connect(menu->addAction(Q(game.name).replace('&', "&&") + "\t" + when), &QAction::triggered, this, [this, name = game.name] {
            if (m_saveCap.isActive()) { m_saveCap.stop(); SaveCap(); }
            m_game = name;
            ReadCap();
            ShowOverview();
        });
    }
    m_picker->SetOpen(true);
    connect(menu, &QMenu::aboutToHide, this, [this] { m_picker->SetOpen(false); });
    menu->popup(m_picker->mapToGlobal(QPoint(0, m_picker->height())));
}

void Window::SetLimiter(int choice) {
    const int recommended = core::RecommendedCapFps(std::round(m_host.refreshHz()));
    if (choice == 1 && recommended < 10) { Toast("Flatline couldn't read your screen's refresh rate. Use Manual."); ShowNumbers(); return; }
    m_limiter = choice;
    if (choice == 1) m_cap = recommended;
    if (choice == 2 && m_cap <= 0) m_cap = recommended >= kLowestCap ? recommended : kDefaultCap;
    SaveCap();
    ShowNumbers();
}
void Window::SetCap(int fps) {   // Moving the slider means Manual.
    m_limiter = 2;
    m_cap = fps;
    if (!m_saveCap.isActive()) m_saveCap.start();
    ShowNumbers();
}
void Window::SaveCap() {
    if (m_game.empty()) return;
    const auto path = ProfilePath(Data(), m_game);
    core::GameRule rule;
    LoadProfile(path, rule);
    rule.mode = m_limiter == 1 ? core::LimiterMode::Recommended : m_limiter == 2 ? core::LimiterMode::Manual : core::LimiterMode::Off;
    rule.manualFps = m_cap;
    if (!SaveProfile(path, m_game, rule)) Toast("Couldn't save the cap. Is Flatline in a folder you can write to?");
}

void Window::AddGame() {
    auto* dialog = Dialog("Add a game");
    auto* column = static_cast<QVBoxLayout*>(dialog->layout());
    column->addWidget(BuildSteps(dialog));
    auto* close = Button("close", "Close", dialog);
    connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    column->addWidget(close, 0, Qt::AlignLeft);
    dialog->open();
}

// ---- Reports -------------------------------------------------------------------------------------------------------

void Window::BuildReports() {
    auto* column = AddPage();
    auto* page = m_pages.back()->widget();
    m_reportList = new QWidget(page);
    column->addWidget(m_reportList);
    auto* folder = Button("reportsFolder", "Open the reports folder", page);
    connect(folder, &QPushButton::clicked, this, [this] { m_host.open(QUrl::fromLocalFile(Q(Data() + "/Reports"))); });
    column->addWidget(folder, 0, Qt::AlignLeft);
    column->addWidget(Text("Times are when the game sent each frame. Flatline can't see on Linux when the screen showed it.", "note", page));
    column->addStretch(1);
}

void Window::ShowReports() {
    if (!m_reportList) return;
    const auto* focused = m_reportList->focusWidget();
    const QString focusedFile = focused && focused->hasFocus() ? focused->property("file").toString() : QString();
    qDeleteAll(m_reportList->findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
    delete m_reportList->layout();
    const Look& look = TheLook();
    auto* column = new QVBoxLayout(m_reportList);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(look.Px(6));
    if (m_reports.empty()) {
        column->addWidget(Text("No reports yet", "bold", m_reportList));
        column->addWidget(Text(Setting("reports", "on") == "off" ? "Reports are off. You can turn them on in Settings, under General." : "Flatline writes one each time you close a game.", "", m_reportList));
        return;
    }
    constexpr size_t kMost = 50;
    const auto today = QDateTime::fromSecsSinceEpoch(m_host.now()).date();
    for (size_t i = 0; i < std::min(m_reports.size(), kMost); ++i) {
        const auto& report = m_reports[i];
        const bool open = report.file == m_openReport;
        const auto when = QDateTime::fromString(Q(report.when), "yyyy-MM-dd HH.mm.ss");
        const QString date = when.isValid() ? Day(when.date(), today) + ", " + when.toString("HH:mm") : Q(report.when);
        auto* card = new QPushButton(m_reportList);
        card->setObjectName("report");
        card->setFocusPolicy(Qt::TabFocus);
        card->setAccessibleName(Q(report.game) + ", " + date);
        card->setStyleSheet("QPushButton { border-color: transparent; padding: 0; }");
        auto* grid = new QGridLayout(card);
        grid->setContentsMargins(look.Px(11), look.Px(8), look.Px(11), look.Px(8));
        grid->setVerticalSpacing(0);
        grid->setColumnStretch(0, 1);
        const QString average = QString::number(std::lround(Number(report.Row("Average")))) + " fps";
        const std::pair<QString, const char*> texts[]{{Q(report.game), "bold"}, {average, ""}, {date, "note"}, {Length(report.Row("Frames")), "note"}};
        for (int k = 0; k < 4; ++k) {
            auto* label = Text(texts[k].first, texts[k].second, card);
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(k == 0);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            grid->addWidget(label, k / 2, k % 2, k % 2 ? Qt::AlignRight : Qt::Alignment());
        }
        card->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);   // As high as a long name needs.
        connect(card, &QPushButton::clicked, this, [this, file = report.file, open] {
            m_openReport = open ? "" : file;
            QTimer::singleShot(0, this, [this] { ShowReports(); });   // The button that was clicked is one of those replaced.
        });
        column->addWidget(card);
        card->setProperty("file", Q(report.file));
        if (!focusedFile.isEmpty() && focusedFile == Q(report.file)) card->setFocus();
        if (!open) continue;

        auto* detail = new QWidget(m_reportList);
        detail->setObjectName("detail");
        auto* inside = new QVBoxLayout(detail);
        inside->setContentsMargins(look.Px(11), 0, look.Px(11), look.Px(10));
        inside->setSpacing(look.Px(6));
        if (report.graph.size() > 1) {
            inside->addWidget(Text("Frame time", "note", detail));
            auto* graph = new Graph(detail);
            graph->Set(report.graph, 0);
            graph->setAccessibleName("Frame time of the session");
            inside->addWidget(graph);
        }
        for (const auto& [name, value] : report.rows) {
            auto* line = new QWidget(detail);
            auto* ends = new WrapLayout(line, WrapLayout::Fill::Ends, 8);
            auto* label = new QLabel(Q(name), line);
            label->setProperty("kind", "muted");
            ends->addWidget(label);
            ends->addWidget(new QLabel(Q(value.substr(0, value.find(" ("))), line));
            inside->addWidget(line);
        }
        auto* copy = Button("copyReport", "Copy as text", detail);
        connect(copy, &QPushButton::clicked, this, [this, text = Q(report.text)] { Copy(text, "Copied."); });
        inside->addWidget(copy, 0, Qt::AlignLeft);
        column->addWidget(detail);
    }
    if (m_reports.size() > kMost) column->addWidget(Text(QString("The %1 older ones are in the folder.").arg(m_reports.size() - kMost), "note", m_reportList));
}

// ---- Settings ------------------------------------------------------------------------------------------------------

void Window::BuildSettings() {
    auto* column = AddPage();
    auto* page = m_pages.back()->widget();
    const auto section = [&](const QString& name, bool open) {
        auto* header = new ArrowButton(true, page);
        header->setObjectName("section" + name);
        header->setText(name);
        header->SetOpen(open);
        auto* body = new QWidget(page);
        body->setObjectName("body" + name);
        body->setVisible(open);
        auto* inside = new QVBoxLayout(body);
        m_onLook.push_back([inside] { const Look& l = TheLook(); inside->setContentsMargins(l.Px(3), l.Px(2), l.Px(3), l.Px(8)); inside->setSpacing(l.Px(10)); });
        connect(header, &QPushButton::clicked, this, [header, body] {
            body->setVisible(body->isHidden());
            header->SetOpen(!body->isHidden());
        });
        column->addWidget(header);
        column->addWidget(body);
        return inside;
    };

    auto* general = section("General", true);
    auto* body = general->parentWidget();
    auto* theme = new Segments("theme", {"Dark", "Light", "Match system"}, body);
    const auto now = Setting("theme", "dark");
    theme->SetChoice(now == "light" ? 1 : now == "system" ? 2 : 0);
    theme->chosen = [this](int choice) { SetSetting("theme", choice == 1 ? "light" : choice == 2 ? "system" : "dark"); ApplyLook(); };
    general->addWidget(Row("Theme", theme, 80, body));

    auto* size = new QWidget(body);
    auto* sizeRow = new QHBoxLayout(size);
    sizeRow->setContentsMargins(0, 0, 0, 0);
    auto* slider = new Slider("textSize", size);
    slider->setAccessibleName("Text size");
    slider->setRange(0, static_cast<int>(core::kTextSizeStops.size()) - 1);
    slider->setPageStep(1);
    slider->setValue(core::TextSizeStopFor(std::atoi(Setting("text-size", "100").c_str())));
    auto* percent = new QLabel(size);
    percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    connect(slider, &QSlider::valueChanged, this, [this, slider, percent](int stop) {
        SetSetting("text-size", std::to_string(core::TextSizeAtStop(stop)));
        // Growing under the pointer would move the slider away from it, so a drag applies when it ends.
        if (!slider->isSliderDown()) ApplyLook();
        percent->setText(QString("%1%").arg(core::TextSizeAtStop(stop)));
    });
    connect(slider, &QSlider::sliderReleased, this, [this] { ApplyLook(); });
    sizeRow->addWidget(slider, 1);
    sizeRow->addWidget(percent);
    m_onLook.push_back([sizeRow, percent] { sizeRow->setSpacing(TheLook().Px(10)); percent->setMinimumWidth(TheLook().Px(42)); percent->setText(QString("%1%").arg(TheLook().percent)); });
    general->addWidget(Row("Text size", size, 80, body));

    auto* reports = new CheckRow("Write a report when a game closes", "", body);
    reports->setObjectName("reports");
    reports->setChecked(Setting("reports", "on") != "off");
    connect(reports, &QAbstractButton::toggled, this, [this](bool on) { SetSetting("reports", on ? "on" : "off"); ShowReports(); });
    general->addWidget(reports);
    general->addWidget(Text("Everything Flatline saves is in the Data folder next to it.", "note", body));
    auto* remove = Button("remove", "Remove Flatline", body);
    connect(remove, &QPushButton::clicked, this, [this] { AskRemove(); });
    general->addWidget(remove, 0, Qt::AlignLeft);

    auto* about = section("About", false);
    body = about->parentWidget();
    about->addWidget(Text("Flatline " FLATLINE_LINUX_VERSION " for Linux", "", body));
    m_newVersion = Text("", "new", body);
    m_newVersion->setObjectName("newVersion");
    connect(m_newVersion, &QLabel::linkActivated, this, [this](const QString& link) { m_host.open(QUrl(link)); });
    about->addWidget(m_newVersion);
    auto* check = Button("check", "Check for updates", body);
    connect(check, &QPushButton::clicked, this, [this] { CheckForUpdates(true); });
    about->addWidget(check, 0, Qt::AlignLeft);
    m_updateText = Text("", "note", body);
    m_updateText->setObjectName("updateText");
    m_updateText->hide();
    about->addWidget(m_updateText);
    auto* startup = new CheckRow("Check at startup", "Asks GitHub once a day. Flatline never downloads or installs anything by itself.", body);
    startup->setObjectName("startup");
    startup->setChecked(Setting("check-at-startup", "on") != "off");
    connect(startup, &QAbstractButton::toggled, this, [this](bool on) { SetSetting("check-at-startup", on ? "on" : "off"); });
    about->addWidget(startup);
    auto* channel = new Segments("channel", {"Stable", "Experimental"}, body);
    const bool experimental = Setting("channel", "stable") == "experimental";
    channel->SetChoice(experimental ? 1 : 0);
    about->addWidget(Row("Update channel", channel, 110, body));
    auto* nothing = Text("No experimental features right now, so this channel gives you Stable.", "note", body);
    nothing->setVisible(experimental);
    channel->chosen = [this, nothing](int choice) { SetSetting("channel", choice ? "experimental" : "stable"); nothing->setVisible(choice == 1); };
    about->addWidget(nothing);
    about->addWidget(Text("Flatline runs without root and adds nothing to your system. Other than the update check, it stays offline.", "", body));
    const auto feedback = Q(core::FeedbackUrl(kRepo, FLATLINE_LINUX_VERSION " for Linux", false, QSysInfo::prettyProductName().toStdString()));
    auto* links = Text("", "", body);
    links->setObjectName("links");
    links->setFocusPolicy(Qt::TabFocus);
    links->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    connect(links, &QLabel::linkActivated, this, [this](const QString& link) { m_host.open(QUrl(link)); });
    m_onLook.push_back([links, feedback] {
        QString text;
        const std::pair<QString, QString> all[]{{kKofi, "Support me on Ko-fi"}, {feedback, "Send feedback"},
                                                {QString("https://github.com/%1").arg(kRepo), "Source code (GPL-3.0)"}};
        for (const auto& [url, name] : all) text += QString("%1<a href=\"%2\" style=\"color:%3\">%4</a>").arg(text.isEmpty() ? "" : "<br>", url, TheLook().accent.name(), name);
        links->setText(text);
    });
    about->addWidget(links);
    about->addWidget(Text(QString("The window is made with Qt %1 (LGPL-3.0). Its license and source are described in window/licenses.").arg(qVersion()), "note", body));
    column->addStretch(1);
    m_onLook.push_back([this] { ShowUpdate(); });
}

void Window::AskRemove() {
    auto* dialog = Dialog("Remove Flatline?");
    auto* column = static_cast<QVBoxLayout*>(dialog->layout());
    const auto games = KnownGames(Data());
    if (!games.empty()) {
        QStringList names;
        for (const auto& game : games) if (names.size() < 8) names << Q(game.name);
        const auto more = static_cast<qsizetype>(games.size()) - names.size();
        auto* warning = new QWidget(dialog);
        warning->setObjectName("warning");
        warning->setAttribute(Qt::WA_StyledBackground);
        auto* inside = new QVBoxLayout(warning);
        const Look& l = TheLook();
        inside->setContentsMargins(l.Px(14), l.Px(10), l.Px(12), l.Px(10));
        inside->setSpacing(l.Px(2));
        inside->addWidget(Text("Clear the Launch Options first", "bold", warning));
        auto* text = Text("These games won't start without Flatline while its line is still in Steam: " + names.join(", ") +
                          (more > 0 ? QString(" and %1 more.").arg(more) : QString(".")), "", warning);
        text->setObjectName("removeGames");
        text->setTextFormat(Qt::PlainText);
        inside->addWidget(text);
        column->addWidget(warning);
    }
    auto* keep = new CheckRow("Keep my caps and reports", "", dialog);
    keep->setObjectName("keep");
    const auto explain = [keep] { keep->SetNote(keep->isChecked() ? "Deletes the program and leaves the Data folder." : "Deletes the program, your caps, your reports and your settings."); };
    keep->setChecked(true);
    explain();
    connect(keep, &QAbstractButton::toggled, dialog, explain);
    column->addWidget(keep);
    auto* failed = Text("", "", dialog);
    failed->setObjectName("removeFailed");
    failed->hide();
    column->addWidget(failed);
    auto* buttons = new QWidget(dialog);
    auto* row = new WrapLayout(buttons, WrapLayout::Fill::None, 8);
    auto* remove = Button("removeNow", "Remove", buttons);
    remove->setProperty("kind", "main");
    auto* cancel = Button("cancel", "Cancel", buttons);
    row->addWidget(remove);
    row->addWidget(cancel);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::close);
    connect(remove, &QPushButton::clicked, dialog, [this, dialog, keep, failed] {
        m_saveCap.stop();
        const auto problem = RemoveFlatline(m_host.folder, keep->isChecked());
        if (!problem.empty()) { failed->setText(Q(problem)); failed->show(); dialog->adjustSize(); return; }
        m_removed = true;
        m_tick.stop();
        dialog->close();
        close();
    });
    column->addWidget(buttons);
    dialog->open();
}

// ---- Updates -------------------------------------------------------------------------------------------------------

void Window::ShowUpdate() {
    const auto known = Setting("new-version", "");
    const bool newer = !known.empty() && core::CompareVersions(known, FLATLINE_LINUX_VERSION) > 0;
    m_dot->setVisible(newer);
    m_dot->move(m_tabs[2]->sizeHint().width() - m_dot->width() - 3, 3);
    m_newVersion->setVisible(newer);
    if (newer) m_newVersion->setText(QString("Version %1 is out. <a href=\"https://github.com/%2/releases\" style=\"color:%3\">Get it on GitHub</a>").arg(Q(known).toHtmlEscaped(), kRepo, TheLook().accent.name()));
}

// GitHub's API first, and its plain address when the API's hourly limit is reached, as on Windows (core/update.h).
void Window::Fetch(const std::string& file, bool plain, std::function<void(int, QByteArray)> done) {
    const auto url = core::BuildsFileUrl(plain ? core::BuildsSource::Plain : core::BuildsSource::Api, Widen(kRepo), Widen(file));
    m_host.get(QUrl(Q(Narrow(url))), [this, file, plain, done](int status, const QByteArray& text) {
        if (!plain && core::GitHubLimited(static_cast<unsigned long>(status))) Fetch(file, true, done);
        else done(status, text);
    });
}

// At most one check a day, and none while a game runs.
void Window::AutoCheck() {
    if (!core::AutoCheckDue(Setting("check-at-startup", "on") != "off", std::atoll(Setting("last-check", "0").c_str()), m_host.now())) return;
    if (!ReadLive(Data(), 1).game.empty()) { QTimer::singleShot(core::kAutoCheckBusyRetryMs, this, [this] { AutoCheck(); }); return; }
    CheckForUpdates(false);
}

void Window::CheckForUpdates(bool byUser) {
    if (m_checking) return;
    m_checking = true;
    const auto say = [this, byUser](const QString& text) { if (byUser) { m_updateText->setText(text); m_updateText->show(); } };
    say("Checking...");
    Fetch("latest-linux.json", false, [this, say](int status, const QByteArray& text) {
        m_checking = false;
        if (status == 200 || status == 404) SetSetting("last-check", std::to_string(m_host.now()));
        if (status == 404) { say("There's no release for Linux yet."); return; }
        const auto version = QJsonDocument::fromJson(text).object().value("version").toString().toStdString();
        if (status != 200 || !core::ParseVersion(version)) { say(status == 0 ? "Couldn't reach GitHub. Try again later." : "GitHub gave an answer Flatline can't read. Try again later."); return; }
        SetSetting("new-version", version);
        ShowUpdate();
        say(core::CompareVersions(version, FLATLINE_LINUX_VERSION) > 0 ? "Version " + Q(version) + " is out." : "You have the latest version.");
    });
}

} // namespace flatline::linux_app
