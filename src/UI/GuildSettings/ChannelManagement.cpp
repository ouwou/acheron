#include "ChannelManagement.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include "Core/ClientInstance.hpp"
#include "UI/Dialogs/BasePopup.hpp"
#include "UI/Dialogs/ConfirmPopup.hpp"

#include "ChannelPermissionsPopup.hpp"
#include "GuildSettingsPage.hpp"

namespace Acheron {
namespace UI {
namespace ChannelManagement {

using Discord::ChannelType;
using Discord::Permission;

namespace {

// off by default, it's too easy to move something for everyone by accident
constexpr const char *DRAG_CHANNELS_KEY = "ui/drag_channels";

constexpr int NameMaxLength = 100;
constexpr int TopicMaxLength = 1024;
constexpr int ForumTopicMaxLength = 4096;
constexpr int VoiceMaxUsers = 99;
constexpr int StageMaxUsers = 10000;
constexpr int FieldWidth = 320;

QString tr(const char *text)
{
    return QCoreApplication::translate("ChannelManagement", text);
}

struct TypeChoice
{
    ChannelType type;
    const char *label;
    bool communityOnly;
};

constexpr TypeChoice TypeChoices[] = {
    { ChannelType::GUILD_TEXT, QT_TRANSLATE_NOOP("ChannelManagement", "Text"), false },
    { ChannelType::GUILD_VOICE, QT_TRANSLATE_NOOP("ChannelManagement", "Voice"), false },
    { ChannelType::GUILD_FORUM, QT_TRANSLATE_NOOP("ChannelManagement", "Forum"), true },
    { ChannelType::GUILD_NEWS, QT_TRANSLATE_NOOP("ChannelManagement", "Announcement"), true },
    { ChannelType::GUILD_STAGE_VOICE, QT_TRANSLATE_NOOP("ChannelManagement", "Stage"), true },
};

// as the official client
constexpr int SlowModeSeconds[] = { 0, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 21600 };

QString slowModeLabel(int seconds)
{
    if (seconds == 0)
        return tr("Off");
    if (seconds % 3600 == 0)
        return tr("%1h").arg(seconds / 3600);
    if (seconds % 60 == 0)
        return tr("%1m").arg(seconds / 60);
    return tr("%1s").arg(seconds);
}

class ChannelPopup : public BasePopup
{
public:
    ChannelPopup(const QString &title, const QString &confirmLabel, const QString &name, QWidget *parent) : BasePopup(parent)
    {
        setAttribute(Qt::WA_DeleteOnClose);

        auto *layout = new QVBoxLayout(getContainer());
        layout->setSpacing(10);
        layout->setContentsMargins(24, 24, 24, 24);

        auto *titleLabel = new QLabel(title, getContainer());
        titleLabel->setTextFormat(Qt::PlainText);
        titleLabel->setWordWrap(true);
        QFont titleFont = titleLabel->font();
        titleFont.setBold(true);
        titleFont.setPointSize(titleFont.pointSize() + 2);
        titleLabel->setFont(titleFont);
        layout->addWidget(titleLabel);

        form = new QFormLayout();
        layout->addLayout(form);

        nameEdit = new QLineEdit(name, getContainer());
        nameEdit->setMaxLength(NameMaxLength);
        nameEdit->setMinimumWidth(FieldWidth);

        buttons = new QDialogButtonBox(getContainer());
        buttons->addButton(QDialogButtonBox::Cancel);
        QPushButton *confirm = buttons->addButton(confirmLabel, QDialogButtonBox::AcceptRole);
        confirm->setDefault(true);
        const auto update = [this, confirm] { confirm->setEnabled(!this->name().isEmpty()); };
        connect(nameEdit, &QLineEdit::textChanged, confirm, update);
        update();
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        nameEdit->setFocus();
    }

    [[nodiscard]] QString name() const { return nameEdit->text().trimmed(); }

    void addNameRow() { form->addRow(tr("Name"), nameEdit); }

    template <typename Field>
    Field *addRow(const QString &label)
    {
        auto *field = new Field(getContainer());
        form->addRow(label, field);
        return field;
    }

    QPushButton *addButton(const QString &text)
    {
        QPushButton *button = buttons->addButton(text, QDialogButtonBox::ActionRole);
        button->setAutoDefault(false);
        return button;
    }

private:
    QDialogButtonBox *buttons;
    QFormLayout *form;
    QLineEdit *nameEdit;
};

Discord::Client::ActionCallback reportFailure(QWidget *parent)
{
    return [parent = QPointer<QWidget>(parent)](const Core::Result<void> &result) {
        if (!result.success() && parent)
            GuildSettingsPage::showError(parent, result.error);
    };
}

void createChannel(QWidget *parent, Core::ClientInstance *instance, Core::Snowflake guildId, Core::Snowflake categoryId)
{
    const auto guild = instance->getGuild(guildId);
    if (!guild)
        return;

    auto *popup = new ChannelPopup(tr("Create Channel"), tr("Create Channel"), {}, parent);
    auto *type = popup->addRow<QComboBox>(tr("Type"));
    const bool community = guild->hasFeature(QStringLiteral("COMMUNITY"));
    for (const TypeChoice &choice : TypeChoices) {
        if (community || !choice.communityOnly)
            type->addItem(tr(choice.label), static_cast<int>(choice.type));
    }
    popup->addNameRow();

    QObject::connect(popup, &QDialog::accepted, instance, [=] {
        Discord::ChannelEdit edit;
        edit.type = static_cast<ChannelType>(type->currentData().toInt());
        edit.name = popup->name();
        if (categoryId.isValid())
            edit.parentId = categoryId;
        instance->discord()->createGuildChannel(guildId, edit, reportFailure(parent));
    });
    popup->open();
}

void createCategory(QWidget *parent, Core::ClientInstance *instance, Core::Snowflake guildId)
{
    auto *popup = new ChannelPopup(tr("Create Category"), tr("Create Category"), {}, parent);
    popup->addNameRow();
    QObject::connect(popup, &QDialog::accepted, instance, [=] {
        Discord::ChannelEdit edit;
        edit.type = ChannelType::GUILD_CATEGORY;
        edit.name = popup->name();
        instance->discord()->createGuildChannel(guildId, edit, reportFailure(parent));
    });
    popup->open();
}

void editPermissions(QWidget *parent, Core::ClientInstance *instance, Core::Snowflake channelId)
{
    const auto channel = instance->getChannel(channelId);
    if (channel && ChannelPermissionsPopup::canOpen(instance, channelId))
        (new ChannelPermissionsPopup(instance, *channel, parent))->open();
}

void editChannel(QWidget *parent, Core::ClientInstance *instance, const Discord::Channel &channel, int userLimit)
{
    const ChannelType type = channel.type.get();
    const Core::Snowflake channelId = channel.id.get();
    const QString name = channel.name.get();
    const QString topic = channel.topic.hasValue() ? channel.topic.get() : QString();
    const int slowMode = channel.rateLimitPerUser.valueOr(0);

    auto *popup = new ChannelPopup(type == ChannelType::GUILD_CATEGORY ? tr("Edit Category") : tr("Edit Channel"), tr("Save"), name, parent);
    popup->addNameRow();

    QPlainTextEdit *topicEdit = nullptr;
    if (type == ChannelType::GUILD_TEXT || type == ChannelType::GUILD_NEWS || type == ChannelType::GUILD_FORUM) {
        const int maxLength = type == ChannelType::GUILD_FORUM ? ForumTopicMaxLength : TopicMaxLength;
        topicEdit = popup->addRow<QPlainTextEdit>(type == ChannelType::GUILD_FORUM ? tr("Guidelines") : tr("Topic"));
        topicEdit->setPlainText(topic);
        topicEdit->setTabChangesFocus(true);
        topicEdit->setFixedHeight(topicEdit->fontMetrics().lineSpacing() * 4 + 12);
        QObject::connect(topicEdit, &QPlainTextEdit::textChanged, topicEdit, [topicEdit, maxLength] {
            if (topicEdit->toPlainText().size() <= maxLength)
                return;
            topicEdit->setPlainText(topicEdit->toPlainText().left(maxLength));
            topicEdit->moveCursor(QTextCursor::End);
        });
    }

    QComboBox *slowModeCombo = nullptr;
    if (type == ChannelType::GUILD_TEXT || type == ChannelType::GUILD_FORUM) {
        slowModeCombo = popup->addRow<QComboBox>(tr("Slow Mode"));
        for (int seconds : SlowModeSeconds)
            slowModeCombo->addItem(slowModeLabel(seconds), seconds);
        // bots can set any other
        if (slowModeCombo->findData(slowMode) < 0)
            slowModeCombo->addItem(slowModeLabel(slowMode), slowMode);
        slowModeCombo->setCurrentIndex(slowModeCombo->findData(slowMode));
    }

    QSpinBox *userLimitSpin = nullptr;
    if (type == ChannelType::GUILD_VOICE || type == ChannelType::GUILD_STAGE_VOICE) {
        userLimitSpin = popup->addRow<QSpinBox>(tr("User Limit"));
        userLimitSpin->setRange(0, type == ChannelType::GUILD_VOICE ? VoiceMaxUsers : StageMaxUsers);
        userLimitSpin->setSpecialValueText(tr("No limit"));
        userLimitSpin->setValue(userLimit);
    }

    if (ChannelPermissionsPopup::canOpen(instance, channelId))
        QObject::connect(popup->addButton(tr("Permissions...")), &QPushButton::clicked, instance, [=] { editPermissions(popup, instance, channelId); });

    QObject::connect(popup, &QDialog::accepted, instance, [=] {
        // only what was changed, someone else may have changed the rest
        Discord::ChannelEdit edit;
        if (popup->name() != name)
            edit.name = popup->name();
        if (topicEdit && topicEdit->toPlainText() != topic)
            edit.topic = topicEdit->toPlainText();
        if (slowModeCombo && slowModeCombo->currentData().toInt() != slowMode)
            edit.rateLimitPerUser = slowModeCombo->currentData().toInt();
        if (userLimitSpin && userLimitSpin->value() != userLimit)
            edit.userLimit = userLimitSpin->value();
        if (!edit.isEmpty())
            instance->discord()->modifyChannel(channelId, edit, reportFailure(parent));
    });
    popup->open();
}

void deleteChannel(QWidget *parent, Core::ClientInstance *instance, const Discord::Channel &channel)
{
    const bool category = channel.type.get() == ChannelType::GUILD_CATEGORY;
    const Core::Snowflake channelId = channel.id.get();
    const QString name = QStringLiteral("<b>%1</b>").arg(channel.name.get().toHtmlEscaped());

    auto *popup = new ConfirmPopup(category ? tr("Delete Category") : tr("Delete Channel"),
                                   category ? tr("Are you sure you want to delete %1? The channels in it are kept. This can't be undone.").arg(name)
                                            : tr("Are you sure you want to delete %1? This can't be undone.").arg(name),
                                   category ? tr("Delete Category") : tr("Delete Channel"), parent);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(popup, &QDialog::accepted, instance, [=] {
        instance->discord()->deleteChannel(channelId, reportFailure(parent));
    });
    popup->open();
}

bool samePermissions(const QList<Discord::PermissionOverwrite> &a, const QList<Discord::PermissionOverwrite> &b)
{
    using Rights = QPair<quint64, quint64>;
    const auto byTarget = [](const QList<Discord::PermissionOverwrite> &overwrites) {
        QMap<quint64, Rights> rights;
        for (const Discord::PermissionOverwrite &overwrite : overwrites) {
            const Rights its(static_cast<quint64>(overwrite.allow.get()), static_cast<quint64>(overwrite.deny.get()));
            if (its != Rights(0, 0))
                rights.insert(overwrite.id.get(), its);
        }
        return rights;
    };
    return byTarget(a) == byTarget(b);
}

} // namespace

void addServerActions(QMenu *menu, QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake guildId)
{
    if (!instance || !instance->permissions()->hasGuildPermission(instance->accountId(), guildId, Permission::MANAGE_CHANNELS))
        return;
    menu->addSeparator();
    QObject::connect(menu->addAction(tr("Create Channel")), &QAction::triggered, instance, [=] { createChannel(dialogParent, instance, guildId, {}); });
    QObject::connect(menu->addAction(tr("Create Category")), &QAction::triggered, instance, [=] { createCategory(dialogParent, instance, guildId); });
    QAction *drag = menu->addAction(tr("Drag to Rearrange Channels"));
    drag->setCheckable(true);
    drag->setChecked(QSettings().value(DRAG_CHANNELS_KEY, false).toBool());
    QObject::connect(drag, &QAction::toggled, instance, [](bool on) { QSettings().setValue(DRAG_CHANNELS_KEY, on); });
}

bool canMove(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    if (!QSettings().value(DRAG_CHANNELS_KEY, false).toBool())
        return false;
    if (!instance || !instance->permissions()->hasChannelPermission(instance->accountId(), channelId, Permission::MANAGE_CHANNELS))
        return false;
    const auto channel = instance->getChannel(channelId);
    return channel && channel->guildId.hasValue() && instance->permissions()->hasGuildPermission(instance->accountId(), channel->guildId.get(), Permission::MANAGE_CHANNELS);
}

void move(QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake guildId, QList<Discord::ChannelPosition> positions)
{
    for (Discord::ChannelPosition &position : positions) {
        if (!position.newParentId || !position.newParentId->isValid())
            continue;
        const auto channel = instance->getChannel(position.id);
        const auto category = instance->getChannel(*position.newParentId);
        if (!channel || !category || samePermissions(channel->permissionOverwrites.valueOr({}), category->permissionOverwrites.valueOr({})))
            continue;

        QMessageBox box(QMessageBox::Question, tr("Move Channel"),
                        tr("The permissions of %1 aren't the same as those of %2. Which should it have there?").arg(channel->name.get(), category->name.get()), QMessageBox::Cancel, dialogParent);
        box.setTextFormat(Qt::PlainText);
        QPushButton *keep = box.addButton(tr("Keep Its Own"), QMessageBox::AcceptRole);
        QPushButton *take = box.addButton(tr("Use the Category's"), QMessageBox::AcceptRole);
        box.setDefaultButton(keep);
        const QPointer<Core::ClientInstance> stillThere(instance);
        box.exec();
        if (!stillThere || (box.clickedButton() != keep && box.clickedButton() != take))
            return;
        position.takeParentPermissions = box.clickedButton() == take;
    }
    if (!positions.isEmpty())
        instance->discord()->moveChannels(guildId, positions, reportFailure(dialogParent));
}

void addChannelActions(QMenu *menu, QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake channelId, int userLimit)
{
    if (!instance || !instance->permissions()->hasChannelPermission(instance->accountId(), channelId, Permission::MANAGE_CHANNELS))
        return;
    const auto channel = instance->getChannel(channelId);
    if (!channel || !channel->guildId.hasValue())
        return;

    const bool category = channel->type.get() == ChannelType::GUILD_CATEGORY;
    const Core::Snowflake guildId = channel->guildId.get();
    menu->addSeparator();
    if (category)
        QObject::connect(menu->addAction(tr("Create Channel")), &QAction::triggered, instance, [=] { createChannel(dialogParent, instance, guildId, channelId); });
    QObject::connect(menu->addAction(category ? tr("Edit Category") : tr("Edit Channel")), &QAction::triggered, instance, [=] { editChannel(dialogParent, instance, *channel, userLimit); });
    if (ChannelPermissionsPopup::canOpen(instance, channelId))
        QObject::connect(menu->addAction(tr("Edit Permissions")), &QAction::triggered, instance, [=] { editPermissions(dialogParent, instance, channelId); });
    QObject::connect(menu->addAction(category ? tr("Delete Category") : tr("Delete Channel")), &QAction::triggered, instance, [=] { deleteChannel(dialogParent, instance, *channel); });
}

} // namespace ChannelManagement
} // namespace UI
} // namespace Acheron
