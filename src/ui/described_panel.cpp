#include "described_panel.h"
#include "described_text.h"
#include "described_tree.h"
#include "library_actions.h"

#include <QLabel>
#include <QVBoxLayout>

namespace lv::ui {

DescribedPanel::DescribedPanel(Controller* controller, const components::Component& component, const bridge::Described& what, QWidget* parent)
    : QWidget(parent), c_(controller), component_(component), what_(what), note_(new QLabel) {
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    note_->setAlignment(Qt::AlignCenter);
    note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(note_);
    // Its worker is to end when another one takes its place, or both would tell a server what is played
    again_.setSingleShot(true);
    again_.setInterval(0);
    connect(&again_, &QTimer::timeout, this, [this] {
        close();
        if (isVisible()) open();
    });
    const auto replaced = [this](const QString& path) { if (qt(component_.path) == path && (host_ || asked_)) again_.start(); };
    connect(c_, &Controller::listenerReplaced, this, replaced);
    connect(c_, &Controller::componentSettingsChanged, this, replaced);
    if (what_.kind != bridge::Described::Text) return;
    connect(c_, &Controller::stateChanged, this, &DescribedPanel::place);
    connect(c_, &Controller::positionChanged, this, &DescribedPanel::place);
}
DescribedPanel::~DescribedPanel() { close(); }

void DescribedPanel::showEvent(QShowEvent*) { if (!host_ && !asked_) open(); }

void DescribedPanel::say(const QString& text) {
    note_->setText(text);
    note_->show();
}

void DescribedPanel::close() {
    asked_.reset();
    delete view_; // first, as it tells the component
    if (host_) c_->closePages(std::move(host_), nullptr, false);
    host_.reset();
}

void DescribedPanel::open() {
    say("");
    asked_ = std::make_shared<int>();
    c_->openDescribed(component_, false, [this, self = QPointer(this), c = c_, weak = std::weak_ptr(asked_)](Controller::HostRef host, DescribedLink* link, const QString& problem) {
        if (!self || weak.expired()) { if (host) c->closePages(std::move(host), nullptr, false); return; }
        if (!host || !link) return say(qt(what_.name) + " cannot be shown: " + (problem.isEmpty() ? "its worker ended" : problem));
        host_ = std::move(host);
        auto view = link->open(what_.id);
        if (what_.kind == bridge::Described::Tree) {
            const auto use = [c](const char* id) { return [c, id = QString(id)](const Tracks& tracks, const QString& name) { act(c, id, tracks, name); }; };
            DescribedTree::Actions actions{use("play"), use("add"), use("new"), [c](const Tracks& tracks, const QString& name) {
                const QString chosen = c->settings().value("album_list/double_click").toString(); // as there
                act(c, chosen.isEmpty() ? "play" : chosen, tracks, name);
            }, [c](const std::vector<bridge::TrackData>& data) { return c->resolveTracks(data); }};
            auto* tree = new DescribedTree(std::move(view), std::move(actions));
            connect(tree, &DescribedTree::againWanted, &again_, qOverload<>(&QTimer::start));
            const QString place = "described/" + qt(what_.id) + "/place";
            std::vector<std::string> way;
            for (auto& id : c->settings().value(place).toStringList()) way.push_back(std8(id));
            if (!way.empty()) tree->goTo(std::move(way));
            connect(tree, &DescribedTree::placeChanged, c, [c, place](const std::vector<std::string>& now) {
                QStringList ids;
                for (auto& id : now) ids << qt(id);
                c->settings().setValue(place, ids);
            });
            show(tree);
        } else {
            auto* text = new DescribedText(std::move(view));
            connect(text, &DescribedText::againWanted, &again_, qOverload<>(&QTimer::start));
            connect(text, &DescribedText::seekWanted, c_, &Controller::seek);
            text_ = text;
            show(text);
            place();
        }
    });
}

void DescribedPanel::show(QWidget* w) {
    note_->hide();
    view_ = w;
    setFocusProxy(w);
    layout()->addWidget(w);
}

void DescribedPanel::place() {
    if (text_) text_->setPosition(c_->track() ? c_->status().position : -1, c_->state() == Controller::State::Playing);
}

} // namespace lv::ui
