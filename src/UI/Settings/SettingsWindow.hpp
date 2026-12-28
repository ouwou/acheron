#pragma once

#include <QtWidgets>

#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Core {
class Session;
}

namespace UI {

class StatusPage;

class SettingsWindow : public QWidget
{
    Q_OBJECT
public:
    explicit SettingsWindow(Core::Session *session, QWidget *parent = nullptr);

    void selectAccount(Core::Snowflake accountId);

#ifndef ACHERON_NO_VOICE
    void showVoicePage();
#endif

signals:
    void channelListModeChanged(bool classic);
    void channelListIndentChanged();
    void showAllTimestampsChanged(bool show);
    void closeToTrayChanged();
    void animateEmojiChanged(bool enabled);
    void animateStickersChanged(bool enabled);
    void gifSettingsChanged();
    void animationCacheLimitChanged(int megabytes);
    void animationSizeLimitChanged(int megabytes);
    void gamingModeSettingsChanged();

private:
    void setupUi();

    QListWidget *categoryList;
    QStackedWidget *pages;
    Core::Session *session;
    StatusPage *statusPage;
#ifndef ACHERON_NO_VOICE
    int voicePage = 0;
#endif
};

} // namespace UI
} // namespace Acheron
