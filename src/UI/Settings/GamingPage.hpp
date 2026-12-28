#pragma once

#include <QWidget>

class QListWidget;

namespace Acheron {
namespace UI {

class GamingPage : public QWidget
{
    Q_OBJECT
public:
    explicit GamingPage(QWidget *parent = nullptr);

signals:
    void gamingModeSettingsChanged();

private:
    void addProgram(const QString &program);
    void removeSelected();
    void save();

    QListWidget *programs;
};

} // namespace UI
} // namespace Acheron
