#include "item_details.h"
#include "styling.h"
#include "../playlist_columns.h"

#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTextBlock>
#include <QTextFrame>
#include <QVBoxLayout>

namespace lv::ui::columns {

const char* const ItemDetails::kPattern = "$set_format(font-size: $add(%default_font_size%,4); font-weight: bold)%title%$reset_format()$crlf()%artist%[$crlf()%album%[ '('%date%')']]";

ItemDetails::ItemDetails(Controller* controller, const QJsonObject& node, QWidget* parent)
    : QTextEdit(parent), c_(controller), across_(std::clamp(node["across"].toInt(1), 0, 2)), down_(std::clamp(node["down"].toInt(1), 0, 2)), wraps_(node["wraps"].toBool(true)) {
    setObjectName("item_details");
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setMinimumSize(20, 20);
    for (auto changed : {&Controller::trackChanged, &Controller::songChanged, &Controller::stateChanged, &Controller::selectionChanged, &Controller::statisticsChanged, &Controller::listsChanged})
        connect(c_, changed, this, &ItemDetails::reload);
    connect(c_, &Controller::styleChanged, this, [this] { text_.clear(); reload(); });
    connect(c_, &Controller::positionChanged, this, [this] { if (showsTime(pattern_)) reload(); });
    setPattern(node["pattern"].toString(kPattern));
}
void ItemDetails::save(QJsonObject& node) const {
    node["pattern"] = pattern_;
    node["across"] = across_;
    node["down"] = down_;
    node["wraps"] = wraps_;
}
void ItemDetails::setPattern(const QString& pattern) {
    pattern_ = pattern;
    format_ = core::TitleFormat(std8(marked(pattern)));
    text_.clear();
    reload();
}
void ItemDetails::setPlace(int across, int down, bool wraps) {
    across_ = across;
    down_ = down;
    wraps_ = wraps;
    text_.clear();
    reload();
}

void ItemDetails::changeEvent(QEvent* e) {
    QTextEdit::changeEvent(e);
    if (e->type() == QEvent::FontChange) QMetaObject::invokeMethod(this, [this] { text_.clear(); reload(); }, Qt::QueuedConnection);
}
void ItemDetails::reload() {
    const core::TrackRef t = c_->viewed();
    QString text;
    if (t) {
        const auto playing = t == c_->track() ? c_->extra() : core::TitleFormat::Extra{};
        text = qt(format_(*t, [&](std::string_view name) -> std::optional<core::Value> {
            if (name == "default_font_size") return core::Value{std8(QString::number(QFontInfo(font()).pointSizeF(), 'f', 1)), true};
            if (name == "default_font_face") return core::Value{std8(font().family()), true};
            return playing ? playing(name) : std::nullopt;
        }));
    }
    if (text == text_ && (!text.isEmpty() || document()->isEmpty())) return;
    text_ = text;
    setLineWrapMode(wraps_ ? WidgetWidth : NoWrap);
    showMarked(document(), text, font());
    QTextCursor all(document());
    all.select(QTextCursor::Document);
    QTextBlockFormat side;
    side.setAlignment(across_ == 0 ? Qt::AlignLeft : across_ == 1 ? Qt::AlignHCenter : Qt::AlignRight);
    all.mergeBlockFormat(side);
    place();
}
void ItemDetails::place() { // puts the text at the top, in the middle or at the bottom
    if (std::exchange(placing_, true)) return;
    QTextFrameFormat f = document()->rootFrame()->frameFormat();
    const double usual = document()->documentMargin();
    f.setTopMargin(usual);
    document()->rootFrame()->setFrameFormat(f);
    const double free = viewport()->height() - document()->size().height();
    if (down_ && free > 1) {
        f.setTopMargin(usual + std::floor(free * down_ / 2));
        document()->rootFrame()->setFrameFormat(f);
    }
    placing_ = false;
}
void ItemDetails::resizeEvent(QResizeEvent* e) {
    QTextEdit::resizeEvent(e);
    place();
}

void ItemDetails::edit() {
    auto* d = new QDialog(window());
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setObjectName("item_details_text");
    d->setWindowTitle("Item details");
    d->resize(620, 340);
    auto* text = new QPlainTextEdit(pattern_);
    auto* about = new QLabel("Title formatting. <tt>$crlf()</tt> begins a new line, <tt>$rgb(200,80,0)</tt> sets a colour, <tt>$set_format(font-size: 14; font-weight: bold)</tt> a font, and <tt>$reset_format()</tt> ends it.");
    about->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply | QDialogButtonBox::RestoreDefaults);
    auto* all = new QVBoxLayout(d);
    all->addWidget(text, 1);
    all->addWidget(about);
    all->addWidget(buttons);
    const auto apply = [panel = QPointer<ItemDetails>(this), text] { if (panel) panel->setPattern(text->toPlainText()); };
    connect(buttons, &QDialogButtonBox::accepted, d, [d, apply] { apply(); d->accept(); });
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, d, apply);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, text, [text] { text->setPlainText(kPattern); });
    d->show();
}
void ItemDetails::fillMenu(QMenu* menu) {
    menu->addAction("Edit text...", this, &ItemDetails::edit);
    menu->addSeparator();
    const auto option = [&](const QString& name, bool on, auto set) { auto* a = menu->addAction(name, this, set); a->setCheckable(true); a->setChecked(on); };
    constexpr const char *kAcross[] = {"Left", "Centre", "Right"}, *kDown[] = {"Top", "Middle", "Bottom"};
    for (int i = 0; i < 3; ++i) option(kAcross[i], across_ == i, [this, i] { setPlace(i, down_, wraps_); });
    menu->addSeparator();
    for (int i = 0; i < 3; ++i) option(kDown[i], down_ == i, [this, i] { setPlace(across_, i, wraps_); });
    menu->addSeparator();
    option("Wrap long lines", wraps_, [this] { setPlace(across_, down_, !wraps_); });
}
void ItemDetails::contextMenuEvent(QContextMenuEvent* e) {
    QMenu menu;
    if (textCursor().hasSelection()) { menu.addAction("Copy", this, &QTextEdit::copy); menu.addSeparator(); }
    fillMenu(&menu);
    menu.exec(e->globalPos());
}

} // namespace lv::ui::columns
