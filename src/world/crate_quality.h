#pragma once
// The quality of a commodity crate a station packs: one rule for the starter crate (world/station_craft.h) and for the node and harbour crates
// (world/crate_craft.h), fitted to the five node packs retail's captures hold (design generator/; the packs and their numbers are
// docs/trading.md "Where the captures differ from what is built"). INFERRED: no client function or table gives it.
//
// An entry is the certificate, or one tag cost (ore, plants, animals): the stacks taken for it. Its band is the count-weighted mean of those
// stacks' rarity bands 0-5 (Common .. Legendary), NOT floored: 8 stacks of band 4 and 4 of band 3 are 11/3. With m the mean of the entries' bands,
// b = floor(m) and F the rarity floors (items::kRarityQualityFloors: 1, 6, 16, 31, 51, 71), the crate's quality is a position between b's floor
// and the next band's:
//
//     quality = floor(F[b] + (m - b) x (F[b+1] - 1 - F[b]))        (b = 5 is F[5], 71)
//
// That is 1, 2, 31, 40 (40.5) and 57 for the five packs. Every captured stack sat on a band floor (quality 1, 6, 31, 51 or 71), so a stack off a
// floor (quality 10, 40) and the band tops, taken as the next floor less one (5, 15, 30, 50, 70), follow the hypothesis only; a harbour's and a
// starter pack have no capture of their own.
//
// The arithmetic is integer, on one common denominator (crate_quality.cpp): the mean of fractions floors exactly, with no float to argue about.
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::world {

/// `count` items of one rarity band: the stacks taken for an entry, as the rule reads them. A band above Legendary (5; Artifact is 6) counts as 5.
struct BandedItems {
    uint8_t band = 0;
    uint32_t count = 0;
};

/// An entry's band as the fraction num/den in lowest terms, so that the entries' bands add exactly. A den of 0 is an entry with nothing taken for
/// it, which counts for nothing.
struct EntryBand {
    uint64_t num = 0;
    uint64_t den = 0;
    bool operator==(const EntryBand&) const = default;
};

/// The count-weighted mean band of the stacks taken for one entry: the sum of band x count over the sum of the counts, in lowest terms.
EntryBand entry_band(const std::vector<BandedItems>& taken);

/// The crate's quality, 1 to 71, from its entries' bands (the certificate's and each tag cost's): the rule above. No entries, or entries with
/// nothing taken, make quality 1, the first floor. The entries' denominators multiply into one uint64_t and every product and sum on the way is
/// checked: when one passes it the answer is nullopt, never a quality made of a wrapped number, and the planners refuse the pack. The station's
/// strict packs cannot get there; the materials-not-required mode can, with enough items held (crate_quality.cpp holds how many).
std::optional<uint32_t> crate_quality(const std::vector<EntryBand>& entries);

}  // namespace aoc::world
