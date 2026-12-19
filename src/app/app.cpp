#include "app/app.h"

#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QStyleFactory>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "app/mpris.h"
#include "app/window.h"

static void load_resources() { Q_INIT_RESOURCE(app); }  // not possible inside a namespace

namespace offbeat {
namespace {

constexpr const char* kHelp =
    "Usage: offbeat [options] [files or folders]\n"
    "\n"
    "An offline music player that picks songs from your own library.\n"
    "Plays MP3, FLAC, WAV and Ogg Vorbis. With ffmpeg installed also Opus, M4A and M4B (AAC, ALAC),\n"
    "WMA, APE, WavPack, AIFF, Musepack, TTA and DSF.\n"
    "\n"
    "Options:\n"
    "  --db FILE      use this library instead of the one in the data folder\n"
    "                 (also: the environment variable OFFBEAT_DB)\n"
    "  -h, --help     show this help\n"
    "  -v, --version  show the version\n"
    "\n"
    "If offbeat is already running, its window comes to the front and opens the files.\n";

int signal_pipe[2] = {-1, -1};

}  // namespace

void set_style() {
    load_resources();
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, colour::window);
    p.setColor(QPalette::Base, colour::window);
    p.setColor(QPalette::AlternateBase, colour::panel);
    p.setColor(QPalette::Button, colour::panel);
    p.setColor(QPalette::ToolTipBase, colour::line);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText, QPalette::BrightText}) p.setColor(role, colour::text);
    p.setColor(QPalette::PlaceholderText, colour::dim);
    p.setColor(QPalette::Highlight, colour::accent);
    p.setColor(QPalette::HighlightedText, colour::on_accent);
    p.setColor(QPalette::Link, colour::accent);
    QApplication::setPalette(p);
    QFile css(":/style.qss");
    if (css.open(QIODevice::ReadOnly)) qApp->setStyleSheet(QString::fromUtf8(css.readAll()));
}

int run(int argc, char** argv) {
    for (int i = 1; i < argc && std::strcmp(argv[i], "--") != 0; ++i) {  // before anything needs a display
        if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) return std::fputs(kHelp, stdout) < 0;
        if (!std::strcmp(argv[i], "--version") || !std::strcmp(argv[i], "-v")) return std::puts("offbeat " OFFBEAT_VERSION) < 0;
    }
    QApplication app(argc, argv);
    QApplication::setApplicationName("offbeat");
    QApplication::setApplicationVersion(OFFBEAT_VERSION);
    QApplication::setDesktopFileName("offbeat");
    QApplication::setWindowIcon(app_icon());

    std::string db = qgetenv("OFFBEAT_DB").toStdString();
    auto output = Player::Output::device;
    std::vector<std::string> files;  // raw bytes: a file name need not be UTF-8
    bool options = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (options && a == "--") {
            options = false;
        } else if (options && a == "--db" && i + 1 < argc) {
            db = argv[++i];
        } else if (options && a == "--no-sound") {  // hidden, for tests: songs are loaded but do not move on
            output = Player::Output::none;
        } else if (options && a.size() > 1 && a[0] == '-') {
            std::fprintf(stderr, "offbeat: unknown option %s, see offbeat --help\n", argv[i]);
            return 2;
        } else {
            files.push_back(a.starts_with("file://") ? from_uri(QString::fromStdString(a)) : std::filesystem::absolute(a).native());
        }
    }

    Instance instance;
    if (!instance.claim()) {
        QStringList uris;
        for (const auto& f : files) uris << to_uri(f);
        if (Instance::hand_over(uris)) return 0;
        std::fputs("offbeat: another offbeat is running but does not answer\n", stderr);
        return 1;
    }
    set_style();
    try {
        if (db.empty()) {
            const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/offbeat";
            QDir().mkpath(folder);
            db = QFile::encodeName(folder + "/offbeat.db").toStdString();
        }
        Window window(db, output);
        Mpris mpris(window.controller(), window.covers(), nullptr);
        mpris.volume = window.volume() / 100.0;
        const auto open = [&](const QStringList& uris) {
            std::vector<std::string> paths;
            for (const QString& u : uris)
                if (auto p = from_uri(u); !p.empty()) paths.push_back(std::move(p));
            if (!paths.empty()) window.open(paths);
        };
        QObject::connect(&window, &Window::volume_changed, &mpris, [&](int v) { mpris.set_volume(v / 100.0); });
        QObject::connect(&mpris, &Mpris::volume_requested, &window, [&](double v) { window.set_volume(qRound(std::clamp(v, 0.0, 1.0) * 100)); });
        QObject::connect(&mpris, &Mpris::raise_requested, &window, &Window::raise_window);
        QObject::connect(&mpris, &Mpris::play_anything, &window, &Window::play_anything);
        QObject::connect(&mpris, &Mpris::quit_requested, &window, &QWidget::close, Qt::QueuedConnection);
        QObject::connect(&mpris, &Mpris::open_requested, &window, open);
        QObject::connect(&instance, &Instance::opened, &window, [&](const QStringList& uris) {
            window.raise_window();
            open(uris);
        });

        // Ctrl+C or the end of the session: leave as if the window had been closed, so that the last play is recorded.
        std::unique_ptr<QSocketNotifier> stop;
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, signal_pipe) == 0) {
            stop = std::make_unique<QSocketNotifier>(signal_pipe[0], QSocketNotifier::Read);
            QObject::connect(stop.get(), &QSocketNotifier::activated, &app, &QCoreApplication::quit);
            for (const int s : {SIGINT, SIGTERM, SIGHUP}) ::signal(s, [](int) { [[maybe_unused]] const auto n = ::write(signal_pipe[1], "x", 1); });
        }
        window.show();
        if (!files.empty()) window.open(files);
        return QApplication::exec();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "offbeat: %s\n", e.what());
        QMessageBox::critical(nullptr, "offbeat", QString::fromUtf8(e.what()));
        return 1;
    }
}

}  // namespace offbeat
