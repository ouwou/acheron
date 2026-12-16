#pragma once

#include "BasePopup.hpp"

class QCheckBox;
class QLineEdit;

namespace Acheron {
namespace UI {

class CustomStatusPopup : public BasePopup
{
    Q_OBJECT
public:
    CustomStatusPopup(const QString &text, const QString &emoji, QWidget *parent = nullptr);

    [[nodiscard]] QString text() const;
    [[nodiscard]] bool keepsEmoji() const;

private:
    void onClear();

    QLineEdit *textEdit;
    QCheckBox *emojiCheck;
};

} // namespace UI
} // namespace Acheron
