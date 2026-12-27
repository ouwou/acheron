#pragma once

#include <QAbstractTableModel>

#include <functional>

#include "BasePopup.hpp"
#include "Core/MessageTimeFormat.hpp"
#include "Storage/VoiceHistory.hpp"

namespace Acheron {
namespace UI {

// reads the history a page at a time, as it's scrolled
class VoiceHistoryModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column {
        When,
        Who,
        What,
        Where,
        ColumnCount,
    };

    using NameResolver = std::function<QString(Core::Snowflake id)>;
    VoiceHistoryModel(const Core::MessageTimeFormat &timeFormat, NameResolver userName, NameResolver channelName, QObject *parent = nullptr);

    void show(const Storage::VoiceHistory::Filter &wanted);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

private:
    static constexpr int PageSize = 100;

    Core::MessageTimeFormat timeFormat;
    NameResolver userName;
    NameResolver channelName;
    Storage::VoiceHistory::Filter filter;
    QList<Storage::VoiceHistory::Entry> entries;
    bool hasMore = false;
};

class VoiceHistoryPopup : public BasePopup
{
    Q_OBJECT
public:
    // for one channel, with a choice of the whole server
    VoiceHistoryPopup(const QString &channel, const Storage::VoiceHistory::Filter &filter, bool isRecording, const Core::MessageTimeFormat &timeFormat, VoiceHistoryModel::NameResolver userName, VoiceHistoryModel::NameResolver channelName,
                      QWidget *parent = nullptr);

signals:
    void settingsRequested();
};

} // namespace UI
} // namespace Acheron
