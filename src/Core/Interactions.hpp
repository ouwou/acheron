#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>

#include "Discord/Entities.hpp"
#include "Discord/Events.hpp"
#include "Snowflake.hpp"

namespace Acheron {
namespace Discord {
class Client;
}
namespace Core {

// what was pressed or picked on bots' messages, until the bot answers
class Interactions : public QObject
{
    Q_OBJECT
public:
    explicit Interactions(Discord::Client *client, QObject *parent = nullptr);

    void use(const Discord::Message &message, Snowflake guildId, const Discord::MessageComponent &component, const QStringList &values = {});
    [[nodiscard]] bool isWaiting(Snowflake messageId) const;

signals:
    void waitingChanged(Core::Snowflake messageId);
    void failed(const QString &error); // empty if the bot didn't answer
    void formRequested();

private:
    bool finish(const QString &nonce);
    void onAnswered(const Discord::InteractionAnswer &answer);

    Discord::Client *client;
    QHash<QString, Snowflake> waiting; // message by nonce
};

} // namespace Core
} // namespace Acheron
