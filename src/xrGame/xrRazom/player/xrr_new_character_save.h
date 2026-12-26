#pragma once

#include <chrono>
#include <optional>

namespace xrr
{
class NewCharacterSave
{
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> deadline_;
    std::optional<Clock::time_point> saved_at_;

public:
    void schedule(Clock::time_point now) { deadline_ = now + std::chrono::seconds(5); }
    void reset()
    {
        deadline_.reset();
        saved_at_.reset();
    }

    // The vanilla new-game script can request the same autosave just
    // before or after the host timer fires.
    bool covers_autosave(Clock::time_point now) const
    {
        return deadline_ || (saved_at_ && now - *saved_at_ < std::chrono::seconds(5));
    }

    bool take_due(Clock::time_point now)
    {
        if (!deadline_ || now < *deadline_)
            return false;
        deadline_.reset();
        saved_at_ = now;
        return true;
    }
};
}
