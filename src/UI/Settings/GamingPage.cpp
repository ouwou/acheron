#include "GamingPage.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QVBoxLayout>

#include "Core/Gaming/GamingMode.hpp"
#include "Core/Gaming/RunningPrograms.hpp"
#include "OpenPrograms.hpp"

namespace Acheron {
namespace UI {

using Core::GamingMode;
using Core::RunningPrograms::normalizedName;

namespace {

// looks for what's open each time it's opened
class OpenProgramPicker : public QComboBox
{
public:
    explicit OpenProgramPicker(QWidget *parent) : QComboBox(parent)
    {
        addItem(GamingPage::tr("Add an open program..."));
        setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        setMinimumContentsLength(20);
    }

    void showPopup() override
    {
        while (count() > 1)
            removeItem(count() - 1);
        for (const OpenProgram &open : openPrograms())
            addItem(open.icon, open.title.isEmpty() ? open.program : QString("%1 (%2)").arg(fontMetrics().elidedText(open.title, Qt::ElideRight, MaxTitleWidth), open.program), open.program);
        view()->setMinimumWidth(view()->sizeHintForColumn(0) + ScrollBarRoom);
        QComboBox::showPopup();
    }

private:
    static constexpr int MaxTitleWidth = 300;
    static constexpr int ScrollBarRoom = 24;
};

} // namespace

GamingPage::GamingPage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);

    auto *explanation = new QLabel(tr("Gaming mode is only for voice. The chat goes away and what it kept in memory is freed, streams you're watching are closed, and what's left is a small window with the voice channels. Turn it on and off with View > Gaming Mode."), this);
    explanation->setWordWrap(true);
    explanation->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(explanation);

    auto *automatic = new QCheckBox(tr("Turn it on while one of these programs is running"), this);
    automatic->setChecked(QSettings().value(GamingMode::AutomaticKey, false).toBool());
    layout->addWidget(automatic);

    auto *chooser = new QWidget(this);
    auto *chooserLayout = new QVBoxLayout(chooser);
    chooserLayout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(chooser, 1);

    programs = new QListWidget(chooser);
    programs->setSelectionMode(QAbstractItemView::ExtendedSelection);
    programs->addItems(GamingMode::savedPrograms());
    chooserLayout->addWidget(programs, 1);

    auto *buttons = new QHBoxLayout();
    auto *picker = new OpenProgramPicker(chooser);
    buttons->addWidget(picker, 1);
    auto *browse = new QPushButton(tr("Browse..."), chooser);
    browse->setToolTip(tr("Add a program that isn't open"));
    buttons->addWidget(browse);
    auto *remove = new QPushButton(tr("Remove"), chooser);
    remove->setEnabled(false);
    buttons->addWidget(remove);
    chooserLayout->addLayout(buttons);

    const bool available = Core::RunningPrograms::canBeListed();
    automatic->setEnabled(available);
    chooser->setEnabled(available && automatic->isChecked());

    connect(automatic, &QCheckBox::toggled, this, [this, chooser](bool checked) {
        QSettings().setValue(GamingMode::AutomaticKey, checked);
        chooser->setEnabled(checked);
        emit gamingModeSettingsChanged();
    });
    connect(picker, qOverload<int>(&QComboBox::activated), this, [this, picker](int index) {
        const QString program = picker->itemData(index).toString();
        picker->setCurrentIndex(0);
        addProgram(program);
    });
    connect(browse, &QPushButton::clicked, this, [this] {
#ifdef Q_OS_WIN
        const QString filter = tr("Programs (*.exe)");
#else
        const QString filter;
#endif
        addProgram(QFileInfo(QFileDialog::getOpenFileName(this, tr("Choose a Program"), {}, filter)).fileName());
    });
    connect(programs, &QListWidget::itemSelectionChanged, remove, [this, remove] { remove->setEnabled(!programs->selectedItems().isEmpty()); });
    connect(remove, &QPushButton::clicked, this, &GamingPage::removeSelected);
    auto *deleteKey = new QShortcut(QKeySequence::Delete, programs);
    deleteKey->setContext(Qt::WidgetShortcut);
    connect(deleteKey, &QShortcut::activated, this, &GamingPage::removeSelected);
}

void GamingPage::addProgram(const QString &program)
{
    if (program.isEmpty())
        return;
    for (int row = 0; row < programs->count(); row++) {
        if (normalizedName(programs->item(row)->text()) == normalizedName(program)) {
            programs->setCurrentRow(row);
            return;
        }
    }
    programs->addItem(program);
    programs->setCurrentRow(programs->count() - 1);
    save();
}

void GamingPage::removeSelected()
{
    qDeleteAll(programs->selectedItems());
    save();
}

void GamingPage::save()
{
    QStringList names;
    for (int row = 0; row < programs->count(); row++)
        names.append(programs->item(row)->text());
    GamingMode::savePrograms(names);
    emit gamingModeSettingsChanged();
}

} // namespace UI
} // namespace Acheron
