#include "App.hpp"
#include "UI/MainWindow.hpp"
#include "Storage/DatabaseManager.hpp"
#include "Core/Session.hpp"
#include "Core/Logging.hpp"
#include "Core/SingleInstance.hpp"
#include "Core/Theme/Manager.hpp"

#include <curl/curl.h>

#include <QtGlobal>
#include <QFontDatabase>
#include <QSettings>

#ifndef ACHERON_NO_VOICE
#include <dave/dave.h>
#include <dave/logger.h>
#endif

// potentially named after that river
// or the honkai star rail character
// who knows

void registerMetatypes()
{
    qRegisterMetaType<Acheron::Core::Snowflake>("Snowflake");

    QMetaType::registerConverter<Snowflake, QString>(
            [](const Snowflake &s) { return s.toString(); });
}

#ifndef ACHERON_NO_VOICE
static void DaveLogSink(discord::dave::LoggingSeverity severity, const char *file, int line, const std::string &message)
{
    switch (severity) {
    case discord::dave::LoggingSeverity::LS_ERROR:
        qCCritical(LogDave) << file << ":" << line << ": " << message.c_str();
        break;
    case discord::dave::LoggingSeverity::LS_WARNING:
        qCWarning(LogDave) << file << ":" << line << ": " << message.c_str();
        break;
    case discord::dave::LoggingSeverity::LS_INFO:
        qCInfo(LogDave) << file << ":" << line << ": " << message.c_str();
        break;
    case discord::dave::LoggingSeverity::LS_VERBOSE:
        qCDebug(LogDave) << file << ":" << line << ": " << message.c_str();
        break;
    case discord::dave::LoggingSeverity::LS_NONE:
        break;
    }
}
#endif

static void applyFontEngineSetting()
{
#ifdef Q_OS_WINDOWS
    if (qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        return;
    if (QSettings().value("general/font_engine", "directwrite").toString() == "freetype")
        qputenv("QT_QPA_PLATFORM", "windows:fontengine=freetype");
#endif
}

int main(int argc, char *argv[])
{
    using namespace Acheron;

    curl_global_init(CURL_GLOBAL_DEFAULT);

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif

    QApplication::setOrganizationName("ouwou");
    QApplication::setApplicationName("Acheron");
    applyFontEngineSetting();

    App app(argc, argv);
    app.setDesktopFileName("io.github.ouwou.acheron");

    // unless more are allowed, opening it again shows the one that's running
    Core::SingleInstance instance;
    if (QSettings().value("general/allow_multiple_instances", false).toBool())
        Storage::DatabaseManager::instance().setCacheShared(!instance.claim());
    else if (!instance.claimOrShowRunning())
        return 0;
    if (!Core::Theme::Manager::startsWithSystemStyle())
        app.setStyle("Fusion");

    Core::Theme::Manager::instance().load();
    Core::Theme::Manager::instance().apply();
    Core::Theme::Manager::instance().applyFonts();

    registerMetatypes();

    Acheron::Core::Logger::init();

#ifndef ACHERON_NO_VOICE
    discord::dave::SetLogSink(DaveLogSink);
#endif

    qCInfo(LogCore) << "Starting Acheron...";

#ifdef Q_OS_WINDOWS
    int emojiFontId = QFontDatabase::addApplicationFont(
            QCoreApplication::applicationDirPath() + "/fonts/TwemojiCOLRv0.ttf");
    if (emojiFontId != -1) {
        QStringList families = QFontDatabase::applicationFontFamilies(emojiFontId);
        qCInfo(LogCore) << "Loaded emoji font:" << families;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        if (!families.isEmpty())
            QFontDatabase::addApplicationEmojiFontFamily(families.first());
#endif
    } else {
        qCWarning(LogCore) << "Failed to load TwemojiCOLRv0.ttf";
    }
#endif

    if (!Storage::DatabaseManager::instance().init()) {
        QMessageBox::critical(nullptr, "Fatal error",
                              "Could not initialize the database. Acheron will now close.");
        return -1;
    }

    int exitCode = 0;

    {
        Core::Session session;
        UI::MainWindow window(&session);
        window.show();
        QObject::connect(&instance, &Core::SingleInstance::showRequested, &window, &UI::MainWindow::bringToFront);

        session.autoConnectAccounts();

        exitCode = app.exec();
    }

    Storage::DatabaseManager::instance().shutdown();

    curl_global_cleanup();

    Core::Logger::cleanup();

    return exitCode;
}
