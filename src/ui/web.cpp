#include "web.h"
#include "audio/source.h"
#include "audio/stream.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QSslConfiguration>
#include <QTimer>

#include <memory>

namespace lv::ui {

namespace {

constexpr qint64 kMost = 16 << 20; // of an answer. No page comes near, but music would never end

struct SystemProxy : QNetworkProxyFactory {
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& q) override { return systemProxyForQuery(q); }
};

} // namespace

void askServer(const bridge::SourceQuestion& q, bridge::SourceAnswer& a, const std::function<bool()>& unwanted) {
    const QUrl url(QString::fromStdString(q.path));
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https")) throw audio::Error("this is no address on the web");
    const bool post = q.method == "POST";
    if (!post && q.method != "GET") throw audio::Error("servers are not asked in this way");
    const audio::Network set = audio::networkNow();

    QNetworkRequest r(url);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    for (const auto what : {QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::CookieSaveControlAttribute}) r.setAttribute(what, QNetworkRequest::Manual); // those of the component stay
    r.setTransferTimeout(set.patience * 1000);
    r.setRawHeader("User-Agent", APP_NAME "/" APP_VERSION);
    for (const QByteArray& line : QByteArray::fromStdString(q.headers).split('\n')) {
        const auto colon = line.indexOf(':');
        const QByteArray name = line.left(colon).trimmed(), lower = name.toLower();
        // The rest is Qt's own business: what it packs, it also unpacks
        if (colon > 0 && !name.isEmpty() && lower != "accept-encoding" && lower != "content-length" && lower != "transfer-encoding" && lower != "connection" && lower != "host") r.setRawHeader(name, line.mid(colon + 1).trimmed());
    }
    if (post && !r.hasRawHeader("Content-Type")) r.setRawHeader("Content-Type", "application/x-www-form-urlencoded");
    if (!set.checkCertificates) {
        QSslConfiguration any = r.sslConfiguration();
        any.setPeerVerifyMode(QSslSocket::VerifyNone);
        r.setSslConfiguration(any);
    }

    QNetworkAccessManager manager;
    if (!set.proxy) manager.setProxyFactory(new SystemProxy);
    else if (set.proxy->empty()) manager.setProxy(QNetworkProxy::NoProxy);
    else {
        const QUrl p("http://" + QString::fromStdString(*set.proxy));
        manager.setProxy({QNetworkProxy::HttpProxy, p.host(), quint16(p.port(8080)), p.userName(), p.password()});
    }
    const std::unique_ptr<QNetworkReply> reply(post ? manager.post(r, QByteArray(reinterpret_cast<const char*>(q.body.data()), qsizetype(q.body.size()))) : manager.get(r));
    QEventLoop loop;
    QTimer look;
    bool much = false, stopped = false;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] { if (!much && reply->bytesAvailable() > kMost) { much = true; reply->abort(); } });
    QObject::connect(&look, &QTimer::timeout, &loop, [&] { if (!stopped && unwanted()) { stopped = true; reply->abort(); } });
    look.start(50);
    if (!reply->isFinished()) loop.exec();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (stopped) throw audio::Error("given up");
    if (much) throw audio::Error("too much at " + q.path);
    if (reply->error() != QNetworkReply::NoError && status < 400) throw audio::Error(reply->error() == QNetworkReply::OperationCanceledError ? "the server does not answer" : reply->errorString().toStdString());
    a.status = std::to_string(status) + " " + reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString().toStdString();
    for (auto& [name, value] : reply->rawHeaderPairs()) for (const QByteArray& one : value.split('\n')) a.headers += name.toStdString() + ": " + one.toStdString() + "\r\n";
    const QByteArray all = reply->readAll();
    a.body.assign(all.begin(), all.end());
}

} // namespace lv::ui
