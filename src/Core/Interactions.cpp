#include "Interactions.hpp"

#include <algorithm>

#include <QPointer>
#include <QTimer>

#include "Discord/Client.hpp"

namespace Acheron {
namespace Core {

// Discord itself gives up on the bot sooner, this is for when that isn't heard
static constexpr int GIVE_UP_MS = 15000;

Interactions::Interactions(Discord::Client *client, QObject *parent)
    : QObject(parent), client(client)
{
    connect(client, &Discord::Client::interactionAnswered, this, &Interactions::onAnswered);
}

void Interactions::use(const Discord::Message &message, Snowflake guildId, const Discord::MessageComponent &component, const QStringList &values)
{
    if (isWaiting(message.id))
        return;

    const QString nonce = Snowflake::generateNonce().toString();
    waiting.insert(nonce, message.id);
    emit waitingChanged(message.id);

    QTimer::singleShot(GIVE_UP_MS, this, [this, nonce]() { finish(nonce); });
    client->sendComponentInteraction(message, guildId, component, values, nonce, [self = QPointer<Interactions>(this), nonce](const Result<void> &result) {
        if (!result.success() && self && self->finish(nonce))
            emit self->failed(result.error);
    });
}

bool Interactions::isWaiting(Snowflake messageId) const
{
    return std::find(waiting.cbegin(), waiting.cend(), messageId) != waiting.cend();
}

bool Interactions::finish(const QString &nonce)
{
    const auto found = waiting.constFind(nonce);
    if (found == waiting.cend())
        return false;
    const Snowflake messageId = found.value();
    waiting.erase(found);
    emit waitingChanged(messageId);
    return true;
}

void Interactions::onAnswered(const Discord::InteractionAnswer &answer)
{
    if (!finish(answer.nonce))
        return;
    if (answer.kind == Discord::InteractionAnswer::Kind::Failure)
        emit failed({});
    else if (answer.kind == Discord::InteractionAnswer::Kind::Form)
        emit formRequested();
}

} // namespace Core
} // namespace Acheron
