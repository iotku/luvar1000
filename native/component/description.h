// Windows of a component, described in a file beside it: foo_x.qml next to foo_x.so. The syntax is that of QML, the elements are
// our own, and nothing in it is a program. docs/component-authors.md has the elements. This part only reads the file and knows nothing of the SDK.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace description {

using Id = std::array<uint8_t, 16>; // a GUID, as it is in memory
using Value = std::variant<bool, double, std::string>;

struct Problem { int line = 0; std::string text; };

struct Expression { // of values of other elements
    enum Kind { Constant, Member, Not, And, Or, Equal, Unequal, Less, LessEqual, More, MoreEqual, Plus } kind = Constant;
    Value value;              // Constant
    std::string id, member;   // Member: id.checked or id.value
    std::vector<Expression> parts;
};
bool isTrue(const Value& v);
// of: what an element with that id has now
Value evaluate(const Expression& e, const std::function<Value(const std::string& id)>& of);

enum class Kind { Group, Note, Link, Text, Lines, Password, Folder, Number, Toggle, Choice, Button };
enum class Type { Unknown, Bool, Uint8, Int32, Int64, Float, Double, Text }; // how a value is kept
size_t sizeOf(Type t); // in a preset; 0 if it has none

struct Element {
    Kind kind = Kind::Note;
    int line = 0;
    std::string id, label, help, url, suffix;
    std::string question; // of a Button, before it does anything
    bool sameRow = false, warning = false;
    bool saves = false; // a Button: the page is applied first
    bool stored = false; // it has a value: in the setting, or in the preset from byte `at` on
    Id setting{};
    size_t at = 0;
    Type type = Type::Unknown;
    double from = 0, to = 0, step = 1; // to is not above from: no limits
    bool listed = false; // a Choice whose options the component says
    std::vector<std::string> options;
    std::vector<Value> values; // of options; none: their numbers
    Expression enabled{Expression::Constant, true, {}, {}, {}}, visible{Expression::Constant, true, {}, {}, {}};
};
struct Window {
    bool dialog = false; // of the DSP with this guid, instead of a page
    int line = 0;
    std::string name;
    Id guid{};
    std::string parent; // of a page: such as "tools", or the 32 digits of a GUID
    std::vector<Element> elements; // groups before what is in them
};
struct File {
    std::vector<Window> windows;
    std::vector<Problem> problems; // what is wrong is left out of windows
};
File read(std::string_view text);

bool parseId(std::string_view text, Id& out); // "{01234567-89ab-...}", or as in C: "{ 0x1234567, 0x89ab, ... }"
std::string print(double v); // as short as possible

} // namespace description
