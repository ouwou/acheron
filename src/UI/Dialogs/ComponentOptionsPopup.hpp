#pragma once

#include <QStringList>

#include "BasePopup.hpp"
#include "Discord/Entities.hpp"

class QListWidget;

namespace Acheron {
namespace UI {

// for a bot's menu that more than one thing can be picked from
class ComponentOptionsPopup : public BasePopup
{
    Q_OBJECT
public:
    explicit ComponentOptionsPopup(const Discord::MessageComponent &component, QWidget *parent = nullptr);

    [[nodiscard]] QStringList values() const;

private:
    QListWidget *list;
};

} // namespace UI
} // namespace Acheron
