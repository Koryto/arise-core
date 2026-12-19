// Grid occupancy of a resource bag: slot = (x, y) anchor, footprint to the right and down.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "items/resource_bag_layout.h"
#include <cassert>
#include <iostream>
using namespace aoc::items;
template <class F> static void rejects(F f) { bool r = false; try { f(); } catch (const std::invalid_argument&) { r = true; } assert(r); }

int main() {
    ResourceBagLayout bag({6, 4}); // the Sanctus starter bag
    assert(bag.width() == 6 && bag.height() == 4);
    const ItemFootprint flower{1, 2}, ore{2, 2}, log{1, 3}, single{};
    assert(bag.fits(0, single) && bag.fits(23, single) && !bag.fits(24, single));
    assert(bag.fits(0, ore) && bag.fits(4, ore) && !bag.fits(5, ore));   // x + 2 exceeds width 6
    assert(bag.fits(12, ore) && !bag.fits(18, ore));                       // y + 2 exceeds height 4
    assert(bag.fits(6, log) && !bag.fits(12, log));                        // 1x3 needs rows y..y+2
    bag.place(0, ore);                                                     // cells (0,0) (1,0) (0,1) (1,1)
    assert(!bag.fits(1, single) && !bag.fits(6, single) && !bag.fits(7, single) && bag.fits(2, single));
    assert(!bag.fits(1, ore) && bag.fits(2, ore) && bag.fits(12, ore));
    bag.place(2, flower);                                                  // (2,0) (2,1)
    assert(!bag.fits(8, single) && bag.fits(14, single));
    rejects([&] { bag.place(8, single); });
    rejects([&] { bag.place(24, single); });
    bag.release(0, ore);
    assert(bag.fits(0, ore) && bag.fits(1, single));
    assert(!bag.fits(0, ItemFootprint{0, 1}));
    rejects([] { ResourceBagLayout({0, 4}); });
    // A shaped bag: the T1 herbalism bag, 7x2 with every second column blocked.
    ResourceBagDefinition herb{7, 2, true, {{-1, -1}, {-2, -2}, {-1, -1}, {-2, -2}, {-1, -1}, {-2, -2}, {-1, -1}}};
    ResourceBagLayout shaped(herb);
    assert(herb.usable_cells() == 8 && shaped.fits(0, flower) && !shaped.fits(1, flower) && shaped.fits(2, flower) && !shaped.fits(0, ore));
    shaped.place(0, flower);
    shaped.release(0, flower);
    assert(shaped.fits(0, flower) && !shaped.fits(1, single)); // releasing never frees a blocked cell
    rejects([] { ResourceBagLayout({7, 2, true, {{-1, -1}}}); });
    rejects([] { ResourceBagLayout({7, 2, true, {{-1, -1}, {-2, 0}, {-1, -1}, {-2, -2}, {-1, -1}, {-2, -2}, {-1, -1}}}); });
    // occupy: the client's matrix write (protocol-ref), as a warehouse material tab is laid out (WarehouseService::plan_claim). It
    // takes the covered cells whatever they held, clips at the edges, ignores a slot past the grid and never throws.
    ResourceBagLayout tab({8, 8});                                         // a starting place's material tab
    tab.occupy(2, log);                                                    // cells 2, 10, 18
    assert(!tab.fits(2, single) && !tab.fits(10, single) && !tab.fits(18, single));
    assert(tab.fits(1, single) && tab.fits(3, single) && tab.fits(26, single) && !tab.fits(1, ore) && tab.fits(3, ore));
    tab.occupy(10, single);                                                // a stack on a cell the log covers: no throw
    tab.occupy(18, log);                                                   // a log over the first one's last cell: 18, 26, 34
    assert(!tab.fits(26, single) && !tab.fits(34, single) && tab.fits(42, single));
    tab.occupy(62, log);                                                   // past the bottom edge: 62 only (the last row)
    tab.occupy(47, ore);                                                   // past the right edge: 47, 55
    assert(!tab.fits(62, single) && !tab.fits(55, single) && !tab.fits(47, single) && tab.fits(63, single) && tab.fits(46, single));
    assert(tab.fits(54, single) && tab.fits(61, single));
    tab.occupy(64, single);                                                // past the grid: ignored
    tab.occupy(1000, log);
    assert(tab.fits(63, single) && !tab.fits(64, single));
    rejects([&] { tab.place(10, single); });                               // place stays strict where occupy is not
    rejects([&] { tab.place(56, log); });
    tab.place(56, single);
    assert(!tab.fits(56, single));
    std::cout << "Resource bag layout verified\n";
}
