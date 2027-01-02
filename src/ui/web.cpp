#include "web.h"
#include "audio/source.h"
#include "audio/stream.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QSslConfiguration>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>

namespace lv::ui {

namespace {

constexpr qint64 kMost = 16 << 20; // of an answer. No page comes near, but music would never end
constexpr qint64 kPart = 1 << 20, kAhead = 2 << 20; // of one with parts: in each, and how much waits here at most

struct SystemProxy : QNetworkProxyFactory {
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& q) override { return systemProxyForQuery(q); }
};

std::unique_ptr<QNetworkReply> begin(QNetworkAccessManager& manager, const bridge::SourceQuestion& q, const audio::Network& set) {
    const QUrl url(QString::fromStdString(q.path));
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https")) throw audio::Error("this is no address on the web");
    const bool post = q.method == "POST";
    if (!post && q.method != "GET") throw audio::Error("servers are not asked in this way");

    QNetworkRequest r(url);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    for (const auto what : {QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::CookieSaveControlAttribute}) r.setAttribute(what, QNetworkRequest::Manual); // those of the component stay
    if (q.parts) { // the time limit is ours, as the component may pause
        r.setRawHeader("Accept-Encoding", "identity"); // so that lengths and ranges are those of the file
        r.setAttribute(QNetworkRequest::Http2AllowedAttribute, false); // Qt would not make the server wait
    } else r.setTransferTimeout(set.patience * 1000);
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

    if (!set.proxy) manager.setProxyFactory(new SystemProxy);
    else if (set.proxy->empty()) manager.setProxy(QNetworkProxy::NoProxy);
    else {
        const QUrl p("http://" + QString::fromStdString(*set.proxy));
        manager.setProxy({QNetworkProxy::HttpProxy, p.host(), quint16(p.port(8080)), p.userName(), p.password()});
    }
    return std::unique_ptr<QNetworkReply>(post ? manager.post(r, QByteArray(reinterpret_cast<const char*>(q.body.data()), qsizetype(q.body.size()))) : manager.get(r));
}

int statusOf(const QNetworkReply& reply) { return reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); }
void describe(const QNetworkReply& reply, bridge::SourceAnswer& a) {
    a.status = std::to_string(statusOf(reply)) + " " + reply.attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString().toStdString();
    for (auto& [name, value] : reply.rawHeaderPairs()) for (const QByteArray& one : value.split('\n')) a.headers += name.toStdString() + ": " + one.toStdString() + "\r\n";
}

} // namespace

void askServer(const bridge::SourceQuestion& q, bridge::SourceAnswer& a, const std::function<bool()>& unwanted) {
    QNetworkAccessManager manager;
    const auto reply = begin(manager, q, audio::networkNow());
    QEventLoop loop;
    QTimer look;
    bool much = false, stopped = false;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply.get(), &QNetworkReply::readyRead, &loop, [&] { if (!much && reply->bytesAvailable() > kMost) { much = true; reply->abort(); } });
    QObject::connect(&look, &QTimer::timeout, &loop, [&] { if (!stopped && unwanted()) { stopped = true; reply->abort(); } });
    look.start(50);
    if (!reply->isFinished()) loop.exec();

    if (stopped) throw audio::Error("given up");
    if (much) throw audio::Error("too much at " + q.path);
    if (reply->error() != QNetworkReply::NoError && statusOf(*reply) < 400) throw audio::Error(reply->error() == QNetworkReply::OperationCanceledError ? "the server does not answer" : reply->errorString().toStdString());
    describe(*reply, a);
    const QByteArray all = reply->readAll();
    a.body.assign(all.begin(), all.end());
}

// Answers with parts

namespace {

// One of them. Lives in the thread, and answers once for the question, and once for each More
class Parts : public QObject {
public:
    Parts(std::unique_ptr<QNetworkAccessManager> manager, const bridge::SourceQuestion& q, const audio::Network& set, const WebParts::Answer& answer, std::function<void()> ended) : checked(set.checkCertificates), waits_(q.number), answer_(answer), ended_(std::move(ended)), manager_(std::move(manager)) {
        patience_.setSingleShot(true);
        patience_.setInterval(set.patience * 1000);
        connect(&patience_, &QTimer::timeout, this, [this] { late_ = true; reply_->abort(); });
        reply_ = begin(*manager_, q, set);
        reply_->setReadBufferSize(kAhead); // the server waits while that is full
        const auto look = [this] { if (waits_) patience_.start(); go(); };
        connect(reply_.get(), &QNetworkReply::metaDataChanged, this, look);
        connect(reply_.get(), &QNetworkReply::readyRead, this, look);
        connect(reply_.get(), &QNetworkReply::uploadProgress, this, [this] { if (waits_) patience_.start(); });
        connect(reply_.get(), &QNetworkReply::finished, this, look, Qt::QueuedConnection);
        patience_.start();
    }
    ~Parts() override { leave(); }
    std::unique_ptr<QNetworkAccessManager> leave() { // for the next one
        if (reply_) {
            reply_->disconnect(this);
            reply_->abort();
            reply_.reset();
        }
        return std::move(manager_);
    }
    void more(uint32_t number) {
        if (waits_) return say(number, "one part after the other");
        waits_ = number;
        patience_.start();
        go();
    }
    bool over() const { return over_; } // the last answer was given
    const bool checked; // the certificate

private:
    void say(uint32_t number, const std::string& problem) {
        bridge::SourceAnswer a;
        a.number = number;
        a.problem = problem;
        answer_(a);
    }
    void go() {
        if (!waits_ || over_ || !reply_) return;
        const bool done = reply_->isFinished();
        const int status = statusOf(*reply_);
        bridge::SourceAnswer a;
        a.number = waits_;
        if (!begun_) {
            const bool leads = status / 100 == 3 && reply_->hasRawHeader("Location"); // elsewhere, which Qt follows
            if (!done && (!status || leads)) return;
            if (!status || (done && reply_->error() != QNetworkReply::NoError && status < 400)) return fail();
            begun_ = true;
            bool known = false;
            const qint64 length = reply_->rawHeader("Content-Length").toLongLong(&known);
            if (known && !reply_->hasRawHeader("Content-Encoding")) length_ = length;
            describe(*reply_, a);
        } else if (const qint64 there = reply_->bytesAvailable(); there > 0) {
            a.body.resize(size_t(std::min(there, kPart)));
            const qint64 got = reply_->read(reinterpret_cast<char*>(a.body.data()), qint64(a.body.size()));
            if (got <= 0) return fail();
            a.body.resize(size_t(got));
            given_ += got;
        } else if (!done) return;
        else if ((reply_->error() != QNetworkReply::NoError && status < 400) || (length_ >= 0 && given_ < length_)) return fail();
        else over_ = true;
        waits_ = 0;
        patience_.stop();
        answer_(a);
        if (over_) ended_();
    }
    void fail() {
        over_ = true;
        patience_.stop();
        const auto error = reply_->error();
        say(std::exchange(waits_, 0), late_ ? "the server does not answer" : error == QNetworkReply::NoError ? "the connection broke off" : reply_->errorString().toStdString());
        ended_();
    }

    uint32_t waits_; // the number of what is to be answered next. 0: nothing, and then no time runs
    const WebParts::Answer& answer_;
    const std::function<void()> ended_;
    std::unique_ptr<QNetworkAccessManager> manager_;
    std::unique_ptr<QNetworkReply> reply_;
    QTimer patience_;
    qint64 length_ = -1, given_ = 0;
    bool begun_ = false, over_ = false, late_ = false;
};

} // namespace

struct WebParts::Shared {
    const Answer answer;
    std::mutex mutex; // for these two
    std::set<uint32_t> numbers; // that are not at their end
    bool started = false;
    std::atomic<bool> over{false};
    QThread thread;
    QObject inside; // lives in the thread
    // Kept with their connections for what comes next. Each serves one at a time, as Qt opens only six connections to a server for
    // all of a manager, and one that a component leaves open would hold up the others.
    std::vector<std::unique_ptr<QNetworkAccessManager>> spare;
    std::unique_ptr<QTimer> idle; // only for the thread; drops spare managers after 30 s of rest
    bool checked = true; // whether the certificates of those were
    std::map<uint32_t, std::unique_ptr<Parts>> all; // only for the thread

    explicit Shared(Answer a) : answer([this, a = std::move(a)](const bridge::SourceAnswer& s) { if (!over) a(s); }) { inside.moveToThread(&thread); } // here, as only its own thread may do that
    void refuse(uint32_t number, const std::string& problem) {
        bridge::SourceAnswer a;
        a.number = number;
        a.problem = problem;
        answer(a);
    }
    void end(uint32_t number) {
        { std::lock_guard lock(mutex); numbers.erase(number); }
        if (const auto at = all.find(number); at != all.end()) {
            if (at->second && at->second->checked == checked && spare.size() < 4) spare.push_back(at->second->leave());
            all.erase(at);
        }
        if (!over && all.empty() && !spare.empty()) {
            if (!idle) {
                idle = std::make_unique<QTimer>();
                idle->setSingleShot(true);
                idle->setInterval(30000);
                QObject::connect(idle.get(), &QTimer::timeout, &inside, [this] { if (all.empty()) spare.clear(); });
            }
            idle->start();
        }
    }
    void take(const bridge::SourceQuestion& q) {
        if (over) return;
        if (q.kind == bridge::SourceQuestion::Close) return end(q.source);
        if (q.kind == bridge::SourceQuestion::Web) {
            if (idle) idle->stop();
            try {
                const audio::Network set = audio::networkNow();
                if (std::exchange(checked, set.checkCertificates) != set.checkCertificates) spare.clear(); // not over a connection that nobody checked
                std::unique_ptr<QNetworkAccessManager> manager;
                if (spare.empty()) manager = std::make_unique<QNetworkAccessManager>();
                else { manager = std::move(spare.back()); spare.pop_back(); }
                all[q.number] = std::make_unique<Parts>(std::move(manager), q, set, answer, [this, n = q.number] { QMetaObject::invokeMethod(&inside, [this, n] { end(n); }, Qt::QueuedConnection); }); // it is at work now
            } catch (const std::exception& e) { end(q.number); refuse(q.number, e.what()); }
            return;
        }
        const auto at = all.find(q.source);
        if (at == all.end() || at->second->over()) return refuse(q.number, "this is not open");
        at->second->more(q.number);
    }
};

WebParts::WebParts(Answer answer) : shared_(std::make_unique<Shared>(std::move(answer))) {}
WebParts::~WebParts() {
    shared_->over = true;
    if (!shared_->started) return;
    QMetaObject::invokeMethod(&shared_->inside, [s = shared_.get()] { s->idle.reset(); s->all.clear(); s->spare.clear(); s->thread.quit(); });
    shared_->thread.wait();
}
bool WebParts::ask(const bridge::SourceQuestion& q) {
    using Kind = bridge::SourceQuestion;
    if (q.kind != Kind::More && q.kind != Kind::Close && !(q.kind == Kind::Web && q.parts)) return false;
    std::lock_guard lock(shared_->mutex);
    if (q.kind == Kind::Close && !shared_->numbers.count(q.source)) return false;
    if (q.kind == Kind::Web) shared_->numbers.insert(q.number);
    if (!std::exchange(shared_->started, true)) shared_->thread.start();
    QMetaObject::invokeMethod(&shared_->inside, [s = shared_.get(), q] { s->take(q); }, Qt::QueuedConnection);
    return true;
}

} // namespace lv::ui
