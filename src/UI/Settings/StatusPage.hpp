#pragma once

#include <QWidget>

#include "Core/Snowflake.hpp"

class QComboBox;
class QLabel;

namespace Acheron {
namespace Core {
class OwnStatus;
class Session;
} // namespace Core

namespace UI {

class StatusPage : public QWidget
{
    Q_OBJECT
public:
    explicit StatusPage(Core::Session *session, QWidget *parent = nullptr);

    void selectAccount(Core::Snowflake accountId);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void refreshAccounts();
    void refreshPushDelay();
    void onPushDelayPicked(int index);
    void showPushDelayError(const QString &error);
    [[nodiscard]] Core::OwnStatus *selectedOwnStatus() const;

    Core::Session *session;
    QComboBox *accountCombo;
    QComboBox *pushDelayCombo;
    QLabel *pushDelayError;
};

} // namespace UI
} // namespace Acheron
