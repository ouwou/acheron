#include "CustomStatusPopup.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace Acheron {
namespace UI {

namespace {
constexpr int MaxTextLength = 128;
constexpr int TextWidth = 360;
} // namespace

CustomStatusPopup::CustomStatusPopup(const QString &text, const QString &emoji, QWidget *parent)
    : BasePopup(parent)
{
    auto *layout = new QVBoxLayout(getContainer());
    layout->setSpacing(15);
    layout->setContentsMargins(24, 24, 24, 24);

    auto *titleLabel = new QLabel(tr("Custom Status"), getContainer());
    QFont titleFont = titleLabel->font();
    titleFont.setBold(true);
    titleFont.setPointSize(titleFont.pointSize() + 2);
    titleLabel->setFont(titleFont);
    layout->addWidget(titleLabel);

    textEdit = new QLineEdit(getContainer());
    textEdit->setMaxLength(MaxTextLength);
    textEdit->setMinimumWidth(TextWidth);
    textEdit->setPlaceholderText(tr("What's happening?"));
    textEdit->setText(text);
    textEdit->selectAll();
    layout->addWidget(textEdit);

    emojiCheck = new QCheckBox(tr("Keep the emoji: %1").arg(emoji), getContainer());
    emojiCheck->setChecked(!emoji.isEmpty());
    emojiCheck->setVisible(!emoji.isEmpty());
    layout->addWidget(emojiCheck);

    auto *buttons = new QDialogButtonBox(getContainer());
    QPushButton *save = buttons->addButton(tr("Save"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    QPushButton *clear = buttons->addButton(tr("Clear Status"), QDialogButtonBox::ResetRole);
    save->setDefault(true);
    clear->setEnabled(!text.isEmpty() || !emoji.isEmpty());
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(clear, &QPushButton::clicked, this, &CustomStatusPopup::onClear);
    layout->addWidget(buttons);

    textEdit->setFocus();
}

QString CustomStatusPopup::text() const
{
    return textEdit->text();
}

bool CustomStatusPopup::keepsEmoji() const
{
    return emojiCheck->isChecked();
}

void CustomStatusPopup::onClear()
{
    textEdit->clear();
    emojiCheck->setChecked(false);
    accept();
}

} // namespace UI
} // namespace Acheron
