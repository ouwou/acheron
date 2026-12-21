#include "StatusPage.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Core/Presence/OwnStatus.hpp"
#include "Core/Session.hpp"

namespace Acheron {
namespace UI {

namespace {

constexpr int MaxOfficialPushDelayMinutes = 10;

QLabel *helpLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setForegroundRole(QPalette::PlaceholderText);
    return label;
}

QString pushDelayText(uint32_t seconds)
{
    if (seconds == 0)
        return StatusPage::tr("Right away");
    if (seconds % 60 != 0)
        return StatusPage::tr("%n second(s)", nullptr, int(seconds));
    return StatusPage::tr("%n minute(s)", nullptr, int(seconds / 60));
}

} // namespace

StatusPage::StatusPage(Core::Session *session, QWidget *parent) : QWidget(parent), session(session)
{
    auto *layout = new QVBoxLayout(this);

    auto *idleGroup = new QGroupBox(tr("Idle"), this);
    auto *idleLayout = new QVBoxLayout(idleGroup);
    auto *idleRow = new QHBoxLayout();
    QSettings settings;
    auto *idleCheck = new QCheckBox(tr("Show me as Idle after"), idleGroup);
    idleCheck->setChecked(settings.value(Core::Session::AutoIdleKey, true).toBool());
    auto *idleMinutes = new QSpinBox(idleGroup);
    idleMinutes->setRange(1, Core::Session::MaxIdleMinutes);
    idleMinutes->setValue(settings.value(Core::Session::AutoIdleMinutesKey, Core::Session::DefaultIdleMinutes).toInt());
    idleMinutes->setEnabled(idleCheck->isChecked());
    auto *idleUnit = new QLabel(tr("minutes without keyboard or mouse input"), idleGroup);
    idleUnit->setEnabled(idleCheck->isChecked());
    idleRow->addWidget(idleCheck);
    idleRow->addWidget(idleMinutes);
    idleRow->addWidget(idleUnit);
    idleRow->addStretch(1);
    idleLayout->addLayout(idleRow);
    idleLayout->addWidget(helpLabel(tr("Only changes Online, for every account. The official client always uses 10 minutes."), idleGroup));
    layout->addWidget(idleGroup);

    connect(idleCheck, &QCheckBox::toggled, this, [this, idleMinutes, idleUnit](bool checked) {
        QSettings().setValue(Core::Session::AutoIdleKey, checked);
        idleMinutes->setEnabled(checked);
        idleUnit->setEnabled(checked);
        this->session->pollIdle();
    });
    connect(idleMinutes, qOverload<int>(&QSpinBox::valueChanged), this, [this](int minutes) {
        QSettings().setValue(Core::Session::AutoIdleMinutesKey, minutes);
        this->session->pollIdle();
    });

    auto *pushGroup = new QGroupBox(tr("Mobile push notifications"), this);
    auto *pushLayout = new QVBoxLayout(pushGroup);
    auto *form = new QFormLayout();
    accountCombo = new QComboBox(pushGroup);
    pushDelayCombo = new QComboBox(pushGroup);
    form->addRow(tr("Account"), accountCombo);
    form->addRow(tr("Send to my phone after"), pushDelayCombo);
    pushLayout->addLayout(form);
    pushLayout->addWidget(helpLabel(tr("How long without input before Discord sends pushes to your phone instead. Saved to your Discord account, it's the official client's mobile push notification delay."), pushGroup));
    pushDelayError = new QLabel(pushGroup);
    pushDelayError->setWordWrap(true);
    pushDelayError->hide();
    pushLayout->addWidget(pushDelayError);
    layout->addWidget(pushGroup);
    layout->addStretch(1);

    connect(accountCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        pushDelayError->hide();
        refreshPushDelay();
    });
    connect(pushDelayCombo, qOverload<int>(&QComboBox::activated), this, &StatusPage::onPushDelayPicked);
    connect(session, &Core::Session::connectionStateChanged, this, &StatusPage::refreshAccounts);
    connect(session, &Core::Session::ready, this, &StatusPage::refreshAccounts);

    refreshAccounts();
}

void StatusPage::selectAccount(Core::Snowflake accountId)
{
    const int index = accountCombo->findData(QVariant::fromValue(quint64(accountId)));
    if (index >= 0)
        accountCombo->setCurrentIndex(index);
}

void StatusPage::showEvent(QShowEvent *event)
{
    refreshAccounts();
    QWidget::showEvent(event);
}

void StatusPage::refreshAccounts()
{
    const QVariant selected = accountCombo->currentData();
    {
        const QSignalBlocker blocker(accountCombo);
        accountCombo->clear();
        for (Core::ClientInstance *instance : session->getClients()) {
            if (!instance->ownStatus()->isLoaded())
                continue;
            const Core::AccountInfo &info = instance->accountInfo();
            accountCombo->addItem(info.displayName.isEmpty() ? info.username : info.displayName, QVariant::fromValue(quint64(instance->accountId())));
            connect(instance->ownStatus(), &Core::OwnStatus::changed, this, &StatusPage::refreshPushDelay, Qt::UniqueConnection);
            connect(instance->ownStatus(), &Core::OwnStatus::pushDelaySaveFailed, this, &StatusPage::showPushDelayError, Qt::UniqueConnection);
        }
        const int index = accountCombo->findData(selected);
        if (index >= 0)
            accountCombo->setCurrentIndex(index);
    }
    accountCombo->setEnabled(accountCombo->count() > 1);
    refreshPushDelay();
}

Core::OwnStatus *StatusPage::selectedOwnStatus() const
{
    const QVariant id = accountCombo->currentData();
    if (!id.isValid())
        return nullptr;
    Core::ClientInstance *instance = session->client(Core::Snowflake(id.value<quint64>()));
    return instance && instance->ownStatus()->isLoaded() ? instance->ownStatus() : nullptr;
}

void StatusPage::refreshPushDelay()
{
    if (pushDelayCombo->view()->isVisible())
        return;

    const QSignalBlocker blocker(pushDelayCombo);
    pushDelayCombo->clear();
    Core::OwnStatus *own = selectedOwnStatus();
    pushDelayCombo->setEnabled(own != nullptr);
    if (!own)
        return;

    for (int minutes = 1; minutes <= MaxOfficialPushDelayMinutes; minutes++)
        pushDelayCombo->addItem(pushDelayText(uint32_t(minutes * 60)), uint32_t(minutes * 60));

    const uint32_t current = own->pushDelaySeconds();
    int index = pushDelayCombo->findData(current);
    if (index < 0) {
        pushDelayCombo->insertItem(0, pushDelayText(current), current);
        index = 0;
    }
    pushDelayCombo->setCurrentIndex(index);
}

void StatusPage::onPushDelayPicked(int index)
{
    pushDelayError->hide();
    if (Core::OwnStatus *own = selectedOwnStatus())
        own->setPushDelay(pushDelayCombo->itemData(index).toUInt());
}

void StatusPage::showPushDelayError(const QString &error)
{
    pushDelayError->setText(tr("Couldn't save the push notification delay: %1").arg(error));
    pushDelayError->show();
}

} // namespace UI
} // namespace Acheron
