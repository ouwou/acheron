#include "VoiceHistoryPopup.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <limits>

#include "Core/Theme/Manager.hpp"

namespace Acheron {
namespace UI {

VoiceHistoryModel::VoiceHistoryModel(const Core::MessageTimeFormat &timeFormat, NameResolver userName, NameResolver channelName, QObject *parent)
    : QAbstractTableModel(parent), timeFormat(timeFormat), userName(std::move(userName)), channelName(std::move(channelName))
{
}

void VoiceHistoryModel::show(const Storage::VoiceHistory::Filter &wanted)
{
    beginResetModel();
    filter = wanted;
    entries = Storage::VoiceHistory::page(filter, std::numeric_limits<qint64>::max(), PageSize);
    hasMore = entries.size() == PageSize;
    endResetModel();
}

int VoiceHistoryModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(entries.size());
}

int VoiceHistoryModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant VoiceHistoryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    const Storage::VoiceHistory::Entry &entry = entries[index.row()];

    if (role == Qt::ForegroundRole && index.column() == What)
        return Core::Theme::Manager::instance().color(entry.joined ? Core::Theme::Token::StatusOnline : Core::Theme::Token::ChatError);
    if (role == Qt::ToolTipRole && index.column() == When)
        return timeFormat.fullDateTime(entry.at);
    if (role != Qt::DisplayRole)
        return {};

    switch (index.column()) {
    case When:
        return timeFormat.headerTime(entry.at);
    case Who:
        return entry.userName.isEmpty() ? userName(entry.userId) : entry.userName;
    case What:
        return entry.joined ? tr("joined") : tr("left");
    case Where:
        return channelName(entry.channelId);
    default:
        return {};
    }
}

QVariant VoiceHistoryModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case When:
        return tr("When");
    case Who:
        return tr("Who");
    case What:
        return tr("What");
    case Where:
        return tr("Channel");
    default:
        return {};
    }
}

bool VoiceHistoryModel::canFetchMore(const QModelIndex &parent) const
{
    return !parent.isValid() && hasMore;
}

void VoiceHistoryModel::fetchMore(const QModelIndex &parent)
{
    if (!canFetchMore(parent))
        return;
    const auto older = Storage::VoiceHistory::page(filter, entries.last().row, PageSize);
    hasMore = older.size() == PageSize;
    if (older.isEmpty())
        return;
    const int first = static_cast<int>(entries.size());
    beginInsertRows({}, first, first + static_cast<int>(older.size()) - 1);
    entries.append(older);
    endInsertRows();
}

VoiceHistoryPopup::VoiceHistoryPopup(const QString &channel, const Storage::VoiceHistory::Filter &filter, bool isRecording, const Core::MessageTimeFormat &timeFormat, VoiceHistoryModel::NameResolver userName, VoiceHistoryModel::NameResolver channelName, QWidget *parent)
    : BasePopup(parent)
{
    auto *layout = new QVBoxLayout(getContainer());
    layout->setSpacing(12);
    layout->setContentsMargins(24, 24, 24, 24);

    auto *title = new QLabel(tr("Voice history of %1").arg(channel), getContainer());
    title->setTextFormat(Qt::PlainText);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSize(titleFont.pointSize() + 2);
    title->setFont(titleFont);
    layout->addWidget(title);

    if (!isRecording) {
        auto *offRow = new QHBoxLayout();
        auto *off = new QLabel(tr("Joins and leaves aren't being recorded."), getContainer());
        offRow->addWidget(off, 1);
        auto *settings = new QPushButton(tr("Voice Settings"), getContainer());
        connect(settings, &QPushButton::clicked, this, [this]() {
            reject();
            emit settingsRequested();
        });
        offRow->addWidget(settings);
        layout->addLayout(offRow);
    }

    auto *search = new QLineEdit(getContainer());
    search->setPlaceholderText(tr("Search for a name"));
    search->setClearButtonEnabled(true);
    auto *wholeServer = new QCheckBox(tr("Whole server"), getContainer());
    auto *filterRow = new QHBoxLayout();
    filterRow->addWidget(search, 1);
    filterRow->addWidget(wholeServer);
    layout->addLayout(filterRow);

    auto *model = new VoiceHistoryModel(timeFormat, std::move(userName), std::move(channelName), this);
    auto *list = new QTreeView(getContainer());
    list->setModel(model);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->setFocusPolicy(Qt::NoFocus);
    list->setMinimumSize(520, 380);
    list->header()->setSectionResizeMode(QHeaderView::Interactive);
    list->header()->setStretchLastSection(true);
    list->setColumnWidth(VoiceHistoryModel::When, 170);
    list->setColumnWidth(VoiceHistoryModel::Who, 190);
    list->setColumnWidth(VoiceHistoryModel::What, 60);
    layout->addWidget(list, 1);

    const auto wanted = [filter, search, wholeServer]() {
        Storage::VoiceHistory::Filter chosen = filter;
        if (wholeServer->isChecked())
            chosen.channelId = Core::Snowflake::Invalid;
        chosen.userName = search->text().trimmed();
        return chosen;
    };
    const auto refresh = [model, list, wholeServer, wanted]() {
        model->show(wanted());
        list->setColumnHidden(VoiceHistoryModel::Where, !wholeServer->isChecked());
        list->scrollToTop();
    };
    connect(search, &QLineEdit::textChanged, this, refresh);
    connect(wholeServer, &QCheckBox::toggled, this, refresh);
    refresh();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, getContainer());
    QPushButton *clear = buttons->addButton(tr("Clear"), QDialogButtonBox::ResetRole);
    clear->setToolTip(tr("Deletes what's listed. Anything older than %n days is deleted by itself.", nullptr, Storage::VoiceHistory::DaysKept));
    connect(clear, &QPushButton::clicked, this, [this, wanted, refresh]() {
        if (QMessageBox::question(this, tr("Clear history"), tr("Delete the joins and leaves that are listed here?")) != QMessageBox::Yes)
            return;
        Storage::VoiceHistory::clear(wanted());
        refresh();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

} // namespace UI
} // namespace Acheron
