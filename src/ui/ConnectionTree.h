#pragma once

#include <QWidget>
#include <QStandardItemModel>
#include <QEvent>

class QTreeView;
class QLineEdit;
class QSortFilterProxyModel;
class ConnectionManager;

// ---------------------------------------------------------------------------
// ConnectionTree — left panel
//
// Displays groups and connections in a QTreeView backed by
// QStandardItemModel.  Double-click or Enter on a connection emits
// connectionActivated(uuid).
// ---------------------------------------------------------------------------

class ConnectionTree : public QWidget
{
    Q_OBJECT
public:
    explicit ConnectionTree(ConnectionManager *manager, QWidget *parent = nullptr);

    void reload();

signals:
    void editRequested(const QString &uuid);
    void connectionActivated(const QString &uuid);

private slots:
    void onItemActivated(const QModelIndex &index);
    void onContextMenu(const QPoint &pos);
    void onEditConnection();
    void onDeleteConnection();
    void onRenameItem();
    void onAddToCluster();

private:
    void buildModel();
    void populateGroup(QStandardItem *parentItem, const QString &groupUuid);

    static constexpr int UuidRole  = Qt::UserRole + 1;
    static constexpr int TypeRole  = Qt::UserRole + 2; // "group" | "connection"

    bool eventFilter(QObject *obj, QEvent *event) override;

    ConnectionManager        *m_manager        = nullptr;
    QTreeView                *m_view           = nullptr;
    QLineEdit                *m_search         = nullptr;
    QStandardItemModel       *m_model          = nullptr;
    QSortFilterProxyModel    *m_proxy          = nullptr;
    bool                      m_reloading      = false;
    QString                   m_dragSourceUuid;
    QString                   m_dragSourceType;
    QString                   m_dropTargetGroupUuid;
};
