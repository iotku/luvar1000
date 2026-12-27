// What the command line can ask for, of a player that runs already or of the one that starts:
//   luvar1000 --next     luvar1000 --command "Edit / Sort / Reverse"     luvar1000 --track-command "Convert / Phone" *.flac
#pragma once
#include <QStringList>

#include <optional>

namespace lv::ui {

class Controller;
class MainWindow;

struct Request {
    QStringList files;
    QStringList orders; // such as "next", or "command=Edit / Sort / Reverse"
    bool plain() const { return orders.isEmpty(); } // only starts the player, or opens files
};
Request readRequest(const QStringList& arguments); // without the program's name. Throws std::runtime_error with what is wrong
const char* commandLineHelp();

struct Answer { QString text; bool failed = false; };
// Carries it out soon, as some of it opens windows that wait for the user. The answer has what cannot be done, or what was asked for.
Answer carryOut(const Request& request, Controller* controller, MainWindow* window);

} // namespace lv::ui
