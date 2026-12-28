#pragma once

#include <QFuture>
#include <QJsonObject>
#include <QNetworkAccessManager>

class QWidget;

struct KvV2Result {
    QJsonObject data;
    QString error;
    qint64 version = 0;
    bool missing = false;
    bool conflict = false;
};

class KvV2Client
{
public:
    // An empty document performs a read. Version zero creates a new entry.
    QFuture<KvV2Result> request(const QString &reference, QWidget *parent,
                                const QJsonObject &data = {}, qint64 expectedVersion = 0);

private:
    QNetworkAccessManager m_network;
    QByteArray m_token;
};
