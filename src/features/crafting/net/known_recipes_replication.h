#pragma once
// What one client's OwnerInfo holds of the character's PlayerKnownRecipeIds (handle 60), and whether it is owed the
// list again. Every captured send is the whole list (design generator*), so the
// whole list is what goes out, at world entry and after a learn. The pawn opening again and a new handshake `reset` it
// (a new OwnerInfo holds no list). An empty book is not sent: the component starts with an empty array.
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::net {

class KnownRecipesReplication {
public:
    /// Whether `book` has to be sent: it is not empty and not what the client was last sent.
    bool due(const std::vector<uint64_t>& book) const { return !book.empty() && sent_ != book; }
    /// `book` reached the client.
    void sent(const std::vector<uint64_t>& book) { sent_ = book; }
    void reset() { sent_.reset(); }

private:
    std::optional<std::vector<uint64_t>> sent_;
};

}  // namespace aoc::net
