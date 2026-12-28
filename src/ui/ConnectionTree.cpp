#include "ConnectionTree.h"
#include "core/ConnectionManager.h"

#include <QTreeView>
#include <QLineEdit>
#include <QInputDialog>
#include <QVBoxLayout>
#include <QStandardItem>
#include <QSortFilterProxyModel>
#include <QMenu>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QApplication>
#include <QStyle>
#include <QMouseEvent>
#include <QDropEvent>
#include <QTimer>

ConnectionTree::ConnectionTree(ConnectionManager *manager, QWidget *parent)
    : QWidget(parent), m_manager(manager)
{
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search connections…");
    m_search->setClearButtonEnabled(true);

    m_model = new QStandardItemModel(this);
    m_model->setHorizontalHeaderLabels({"Connections"});

    m_proxy = new QSortFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterRole(Qt::DisplayRole);
    m_proxy->setRecursiveFilteringEnabled(true);

    m_view = new QTreeView(this);
    m_view->setModel(m_proxy);
    m_view->setHeaderHidden(true);
    m_view->setUniformRowHeights(true);
    m_view->setExpandsOnDoubleClick(false);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setDragDropMode(QAbstractItemView::InternalMove);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(m_search);
    layout->addWidget(m_view);

    connect(m_search, &QLineEdit::textChanged,
            m_proxy,  qOverload<const QString&>(&QSortFilterProxyModel::setFilterFixedString));
    connect(m_view, &QTreeView::activated,
            this,   &ConnectionTree::onItemActivated);
    connect(m_view, &QTreeView::customContextMenuRequested,
            this,   &ConnectionTree::onContextMenu);

    m_view->viewport()->installEventFilter(this);

    reload();

    // Connect AFTER initial reload so the first population doesn't trigger persistence.
    // QStandardItemModel drag-and-drop uses removeRow+insertRow, so rowsInserted fires
    // (not rowsMoved) when an item is dropped into a new parent.
}

void ConnectionTree::reload()
{
    m_reloading = true;

    // Remember expanded groups
    QSet<QString> expanded;
    std::function<void(QStandardItem*)> collect = [&](QStandardItem *item) {
        for (int i = 0; i < item->rowCount(); ++i) {
            auto *child = item->child(i);
            if (child->data(TypeRole).toString() == "group") {
                const QModelIndex idx = m_proxy->mapFromSource(m_model->indexFromItem(child));
                if (m_view->isExpanded(idx))
                    expanded.insert(child->data(UuidRole).toString());
                collect(child);
            }
        }
    };
    collect(m_model->invisibleRootItem());

    m_model->removeRows(0, m_model->rowCount());
    populateGroup(m_model->invisibleRootItem(), {});
    m_view->expandAll();

    m_reloading = false;
}

void ConnectionTree::populateGroup(QStandardItem *parentItem, const QString &groupUuid)
{
    // Child groups
    for (const Group &g : m_manager->groups()) {
        if (g.parentUuid != groupUuid) continue;

        auto *gItem = new QStandardItem(
            qApp->style()->standardIcon(QStyle::SP_DirIcon), g.name);
        gItem->setData("group",  TypeRole);
        gItem->setData(g.uuid,   UuidRole);
        gItem->setEditable(false);
        parentItem->appendRow(gItem);
        populateGroup(gItem, g.uuid);
    }

    // Connections in this group
    for (const Connection &c : m_manager->connectionsInGroup(groupUuid)) {
        auto *cItem = new QStandardItem(
            qApp->style()->standardIcon(QStyle::SP_ComputerIcon), c.name);
        cItem->setData("connection", TypeRole);
        cItem->setData(c.uuid,       UuidRole);
        cItem->setEditable(false);
        cItem->setToolTip(QStringLiteral("%1@%2:%3")
                          .arg(c.username, c.host)
                          .arg(c.port));
        parentItem->appendRow(cItem);
    }
}

void ConnectionTree::onItemActivated(const QModelIndex &proxyIndex)
{
    const QModelIndex idx = m_proxy->mapToSource(proxyIndex);
    auto *item = m_model->itemFromIndex(idx);
    if (!item) return;

    if (item->data(TypeRole).toString() == "connection")
        emit connectionActivated(item->data(UuidRole).toString());
    else
        m_view->setExpanded(proxyIndex, !m_view->isExpanded(proxyIndex));
}

void ConnectionTree::onContextMenu(const QPoint &pos)
{
    const QModelIndex proxyIndex = m_view->indexAt(pos);
    if (!proxyIndex.isValid()) return;

    const QModelIndex idx = m_proxy->mapToSource(proxyIndex);
    auto *item = m_model->itemFromIndex(idx);
    if (!item) return;

    const QString type = item->data(TypeRole).toString();

    QMenu menu(this);
    if (type == "connection") {
        menu.addAction("Open",   this, [this, item]() {
            emit connectionActivated(item->data(UuidRole).toString());
        });
        menu.addAction("Edit…",  this, &ConnectionTree::onEditConnection);
        menu.addAction("Delete", this, &ConnectionTree::onDeleteConnection);
        menu.addSeparator();
        menu.addAction("Add to Cluster", this, &ConnectionTree::onAddToCluster);
    } else {
        menu.addAction("Rename…", this, &ConnectionTree::onRenameItem);
        menu.addAction("Delete",  this, &ConnectionTree::onDeleteConnection);
    }
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

void ConnectionTree::onEditConnection()
{
    const QModelIndex idx = m_proxy->mapToSource(m_view->currentIndex());
    auto *item = m_model->itemFromIndex(idx);
    if (!item || item->data(TypeRole).toString() != "connection") return;

    emit editRequested(item->data(UuidRole).toString());
}

void ConnectionTree::onDeleteConnection()
{
    const QModelIndex idx = m_proxy->mapToSource(m_view->currentIndex());
    auto *item = m_model->itemFromIndex(idx);
    if (!item) return;

    const QString type = item->data(TypeRole).toString();
    const QString uuid = item->data(UuidRole).toString();

    if (type == "connection")
        m_manager->deleteConnection(uuid);
    else
        m_manager->deleteGroup(uuid);
}

void ConnectionTree::onRenameItem()
{
    const QModelIndex idx = m_proxy->mapToSource(m_view->currentIndex());
    auto *item = m_model->itemFromIndex(idx);
    if (!item) return;

    const QString type = item->data(TypeRole).toString();
    const QString uuid = item->data(UuidRole).toString();
    const QString current = item->text();

    bool ok = false;
    const QString newName = QInputDialog::getText(this, "Rename", "New name:",
                                                  QLineEdit::Normal, current, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName == current) return;

    if (type == "group") {
        auto groups = m_manager->groups();
        for (auto g : groups) {
            if (g.uuid == uuid) {
                g.name = newName.trimmed();
                m_manager->updateGroup(g);
                break;
            }
        }
    } else {
        Connection conn = m_manager->connectionByUuid(uuid);
        if (conn.uuid.isEmpty()) return;
        conn.name = newName.trimmed();
        m_manager->updateConnection(conn);
    }
}

void ConnectionTree::onAddToCluster()
{
    // TODO: integrate with ClusterManager via MainWindow signal
}

bool ConnectionTree::eventFilter(QObject *obj, QEvent *event)
{
    if (obj != m_view->viewport())
        return QWidget::eventFilter(obj, event);

    if (event->type() == QEvent::MouseButtonPress) {
        const auto *me = static_cast<QMouseEvent *>(event);
        const QModelIndex proxyIdx = m_view->indexAt(me->pos());
        if (proxyIdx.isValid()) {
            const QModelIndex srcIdx = m_proxy->mapToSource(proxyIdx);
            auto *item = m_model->itemFromIndex(srcIdx);
            if (item) {
                m_dragSourceUuid = item->data(UuidRole).toString();
                m_dragSourceType = item->data(TypeRole).toString();
            }
        } else {
            m_dragSourceUuid.clear();
            m_dragSourceType.clear();
        }
    }
    else if (event->type() == QEvent::Drop) {
        if (m_dragSourceUuid.isEmpty())
            return QWidget::eventFilter(obj, event);

        // Read drop target BEFORE the model processes the event
        const auto *de = static_cast<QDropEvent *>(event);
        const QModelIndex proxyIdx = m_view->indexAt(de->position().toPoint());
        QString targetGroupUuid;
        if (proxyIdx.isValid()) {
            const QModelIndex srcIdx = m_proxy->mapToSource(proxyIdx);
            auto *targetItem = m_model->itemFromIndex(srcIdx);
            if (targetItem && targetItem->data(TypeRole).toString() == "group")
                targetGroupUuid = targetItem->data(UuidRole).toString();
        }

        const QString uuid = m_dragSourceUuid;
        const QString type = m_dragSourceType;
        m_dragSourceUuid.clear();
        m_dragSourceType.clear();

        // Defer the DB write until after the model finishes its own drop handling
        QTimer::singleShot(0, this, [this, uuid, type, targetGroupUuid]() {
            if (type == "connection") {
                m_manager->moveConnection(uuid, targetGroupUuid);
            } else if (type == "group") {
                for (auto g : m_manager->groups()) {
                    if (g.uuid == uuid) {
                        g.parentUuid = targetGroupUuid;
                        m_manager->updateGroup(g);
                        break;
                    }
                }
            }
        });
    }

    return QWidget::eventFilter(obj, event);
}
