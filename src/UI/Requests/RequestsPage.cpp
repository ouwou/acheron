#include "RequestsPage.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "Core/ClientInstance.hpp"
#include "Core/RelationshipManager.hpp"
#include "Core/UserManager.hpp"
#include "Discord/ApiError.hpp"
#include "Discord/Client.hpp"
#include "UI/Dialogs/ConfirmPopup.hpp"

namespace Acheron {
namespace UI {

RequestsPage::RequestsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 16, 24, 16);

    auto *title = new QLabel(tr("Requests"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.3);
    title->setFont(titleFont);
    layout->addWidget(title);

    status = new QLabel(this);
    status->setWordWrap(true);
    status->hide();
    layout->addWidget(status);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // rows fit the width; long names are elided
    auto *content = new QWidget(scroll);
    content->setMaximumWidth(640); // keep the buttons near the names on wide windows
    rows = new QVBoxLayout(content);
    rows->setSpacing(0);
    rows->setAlignment(Qt::AlignTop);
    rows->setContentsMargins(0, 8, 0, 0);
    scroll->setWidget(content);
    scroll->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->addWidget(scroll, 1);
}

void RequestsPage::setInstance(Core::ClientInstance *newInstance)
{
    for (const auto &c : connections)
        disconnect(c);
    connections.clear();
    instance = newInstance;
    status->hide();
    if (instance) {
        connections.append(connect(instance->relationships(), &Core::RelationshipManager::relationshipChanged, this, [this] {
            if (isVisible())
                rebuild();
        }));
        connections.append(connect(instance, &Core::ClientInstance::messageRequestsChanged, this, [this] {
            if (isVisible())
                rebuild();
        }));
    }
    if (isVisible())
        rebuild();
}

void RequestsPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    rebuild();
}

void RequestsPage::rebuild()
{
    while (QLayoutItem *item = rows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    if (!instance)
        return;

    auto *users = instance->users();
    auto *client = instance->discord();

    QList<Discord::Relationship> incoming, outgoing;
    for (const auto &rel : instance->relationships()->pendingRequests())
        (rel.type.get() == Discord::RelationshipType::INCOMING_REQUEST ? incoming : outgoing).append(rel);

    auto friendRows = [&](const QList<Discord::Relationship> &list, bool isIncoming) {
        for (const auto &rel : list) {
            const Core::Snowflake userId = rel.id.get();
            if (rel.user.hasValue())
                users->saveUser(rel.user.get());
            const QString name = users->getDisplayName(userId);
            const QString detail = rel.isSpamRequest.valueOr(false) ? tr("Possible spam") : QString();
            QList<QPair<QString, std::function<void()>>> actions;
            if (isIncoming) {
                actions.append({ tr("Accept"), [this, userId] { acceptFriendRequest(userId, false); } });
            }
            actions.append({ isIncoming ? tr("Ignore") : tr("Cancel"), [this, client, userId] {
                                runAction(tr("remove the friend request"), [client, userId](auto done) {
                                    client->removeRelationship(userId, [done](const auto &r) { done(r.success(), r.error); });
                                });
                            } });
            addRow(name, detail, actions);
        }
    };

    if (!incoming.isEmpty()) {
        addSection(tr("Incoming friend requests"));
        friendRows(incoming, true);
    }
    if (!outgoing.isEmpty()) {
        addSection(tr("Sent friend requests"));
        friendRows(outgoing, false);
    }

    const QList<Core::Snowflake> requests = instance->messageRequestChannels();
    if (!requests.isEmpty()) {
        addSection(tr("Message requests"));
        for (Core::Snowflake channelId : requests) {
            QString name;
            if (auto channel = instance->getChannel(channelId)) {
                name = channel->name.valueOr();
                if (name.isEmpty() && channel->recipientIds.hasValue() && !channel->recipientIds->isEmpty())
                    name = users->getDisplayName(channel->recipientIds->first());
            }
            if (name.isEmpty())
                name = tr("Unknown user");

            addRow(name, QString(),
                   { { tr("View"), [this, channelId] { emit openChannelRequested(channelId); } },
                     { tr("Accept"), [this, client, channelId] {
                          runAction(tr("accept the message request"), [client, channelId](auto done) {
                              client->acceptMessageRequest(channelId, [done](const auto &r) { done(r.success(), r.error); });
                          });
                      } },
                     { tr("Ignore"), [this, client, channelId] {
                          runAction(tr("ignore the message request"), [client, channelId](auto done) {
                              client->rejectMessageRequest(channelId, [done](const auto &r) { done(r.success(), r.error); });
                          });
                      } } });
        }
    }

    if (rows->count() == 0) { // isEmpty() leaves out what isn't shown yet
        auto *empty = new QLabel(tr("No pending requests."));
        empty->setAlignment(Qt::AlignCenter);
        empty->setEnabled(false);
        rows->addWidget(empty);
    }
}


void RequestsPage::addSection(const QString &title)
{
    auto *label = new QLabel(title.toUpper());
    QFont font = label->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 0.85);
    label->setFont(font);
    label->setContentsMargins(0, rows->count() == 0 ? 0 : 10, 0, 2);
    rows->addWidget(label);
}

void RequestsPage::addRow(const QString &name, const QString &detail, const QList<QPair<QString, std::function<void()>>> &actions)
{
    // a row per request: the name in bold, any note (e.g. possible spam) under it in
    // a muted colour, and the buttons centred on the right
    auto *row = new QFrame;
    row->setObjectName("requestRow");
    row->setStyleSheet(QStringLiteral("#requestRow { border-bottom: 1px solid rgba(128, 128, 128, 0.2); }"));
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(4, 8, 4, 8);
    layout->setSpacing(12);

    auto *text = new QVBoxLayout;
    text->setSpacing(2);
    auto *nameLabel = new QLabel(row);
    nameLabel->setTextFormat(Qt::PlainText);
    QFont bold = nameLabel->font();
    bold.setBold(true);
    nameLabel->setFont(bold);
    nameLabel->setText(QFontMetrics(bold).elidedText(name, Qt::ElideRight, 260));
    nameLabel->setToolTip(name);
    text->addWidget(nameLabel);
    if (!detail.isEmpty()) {
        auto *detailLabel = new QLabel(detail, row);
        detailLabel->setTextFormat(Qt::PlainText);
        detailLabel->setWordWrap(true);
        QPalette pal = detailLabel->palette();
        pal.setColor(QPalette::WindowText, pal.color(QPalette::PlaceholderText));
        detailLabel->setPalette(pal);
        text->addWidget(detailLabel);
    }
    layout->addLayout(text, 1);
    for (const auto &[text, action] : actions) {
        auto *button = new QPushButton(text, row);
        if (text == tr("View"))
            button->setToolTip(tr("Open the conversation in a new tab"));
        connect(button, &QPushButton::clicked, this, action);
        layout->addWidget(button, 0, Qt::AlignVCenter);
    }
    rows->addWidget(row);
}

void RequestsPage::acceptFriendRequest(Core::Snowflake userId, bool confirmedStranger)
{
    if (!instance)
        return;
    runAction(tr("accept the friend request"), [this, userId, confirmedStranger](auto done) {
        instance->discord()->acceptFriendRequest(userId, confirmedStranger, [self = QPointer<RequestsPage>(this), userId, confirmedStranger, done](const Core::Result<void> &result) {
            if (!self || confirmedStranger || result.code != Discord::ApiError::StrangerNotConfirmed) {
                done(result.success(), result.error);
                return;
            }
            self->confirmStranger(userId);
        });
    });
}

void RequestsPage::confirmStranger(Core::Snowflake userId)
{
    if (!instance)
        return;
    const QString name = instance->users()->getDisplayName(userId).toHtmlEscaped();
    auto *popup = new ConfirmPopup(tr("Accept Friend Request"), tr("You and <b>%1</b> have no friends or small servers in common. Only accept if you know them.").arg(name), tr("Accept"), this);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    connect(popup, &QDialog::accepted, this, [this, userId] { acceptFriendRequest(userId, true); });
    popup->open();
}

void RequestsPage::runAction(const QString &what, const std::function<void(std::function<void(bool, const QString &)>)> &call)
{
    status->hide();
    QPointer<RequestsPage> self(this);
    call([self, what](bool ok, const QString &error) {
        if (!self || ok)
            return; // the gateway event that follows success rebuilds the list
        self->status->setText(tr("Couldn't %1: %2").arg(what, error.isEmpty() ? tr("unknown error") : error));
        self->status->show();
    });
}

} // namespace UI
} // namespace Acheron
