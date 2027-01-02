#include "styling.h"
#include "../controller.h"

#include <QFont>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <map>

namespace lv::ui::columns {

namespace {
// A mark is kBegin, a letter, parts with kNext between them, kEnd
constexpr char kBegin = 1, kNext = 2, kEnd = 3;

enum class Keep { Text, Colours, Marks };

class Rewriter {
    const std::string s_;
    const Keep keep_;
    size_t at_ = 0;
    int depth_ = 0;

    struct Mistake {};

    std::string until(char c) { // the character too
        const size_t end = s_.find(c, at_);
        if (end == s_.npos) throw Mistake{};
        const std::string out = s_.substr(at_, end + 1 - at_);
        at_ = end + 1;
        return out;
    }
    std::string sequence(std::string_view end) {
        if (++depth_ > 150) throw Mistake{};
        std::string out;
        for (;;) {
            if (at_ == s_.size()) { if (!end.empty()) throw Mistake{}; break; }
            const char c = s_[at_];
            if (end.find(c) != end.npos) break;
            ++at_;
            if (c == '\'' || c == '%') out += c + until(c);
            else if (c == '[') { out += '[' + sequence("]") + ']'; ++at_; }
            else if (c == '$' && at_ < s_.size() && s_[at_] == '$') { out += "$$"; ++at_; }
            else if (c == '$') out += call();
            else out += c;
        }
        --depth_;
        return out;
    }
    std::string call() {
        const size_t open = s_.find('(', at_);
        if (open == s_.npos) throw Mistake{};
        std::string name = s_.substr(at_, open - at_);
        at_ = open + 1;
        std::vector<std::string> a;
        if (at_ < s_.size() && s_[at_] == ')') ++at_;
        else do a.push_back(sequence(",)")); while (s_[at_++] == ',');
        std::string lower = name;
        for (char& c : lower) c = char(tolower(uint8_t(c)));
        const auto mark = [&](char kind) {
            if (keep_ != Keep::Marks) return std::string();
            std::string out{kBegin, kind};
            for (size_t i = 0; i < a.size(); ++i) out += (i ? std::string(1, kNext) : "") + a[i];
            return out + kEnd;
        };
        const auto changed = [&](std::string to) { styled = true; return to; };
        const bool stays = keep_ == Keep::Colours;
        if (lower == "rgb" && !stays) return changed(mark('c'));
        if (lower == "set_font" && !stays) return changed(mark('f'));
        if (lower == "set_format" && !stays) return changed(mark('s'));
        if ((lower == "reset_font" || lower == "reset_format") && !stays) return changed(mark('r'));
        if (!stays && (lower == "transition" || lower == "blend") && !a.empty()) return changed(a[0]); // in one colour: the first
        if (!stays && (lower == "hsl" || lower == "set_style" || lower == "offset_colour" || lower == "calculate_blend_target")) return changed("");
        if (lower == "set_global") name = changed("puts");
        else if (lower == "get_global") name = changed("get");
        std::string out = "$" + name + "(";
        for (size_t i = 0; i < a.size(); ++i) out += (i ? "," : "") + a[i];
        return out + ")";
    }
    static std::string withoutComments(const std::string& s) {
        std::string out;
        for (size_t at = 0; at < s.size();) {
            const size_t end = std::min(s.find('\n', at), s.size());
            if (s.compare(at, 2, "//")) out.append(s, at, end - at);
            at = end + 1;
        }
        std::erase(out, '\r');
        return out;
    }

public:
    bool styled = false; // there was something to change
    Rewriter(const std::string& s, Keep keep) : s_(withoutComments(s)), keep_(keep) {}
    std::string all(const std::string& otherwise) { try { return sequence(""); } catch (const Mistake&) { styled = false; return otherwise; } } // whose mistake then shows
};
} // namespace

QString marked(const QString& pattern) { return qt(Rewriter(std8(pattern), Keep::Marks).all(std8(pattern))); }
static QString only(const QString& pattern, Keep keep) {
    Rewriter r(std8(pattern), keep);
    const QString out = qt(r.all(std8(pattern)));
    return r.styled ? out : pattern;
}
QString plain(const QString& pattern) { return only(pattern, Keep::Text); }
QString coloured(const QString& pattern) { return qt(Rewriter(std8(pattern), Keep::Colours).all(std8(pattern))); }

void changeFont(QTextCharFormat& now, QChar kind, const QStringList& a) {
    const auto weight = [](const QString& s) { return s == "bold" ? 700 : s == "normal" || s == "initial" ? 400 : std::clamp(s.toInt(), 1, 999); };
    const auto family = [&](const QString& s) { if (s.isEmpty() || s == "initial") now.clearProperty(QTextFormat::FontFamilies); else now.setFontFamilies(QStringList{s}); };
    const auto size = [&](const QString& s) { if (const double n = s.toDouble(); n > 0) now.setFontPointSize(std::min(n, 500.0)); else now.clearProperty(QTextFormat::FontPointSize); };
    if (kind == 'r') { // the colour stays
        const QBrush colour = now.foreground();
        const bool has = now.hasProperty(QTextFormat::ForegroundBrush);
        now = {};
        if (has) now.setForeground(colour);
    } else if (kind == 'f') {
        family(a.value(0).trimmed());
        size(a.value(1).trimmed());
        const QStringList more = a.value(2).toLower().split(';', Qt::SkipEmptyParts);
        const auto on = [&](const QString& name) { return std::any_of(more.begin(), more.end(), [&](const QString& m) { const QString t = m.trimmed(); return t == name || t == name + "=true"; }); };
        now.setFontWeight(on("bold") ? 700 : 400);
        now.setFontItalic(on("italic"));
        now.setFontUnderline(on("underline"));
    } else if (kind == 's') {
        for (const QString& one : a.join(',').split(';', Qt::SkipEmptyParts)) {
            const QString name = one.section(':', 0, 0).trimmed().toLower(), value = one.section(':', 1).trimmed(), low = value.toLower();
            if (name == "font-family") family(value);
            else if (name == "font-size") size(low);
            else if (name == "font-weight") now.setFontWeight(weight(low));
            else if (name == "font-style") now.setFontItalic(low == "italic" || low == "oblique");
            else if (name == "text-decoration") now.setFontUnderline(low == "underline");
        }
    }
}

void showMarked(QTextDocument* document, const QString& text, const QFont& font) {
    document->clear();
    document->setDefaultFont(font);
    QTextCursor at(document);
    QTextCharFormat now;
    for (qsizetype i = 0; i < text.size();) {
        const qsizetype begin = text.indexOf(QChar(kBegin), i), end = begin < 0 ? -1 : text.indexOf(QChar(kEnd), begin);
        QString part = text.mid(i, end < 0 ? -1 : begin - i);
        if (!part.isEmpty()) at.insertText(part.replace("\r\n", "\n"), now);
        if (end < 0) break;
        const QChar kind = text[begin + 1]; // at most the end
        const QStringList a = text.mid(begin + 2, end - begin - 2).split(QChar(kNext));
        i = end + 1;
        if (kind != 'c') { changeFont(now, kind, a); continue; }
        const auto part255 = [&](int n) { return std::clamp(a[n].trimmed().toInt(), 0, 255); };
        if (a.size() >= 3) now.setForeground(QColor(part255(0), part255(1), part255(2)));
        else now.clearForeground();
    }
}

} // namespace lv::ui::columns
