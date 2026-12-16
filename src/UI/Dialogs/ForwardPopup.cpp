#include "ForwardPopup.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace Acheron {
namespace UI {

static constexpr int ChannelIdRole = Qt::UserRole;
static constexpr int SearchTextRole = Qt::UserRole + 1;
static constexpr int GuildIdRole = Qt::UserRole + 2;

// the server filter's choices besides servers
static constexpr quint64 AllPlaces = ~quint64(0);
static constexpr quint64 DirectMessages = 0;

ForwardPopup::ForwardPopup(const QList<Destination> &destinations, const QList<Server> &servers, QWidget *parent)
    : BasePopup(parent)
{
    auto *layout = new QVBoxLayout(getContainer());
    layout->setSpacing(12);
    layout->setContentsMargins(24, 24, 24, 24);

    auto *titleLabel = new QLabel(tr("Forward To"), getContainer());
    QFont titleFont = titleLabel->font();
    titleFont.setBold(true);
    titleFont.setPointSize(titleFont.pointSize() + 2);
    titleLabel->setFont(titleFont);
    layout->addWidget(titleLabel);

    auto *hint = new QLabel(tr("Choose up to %1 places to send this message to.").arg(MaxDestinations), getContainer());
    hint->setWordWrap(true);
    layout->addWidget(hint);

    // narrows the list to one server, or to DMs; all of them until one is picked
    serverFilter = new QComboBox(getContainer());
    serverFilter->addItem(tr("All servers"), QVariant::fromValue(AllPlaces));
    const bool hasDms = std::any_of(destinations.begin(), destinations.end(), [](const Destination &d) { return !d.guildId.isValid(); });
    if (hasDms)
        serverFilter->addItem(tr("Direct Messages"), QVariant::fromValue(DirectMessages));
    for (const Server &server : servers)
        serverFilter->addItem(server.icon, server.name, QVariant::fromValue(quint64(server.id)));
    layout->addWidget(serverFilter);

    search = new QLineEdit(getContainer());
    search->setPlaceholderText(tr("Search"));
    search->setClearButtonEnabled(true);
    layout->addWidget(search);

    list = new QListWidget(getContainer());
    list->setMinimumSize(420, 320);
    list->setUniformItemSizes(true);
    for (const Destination &destination : destinations) {
        const QString text = destination.place.isEmpty() ? destination.name
                                                         : tr("%1  ·  %2").arg(destination.name, destination.place);
        auto *item = new QListWidgetItem(destination.icon, text, list);
        item->setData(ChannelIdRole, QVariant::fromValue(quint64(destination.channelId)));
        item->setData(SearchTextRole, text);
        item->setData(GuildIdRole, QVariant::fromValue(destination.guildId.isValid() ? quint64(destination.guildId) : DirectMessages));
        item->setFlags(Qt::ItemIsEnabled); // ticked by a click anywhere on the row, below
        item->setCheckState(Qt::Unchecked);
    }
    layout->addWidget(list);

    messageInput = new QLineEdit(getContainer());
    messageInput->setPlaceholderText(tr("Add an optional message..."));
    layout->addWidget(messageInput);

    auto *buttons = new QDialogButtonBox(getContainer());
    sendButton = buttons->addButton(tr("Send"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    sendButton->setEnabled(false);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(search, &QLineEdit::textChanged, this, &ForwardPopup::filter);
    connect(serverFilter, qOverload<int>(&QComboBox::currentIndexChanged), this, &ForwardPopup::filter);
    connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item->flags().testFlag(Qt::ItemIsEnabled))
            return;
        item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
        updateChoices();
    });

    search->setFocus();
}

QList<Core::Snowflake> ForwardPopup::chosenChannels() const
{
    QList<Core::Snowflake> chosen;
    for (int row = 0; row < list->count(); ++row) {
        const QListWidgetItem *item = list->item(row);
        if (item->checkState() == Qt::Checked)
            chosen.append(Core::Snowflake(item->data(ChannelIdRole).toULongLong()));
    }
    return chosen;
}

QString ForwardPopup::message() const
{
    return messageInput->text().trimmed();
}

void ForwardPopup::filter()
{
    const QString text = search->text();
    const quint64 place = serverFilter->currentData().toULongLong();
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem *item = list->item(row);
        const bool inPlace = place == AllPlaces || item->data(GuildIdRole).toULongLong() == place;
        const bool matches = item->data(SearchTextRole).toString().contains(text, Qt::CaseInsensitive);
        // chosen ones stay in sight while looking for the rest
        item->setHidden(item->checkState() != Qt::Checked && !(inPlace && matches));
    }
}

void ForwardPopup::updateChoices()
{
    const int chosen = int(chosenChannels().size());
    const bool full = chosen >= MaxDestinations;

    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem *item = list->item(row);
        const bool checked = item->checkState() == Qt::Checked;
        item->setFlags(full && !checked ? Qt::NoItemFlags : Qt::ItemIsEnabled);
    }
    sendButton->setEnabled(chosen > 0);
}

} // namespace UI
} // namespace Acheron
