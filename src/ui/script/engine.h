// The JavaScript engine behind a scripted panel, as narrow as it can be: it knows nothing of the player.
//
// QuickJS is the one that is written for, in quickjs_engine.cpp, and is optional when building. Tests bring another.
#pragma once
#include "value.h"

#include <chrono>
#include <functional>

namespace lv::ui::script {

// How long the script has been at it. One that never returns is stopped through this
class Clock {
public:
    using Time = std::chrono::steady_clock;
    // While one of these exists, the script runs, for so long at most
    class Turn {
    public:
        Turn(Clock& clock, std::chrono::milliseconds most);
        ~Turn();
        Turn(const Turn&) = delete;

    private:
        Clock& clock_;
        const Time::time_point deadline_, stopped_;
        const int pauses_;
        const Time::time_point began_ = Time::now();
        const Time::duration idle_;
    };
    class Pause { // while the user is asked something, which does not count
    public:
        explicit Pause(Clock& clock);
        ~Pause();
        Pause(const Pause&) = delete;

    private:
        Clock& clock_;
    };
    bool over() const { return !pauses_ && (ended_ || Time::now() > deadline_); }
    void end() { ended_ = true; } // at once: nobody needs the script any more
    bool ended() const { return ended_; }
    std::chrono::milliseconds left() const { return ended_ ? std::chrono::milliseconds(0) : std::chrono::ceil<std::chrono::milliseconds>(deadline_ - Time::now()); }
    // Whether it hardly ever rests: many short turns can keep the player busy, too. Of the last whole stretch
    bool busy() const { return busy_; }
    static constexpr std::chrono::seconds kStretch{10};
    static constexpr double kMost = 0.9; // of it

private:
    Time::time_point deadline_ = Time::time_point::max(), stopped_{}, stretch_ = Time::now();
    Time::duration used_{}, idle_{}; // idle_: in pauses, of the turns that are going on
    int turns_ = 0, pauses_ = 0;
    bool ended_ = false, busy_ = false;
};

struct Stopped : Error { using Error::Error; }; // the script took too long or too much, and cannot go on

class Engine {
public:
    struct Limits { size_t memory = 256u << 20, stack = 1u << 20; };
    // What the script finds. owner: a global object such as "fb", or a kind of HostObject such as "GdiFont"
    struct Member {
        enum Type { Method, Get, Set } type;
        QByteArray owner, name;
        std::function<Value(HostObject* self, const Args& args)> call; // self: null for globals. An Error becomes one of the script's
    };

    virtual ~Engine() = default;
    virtual const char* name() const = 0;
    virtual void define(const std::vector<Member>& members) = 0; // once, first. Also makes __prototype(kind) for the prelude
    // These throw Error with what the script did not catch and where, or Stopped. Promises that became ready are seen to
    virtual Value run(const QString& source, const QString& file) = 0;
    virtual bool has(const QString& function) = 0; // a global one
    virtual Value call(const QString& function, const List& args) = 0; // the same
    virtual Value call(const Function& function, const List& args) = 0;
    virtual size_t memory() = 0; // that the script takes, in bytes
    Clock& clock() { return clock_; }

private:
    Clock clock_;
};

using EngineMaker = std::function<std::unique_ptr<Engine>(const Engine::Limits&)>;
std::unique_ptr<Engine> makeEngine(const Engine::Limits& limits = {}); // null if the player was built without one
void setEngineMaker(EngineMaker maker);

} // namespace lv::ui::script
