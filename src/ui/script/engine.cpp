#include "engine.h"

namespace lv::ui::script {

Clock::Turn::Turn(Clock& clock, std::chrono::milliseconds most)
    : clock_(clock), deadline_(clock.deadline_), stopped_(clock.stopped_), pauses_(clock.pauses_), idle_(clock.idle_) {
    ++clock.turns_;
    clock.pauses_ = 0;
    clock.idle_ = {};
    clock.deadline_ = Time::now() + most;
}
Clock::Turn::~Turn() {
    const auto now = Time::now();
    clock_.deadline_ = deadline_;
    clock_.stopped_ = stopped_;
    clock_.pauses_ = pauses_;
    const auto idle = std::exchange(clock_.idle_, idle_);
    clock_.used_ += now - began_ - idle; // one inside a pause of another counts for itself
    if (--clock_.turns_ || now - clock_.stretch_ < kStretch) return;
    clock_.busy_ = clock_.used_ > kMost * std::chrono::duration<double>(now - clock_.stretch_);
    clock_.used_ = {};
    clock_.stretch_ = now;
}
Clock::Pause::Pause(Clock& clock) : clock_(clock) { if (!clock.pauses_++) clock.stopped_ = Time::now(); }
Clock::Pause::~Pause() {
    if (--clock_.pauses_) return;
    const auto rest = Time::now() - clock_.stopped_;
    clock_.idle_ += rest;
    if (clock_.deadline_ != Time::time_point::max()) clock_.deadline_ += rest;
}

static EngineMaker& maker() { static EngineMaker m; return m; }
void setEngineMaker(EngineMaker m) { maker() = std::move(m); }

#ifdef HAVE_QUICKJS
std::unique_ptr<Engine> makeQuickJs(const Engine::Limits& limits); // quickjs_engine.cpp
#endif

std::unique_ptr<Engine> makeEngine(const Engine::Limits& limits) {
    if (maker()) return maker()(limits);
#ifdef HAVE_QUICKJS
    return makeQuickJs(limits);
#else
    return nullptr;
#endif
}

} // namespace lv::ui::script
