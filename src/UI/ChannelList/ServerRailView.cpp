#include "ServerRailView.hpp"

#include "MentionJumpIndicator.hpp"
#include "ServerRailModel.hpp"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDrag>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

namespace Acheron {
namespace UI {

static constexpr auto DragMimeType = "application/x-acheron-server-rail-item";

ServerRailView::ServerRailView(QWidget *parent)
    : QListView(parent)
{
    setSelectionMode(QAbstractItemView::NoSelection);
    setFocusPolicy(Qt::NoFocus);
    setUniformItemSizes(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false);
}

void ServerRailView::setModel(QAbstractItemModel *model)
{
    QListView::setModel(model);
    delete mentionJump;
    mentionJump = nullptr;
    if (!model)
        return;

    mentionJump = new MentionJumpIndicator(
            this,
            [](const QModelIndex &row) { return row.sibling(row.row() - 1, 0); },
            [](const QModelIndex &row) { return row.sibling(row.row() + 1, 0); },
            [](const QModelIndex &row) {
                const bool childRowsShowTheirOwn = row.data(ServerRailModel::IsExpandedRole).toBool();
                return !childRowsShowTheirOwn && row.data(ServerRailModel::MentionCountRole).toInt() > 0;
            });
}

void ServerRailView::setGuildSettingsProvider(GuildSettingsAccess::SectionsProvider provider)
{
    guildSettingsProvider = std::move(provider);
}

void ServerRailView::mousePressEvent(QMouseEvent *event)
{
    pressed = event->button() == Qt::LeftButton ? indexAt(event->pos()) : QModelIndex();
    pressPos = event->pos();
    if (!pressed.isValid())
        return QListView::mousePressEvent(event);
    event->accept();
}

void ServerRailView::mouseReleaseEvent(QMouseEvent *event)
{
    const QModelIndex released = pressed;
    pressed = QModelIndex();
    if (event->button() != Qt::LeftButton || !released.isValid())
        return QListView::mouseReleaseEvent(event);
    if (indexAt(event->pos()) == released)
        click(released);
    event->accept();
}

void ServerRailView::click(const QModelIndex &index)
{
    auto kind = static_cast<ServerRailModel::Kind>(index.data(ServerRailModel::KindRole).toInt());
    Core::Snowflake accountId(index.data(ServerRailModel::AccountIdRole).toULongLong());
    Core::Snowflake id(index.data(ServerRailModel::IdRole).toULongLong());

    switch (kind) {
    case ServerRailModel::Kind::AccountHome:
        emit accountHomeClicked(accountId);
        break;
    case ServerRailModel::Kind::Server:
        emit guildClicked(accountId, id);
        break;
    case ServerRailModel::Kind::Folder:
        emit folderToggleClicked(accountId, id);
        break;
    }
}

void ServerRailView::contextMenuEvent(QContextMenuEvent *event)
{
    QModelIndex idx = indexAt(event->pos());
    if (!idx.isValid())
        return;

    auto kind = static_cast<ServerRailModel::Kind>(idx.data(ServerRailModel::KindRole).toInt());
    if (kind != ServerRailModel::Kind::Folder && kind != ServerRailModel::Kind::Server)
        return;

    Core::Snowflake accountId(idx.data(ServerRailModel::AccountIdRole).toULongLong());
    Core::Snowflake id(idx.data(ServerRailModel::IdRole).toULongLong());
    const bool isFolder = kind == ServerRailModel::Kind::Folder;
    const bool isUnread = idx.data(ServerRailModel::IsUnreadRole).toBool();
    const int mentions = idx.data(ServerRailModel::MentionCountRole).toInt();

    QMenu menu(this);
    QAction *markRead = menu.addAction(tr("Mark As Read"));
    markRead->setEnabled(isUnread || mentions > 0);
    connect(markRead, &QAction::triggered, this, [this, accountId, id, isFolder]() {
        emit markAsReadRequested(accountId, id, isFolder);
    });

    if (!isFolder) {
        Core::Snowflake ownerId(idx.data(ServerRailModel::OwnerIdRole).toULongLong());

        GuildSettingsAccess::addMenu(&menu, guildSettingsProvider, accountId, id, [this, accountId, id](GuildSettingsSection section) {
            emit guildSettingsRequested(accountId, id, section);
        });

        menu.addSeparator();
        QAction *leaveAction = menu.addAction(tr("Leave"));
        leaveAction->setEnabled(ownerId != accountId);
        connect(leaveAction, &QAction::triggered, this, [this, accountId, id]() {
            emit leaveGuildRequested(accountId, id);
        });

        menu.addSeparator();
        QAction *copyIdAction = menu.addAction(tr("Copy Server ID"));
        connect(copyIdAction, &QAction::triggered, this, [id]() {
            QGuiApplication::clipboard()->setText(QString::number(quint64(id)));
        });
    }

    menu.exec(event->globalPos());
}

void ServerRailView::mouseMoveEvent(QMouseEvent *event)
{
    viewport()->setCursor(indexAt(event->pos()).isValid() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (pressed.isValid() && (event->buttons() & Qt::LeftButton)) {
        if ((event->pos() - pressPos).manhattanLength() >= QApplication::startDragDistance())
            startRowDrag();
        return;
    }
    QListView::mouseMoveEvent(event);
}

std::optional<ServerRailView::Row> ServerRailView::rowFor(const QModelIndex &index)
{
    const auto kind = static_cast<ServerRailModel::Kind>(index.data(ServerRailModel::KindRole).toInt());
    if (!index.isValid() || kind == ServerRailModel::Kind::AccountHome)
        return std::nullopt;
    return Row{ Core::Snowflake(index.data(ServerRailModel::AccountIdRole).toULongLong()),
                { kind == ServerRailModel::Kind::Folder, Core::Snowflake(index.data(ServerRailModel::IdRole).toULongLong()) } };
}

void ServerRailView::startRowDrag()
{
    const QModelIndex index = pressed;
    pressed = QModelIndex();
    dragged = rowFor(index);
    if (!dragged)
        return;

    // next to the cursor and small, so it doesn't cover the mark
    const QPixmap icon = viewport()->grab(visualRect(index).adjusted(10, 4, -10, -4));
    const qreal ratio = icon.devicePixelRatio();
    const QSize size = (QSizeF(icon.size()) / ratio * 0.75).toSize();
    QPixmap picture(size * ratio);
    picture.setDevicePixelRatio(ratio);
    picture.fill(Qt::transparent);
    {
        QPainter painter(&picture);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        painter.setOpacity(0.85);
        QPainterPath shape;
        shape.addRoundedRect(QRect({ 0, 0 }, size), 10, 10);
        painter.setClipPath(shape);
        painter.drawPixmap(QRect({ 0, 0 }, size), icon);
    }

    auto *data = new QMimeData;
    data->setData(DragMimeType, {});
    auto *drag = new QDrag(this);
    drag->setMimeData(data);
    drag->setPixmap(picture);
    drag->setHotSpot({ -14, size.height() / 2 });
    drag->exec(Qt::MoveAction);

    dragged.reset();
    setDrop(std::nullopt);
}

std::optional<ServerRailView::Drop> ServerRailView::dropAt(const QPoint &pos) const
{
    using Core::ServerOrder::Place;
    if (!dragged || !model())
        return std::nullopt;

    QModelIndex index = indexAt(pos);
    bool lowerHalf = true;
    if (index.isValid())
        lowerHalf = pos.y() > visualRect(index).center().y();
    else if (pos.y() >= 0) // under the last one
        index = model()->index(model()->rowCount() - 1, 0);
    if (!index.isValid() || Core::Snowflake(index.data(ServerRailModel::AccountIdRole).toULongLong()) != dragged->accountId)
        return std::nullopt;

    std::optional<Row> row = rowFor(index);
    if (!row) { // the account's own icon, its servers start below it
        index = index.sibling(index.row() + 1, 0);
        row = rowFor(index);
        lowerHalf = false;
        if (!row || row->accountId != dragged->accountId)
            return std::nullopt;
    }

    const auto line = [&](const QModelIndex &at, bool below) {
        const QRect rect = visualRect(at);
        return QRect(rect.left() + 8, below ? rect.bottom() : rect.top() - 1, rect.width() - 16, 2);
    };
    const bool inFolder = index.data(ServerRailModel::DepthRole).toInt() > 0;
    const bool isExpanded = index.data(ServerRailModel::IsExpandedRole).toBool();

    if (dragged->item.isFolder) {
        // folders don't go in each other
        if (inFolder || (isExpanded && lowerHalf)) {
            QModelIndex last = index;
            for (QModelIndex next = last.sibling(last.row() + 1, 0); next.data(ServerRailModel::DepthRole).toInt() > 0; next = next.sibling(next.row() + 1, 0))
                last = next;
            return Drop{ row->item, Place::After, line(last, true) };
        }
    } else if (row->item.isFolder) {
        const QRect rect = visualRect(index);
        const int edge = rect.height() / 4;
        if (isExpanded && lowerHalf)
            return Drop{ row->item, Place::FirstInside, line(index, true) };
        if (!isExpanded && rect.contains(pos) && pos.y() > rect.top() + edge && pos.y() < rect.bottom() - edge)
            return Drop{ row->item, Place::LastInside, rect.adjusted(6, 1, -6, -1) };
    }
    return Drop{ row->item, lowerHalf ? Place::After : Place::Before, line(index, lowerHalf) };
}

void ServerRailView::setDrop(const std::optional<Drop> &next)
{
    drop = next;
    viewport()->update();
}

void ServerRailView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->source() == this && dragged && event->mimeData()->hasFormat(DragMimeType))
        event->acceptProposedAction();
    else
        event->ignore();
}

void ServerRailView::dragMoveEvent(QDragMoveEvent *event)
{
    QListView::dragMoveEvent(event); // scrolls near the ends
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

void ServerRailView::dragLeaveEvent(QDragLeaveEvent *event)
{
    setDrop(std::nullopt);
    QListView::dragLeaveEvent(event);
}

void ServerRailView::dropEvent(QDropEvent *event)
{
    QDragLeaveEvent done;
    QListView::dragLeaveEvent(&done); // stops the scrolling
    if (!dragged || !drop)
        return event->ignore();

    event->acceptProposedAction();
    // once the drag is over, as it can put up a message
    QMetaObject::invokeMethod(
            this, [this, row = *dragged, to = *drop]() { emit moveRequested(row.accountId, row.item, to.anchor, to.place); }, Qt::QueuedConnection);
    setDrop(std::nullopt);
}

void ServerRailView::paintEvent(QPaintEvent *event)
{
    QListView::paintEvent(event);
    if (!drop)
        return;

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor colour = palette().color(QPalette::Highlight);
    if (drop->place == Core::ServerOrder::Place::LastInside) {
        painter.setPen(QPen(colour, 2));
        painter.drawRoundedRect(drop->mark, 14, 14);
    } else {
        painter.fillRect(drop->mark, colour);
    }
}

} // namespace UI
} // namespace Acheron
