#include "ComponentOptionsPopup.hpp"

#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace Acheron {
namespace UI {

ComponentOptionsPopup::ComponentOptionsPopup(const Discord::MessageComponent &component, QWidget *parent)
    : BasePopup(parent)
{
    auto *layout = new QVBoxLayout(getContainer());
    layout->setSpacing(12);
    layout->setContentsMargins(24, 24, 24, 24);

    auto *title = new QLabel(component.label.isEmpty() ? tr("Make a selection") : component.label, getContainer());
    title->setTextFormat(Qt::PlainText);
    title->setWordWrap(true);
    layout->addWidget(title);

    list = new QListWidget(getContainer());
    list->setMinimumWidth(320);
    for (const Discord::SelectOption &option : component.options) {
        auto *item = new QListWidgetItem(option.label, list);
        item->setData(Qt::UserRole, option.value);
        item->setToolTip(option.description.toHtmlEscaped());
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(option.chosen ? Qt::Checked : Qt::Unchecked);
    }
    layout->addWidget(list);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, getContainer());
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const auto update = [this, ok = buttons->button(QDialogButtonBox::Ok), fewest = component.minValues, most = component.maxValues]() {
        const auto count = values().size();
        ok->setEnabled(count >= fewest && count <= most);
    };
    connect(list, &QListWidget::itemChanged, this, update);
    update();
}

QStringList ComponentOptionsPopup::values() const
{
    QStringList checked;
    for (int i = 0; i < list->count(); i++) {
        if (list->item(i)->checkState() == Qt::Checked)
            checked.append(list->item(i)->data(Qt::UserRole).toString());
    }
    return checked;
}

} // namespace UI
} // namespace Acheron
