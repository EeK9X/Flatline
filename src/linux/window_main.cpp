// Flatline for Linux: the program behind the window (window/flatline-window). `flatline` without options starts it.
#include "core/update.h"
#include "linux/window.h"

#include <QApplication>
#include <QDesktopServices>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScreen>

#include <algorithm>
#include <ctime>
#include <filesystem>

using namespace flatline::linux_app;

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName("Flatline");
    app.setStyle("Fusion");   // The same on every desktop; the colors and sizes are Flatline's own.

    QNetworkAccessManager* network = nullptr;   // Made at the first update check: nothing goes online before.
    Host host;
    host.folder = std::filesystem::path(QFileInfo(app.applicationFilePath()).canonicalFilePath().toStdString()).parent_path().parent_path().string();
    // Which screen a game is on isn't known here. With two, it is nearly always the faster one.
    host.refreshHz = [] { double hz = 0; for (const auto* screen : QGuiApplication::screens()) hz = std::max(hz, screen->refreshRate()); return hz; };
    for (const auto* screen : QGuiApplication::screens()) host.severalScreens |= screen->refreshRate() < host.refreshHz() - 1;
    host.open = [](const QUrl& url) { QDesktopServices::openUrl(url); };
    host.now = [] { return static_cast<int64_t>(time(nullptr)); };
    host.get = [&](const QUrl& url, std::function<void(int, QByteArray)> done) {
        if (!network) network = new QNetworkAccessManager(&app);
        QNetworkRequest request(url);
        request.setTransferTimeout(15000);
        request.setRawHeader("User-Agent", "Flatline-update-check");
        request.setRawHeader("Accept", "application/vnd.github.raw+json");
        request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
        auto* reply = network->get(request);
        QObject::connect(reply, &QNetworkReply::finished, reply, [reply, done] {
            reply->deleteLater();
            done(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll());
        });
    };
    Window shown(std::move(host));
    shown.show();
    QTimer::singleShot(spikebuster::core::kAutoCheckDelayMs, &shown, [&shown] { shown.AutoCheck(); });
    return app.exec();
}
