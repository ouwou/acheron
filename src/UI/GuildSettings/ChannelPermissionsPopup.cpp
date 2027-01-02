#include "ChannelPermissionsPopup.hpp"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

#include "Core/ClientInstance.hpp"
#include "Core/RoleHierarchy.hpp"
#include "Core/Theme/Manager.hpp"

#include "GuildRolesPage.hpp"
#include "GuildSettingsPage.hpp"

namespace Acheron {
namespace UI {

using Discord::ChannelType;
using Discord::Permission;
using Discord::PermissionOverwrite;

namespace {

constexpr int IdRole = Qt::UserRole;
constexpr int TypeRole = Qt::UserRole + 1;
constexpr int PopupWidth = 760;
constexpr int ListWidth = 210;
constexpr int ListHeight = 420;
constexpr int MembersShown = 50;
constexpr int MemberQueryLimit = 50;
constexpr int SearchDelayMs = 300;

enum ChannelKind {
    Text = 1 << 0,
    News = 1 << 1,
    Forum = 1 << 2,
    Voice = 1 << 3,
    Stage = 1 << 4,
    Category = 1 << 5,
    Any = Text | News | Forum | Voice | Stage | Category,
    WithThreads = Text | News | Forum | Category,
    Spoken = Voice | Stage | Category,
};

struct ChannelPermission
{
    Permission permission;
    int kinds;
};

// grouped and ordered as in the official client
constexpr ChannelPermission ChannelPermissions[] = {
    { Permission::VIEW_CHANNEL, Any },
    { Permission::MANAGE_CHANNELS, Any },
    { Permission::MANAGE_ROLES, Any },
    { Permission::MANAGE_WEBHOOKS, Any },
    { Permission::CREATE_INSTANT_INVITE, Any },
    { Permission::SEND_MESSAGES, Any },
    { Permission::SEND_MESSAGES_IN_THREADS, WithThreads },
    { Permission::CREATE_PUBLIC_THREADS, Text | News | Category },
    { Permission::CREATE_PRIVATE_THREADS, Text | Category },
    { Permission::EMBED_LINKS, Any },
    { Permission::ATTACH_FILES, Any },
    { Permission::ADD_REACTIONS, Any },
    { Permission::USE_EXTERNAL_EMOJIS, Any },
    { Permission::USE_EXTERNAL_STICKERS, Any },
    { Permission::MENTION_EVERYONE, Any },
    { Permission::MANAGE_MESSAGES, Any },
    { Permission::PIN_MESSAGES, Any },
    { Permission::BYPASS_SLOWMODE, Any },
    { Permission::MANAGE_THREADS, WithThreads },
    { Permission::READ_MESSAGE_HISTORY, Any },
    { Permission::SEND_TTS_MESSAGES, Any },
    { Permission::SEND_VOICE_MESSAGES, Any },
    { Permission::SEND_POLLS, Any },
    { Permission::CONNECT, Spoken },
    { Permission::SPEAK, Voice | Category },
    { Permission::STREAM, Spoken },
    { Permission::USE_SOUNDBOARD, Voice | Category },
    { Permission::USE_EXTERNAL_SOUNDS, Voice | Category },
    { Permission::USE_VAD, Voice | Category },
    { Permission::PRIORITY_SPEAKER, Voice | Category },
    { Permission::MUTE_MEMBERS, Spoken },
    { Permission::DEAFEN_MEMBERS, Voice | Category },
    { Permission::MOVE_MEMBERS, Spoken },
    { Permission::SET_VOICE_CHANNEL_STATUS, Voice | Category },
    { Permission::REQUEST_TO_SPEAK, Stage | Category },
    { Permission::USE_APPLICATION_COMMANDS, Any },
    { Permission::USE_EMBEDDED_ACTIVITIES, Any },
    { Permission::USE_EXTERNAL_APPS, Any },
    { Permission::CREATE_EVENTS, Spoken },
    { Permission::MANAGE_EVENTS, Spoken },
};

int kindOf(ChannelType type)
{
    switch (type) {
    case ChannelType::GUILD_NEWS:
        return News;
    case ChannelType::GUILD_FORUM:
    case ChannelType::GUILD_MEDIA:
        return Forum;
    case ChannelType::GUILD_VOICE:
        return Voice;
    case ChannelType::GUILD_STAGE_VOICE:
        return Stage;
    case ChannelType::GUILD_CATEGORY:
        return Category;
    default:
        return Text;
    }
}

bool sameTarget(const PermissionOverwrite &a, const PermissionOverwrite &b)
{
    return a.id.get() == b.id.get();
}

const PermissionOverwrite *findIn(const QList<PermissionOverwrite> &overwrites, const PermissionOverwrite &wanted)
{
    const auto it = std::find_if(overwrites.begin(), overwrites.end(), [&](const PermissionOverwrite &o) { return sameTarget(o, wanted); });
    return it != overwrites.end() ? &*it : nullptr;
}

PermissionOverwrite emptyFor(Core::Snowflake id, PermissionOverwrite::Type type)
{
    PermissionOverwrite overwrite;
    overwrite.id = id;
    overwrite.type = type;
    overwrite.allow = Discord::NO_PERMISSIONS;
    overwrite.deny = Discord::NO_PERMISSIONS;
    return overwrite;
}

void addTitle(QVBoxLayout *layout, const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    QFont font = label->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 2);
    label->setFont(font);
    layout->addWidget(label);
}

class AddTargetPopup : public BasePopup
{
public:
    AddTargetPopup(Core::ClientInstance *instance, Core::Snowflake guildId, QList<Core::Snowflake> present, std::function<void(const PermissionOverwrite &)> added, QWidget *parent)
        : BasePopup(parent), instance(instance), guildId(guildId), present(std::move(present))
    {
        setAttribute(Qt::WA_DeleteOnClose);
        auto *layout = new QVBoxLayout(getContainer());
        layout->setSpacing(10);
        layout->setContentsMargins(24, 24, 24, 24);
        addTitle(layout, tr("Add a role or member"), getContainer());

        search = new QLineEdit(getContainer());
        search->setPlaceholderText(tr("Search roles and members"));
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        list = new QListWidget(getContainer());
        list->setMinimumSize(320, 260);
        layout->addWidget(list);

        auto *buttons = new QDialogButtonBox(getContainer());
        buttons->addButton(QDialogButtonBox::Cancel);
        QPushButton *add = buttons->addButton(tr("Add"), QDialogButtonBox::AcceptRole);
        add->setDefault(true);
        add->setEnabled(false);
        layout->addWidget(buttons);

        connect(list, &QListWidget::currentItemChanged, add, [add](const QListWidgetItem *item) { add->setEnabled(item); });
        connect(list, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(this, &QDialog::accepted, this, [this, added = std::move(added)] {
            if (const QListWidgetItem *item = list->currentItem())
                added(emptyFor(Core::Snowflake(item->data(IdRole).toULongLong()), static_cast<PermissionOverwrite::Type>(item->data(TypeRole).toInt())));
        });

        // not every member is known until it's searched for
        auto *searchDelay = new QTimer(this);
        searchDelay->setSingleShot(true);
        searchDelay->setInterval(SearchDelayMs);
        connect(search, &QLineEdit::textChanged, this, [this, searchDelay] {
            refill();
            searchDelay->start();
        });
        connect(searchDelay, &QTimer::timeout, this, [this] {
            const QString query = search->text().trimmed();
            if (this->instance && !query.isEmpty())
                this->instance->discord()->queryGuildMembers(this->guildId, query, MemberQueryLimit);
        });
        connect(instance, &Core::ClientInstance::membersUpdated, this, [this](Core::Snowflake changedGuildId) {
            if (changedGuildId == this->guildId)
                refill();
        });
        refill();
        search->setFocus();
    }

private:
    void add(const QString &text, Core::Snowflake id, PermissionOverwrite::Type type, const QIcon &icon = {})
    {
        auto *item = new QListWidgetItem(icon, text, list);
        item->setData(IdRole, QVariant::fromValue<quint64>(id));
        item->setData(TypeRole, static_cast<int>(type));
    }

    void refill()
    {
        if (!instance)
            return;
        const QString query = search->text().trimmed();
        const quint64 current = list->currentItem() ? list->currentItem()->data(IdRole).toULongLong() : 0;
        list->clear();

        for (const Discord::Role &role : Core::RoleHierarchy::sorted(instance->getRolesForGuild(guildId), guildId)) {
            if (!present.contains(role.id.get()) && role.name->contains(query, Qt::CaseInsensitive))
                add(role.name.get(), role.id.get(), PermissionOverwrite::Type::Role, GuildSettingsPage::colorDot(role.hasColor() ? role.getColor() : palette().color(QPalette::PlaceholderText)));
        }

        QList<QPair<QString, Core::Snowflake>> members;
        for (const Discord::Member &member : instance->users()->getKnownMembers(guildId)) {
            if (!member.user.hasValue() || present.contains(member.user->id.get()))
                continue;
            const QString name = instance->users()->getDisplayName(member.user->id.get(), guildId);
            const QString username = member.user->username.get();
            if (name.contains(query, Qt::CaseInsensitive) || username.contains(query, Qt::CaseInsensitive))
                members.append({ name == username ? name : QStringLiteral("%1 (%2)").arg(name, username), member.user->id.get() });
        }
        std::sort(members.begin(), members.end(), [](const auto &a, const auto &b) { return a.first.localeAwareCompare(b.first) < 0; });
        for (const auto &[name, id] : members.mid(0, MembersShown))
            add(name, id, PermissionOverwrite::Type::Member);

        for (int row = 0; current != 0 && row < list->count(); row++) {
            if (list->item(row)->data(IdRole).toULongLong() == current)
                list->setCurrentRow(row);
        }
    }

    QPointer<Core::ClientInstance> instance;
    Core::Snowflake guildId;
    QList<Core::Snowflake> present;
    QLineEdit *search;
    QListWidget *list;
};

} // namespace

bool ChannelPermissionsPopup::canOpen(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    return instance && instance->permissions()->hasChannelPermission(instance->accountId(), channelId, Permission::MANAGE_CHANNELS | Permission::MANAGE_ROLES);
}

ChannelPermissionsPopup::ChannelPermissionsPopup(Core::ClientInstance *instance, const Discord::Channel &channel, QWidget *parent)
    : BasePopup(parent), instance(instance), channel(channel), guildId(channel.guildId.get())
{
    setAttribute(Qt::WA_DeleteOnClose);
    original = withEveryone(channel.permissionOverwrites.valueOr({}), guildId);
    draft = original;
    changeable = instance->permissions()->getChannelPermissions(instance->accountId(), channel.id.get());
    if (!instance->permissions()->hasGuildPermission(instance->accountId(), guildId, Permission::ADMINISTRATOR))
        changeable &= ~Discord::Permissions(Permission::MANAGE_ROLES);

    getContainer()->setMaximumWidth(PopupWidth);
    auto *layout = new QVBoxLayout(getContainer());
    layout->setSpacing(10);
    layout->setContentsMargins(24, 24, 24, 24);
    addTitle(layout, tr("Permissions of %1").arg(channel.name.get()), getContainer());

    auto *body = new QHBoxLayout();
    body->setSpacing(16);
    auto *left = new QVBoxLayout();
    targets = new QListWidget(getContainer());
    targets->setFixedWidth(ListWidth);
    targets->setMinimumHeight(ListHeight);
    left->addWidget(targets, 1);
    auto *targetButtons = new QHBoxLayout();
    auto *addButton = new QPushButton(tr("Add..."), getContainer());
    addButton->setAutoDefault(false);
    removeButton = new QPushButton(tr("Remove"), getContainer());
    removeButton->setAutoDefault(false);
    targetButtons->addWidget(addButton);
    targetButtons->addWidget(removeButton);
    left->addLayout(targetButtons);
    body->addLayout(left);

    auto *scroll = new QScrollArea(getContainer());
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    permissionList = new QWidget(scroll);
    auto *rows = new QVBoxLayout(permissionList);
    rows->setSpacing(2);
    rows->setContentsMargins(0, 0, 8, 0);
    addPermissionRows(rows);
    rows->addStretch(1);
    scroll->setWidget(permissionList);
    scroll->setMinimumWidth(permissionList->sizeHint().width() + 24);
    body->addWidget(scroll, 1);
    layout->addLayout(body, 1);

    auto *buttons = new QDialogButtonBox(getContainer());
    if (channel.parentId.hasValue() && channel.parentId->isValid()) {
        QPushButton *copy = buttons->addButton(tr("Copy from Category"), QDialogButtonBox::ActionRole);
        copy->setAutoDefault(false);
        copy->setToolTip(tr("Use the same permissions as the category this channel is in"));
        connect(copy, &QPushButton::clicked, this, &ChannelPermissionsPopup::copyFromCategory);
    }
    buttons->addButton(QDialogButtonBox::Cancel);
    buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole)->setDefault(true);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &ChannelPermissionsPopup::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(addButton, &QPushButton::clicked, this, &ChannelPermissionsPopup::addTarget);
    connect(removeButton, &QPushButton::clicked, this, &ChannelPermissionsPopup::removeTarget);
    connect(targets, &QListWidget::currentItemChanged, this, &ChannelPermissionsPopup::showTarget);

    QList<Core::Snowflake> unknown;
    for (const PermissionOverwrite &overwrite : std::as_const(draft)) {
        if (overwrite.type.get() == PermissionOverwrite::Type::Member && !instance->users()->getUser(overwrite.id.get()))
            unknown.append(overwrite.id.get());
    }
    if (!unknown.isEmpty()) {
        connect(instance, &Core::ClientInstance::membersUpdated, this, [this](Core::Snowflake changedGuildId) {
            const PermissionOverwrite *current = selected();
            if (changedGuildId == guildId && current)
                rebuildTargets(current->id.get());
        });
        instance->discord()->requestGuildMembers(guildId, unknown);
    }

    rebuildTargets(guildId);
}

QList<PermissionOverwrite> ChannelPermissionsPopup::withEveryone(QList<PermissionOverwrite> overwrites, Core::Snowflake guildId)
{
    const PermissionOverwrite everyone = emptyFor(guildId, PermissionOverwrite::Type::Role);
    if (!findIn(overwrites, everyone))
        overwrites.prepend(everyone);
    return overwrites;
}

void ChannelPermissionsPopup::addPermissionRows(QVBoxLayout *layout)
{
    const int kind = kindOf(channel.type.get());
    const auto guild = instance->getGuild(guildId);
    const bool community = guild && guild->hasFeature(QStringLiteral("COMMUNITY"));

    QString section, firstSection;
    for (const ChannelPermission &entry : ChannelPermissions) {
        if (!(entry.kinds & kind) || (entry.permission == Permission::REQUEST_TO_SPEAK && kind == Category && !community))
            continue;
        QString itsSection = GuildRolesPage::permissionSection(entry.permission);
        if (layout->count() == 0 || (section == tr("General") && itsSection == firstSection)) {
            firstSection = itsSection;
            itsSection = tr("General"); // not of the server here
        }
        if (itsSection != section) {
            section = itsSection;
            auto *label = new QLabel(section, permissionList);
            QFont font = label->font();
            font.setBold(true);
            label->setFont(font);
            label->setContentsMargins(0, layout->count() == 0 ? 0 : 12, 0, 4);
            layout->addWidget(label);
        }
        addPermissionRow(layout, entry.permission);
    }
}

void ChannelPermissionsPopup::addPermissionRow(QVBoxLayout *layout, Permission permission)
{
    QString title = GuildRolesPage::permissionTitle(permission);
    if (permission == Permission::VIEW_CHANNEL)
        title = tr("View Channel");
    else if (permission == Permission::MANAGE_CHANNELS)
        title = tr("Manage Channel");
    else if (permission == Permission::MANAGE_ROLES)
        title = tr("Manage Permissions");

    auto *row = new QHBoxLayout();
    row->setSpacing(0);
    auto *label = new QLabel(title, permissionList);
    row->addWidget(label, 1);
    row->addSpacing(12);

    struct Option
    {
        Choice choice;
        QString text;
        QString name;
    };
    const auto &theme = Core::Theme::Manager::instance();
    auto *group = new QButtonGroup(this);
    for (const Option &option : { Option{ Choice::Deny, QString(QChar(0x2715)), tr("Deny") }, Option{ Choice::Default, QStringLiteral("/"), tr("Default") }, Option{ Choice::Allow, QString(QChar(0x2713)), tr("Allow") } }) {
        auto *button = new QToolButton(permissionList);
        button->setText(option.text);
        button->setToolTip(option.name);
        button->setAccessibleName(QStringLiteral("%1: %2").arg(title, option.name));
        button->setCheckable(true);
        button->setFixedSize(30, 24);
        if (option.choice != Choice::Default) {
            const QColor color = theme.color(option.choice == Choice::Deny ? Core::Theme::Token::ChatError : Core::Theme::Token::StatusOnline);
            button->setStyleSheet(QStringLiteral("QToolButton:checked { background: %1; color: white; }").arg(color.name()));
        }
        group->addButton(button, static_cast<int>(option.choice));
        row->addWidget(button);
    }
    if (!changeable.testFlag(permission)) {
        for (QAbstractButton *button : group->buttons())
            button->setEnabled(false);
        label->setEnabled(false);
        label->setToolTip(tr("You can't change a permission that you don't have"));
    }
    connect(group, &QButtonGroup::idClicked, this, [this, permission](int choice) { choose(permission, static_cast<Choice>(choice)); });
    choices.insert(permission, group);
    layout->addLayout(row);
}

QString ChannelPermissionsPopup::nameOf(const PermissionOverwrite &overwrite) const
{
    if (!instance)
        return {};
    if (overwrite.type.get() == PermissionOverwrite::Type::Member)
        return instance->users()->getDisplayName(overwrite.id.get(), guildId);
    for (const Discord::Role &role : instance->getRolesForGuild(guildId)) {
        if (role.id.get() == overwrite.id.get())
            return role.name.get();
    }
    return tr("Deleted role");
}

void ChannelPermissionsPopup::rebuildTargets(Core::Snowflake selectedId)
{
    {
        QSignalBlocker blocker(targets);
        targets->clear();
        const QList<Discord::Role> roles = instance ? instance->getRolesForGuild(guildId) : QList<Discord::Role>();
        for (const PermissionOverwrite &overwrite : std::as_const(draft)) {
            auto *item = new QListWidgetItem(nameOf(overwrite), targets);
            item->setData(IdRole, QVariant::fromValue<quint64>(overwrite.id.get()));
            const auto role = std::find_if(roles.begin(), roles.end(), [&](const Discord::Role &r) { return r.id.get() == overwrite.id.get(); });
            if (role != roles.end())
                item->setIcon(GuildSettingsPage::colorDot(role->hasColor() ? role->getColor() : palette().color(QPalette::PlaceholderText)));
            if (overwrite.id.get() == selectedId)
                targets->setCurrentItem(item);
        }
        if (!targets->currentItem())
            targets->setCurrentRow(0);
    }
    showTarget(targets->currentItem());
}

PermissionOverwrite *ChannelPermissionsPopup::selected()
{
    const QListWidgetItem *item = targets->currentItem();
    const int row = item ? targets->row(item) : -1;
    return row >= 0 && row < draft.size() ? &draft[row] : nullptr;
}

void ChannelPermissionsPopup::showTarget(const QListWidgetItem *item)
{
    const PermissionOverwrite *overwrite = selected();
    removeButton->setEnabled(item && overwrite && overwrite->id.get() != guildId);
    if (!overwrite)
        return;
    for (auto it = choices.constBegin(); it != choices.constEnd(); ++it) {
        const Choice choice = overwrite->allow->testFlag(it.key()) ? Choice::Allow : overwrite->deny->testFlag(it.key()) ? Choice::Deny
                                                                                                                             : Choice::Default;
        it.value()->button(static_cast<int>(choice))->setChecked(true);
    }
}

void ChannelPermissionsPopup::choose(Permission permission, Choice choice)
{
    PermissionOverwrite *overwrite = selected();
    if (!overwrite)
        return;
    overwrite->allow = overwrite->allow.get() & ~Discord::Permissions(permission);
    overwrite->deny = overwrite->deny.get() & ~Discord::Permissions(permission);
    if (choice == Choice::Allow)
        overwrite->allow = overwrite->allow.get() | permission;
    else if (choice == Choice::Deny)
        overwrite->deny = overwrite->deny.get() | permission;
}

void ChannelPermissionsPopup::addTarget()
{
    if (!instance)
        return;
    QList<Core::Snowflake> present;
    for (const PermissionOverwrite &overwrite : std::as_const(draft))
        present.append(overwrite.id.get());
    auto *popup = new AddTargetPopup(
            instance, guildId, present, [this](const PermissionOverwrite &added) {
                draft.append(added);
                rebuildTargets(added.id.get());
            },
            this);
    popup->open();
}

void ChannelPermissionsPopup::removeTarget()
{
    const PermissionOverwrite *overwrite = selected();
    if (!overwrite || overwrite->id.get() == guildId)
        return;
    draft.removeAt(targets->currentRow());
    rebuildTargets(guildId);
}

void ChannelPermissionsPopup::copyFromCategory()
{
    const auto category = instance ? instance->getChannel(channel.parentId.get()) : std::nullopt;
    if (!category)
        return;
    draft = withEveryone(category->permissionOverwrites.valueOr({}), guildId);
    rebuildTargets(guildId);
}

void ChannelPermissionsPopup::save()
{
    const auto current = instance ? instance->getChannel(channel.id.get()) : std::nullopt;
    if (!current) {
        reject();
        return;
    }

    // only what was changed here, someone else may have changed the rest
    QList<PermissionOverwrite> result = current->permissionOverwrites.valueOr({});
    bool changed = false;
    for (const PermissionOverwrite &before : std::as_const(original)) {
        if (findIn(draft, before))
            continue;
        const auto removed = std::remove_if(result.begin(), result.end(), [&](const PermissionOverwrite &o) { return sameTarget(o, before); });
        changed |= removed != result.end();
        result.erase(removed, result.end());
    }
    for (const PermissionOverwrite &wanted : std::as_const(draft)) {
        const PermissionOverwrite *before = findIn(original, wanted);
        const PermissionOverwrite base = before ? *before : emptyFor(wanted.id.get(), wanted.type.get());
        const Discord::Permissions touched = (wanted.allow.get() ^ base.allow.get()) | (wanted.deny.get() ^ base.deny.get());
        if (before && touched == Discord::NO_PERMISSIONS)
            continue;
        changed = true;
        auto it = std::find_if(result.begin(), result.end(), [&](const PermissionOverwrite &o) { return sameTarget(o, wanted); });
        if (it == result.end())
            it = result.insert(result.end(), base);
        it->allow = (it->allow.get() & ~touched) | (wanted.allow.get() & touched);
        it->deny = (it->deny.get() & ~touched) | (wanted.deny.get() & touched);
    }

    if (changed) {
        Discord::ChannelEdit edit;
        edit.permissionOverwrites = result;
        instance->discord()->modifyChannel(channel.id.get(), edit, [parent = QPointer<QWidget>(parentWidget())](const Core::Result<void> &saved) {
            if (!saved.success() && parent)
                GuildSettingsPage::showError(parent, saved.error);
        });
    }
    accept();
}

} // namespace UI
} // namespace Acheron
