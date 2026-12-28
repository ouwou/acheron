#include "SettingsWindow.hpp"

#include "AppearancePage.hpp"
#include "GeneralPage.hpp"
#include "StatusPage.hpp"

#ifndef ACHERON_NO_VOICE
#include "GamingPage.hpp"
#include "VoicePage.hpp"
#elif defined(ACHERON_HAVE_MINIAUDIO)
#include "AudioPage.hpp"
#endif
#ifdef ACHERON_HAVE_VIDEO
#include "VideoPage.hpp"
#endif

namespace Acheron {
namespace UI {

SettingsWindow::SettingsWindow(Core::Session *session, QWidget *parent)
    : QWidget(parent, Qt::Window), session(session)
{
    setWindowTitle(tr("Settings"));
    resize(550, 400);

    setupUi();
}

void SettingsWindow::setupUi()
{
    auto *mainLayout = new QHBoxLayout(this);

    categoryList = new QListWidget(this);
    categoryList->setFixedWidth(150);

    pages = new QStackedWidget(this);

    auto addPage = [this](const QString &name, QWidget *page) {
        categoryList->addItem(name);
        pages->addWidget(page);
    };

    auto *general = new GeneralPage(this);
    addPage(tr("General"), general);
    connect(general, &GeneralPage::closeToTrayChanged, this, &SettingsWindow::closeToTrayChanged);
    connect(general, &GeneralPage::animateEmojiChanged, this, &SettingsWindow::animateEmojiChanged);
    connect(general, &GeneralPage::animateStickersChanged, this, &SettingsWindow::animateStickersChanged);
    connect(general, &GeneralPage::gifSettingsChanged, this, &SettingsWindow::gifSettingsChanged);
    connect(general, &GeneralPage::animationCacheLimitChanged, this, &SettingsWindow::animationCacheLimitChanged);
    connect(general, &GeneralPage::animationSizeLimitChanged, this, &SettingsWindow::animationSizeLimitChanged);

    statusPage = new StatusPage(session, this);
    addPage(tr("Status"), statusPage);

    auto *appearance = new AppearancePage(this);
    addPage(tr("Appearance"), appearance);
    connect(appearance, &AppearancePage::channelListModeChanged, this, &SettingsWindow::channelListModeChanged);
    connect(appearance, &AppearancePage::channelListIndentChanged, this, &SettingsWindow::channelListIndentChanged);
    connect(appearance, &AppearancePage::showAllTimestampsChanged, this, &SettingsWindow::showAllTimestampsChanged);

#ifndef ACHERON_NO_VOICE
    voicePage = pages->count();
    addPage(tr("Voice"), new VoicePage(this));
    auto *gaming = new GamingPage(this);
    addPage(tr("Gaming Mode"), gaming);
    connect(gaming, &GamingPage::gamingModeSettingsChanged, this, &SettingsWindow::gamingModeSettingsChanged);
#elif defined(ACHERON_HAVE_MINIAUDIO)
    addPage(tr("Audio"), new AudioPage(this));
#endif
#ifdef ACHERON_HAVE_VIDEO
    addPage(tr("Video"), new VideoPage(this));
#endif

    categoryList->setCurrentRow(0);

    connect(categoryList, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);

    mainLayout->addWidget(categoryList);
    mainLayout->addWidget(pages, 1);
}

void SettingsWindow::selectAccount(Core::Snowflake accountId)
{
    statusPage->selectAccount(accountId);
}

#ifndef ACHERON_NO_VOICE
void SettingsWindow::showVoicePage()
{
    categoryList->setCurrentRow(voicePage);
}
#endif

} // namespace UI
} // namespace Acheron
