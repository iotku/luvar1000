// For tests: scripts run in gjs, which many desktops have, instead of the engine that the player is built with. It is
// another process, too slow for a player, but real JavaScript, so that everything around the engine can be tried.
#pragma once
#include "ui/script/engine.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

#include <map>

namespace lv::ui::script {

class GjsEngine : public Engine {
public:
    static bool available() { return !QStandardPaths::findExecutable("gjs").isEmpty(); }
    GjsEngine() {
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process_.start("gjs", {GJS_ENGINE});
        if (!process_.waitForStarted()) throw Error("gjs does not start");
    }
    ~GjsEngine() override { *alive_ = false; process_.kill(); process_.waitForFinished(); }
    const char* name() const override { return "gjs"; }

    void define(const std::vector<Member>& members) override {
        members_ = members;
        QJsonArray all;
        for (auto& m : members_) all.append(QJsonObject{{"type", int(m.type)}, {"owner", QString(m.owner)}, {"name", QString(m.name)}});
        exchange({{"define", all}});
    }
    Value run(const QString& source, const QString& file) override { return exchange({{"run", source}, {"file", file}}); }
    bool has(const QString& f) override { const Value v = exchange({{"has", f}}); return v.get<bool>() && *v.get<bool>(); }
    Value call(const QString& f, const List& args) override { return exchange({{"call", f}, {"args", packed(args)}}); }
    Value call(const Function& f, const List& args) override {
        const auto* n = dynamic_cast<Number*>(f.get());
        if (!n || n->engine != this) throw Error("this function belongs to another script");
        return exchange({{"function", n->number}, {"args", packed(args)}});
    }
    size_t memory() override { return 1; }

private:
    struct Number : ScriptFunction { GjsEngine* engine; int number; Number(GjsEngine* e, int n) : engine(e), number(n) {} };
    QJsonArray packed(const List& l) { QJsonArray a; for (auto& v : l) a.append(pack(v)); return a; }
    QJsonObject pack(const Value& v) {
        if (v.get<std::monostate>()) return {{"is", "undefined"}};
        if (const auto* b = v.get<bool>()) return {{"is", "plain"}, {"v", *b}};
        if (v.get<double>()) return {{"is", "number"}, {"v", toText(v)}};
        if (const auto* s = v.get<QString>()) return {{"is", "plain"}, {"v", *s}};
        if (const auto* l = v.get<List>()) return {{"is", "list"}, {"v", packed(*l)}};
        if (const auto* m = v.get<Map>()) { QJsonArray a; for (auto& [k, i] : *m) a.append(QJsonArray{k, pack(i)}); return {{"is", "map"}, {"v", a}}; }
        if (const auto* o = v.get<Object>()) { objects_.push_back(*o); return {{"is", "object"}, {"kind", (*o)->kind()}, {"v", int(objects_.size()) - 1}}; }
        if (const auto* f = v.get<Function>()) if (const auto* n = dynamic_cast<Number*>(f->get()); n && n->engine == this) return {{"is", "function"}, {"v", n->number}};
        return {{"is", "plain"}, {"v", QJsonValue()}};
    }
    Value unpack(const QJsonObject& o) {
        const QString is = o["is"].toString();
        const QJsonValue v = o["v"];
        if (is == "undefined") return {};
        if (is == "number") { const QString s = v.toString(); return s == "NaN" ? NAN : s == "Infinity" ? INFINITY : s == "-Infinity" ? -INFINITY : s.toDouble(); }
        if (is == "function") return Function(std::make_shared<Number>(this, v.toInt()));
        if (is == "object") { Value out; out.is = objects_.at(size_t(v.toInt())); return out; }
        if (is == "list") { List l; for (auto i : v.toArray()) l.push_back(unpack(i.toObject())); return l; }
        if (is == "map") { Map m; for (auto i : v.toArray()) m.emplace_back(i.toArray()[0].toString(), unpack(i.toArray()[1].toObject())); return m; }
        if (v.isBool()) return v.toBool();
        if (v.isString()) return v.toString();
        return nullptr;
    }
    void write(const QJsonObject& o) { process_.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n"); }
    QJsonObject read() {
        while (!process_.canReadLine()) {
            if (clock().over()) { process_.kill(); throw Stopped("the script took too long and was stopped"); }
            if (process_.state() != QProcess::Running) throw Stopped("the script took too much memory and was stopped");
            process_.waitForReadyRead(int(std::clamp<int64_t>(clock().left().count(), 1, 100)));
        }
        return QJsonDocument::fromJson(process_.readLine()).object();
    }
    Value exchange(const QJsonObject& message) {
        write(message);
        for (;;) {
            const QJsonObject m = read();
            if (m.contains("done")) return unpack(m["done"].toObject());
            if (m.contains("failed")) throw Error(m["failed"].toString());
            const auto& member = members_.at(size_t(m["host"].toInt()));
            List args;
            for (auto a : m["args"].toArray()) args.push_back(unpack(a.toObject()));
            const int self = m["self"].toInt();
            Object me = self >= 0 ? objects_.at(size_t(self)) : nullptr;
            const auto alive = alive_;
            try {
                if (member.owner.size() && member.owner[0] >= 'A' && member.owner[0] <= 'Z' && (!me || member.owner != me->kind())) throw Error("this is no " + QString(member.owner));
                const Value out = member.call(me.get(), Args(args));
                write({{"answer", pack(out)}});
            } catch (const Stopped&) { process_.kill(); throw; }
            catch (const std::exception& e) { write({{"answer", QJsonValue()}, {"problem", QString("%1%2: %3").arg(QString(member.owner) + (member.owner.isEmpty() ? "" : "."), QString(member.name), e.what())}}); }
        }
    }
    QProcess process_;
    std::vector<Member> members_;
    std::vector<Object> objects_; // until it ends
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace lv::ui::script
