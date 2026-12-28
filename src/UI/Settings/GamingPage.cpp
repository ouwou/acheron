#include "GamingPage.hpp"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QSettings>
#include <QVBoxLayout>

#include "Core/Gaming/GamingMode.hpp"
#include "Core/Gaming/RunningPrograms.hpp"

namespace Acheron {
namespace UI {

namespace {

QLabel *explanation(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setForegroundRole(QPalette::PlaceholderText);
    return label;
}

} // namespace

GamingPage::GamingPage(QWidget *parent) : QWidget(parent)
{
    using Core::GamingMode;
    auto *layout = new QVBoxLayout(this);

    layout->addWidget(explanation(tr("Gaming mode is only for voice. The chat goes away and what it kept in memory is freed, streams you're watching are closed, and what's left is a small window with the voice channels. Turn it on and off with View > Gaming Mode."), this));

    auto *automatic = new QCheckBox(tr("Turn it on while one of these programs is running"), this);
    automatic->setChecked(QSettings().value(GamingMode::AutomaticKey, false).toBool());
    layout->addWidget(automatic);

    auto *programs = new QLineEdit(QSettings().value(GamingMode::ProgramsKey, GamingMode::DefaultPrograms).toString(), this);
    programs->setPlaceholderText(GamingMode::DefaultPrograms);
    programs->setEnabled(automatic->isChecked());
    layout->addWidget(programs);
    layout->addWidget(explanation(tr("The names of the programs, separated by commas. Task Manager shows them under Details."), this));

    if (!Core::RunningPrograms::canBeListed()) {
        automatic->setEnabled(false);
        programs->setEnabled(false);
    }

    connect(automatic, &QCheckBox::toggled, this, [this, programs](bool checked) {
        QSettings().setValue(GamingMode::AutomaticKey, checked);
        programs->setEnabled(checked);
        emit gamingModeSettingsChanged();
    });
    connect(programs, &QLineEdit::editingFinished, this, [this, programs] {
        if (!programs->isModified())
            return;
        programs->setModified(false);
        QSettings().setValue(GamingMode::ProgramsKey, programs->text());
        emit gamingModeSettingsChanged();
    });

    layout->addStretch();
}

} // namespace UI
} // namespace Acheron
