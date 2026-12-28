#pragma once

#include <QWidget>

namespace Acheron {
namespace UI {

class GamingPage : public QWidget
{
    Q_OBJECT
public:
    explicit GamingPage(QWidget *parent = nullptr);

signals:
    void gamingModeSettingsChanged();
};

} // namespace UI
} // namespace Acheron
