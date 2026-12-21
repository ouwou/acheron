#pragma once

#include "BasePopup.hpp"
#include "Core/Snowflake.hpp"

#include <QIcon>

class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace Acheron {
namespace UI {

// where to forward a message to, like the official client's: up to five channels or DMs, and an
// optional message sent after the forward (#98)
class ForwardPopup : public BasePopup
{
    Q_OBJECT
public:
    struct Destination
    {
        Core::Snowflake channelId;
        QString name;
        QString place; // the server's name, empty for DMs
        QIcon icon;
        Core::Snowflake guildId; // invalid for DMs
    };

    struct Server
    {
        Core::Snowflake id;
        QString name;
        QIcon icon;
    };

    static constexpr int MaxDestinations = 5;

    // destinations in the order to list them, most recent first; servers in the order to offer them
    explicit ForwardPopup(const QList<Destination> &destinations, const QList<Server> &servers, QWidget *parent = nullptr);

    [[nodiscard]] QList<Core::Snowflake> chosenChannels() const;
    [[nodiscard]] QString message() const;

private:
    void filter();
    void updateChoices();

    QComboBox *serverFilter;
    QLineEdit *search;
    QListWidget *list;
    QLineEdit *messageInput;
    QPushButton *sendButton;
};

} // namespace UI
} // namespace Acheron
