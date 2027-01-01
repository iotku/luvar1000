// What is read from the description of a window, see native/component/description.h.
#include "check.h"
#include "description.h"

#include <iostream>
#include <random>

using namespace description;

static std::string page(const std::string& inside) { return "import luvar 1.0\nPage {\nname: \"P\"; guid: \"{00112233-4455-6677-8899-aabbccddeeff}\"\n" + inside + "\n}"; }
static const std::string kSetting = "setting: \"{00112233-4455-6677-8899-aabbccddeeff}\"";

static std::string wrong(const std::string& text) { // the problems, each with its line
    std::string all;
    for (auto& p : read(text).problems) all += std::to_string(p.line) + ": " + p.text + "\n";
    return all;
}
static void expect(const std::string& text, const std::string& part, int line = __builtin_LINE()) {
    const std::string all = wrong(text);
    if (all.find(part) != all.npos && !part.empty()) return;
    std::cerr << "line " << line << ": expected \"" << part << "\", and got\n" << all;
    std::exit(1);
}
static Value valueOf(const std::string& expression, int line = __builtin_LINE()) {
    const File f = read(page("Toggle { id: on; " + kSetting + " }\nNumber { id: n; " + kSetting + " }\nText { id: t; " + kSetting + "; enabled: " + expression + " }"));
    if (!f.problems.empty()) { std::cerr << "line " << line << ": " << f.problems[0].text << "\n"; std::exit(1); }
    return evaluate(f.windows.at(0).elements.at(2).enabled, [](const std::string& id) -> Value { if (id == "on") return true; if (id == "n") return 3.0; return std::string("text"); });
}

int main() {
    { // GUIDs, as they are in memory
        const Id expected{0x33, 0x22, 0x11, 0x00, 0x55, 0x44, 0x77, 0x66, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
        for (const char* good : {"{00112233-4455-6677-8899-aabbccddeeff}", "00112233-4455-6677-8899-AABBCCDDEEFF", "00112233445566778899aabbccddeeff",
                                 "{0x112233, 0x4455, 0x6677, {0x88, 0x99, 0xaa, 0xbb, 0xCC, 0xdd, 0xee, 0xff}}", "0x00112233,0x4455,0x6677,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff"}) {
            Id id{};
            CHECK(parseId(good, id) && id == expected);
        }
        Id id{};
        CHECK(parseId("{ 0x1, 0x2, 0x3, { 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb } }", id) && id == (Id{1, 0, 0, 0, 2, 0, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11}));
        for (const char* bad : {"", "{}", "{00112233-4455-6677-8899-aabbccddeef}", "{0011223-34455-6677-8899-aabbccddeeff}", "{00112233-4455-6677-8899-aabbccddeegg}", "0x1,0x2", "{0x112233445, 0x4455, 0x6677, {0x88, 0x99, 0xaa, 0xbb, 0xCC, 0xdd, 0xee, 0xff}}"}) CHECK(!parseId(bad, id));
    }
    { // All that there is
        const File f = read(page("/* a\ncomment */ Note { text: 'It\\'s \\u00dc\\ud83d\\ude00 ' + \"two\"; warning: true } // more\n"
            "Group { title: qsTr(\"G\"); visible: on.checked\nToggle { id: on; label: \"On\"; help: \"h\"; " + kSetting + " }\n"
            "Row { Number { from: -1.5; to: 1e3; stepSize: .5; suffix: \"dB\"; " + kSetting + " } Choice { options: [\"A\", \"B\",]; values: [1, 2]; " + kSetting + "; type: \"int32\" } } }"));
        for (auto& p : f.problems) std::cerr << p.line << ": " << p.text << "\n";
        CHECK(f.problems.empty() && f.windows.size() == 1);
        const auto& w = f.windows[0];
        CHECK(!w.dialog && w.name == "P" && w.parent == "tools" && w.elements.size() == 5);
        const auto& e = w.elements;
        CHECK(e[0].kind == Kind::Note && e[0].label == "It's \u00dc\U0001F600 two" && e[0].warning && e[0].line == 5 && !e[0].stored);
        CHECK(e[1].kind == Kind::Group && e[1].label == "G" && e[1].visible.kind == Expression::Member && e[2].kind == Kind::Toggle && e[2].stored && e[2].help == "h");
        CHECK(e[3].from == -1.5 && e[3].to == 1000 && e[3].step == 0.5 && e[3].suffix == "dB" && !e[3].sameRow && e[4].sameRow && e[4].type == Type::Int32);
        CHECK(e[4].options == (std::vector<std::string>{"A", "B"}) && e[4].values == (std::vector<Value>{1.0, 2.0}));
        CHECK(read("Page { name: \"P\"; guid: \"00112233445566778899aabbccddeeff\"; parent: \"{00112233-4455-6677-8899-aabbccddeeff}\" }").windows.at(0).parent == "33221100554477668899aabbccddeeff");
    }
    { // Expressions
        const auto is = [](const std::string& e, int line = __builtin_LINE()) { return isTrue(valueOf(e, line)); };
        CHECK(is("on.checked") && !is("!on.checked") && is("n.value == 3") && is("n.value >= 3 && n.value < 4") && !is("n.value > 3") && is("n.value != 4") && is("n.value <= 3"));
        CHECK(is("false && false || true") && is("true || false && false") && !is("(true || false) && false") && is("t.value === 'text'") && is("t.value != 3") && !is("t.value == 3") && is("t.value"));
        CHECK(is("n.value == 1 + 2") && is("-1 < 0") && is("!(n.value == 1) == true") && !is("''") && is("n.value > 1 == true"));
    }
    { // What is wrong, and where
        expect("", "1: a Page, a Dialog or Windows is expected here, and not the end of the file");
        expect("import QtQuick 2.15\nPage {}", "1: only luvar can be imported");
        expect("Item {}", "1: the outermost is a Page");
        expect("Page {\n}", "1: Page needs guid");
        expect(page("Slider { }"), "4: there is no element called Slider");
        expect(page("\nToggle { }"), "5: Toggle needs setting");
        expect(page("Toggle { setting: \"{1}\" }"), "4: setting is a GUID");
        expect(page("Toggle { colour: 1; " + kSetting + " }"), "4: Toggle has no colour. It has");
        expect(page("Toggle { label: 1; " + kSetting + " }"), "4: label is a text");
        expect(page("Toggle { label: 'a'; label: 'b'; " + kSetting + " }"), "label is there twice");
        expect(page("Toggle { id: a; " + kSetting + " }\nToggle { id: a; " + kSetting + " }"), "5: there is another element with id: a");
        expect(page("Toggle { enabled: b.checked; " + kSetting + " }"), "4: there is no element with id: b");
        expect(page("Toggle { id: a; enabled: a.value; " + kSetting + " }"), "a has checked, and no value");
        expect(page("Toggle { id: a; label: a.checked; " + kSetting + " }"), "only enabled and visible can depend");
        expect(page("Toggle { enabled: a; " + kSetting + " }"), "'a' alone says nothing");
        expect(page("Choice { " + kSetting + " }"), "4: Choice needs options, or an id and a luvar::choices");
        expect(page("Choice { id: a; options: []; " + kSetting + " }"), "4: Choice needs options");
        expect(page("Choice { id: a; values: [1]; " + kSetting + " }"), "4: values belong to options");
        CHECK(read(page("Choice { id: a; " + kSetting + " }")).problems.empty() && read(page("Choice { id: a; " + kSetting + " }")).windows.at(0).elements.at(0).listed);
        expect(page("Choice { options: [\"A\"]; values: [1, 2]; " + kSetting + " }"), "there are 1 options and 2 values");
        expect(page("Number { from: 2; to: 1; " + kSetting + " }"), "to has to be more than from");
        expect(page("Group { title: \"A\" }\nNote { text: \"B\" }"), "5: what is in no Group comes before all Groups");
        expect(page("Group { title: \"A\"; Group { title: \"B\" } }"), "cannot be inside of another one");
        expect(page("Row { Group { title: \"B\" } }"), "only single elements");
        expect(page("Button { label: \"A\" }"), "4: Button needs id");
        expect(page("Button { id: a }"), "4: Button needs label");
        expect(page("Button { id: a; label: \"A\"; " + kSetting + " }"), "4: Button has no setting. It has");
        expect(page("Button { id: a; label: \"A\"; saves: 1 }"), "4: saves is true or false");
        expect(page("Button { id: a; label: \"A\" }\nNote { text: \"B\"; visible: a.checked }"), "5: there is no element with id: a");
        expect("Dialog { title: \"D\"; dsp: \"{00112233-4455-6677-8899-aabbccddeeff}\"\nButton { id: a; label: \"A\"; saves: true } }", "2: saves is for a Page");
        {
            const File f = read(page("Row { Button { id: a; label: \"A\"; saves: true }\nButton { id: b; label: \"B\"; help: \"h\"; question: \"Q?\" } }"));
            CHECK(f.problems.empty());
            const auto& e = f.windows.at(0).elements;
            CHECK(e.size() == 2 && e[0].kind == Kind::Button && e[0].saves && e[0].question.empty() && !e[0].stored && !e[0].sameRow && !e[1].saves && e[1].question == "Q?" && e[1].help == "h" && e[1].sameRow);
        }
        expect(page("Note { text: \"no end }"), "4: this text has no closing quotation mark");
        expect(page("/* no end"), "4: this comment has no end");
        expect(page("Note { text: \"A\" ").substr(0, 120), "'}'");
        expect(page("Note { onClicked: { a = 1 } }"), "a value is expected");
        expect(page("Note { text: \"a\" } = "), "'=' has no place here");
        expect("Dialog { title: \"D\"; dsp: \"{00112233-4455-6677-8899-aabbccddeeff}\"\nNumber { at: 1 } }", "2: Number needs type here");
        expect("Dialog { title: \"D\"; dsp: \"{00112233-4455-6677-8899-aabbccddeeff}\"\nText { at: 1 } }", "only have Toggle, Number and Choice");
        expect("Page {" + std::string(100000, '{'), "expected");
        std::string deep = "Page {";
        for (int i = 0; i < 10000; ++i) deep += "Group {";
        expect(deep, "nested too deeply");
        expect(page("Note { visible: " + std::string(10000, '(') + " }"), "nested too deeply");
        expect(page("Note { visible: " + std::string(10000, '!') + "true }"), "nested too deeply");
        std::string chain = "true";
        for (int i = 0; i < 100000; ++i) chain += " == true";
        expect(page("Note { text: \"a\"; visible: " + chain + " }"), "too long");
        expect(std::string(2 << 20, ' '), "too large");
    }
    { // Anything else at least ends
        const std::string good = page("Group { title: \"G\"; visible: a.checked && !(b.value < 3)\nToggle { id: a; " + kSetting + " } Row { Number { id: b; from: 1; to: 2; " + kSetting + " } Choice { options: ['x', '\\u00e4']; values: [1, 2]; " + kSetting + " } } }");
        CHECK(wrong(good).empty());
        for (size_t n = 0; n < good.size(); ++n) CHECK(!read(good.substr(0, n)).problems.empty());
        std::mt19937 random(7);
#ifdef __SANITIZE_ADDRESS__
        constexpr int kTimes = 2000; // each exception costs it some milliseconds. 30000 were fine on 2026-12-31
#else
        constexpr int kTimes = 30000;
#endif
        for (int i = 0; i < kTimes; ++i) {
            std::string s = good;
            for (auto k = random() % 6 + 1; k; --k) {
                const size_t at = random() % s.size();
                switch (random() % 4) {
                case 0: s[at] = char(random()); break;
                case 1: s.erase(at, random() % 20); break;
                case 2: s.insert(at, good.substr(random() % good.size(), random() % 40)); break;
                default: s.insert(at, 1, "{}[]():;,.!<>=&|\"'\\"[random() % 19]);
                }
                if (s.empty()) s = "P";
            }
            const File f = read(s);
            for (auto& w : f.windows) for (auto& e : w.elements) { const auto of = [](const std::string&) { return Value(1.0); }; evaluate(e.visible, of); evaluate(e.enabled, of); }
        }
    }
    std::cout << "ok   description\n";
}
