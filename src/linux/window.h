// Flatline for Linux: the window. It reads and writes the Data folder (store.h) and never touches a game itself.
#pragma once

#include "linux/store.h"
#include "linux/widgets.h"

#include <QLabel>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

class QDialog;

namespace flatline::linux_app {

// What the window needs from outside, so a test can stand in for it.
struct Host {
    std::string folder;                                   // Flatline's own folder.
    std::function<double()> refreshHz;                    // Of the fastest screen. 0: unknown.
    bool severalScreens = false;                          // With different refresh rates.
    std::function<void(const QUrl&)> open;                // In the browser or file manager.
    // Gets a page from GitHub: the HTTP status (0: no answer) and the text.
    std::function<void(const QUrl&, std::function<void(int, QByteArray)>)> get;
    std::function<int64_t()> now;                         // Unix seconds.
};

class Window : public QWidget {
public:
    explicit Window(Host host);
    QSize sizeHint() const override { return {420, 560}; }
    bool Removed() const { return m_removed; }            // Flatline was deleted: the program ends.
    void Refresh();                                       // Reads the games and live numbers again.
    void ShowTab(int index);
    void AutoCheck();                                     // The once-a-day update check.

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    QVBoxLayout* AddPage();
    void BuildOverview();
    void BuildReports();
    void BuildSettings();
    QWidget* BuildSteps(QWidget* parent);
    QLabel* Text(const QString& text, const char* kind, QWidget* parent);
    QPushButton* Button(const QString& name, const QString& text, QWidget* parent);
    QWidget* Row(const QString& label, QWidget* control, double labelWidth, QWidget* parent);

    void ApplyLook();
    void ShowOverview();
    void ReadCap();
    bool ReadReports();
    void ShowNumbers();
    void ShowReports();
    void ShowUpdate();
    void PickGame();
    void SetLimiter(int choice);
    void SetCap(int fps);
    void SaveCap();
    void AddGame();
    void AskRemove();
    void Toast(const QString& text);
    void Copy(const QString& text, const QString& said);
    QDialog* Dialog(const QString& name);
    void Fetch(const std::string& file, bool plain, std::function<void(int, QByteArray)> done);
    void CheckForUpdates(bool byUser);
    std::string Setting(const char* key, const char* fallback) const;
    void SetSetting(const char* key, const std::string& value);
    const KnownGame* Game() const;
    std::string Data() const { return m_host.folder + "/Data"; }
    std::string SettingsFile() const { return Data() + "/settings.ini"; }

    Host m_host;
    Values m_settings;
    std::vector<std::function<void()>> m_onLook;          // Lengths that follow the text size.
    std::vector<QPushButton*> m_tabs;
    std::vector<QScrollArea*> m_pages;
    QTimer m_tick, m_saveCap;
    bool m_removed = false, m_ready = false;

    std::vector<KnownGame> m_games;
    std::string m_game;                                   // The one shown.
    int m_limiter = 0, m_cap = 0;                         // 0 off, 1 recommended, 2 manual.
    Live m_live;
    QWidget *m_first = nullptr, *m_shown = nullptr, *m_controls = nullptr, *m_warning = nullptr;
    ArrowButton* m_picker = nullptr;
    QLabel *m_state = nullptr, *m_warningText = nullptr, *m_status = nullptr, *m_hint = nullptr;
    QLabel *m_fps = nullptr, *m_low = nullptr, *m_time = nullptr, *m_graphTitle = nullptr, *m_target = nullptr, *m_capText = nullptr;
    Graph* m_graph = nullptr;
    Segments* m_limiterRow = nullptr;
    Slider* m_capSlider = nullptr;

    QWidget* m_reportList = nullptr;
    std::string m_openReport;
    std::vector<Report> m_reports;
    int64_t m_reportsChanged = -1;                        // When the folder last did.

    QLabel *m_newVersion = nullptr, *m_updateText = nullptr, *m_toast = nullptr;
    QWidget* m_dot = nullptr;
    bool m_checking = false;
};

} // namespace flatline::linux_app
