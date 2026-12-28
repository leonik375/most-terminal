#include "KvV2Client.h"

#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPromise>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace {
bool isSecretPath(const QString &path)
{
    for (const QString &part : path.split('/')) {
        if (part.isEmpty() || part == "." || part == "..")
            return false;
        for (const QChar ch : part) {
            if (ch.category() == QChar::Other_Control)
                return false;
        }
    }
    return true;
}
}

QFuture<KvV2Result> KvV2Client::request(const QString &reference, QWidget *parent,
                                      const QJsonObject &data, qint64 expectedVersion)
{
    auto promise = std::make_shared<QPromise<KvV2Result>>();
    promise->start();
    auto future = promise->future();
    auto finish = [promise](const KvV2Result &result) {
        promise->addResult(result);
        promise->finish();
    };

    QUrl url(qEnvironmentVariable("BIFROST_KV_ADDR").trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty()
        || url.authority().contains('@') || url.hasQuery() || url.hasFragment()
        || (!url.path().isEmpty() && url.path() != "/")) {
        finish({{}, "Set BIFROST_KV_ADDR to the HTTPS origin of your Vault or OpenBao server."});
        return future;
    }

    const qsizetype separator = reference.indexOf(':');
    const QString mount = reference.left(separator);
    const QString path = reference.mid(separator + 1);
    if (separator <= 0 || !isSecretPath(mount) || !isSecretPath(path)) {
        finish({{}, "Enter a KV v2 reference in the form mount:path/to/secret."});
        return future;
    }

    if (m_token.isEmpty()) {
        bool accepted = false;
        const QString input = QInputDialog::getText(parent, "Vault / OpenBao",
            "Access token for " + url.authority(), QLineEdit::Password, {}, &accepted);
        if (!accepted) {
            future.cancel();
            promise->finish();
            return future;
        }

        const QByteArray token = input.trimmed().toLatin1();
        for (const char ch : token) {
            if (ch < 33 || ch > 126) {
                finish({{}, "Enter a valid access token."});
                return future;
            }
        }
        if (token.isEmpty()) {
            finish({{}, "Enter an access token."});
            return future;
        }
        m_token = token;
    }

    url.setPath("/v1/" + mount + "/data/" + path, QUrl::DecodedMode);
    QNetworkRequest request(url);
    request.setRawHeader("X-Vault-Token", m_token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    const bool writing = !data.isEmpty();
    QNetworkReply *reply;
    if (writing) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        const QJsonObject payload{
            {"options", QJsonObject{{"cas", expectedVersion}}},
            {"data", data}
        };
        reply = m_network.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    } else {
        reply = m_network.get(request);
    }
    QTimer::singleShot(10000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });

    constexpr qint64 maxResponseSize = 2 * 1024 * 1024;
    reply->setReadBufferSize(maxResponseSize + 1);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > maxResponseSize)
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, &m_network, [this, reply, finish, writing, token = m_token] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 || status == 403) {
            if (m_token == token)
                m_token.clear();
            finish({{}, "The server denied access. Check the token and its policy for this path."});
        } else if (status == 404) {
            finish({{}, "The KV v2 mount or secret was not found.", 0, !writing});
        } else if (writing && status >= 200 && status < 300
                   && reply->error() == QNetworkReply::NoError) {
            finish({{}, {}});
        } else if (writing && status == 400) {
            const auto response = QJsonDocument::fromJson(reply->readAll()).object();
            const auto errors = response.value("errors").toArray();
            for (const auto &error : errors) {
                if (error.toString().contains("check-and-set parameter did not match", Qt::CaseInsensitive)) {
                    finish({{}, "The shared profile revision changed.", 0, false, true});
                    return;
                }
            }
            finish({{}, "The server rejected the update. Check the KV v2 path and size limit."});
        } else if (status != 200 || reply->error() != QNetworkReply::NoError) {
            finish({{}, "The KV v2 request failed. Check the HTTPS server and its TLS certificate."});
        } else {
            const auto envelope = QJsonDocument::fromJson(reply->readAll()).object().value("data").toObject();
            const auto data = envelope.value("data");
            const auto version = envelope.value("metadata").toObject().value("version").toInteger();
            if (!data.isObject())
                finish({{}, "The server returned an invalid KV v2 response."});
            else
                finish({data.toObject(), {}, version});
        }
    });
    return future;
}
