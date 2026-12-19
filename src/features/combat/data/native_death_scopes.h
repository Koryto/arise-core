#pragma once
// Explicit native FScopedDeathCheck value state. CL439850 constructors/
// destructors14614E770/14614FF40, push/pop146114960/14611E8A0,
// merge146166B10. Native lifetime is opt-in; unscoped deaths are unchanged.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace aoc::world {

class NativeDeathScopes {
public:
    using Token = uint64_t;
    using ActorValid = std::function<bool(uint64_t)>;
    struct Death {
        // Zero is an actual absent killer; it is not replaced by the outer
        // hit's instigator. The runtime owns actor resolution/validation.
        uint64_t instigator = 0;
    };

    bool active() const { return !stack_.empty(); }
    std::size_t depth() const { return stack_.size(); }
    std::size_t outstanding_objects() const { return objects_.size(); }

    Token begin(bool stats_dead, uint64_t instigator);
    bool owns_component(Token token) const;

    // Native array destruction releases objects forward, while the owning
    // component pops its current stack top. These identities can differ
    // when the same player received an original plus one or more shares.
    // ActorValid is synchronous and MUST NOT reenter a locked WorldState.
    std::optional<Death> release(Token object, bool stats_dead, const ActorValid& valid_actor);

private:
    struct Frame {
        bool started_stats_dead = false;
        uint64_t instigator = 0;
        uint64_t chosen = 0;
        bool released = false;
        bool popped = false;
    };
    Token next_ = 0;
    std::map<Token, Frame> objects_;
    std::vector<Token> stack_;
};

} // namespace aoc::world
