#include "ChannelTreeView.hpp"
#include "ChannelFilterProxyModel.hpp"
#include "ChannelTreeModel.hpp"
#include "MentionJumpIndicator.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDrag>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSortFilterProxyModel>

namespace Acheron {
namespace UI {

// as the official client
static constexpr int LIVE_HOVER_DELAY_MS = 100;
static const QString DragMimeType = QStringLiteral("application/x-acheron-channel");

static bool isAlwaysExpanded(ChannelNode::Type type)
{
    return type == ChannelNode::Type::Forum;
}

static bool isParticipantWith(const QModelIndex &proxyIndex, int role)
{
    return proxyIndex.isValid() && static_cast<ChannelNode::Type>(proxyIndex.data(ChannelTreeModel::TypeRole).toInt()) == ChannelNode::Type::VoiceParticipant && proxyIndex.data(role).toBool();
}

static ChannelNode::Type typeOf(const QModelIndex &index)
{
    return static_cast<ChannelNode::Type>(index.data(ChannelTreeModel::TypeRole).toInt());
}

static Core::Snowflake idOf(const QModelIndex &proxyIndex)
{
    // not from the proxy, whose SelectedRole has the same number
    const QModelIndex sourceIndex = static_cast<const QSortFilterProxyModel *>(proxyIndex.model())->mapToSource(proxyIndex);
    return Core::Snowflake(sourceIndex.data(ChannelTreeModel::IdRole).toULongLong());
}

static bool isMovableType(ChannelNode::Type type)
{
    return type == ChannelNode::Type::Category || type == ChannelNode::Type::Channel || type == ChannelNode::Type::Forum || type == ChannelNode::Type::VoiceChannel;
}

ChannelTreeView::ChannelTreeView(QWidget *parent)
    : QTreeView(parent)
{
    connect(this, &QTreeView::collapsed, this, [this](const QModelIndex &index) {
        auto nodeType = static_cast<ChannelNode::Type>(index.data(ChannelTreeModel::TypeRole).toInt());
        if (isAlwaysExpanded(nodeType))
            expand(index);
    });

    viewport()->setMouseTracking(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false); // it draws its own
    liveHoverDelay.setSingleShot(true);
    liveHoverDelay.setInterval(LIVE_HOVER_DELAY_MS);
    connect(&liveHoverDelay, &QTimer::timeout, this, [this] {
        if (!pendingLiveHover.isValid())
            return;
        shownLiveHover = pendingLiveHover;
        pendingLiveHover = QPersistentModelIndex();
        emit liveParticipantHoverChanged(shownLiveHover);
    });
}

void ChannelTreeView::mouseMoveEvent(QMouseEvent *event)
{
    if (pressed.isValid() && (event->buttons() & Qt::LeftButton)) {
        if ((event->pos() - pressPos).manhattanLength() >= QApplication::startDragDistance())
            startRowDrag();
        return;
    }
    QTreeView::mouseMoveEvent(event);
    setHoveredLiveParticipant(indexAt(event->pos()));
}

void ChannelTreeView::leaveEvent(QEvent *event)
{
    QTreeView::leaveEvent(event);
    setHoveredLiveParticipant(QModelIndex());
}

void ChannelTreeView::hideLiveHover()
{
    if (!shownLiveHover.isValid())
        return;
    shownLiveHover = QPersistentModelIndex();
    emit liveParticipantHoverChanged(QModelIndex());
}

void ChannelTreeView::setHoveredLiveParticipant(const QModelIndex &proxyIndex)
{
    if (!isParticipantWith(proxyIndex, ChannelTreeModel::IsVoiceLiveRole)) {
        liveHoverDelay.stop();
        pendingLiveHover = QPersistentModelIndex();
        hideLiveHover();
        return;
    }

    if (proxyIndex == shownLiveHover || proxyIndex == pendingLiveHover)
        return;

    hideLiveHover();
    pendingLiveHover = proxyIndex;
    liveHoverDelay.start();
}

void ChannelTreeView::setModel(QAbstractItemModel *m)
{
    QTreeView::setModel(m);
    delete mentionJump;
    mentionJump = nullptr;
    if (!m)
        return;

    connect(m, &QAbstractItemModel::rowsInserted, this, &ChannelTreeView::onRowsInserted);
    mentionJump = new MentionJumpIndicator(
            this,
            [this](const QModelIndex &row) { return indexAbove(row); },
            [this](const QModelIndex &row) { return indexBelow(row); },
            [this](const QModelIndex &row) { return rowHasUnshownMentions(row); });
}

void ChannelTreeView::setMentionJumpEnabled(bool enabled)
{
    if (mentionJump)
        mentionJump->setEnabled(enabled);
}

bool ChannelTreeView::rowHasUnshownMentions(const QModelIndex &row) const
{
    const bool childRowsShowTheirOwn = isExpanded(row) && model()->hasChildren(row);
    return row.data(childRowsShowTheirOwn ? ChannelTreeModel::OwnMentionCountRole : ChannelTreeModel::MentionCountRole).toInt() > 0;
}

void ChannelTreeView::onRowsInserted(const QModelIndex &parent, int first, int last)
{
    if (parent.isValid()) {
        auto parentType = static_cast<ChannelNode::Type>(parent.data(ChannelTreeModel::TypeRole).toInt());
        if ((parentType == ChannelNode::Type::VoiceChannel ||
             parentType == ChannelNode::Type::DMChannel ||
             parentType == ChannelNode::Type::Channel ||
             isAlwaysExpanded(parentType)) &&
            !isExpanded(parent))
            expand(parent);
    }

    for (int row = first; row <= last; row++) {
        QModelIndex index = model()->index(row, 0, parent);
        auto nodeType = static_cast<ChannelNode::Type>(index.data(ChannelTreeModel::TypeRole).toInt());
        if (isAlwaysExpanded(nodeType) && !isExpanded(index))
            expand(index);
    }
}

void ChannelTreeView::performDefaultExpansion()
{
    std::function<void(const QModelIndex &)> walk = [this, &walk](const QModelIndex &parent) {
        int rows = model()->rowCount(parent);
        for (int i = 0; i < rows; ++i) {
            QModelIndex idx = model()->index(i, 0, parent);
            auto nodeType = static_cast<ChannelNode::Type>(idx.data(ChannelTreeModel::TypeRole).toInt());
            if (nodeType == ChannelNode::Type::Category || nodeType == ChannelNode::Type::Account ||
                nodeType == ChannelNode::Type::VoiceChannel || isAlwaysExpanded(nodeType))
                expand(idx);
            else if (nodeType == ChannelNode::Type::Channel && model()->hasChildren(idx))
                expand(idx);
            if (model()->hasChildren(idx))
                walk(idx);
        }
    };
    walk(rootIndex());
}

void ChannelTreeView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        event->accept();
        return;
    }

    pressed = QModelIndex();
    const QModelIndex index = indexAt(event->pos());
    if (canMove && index.isValid() && isMovableType(typeOf(index))) {
        const QModelIndex sourceIndex = static_cast<QSortFilterProxyModel *>(model())->mapToSource(index);
        if (canMove(findAccountIdForIndex(sourceIndex), idOf(index))) {
            pressed = index;
            pressPos = event->pos();
            event->accept();
            return;
        }
    }

    bool handledCategory = handleMouseEventForExpansion(event);

    if (!handledCategory)
        QTreeView::mousePressEvent(event);
}

void ChannelTreeView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && pressed.isValid()) {
        // no drag, so it's the click that was held back
        pressed = QModelIndex();
        QMouseEvent press(QEvent::MouseButtonPress, pressPos, viewport()->mapToGlobal(pressPos), Qt::LeftButton, Qt::LeftButton, event->modifiers());
        if (!handleMouseEventForExpansion(&press))
            QTreeView::mousePressEvent(&press);
    }
    QTreeView::mouseReleaseEvent(event);
}

void ChannelTreeView::mouseDoubleClickEvent(QMouseEvent *event)
{
    const QModelIndex proxyIndex = indexAt(event->pos());
    if (event->button() == Qt::LeftButton && isParticipantWith(proxyIndex, ChannelTreeModel::IsVoiceLiveRole)) {
        emit watchStreamRequested(proxyIndex);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && isParticipantWith(proxyIndex, ChannelTreeModel::IsVoiceVideoRole)) {
        emit showCallVideoRequested(proxyIndex);
        event->accept();
        return;
    }

    handleMouseEventForExpansion(event);
    event->accept(); // shut up
}

bool ChannelTreeView::handleMouseEventForExpansion(QMouseEvent *event)
{
    QModelIndex proxyIndex = indexAt(event->pos());
    if (!proxyIndex.isValid())
        return false;

    auto *proxy = qobject_cast<ChannelFilterProxyModel *>(model());
    if (!proxy)
        return false;

    QModelIndex sourceIndex = proxy->mapToSource(proxyIndex);
    auto *sourceModel = qobject_cast<ChannelTreeModel *>(proxy->sourceModel());
    if (!sourceModel)
        return false;

    auto nodeType = static_cast<ChannelNode::Type>(sourceIndex.data(ChannelTreeModel::TypeRole).toInt());
    if (nodeType == ChannelNode::Type::Category) {
        sourceModel->toggleCollapsed(sourceIndex);
        proxy->invalidateFilter();
        return true;
    } else if (nodeType != ChannelNode::Type::Channel &&
               nodeType != ChannelNode::Type::VoiceChannel &&
               nodeType != ChannelNode::Type::DMChannel &&
               !isAlwaysExpanded(nodeType) &&
               model()->hasChildren(proxyIndex)) {
        setExpanded(proxyIndex, !isExpanded(proxyIndex));
        return true;
    }
    return false;
}

void ChannelTreeView::contextMenuEvent(QContextMenuEvent *event)
{
    QModelIndex proxyIndex = indexAt(event->pos());
    if (!proxyIndex.isValid())
        return;

    auto *proxy = qobject_cast<ChannelFilterProxyModel *>(model());
    if (!proxy)
        return;

    QModelIndex sourceIndex = proxy->mapToSource(proxyIndex);
    auto nodeType = static_cast<ChannelNode::Type>(sourceIndex.data(ChannelTreeModel::TypeRole).toInt());

    if (nodeType == ChannelNode::Type::Root || nodeType == ChannelNode::Type::Account ||
        nodeType == ChannelNode::Type::DMHeader)
        return;

    if (nodeType == ChannelNode::Type::VoiceParticipant) {
        emit voiceParticipantContextMenuRequested(proxyIndex, event->globalPos());
        return;
    }

    bool isUnread = sourceIndex.data(ChannelTreeModel::IsUnreadRole).toBool();
    int mentionCount = sourceIndex.data(ChannelTreeModel::MentionCountRole).toInt();
    bool isVoiceChannel = (nodeType == ChannelNode::Type::VoiceChannel);
    bool isChannel = (nodeType == ChannelNode::Type::Channel ||
                      nodeType == ChannelNode::Type::DMChannel ||
                      isVoiceChannel);

    QMenu menu(this);

    if (isChannel) {
        QAction *openTabAction = menu.addAction(tr("Open in New Tab"));
        connect(openTabAction, &QAction::triggered, this, [this, proxyIndex]() {
            emit openInNewTabRequested(proxyIndex);
        });
        menu.addSeparator();
    }

    auto parentType = static_cast<ChannelNode::Type>(sourceIndex.parent().data(ChannelTreeModel::TypeRole).toInt());
    if (nodeType == ChannelNode::Type::Thread && parentType == ChannelNode::Type::Channel) {
        bool joined = sourceIndex.data(ChannelTreeModel::ThreadJoinedRole).toBool();
        QAction *action = menu.addAction(joined ? tr("Leave Thread") : tr("Join Thread"));
        connect(action, &QAction::triggered, this, [this, proxyIndex, joined]() {
            if (joined)
                emit leaveThreadRequested(proxyIndex);
            else
                emit joinThreadRequested(proxyIndex);
        });
        menu.addSeparator();
    }

    bool isDMChannel = (nodeType == ChannelNode::Type::DMChannel);

    if (isVoiceChannel || isDMChannel) {
        QString joinText = isDMChannel ? tr("Join Call") : tr("Join Voice Channel");
        QAction *joinAction = menu.addAction(joinText);
#ifdef ACHERON_NO_VOICE
        joinAction->setEnabled(false);
#else
        connect(joinAction, &QAction::triggered, this, [this, proxyIndex]() {
            emit joinVoiceChannelRequested(proxyIndex);
        });
#endif

        Core::Snowflake acctId = findAccountIdForIndex(sourceIndex);
        bool inVoice = isAccountInVoice(acctId);

        QAction *disconnectAction = menu.addAction(tr("Disconnect from Voice"));
#ifdef ACHERON_NO_VOICE
        disconnectAction->setEnabled(false);
#else
        disconnectAction->setEnabled(inVoice);
        connect(disconnectAction, &QAction::triggered, this, [this, proxyIndex]() {
            emit disconnectVoiceRequested(proxyIndex);
        });
#endif

        menu.addSeparator();
    }

    if (nodeType == ChannelNode::Type::Server) {
        Core::Snowflake ownerId(sourceIndex.data(ChannelTreeModel::OwnerIdRole).toULongLong());
        Core::Snowflake accountId = findAccountIdForIndex(sourceIndex);
        Core::Snowflake guildId(sourceIndex.data(ChannelTreeModel::IdRole).toULongLong());

        GuildSettingsAccess::addMenu(&menu, guildSettingsProvider, accountId, guildId, [this, accountId, guildId](GuildSettingsSection section) {
            emit guildSettingsRequested(accountId, guildId, section);
        });
        if (addServerActions)
            addServerActions(&menu, accountId, guildId);

        menu.addSeparator();
        QAction *leaveAction = menu.addAction(tr("Leave"));
        leaveAction->setEnabled(ownerId != accountId);
        connect(leaveAction, &QAction::triggered, this, [this, accountId, guildId]() { emit leaveGuildRequested(accountId, guildId); });
    }

    QAction *markReadAction = menu.addAction(tr("Mark As Read"));
    markReadAction->setEnabled(isUnread || mentionCount > 0);

    connect(markReadAction, &QAction::triggered, this, [this, proxyIndex]() {
        emit markAsReadRequested(proxyIndex);
    });

    if (addChannelActions && (nodeType == ChannelNode::Type::Category || nodeType == ChannelNode::Type::Channel || nodeType == ChannelNode::Type::Forum || isVoiceChannel))
        addChannelActions(&menu, findAccountIdForIndex(sourceIndex), Core::Snowflake(sourceIndex.data(ChannelTreeModel::IdRole).toULongLong()));

    if (nodeType != ChannelNode::Type::Folder) {
        Core::Snowflake nodeId(sourceIndex.data(ChannelTreeModel::IdRole).toULongLong());
        QString label = nodeType == ChannelNode::Type::Server ? tr("Copy Server ID") : tr("Copy Channel ID");
        menu.addSeparator();
        QAction *copyIdAction = menu.addAction(label);
        connect(copyIdAction, &QAction::triggered, this, [nodeId]() {
            QGuiApplication::clipboard()->setText(QString::number(quint64(nodeId)));
        });
    }

    menu.exec(event->globalPos());
}

void ChannelTreeView::setAccountVoiceChannel(Core::Snowflake accountId, Core::Snowflake channelId)
{
    if (channelId.isValid())
        accountVoiceChannels[accountId] = channelId;
    else
        accountVoiceChannels.remove(accountId);
}

bool ChannelTreeView::isAccountInVoice(Core::Snowflake accountId) const
{
    return accountVoiceChannels.contains(accountId);
}

void ChannelTreeView::setGuildSettingsProvider(GuildSettingsAccess::SectionsProvider provider)
{
    guildSettingsProvider = std::move(provider);
}

void ChannelTreeView::setManagementActions(ChannelManagement::ServerActions ofServer, ChannelManagement::ChannelActions ofChannel)
{
    addServerActions = std::move(ofServer);
    addChannelActions = std::move(ofChannel);
}

void ChannelTreeView::setMovable(std::function<bool(Core::Snowflake, Core::Snowflake)> canMove)
{
    this->canMove = std::move(canMove);
}

void ChannelTreeView::startRowDrag()
{
    dragged = pressed;
    pressed = QModelIndex();

    // next to the cursor, so it doesn't cover the line
    const QPixmap row = viewport()->grab(visualRect(dragged));
    QPixmap picture(row.size());
    picture.setDevicePixelRatio(row.devicePixelRatio());
    picture.fill(Qt::transparent);
    {
        QPainter painter(&picture);
        painter.setOpacity(0.75);
        painter.drawPixmap(0, 0, row);
    }

    auto *data = new QMimeData;
    data->setData(DragMimeType, {});
    auto *drag = new QDrag(this);
    drag->setMimeData(data);
    drag->setPixmap(picture);
    drag->setHotSpot({ -14, visualRect(dragged).height() / 2 });
    drag->exec(Qt::MoveAction);

    dragged = QModelIndex();
    setDrop(std::nullopt);
}

QList<QModelIndex> ChannelTreeView::childrenOfRank(const QModelIndex &parent, int rank) const
{
    QList<QModelIndex> found;
    for (int row = 0; row < model()->rowCount(parent); row++) {
        const QModelIndex child = model()->index(row, 0, parent);
        if (isMovableType(typeOf(child)) && ChannelNode::sortRank(typeOf(child)) == rank)
            found.append(child);
    }
    return found;
}

int ChannelTreeView::blockBottom(const QModelIndex &index) const
{
    QModelIndex last = index;
    while (isExpanded(last) && model()->rowCount(last) > 0)
        last = model()->index(model()->rowCount(last) - 1, 0, last);
    return visualRect(last).bottom();
}

std::optional<ChannelTreeView::Drop> ChannelTreeView::dropAt(const QPoint &pos) const
{
    if (!dragged.isValid())
        return std::nullopt;

    const auto serverOf = [](QModelIndex index) {
        while (index.isValid() && typeOf(index) != ChannelNode::Type::Server)
            index = index.parent();
        return index;
    };
    const bool isCategory = typeOf(dragged) == ChannelNode::Type::Category;

    QModelIndex over = indexAt(pos);
    if (!over.isValid() && isCategory && pos.y() >= 0 && rootIndex() == serverOf(dragged) && rootIndex().isValid()) // under the last one
        over = model()->index(model()->rowCount(rootIndex()) - 1, 0, rootIndex());
    while (over.isValid() && !isMovableType(typeOf(over))) {
        if (typeOf(over) == ChannelNode::Type::Server)
            return std::nullopt;
        over = over.parent();
    }
    if (!over.isValid() || serverOf(over) != serverOf(dragged))
        return std::nullopt;

    std::optional<Drop> found = isCategory ? categoryDropAt(over, pos.y()) : channelDropAt(over, pos.y());
    if (found)
        found->move.channelId = idOf(dragged);
    return found;
}

std::optional<ChannelTreeView::Drop> ChannelTreeView::categoryDropAt(const QModelIndex &over, int y) const
{
    const QModelIndex block = typeOf(over.parent()) == ChannelNode::Type::Category ? over.parent() : over;
    const QList<QModelIndex> categories = childrenOfRank(block.parent(), ChannelNode::sortRank(ChannelNode::Type::Category));
    const auto from = categories.indexOf(dragged);
    if (from < 0)
        return std::nullopt;

    // above the first one if it's over the channels outside of them
    auto to = categories.indexOf(block);
    if (to < 0)
        to = 0;
    else if (y > (visualRect(block).top() + blockBottom(block)) / 2)
        to++;
    if (to == from || to == from + 1)
        return std::nullopt;

    Drop result;
    result.move.after = to > 0;
    const QModelIndex anchor = categories[to > 0 ? to - 1 : 0];
    result.move.anchorId = idOf(anchor);
    result.lineY = to > 0 ? blockBottom(anchor) : visualRect(anchor).top() - 1;
    return result;
}

std::optional<ChannelTreeView::Drop> ChannelTreeView::channelDropAt(const QModelIndex &over, int y) const
{
    const bool onCategory = typeOf(over) == ChannelNode::Type::Category;
    const QModelIndex parent = onCategory ? over : over.parent();
    const int rank = ChannelNode::sortRank(typeOf(dragged));
    const QList<QModelIndex> siblings = childrenOfRank(parent, rank);

    // between the ones it's sorted with, wherever in the category the cursor is
    auto to = siblings.indexOf(over);
    if (to >= 0)
        to += y > (visualRect(over).top() + blockBottom(over)) / 2 ? 1 : 0;
    else
        to = !onCategory && ChannelNode::sortRank(typeOf(over)) > rank ? siblings.size() : 0;
    const auto from = siblings.indexOf(dragged);
    if (from >= 0 && (to == from || to == from + 1))
        return std::nullopt;

    Drop result;
    result.move.parentId = typeOf(parent) == ChannelNode::Type::Category ? idOf(parent) : Core::Snowflake();
    if (!siblings.isEmpty()) {
        result.move.after = to > 0;
        const QModelIndex anchor = siblings[to > 0 ? to - 1 : 0];
        result.move.anchorId = idOf(anchor);
        result.lineY = to > 0 ? blockBottom(anchor) : visualRect(anchor).top() - 1;
        return result;
    }

    // the first of its kind there, under the kinds above it
    QModelIndex above = parent;
    for (int other = 0; other < rank; other++) {
        const QList<QModelIndex> others = childrenOfRank(parent, other);
        if (!others.isEmpty())
            above = others.last();
    }
    if (above != parent)
        result.lineY = blockBottom(above);
    else if (typeOf(parent) == ChannelNode::Type::Category)
        result.lineY = visualRect(parent).bottom();
    else
        result.lineY = visualRect(model()->index(0, 0, parent)).top();
    return result;
}

void ChannelTreeView::setDrop(const std::optional<Drop> &next)
{
    drop = next;
    viewport()->update();
}

void ChannelTreeView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->source() == this && dragged.isValid() && event->mimeData()->hasFormat(DragMimeType))
        event->acceptProposedAction();
    else
        event->ignore();
}

void ChannelTreeView::dragMoveEvent(QDragMoveEvent *event)
{
    QTreeView::dragMoveEvent(event); // scrolls near the ends
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    setDrop(dropAt(event->position().toPoint()));
#else
    setDrop(dropAt(event->pos()));
#endif
    if (drop)
        event->acceptProposedAction();
    else
        event->ignore();
}

void ChannelTreeView::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDrop(std::nullopt);
    QTreeView::dragLeaveEvent(event);
}

void ChannelTreeView::dropEvent(QDropEvent *event)
{
    QDragLeaveEvent done;
    QTreeView::dragLeaveEvent(&done); // stops the scrolling
    if (!dragged.isValid() || !drop)
        return event->ignore();

    event->acceptProposedAction();
    const QModelIndex sourceIndex = static_cast<QSortFilterProxyModel *>(model())->mapToSource(dragged);
    // once the drag is over, as it can ask something
    QMetaObject::invokeMethod(
            this, [this, accountId = findAccountIdForIndex(sourceIndex), move = drop->move]() { emit moveRequested(accountId, move); }, Qt::QueuedConnection);
    setDrop(std::nullopt);
}

void ChannelTreeView::paintEvent(QPaintEvent *event)
{
    QTreeView::paintEvent(event);
    if (drop)
        QPainter(viewport()).fillRect(QRect(8, drop->lineY, viewport()->width() - 16, 2), palette().color(QPalette::Highlight));
}

Core::Snowflake ChannelTreeView::findAccountIdForIndex(const QModelIndex &sourceIndex) const
{
    QModelIndex current = sourceIndex;
    while (current.isValid()) {
        auto type = static_cast<ChannelNode::Type>(current.data(ChannelTreeModel::TypeRole).toInt());
        if (type == ChannelNode::Type::Account)
            return Core::Snowflake(current.data(ChannelTreeModel::IdRole).toULongLong());
        current = current.parent();
    }
    return Core::Snowflake::Invalid;
}

} // namespace UI
} // namespace Acheron
