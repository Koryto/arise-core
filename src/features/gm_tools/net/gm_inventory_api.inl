// Included inside install_dev_api. Inspect the same committed inventory snapshot gameplay reads, including
// transient test-player inventories. Never manufacture an empty inventory for a failed/missing load.
api.add({"testing.inventory", "reads an online character's equipment and carried containers with revision-bound pages",
    {target_param, {"offset", Type::Integer, false, "0-100000, default 0"},
     {"limit", Type::Integer, false, "1-100 items, default 100"},
     {"expected_revision", Type::Text, false, "the previous page's unsigned decimal revision"}}, "player",
    [this](const Params& p, const std::string&) {
        const auto offset = p.value("offset", int64_t{0}), limit = p.value("limit", int64_t{100});
        if (offset < 0 || offset > 100000 || limit < 1 || limit > 100)
            return CommandAnswer::refused("bad_params", "offset is 0-100000 and limit is 1-100");
        std::optional<uint64_t> expected;
        if (p.contains("expected_revision")) {
            const auto text = p.at("expected_revision").get<std::string>();
            uint64_t revision = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), revision);
            if (text.empty() || text.size() > 20 || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
                !std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
                return CommandAnswer::refused("bad_params", "expected_revision is an unsigned decimal revision");
            expected = revision;
        }
        CommandAnswer refusal;
        const auto key = dev_api_player_key(p, refusal);
        if (!key) return refusal;
        const auto character = character_states_.snapshot(*key);
        if (!character) return CommandAnswer::refused("not_online", "The character is no longer online");
        try {
            const auto inventory = inventory_repository().load(character->identity.id);
            if (!inventory || inventory->owner_id != character->identity.id)
                return CommandAnswer::refused("unavailable", "The character's current inventory is unavailable");
            if (expected && *expected != inventory->revision)
                return CommandAnswer::refused("conflict", "The inventory changed; reload it before reading another page");
            const auto& definitions = design_catalogs().definitions;
            const auto stat_design = character_states_.stat_design();
            const auto bounded = [](std::string text, size_t maximum) {
                if (text.size() <= maximum) return text;
                auto end = maximum;
                while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
                text.resize(end);
                return text;
            };
            using Slot = aoc::items::EquipSlot;
            const auto slot_name = [](Slot slot) -> const char* {
                // Names, and only slots, already declared by items/inventory.h from EEquipSlot evidence.
                switch (slot) {
#define ARISE_INSPECTOR_SLOT(name) case Slot::name: return #name;
                    ARISE_INSPECTOR_SLOT(Helmet) ARISE_INSPECTOR_SLOT(Chest) ARISE_INSPECTOR_SLOT(Wrists)
                    ARISE_INSPECTOR_SLOT(Hands) ARISE_INSPECTOR_SLOT(Legs) ARISE_INSPECTOR_SLOT(Feet)
                    ARISE_INSPECTOR_SLOT(Shoulders) ARISE_INSPECTOR_SLOT(Back) ARISE_INSPECTOR_SLOT(Belt)
                    ARISE_INSPECTOR_SLOT(RingRight) ARISE_INSPECTOR_SLOT(RingLeft) ARISE_INSPECTOR_SLOT(Necklace)
                    ARISE_INSPECTOR_SLOT(EarRight) ARISE_INSPECTOR_SLOT(EarLeft) ARISE_INSPECTOR_SLOT(Primary)
                    ARISE_INSPECTOR_SLOT(Secondary) ARISE_INSPECTOR_SLOT(Ranged) ARISE_INSPECTOR_SLOT(RangedOffHand)
                    ARISE_INSPECTOR_SLOT(Shirt) ARISE_INSPECTOR_SLOT(Undergarment) ARISE_INSPECTOR_SLOT(ToolBelt)
                    ARISE_INSPECTOR_SLOT(ResourceBag) ARISE_INSPECTOR_SLOT(ResourceBag1) ARISE_INSPECTOR_SLOT(ResourceBag2)
                    ARISE_INSPECTOR_SLOT(Pickaxe) ARISE_INSPECTOR_SLOT(Axe) ARISE_INSPECTOR_SLOT(Sickle)
                    ARISE_INSPECTOR_SLOT(FishingRod) ARISE_INSPECTOR_SLOT(HuntingBow) ARISE_INSPECTOR_SLOT(Crowbar) ARISE_INSPECTOR_SLOT(CargoHold)
                    ARISE_INSPECTOR_SLOT(GroundMountCosmetic) ARISE_INSPECTOR_SLOT(Costume)
                    ARISE_INSPECTOR_SLOT(FlyingMountCosmetic) ARISE_INSPECTOR_SLOT(AquaticMountCosmetic)
                    ARISE_INSPECTOR_SLOT(FishingLure) ARISE_INSPECTOR_SLOT(PrimaryCosmetic)
                    ARISE_INSPECTOR_SLOT(SecondaryCosmetic) ARISE_INSPECTOR_SLOT(RangedCosmetic)
                    ARISE_INSPECTOR_SLOT(RangedOffHandCosmetic) ARISE_INSPECTOR_SLOT(CloakCosmetic)
                    ARISE_INSPECTOR_SLOT(CaravanCosmetic) ARISE_INSPECTOR_SLOT(BoatCosmetic)
#undef ARISE_INSPECTOR_SLOT
                }
                return nullptr;
            };
            auto containers = Params::array(), rows = Params::array();
            containers.push_back({{"id", "equipment"}, {"name", "Equipment"}, {"kind", "equipment"},
                                  {"used", inventory->equipment.size()}, {"capacity", nullptr}});
            containers.push_back({{"id", "backpack"}, {"name", "Backpack"}, {"kind", "backpack"},
                                  {"used", inventory->backpack.size()}, {"capacity", inventory->backpack_capacity}});
            std::set<Slot> bags;
            for (const auto bag : aoc::items::kResourceBagSlots) if (inventory->equipment.contains(bag)) bags.insert(bag);
            for (const auto& [bag, cells] : inventory->resource_bags) { (void)cells; bags.insert(bag); }
            for (const auto bag : bags) {
                const auto cells = inventory->resource_bags.find(bag);
                Params metadata{{"id", "resource_bag:" + std::to_string(static_cast<unsigned>(bag))},
                    {"name", slot_name(bag) ? slot_name(bag) : "Resource bag"}, {"kind", "resource_bag"},
                    {"bag_slot", static_cast<unsigned>(bag)},
                    {"used", cells == inventory->resource_bags.end() ? 0 : cells->second.size()}, {"capacity", nullptr}};
                const auto worn = inventory->equipment.find(bag);
                if (worn != inventory->equipment.end()) {
                    const auto definition = definitions.all().find(worn->second.variant.item_id);
                    if (definition != definitions.all().end() && definition->second.resource_bag) {
                        const auto& shape = *definition->second.resource_bag;
                        metadata["capacity"] = shape.capacity();
                        metadata["usable_capacity"] = shape.usable_cells();
                    }
                }
                containers.push_back(std::move(metadata));
            }
            containers.push_back({{"id", "quest"}, {"name", "Quest storage"}, {"kind", "quest"},
                                  {"used", inventory->quest.size()}, {"capacity", aoc::items::kQuestStorageCapacity}});
            size_t total = 0;
            // All maps are slot-ordered. Every page traverses the same equipment/backpack/bags/quest order,
            // and expected_revision refuses mixing pages after a concurrent committed inventory change.
            const auto append = [&](const aoc::items::ItemInstance& item, const std::string& container, uint32_t slot,
                                    std::optional<Slot> equipment, std::optional<Slot> bag) {
                const auto index = total++;
                if (index < static_cast<size_t>(offset) || rows.size() >= static_cast<size_t>(limit)) return;
                Params row{{"instance_id", item.id}, {"item_id", fmt::format("{:#x}", item.variant.item_id)},
                    {"variation_id", fmt::format("{:#x}", item.variant.variation_id)}, {"container", container}, {"slot", slot},
                    {"quantity", item.quantity}, {"enchantment", item.enchantment},
                    {"quality", item.creation ? Params(item.creation->quality) : Params(nullptr)},
                    {"durability", item.creation && std::isfinite(item.creation->durability) ? Params(item.creation->durability) : Params(nullptr)},
                    {"creation_time", item.creation ? Params(std::to_string(item.creation->creation_time)) : Params(nullptr)},
                    {"rarity", nullptr}, {"definition_available", false}, {"stats_available", false}, {"stats", Params::array()}};
                if (equipment && slot_name(*equipment)) row["slot_name"] = slot_name(*equipment);
                if (bag) row["bag_slot"] = static_cast<unsigned>(*bag);
                const auto found = definitions.all().find(item.variant.item_id);
                if (found != definitions.all().end()) {
                    const auto& definition = found->second;
                    row["definition_available"] = true;
                    row["name"] = bounded(definition.display_name.empty() ? definition.name : definition.display_name, 128);
                    row["record"] = bounded(definition.name, 128);
                    row["level"] = definition.level;
                    row["max_stack"] = definition.max_stack_size;
                    row["footprint"] = {{"width", definition.footprint.width}, {"height", definition.footprint.height}};
                    row["tags"] = Params::array();
                    for (size_t i = 0; i < definition.item_type_tags.size() && i < 16; ++i)
                        row["tags"].push_back(bounded(definition.item_type_tags[i], 96));
                    if (item.creation) {
                        row["rarity"] = definitions.rarity(item.variant.item_id, item.creation->quality);
                        row["stats_available"] = true;
                        for (const auto& [id, range] : definition.stats) {
                            (void)range;
                            if (row["stats"].size() >= 32) break; // Bound tooltip metadata separately from the item page.
                            const auto value = definitions.stat_value(item.variant.item_id, id, item.creation->quality);
                            if (!value || !std::isfinite(*value)) continue;
                            Params stat{{"id", fmt::format("{:#x}", id)}, {"value", *value}};
                            if (const auto* named = stat_design ? stat_design->definition(id) : nullptr) stat["name"] = bounded(named->name, 128);
                            row["stats"].push_back(std::move(stat));
                        }
                        row["itemstats_truncated"] = definition.stats.size() > 32;
                    }
                }
                rows.push_back(std::move(row));
            };
            for (const auto& [slot, item] : inventory->equipment) append(item, "equipment", static_cast<uint32_t>(slot), slot, std::nullopt);
            for (const auto& [slot, item] : inventory->backpack) append(item, "backpack", slot, std::nullopt, std::nullopt);
            for (const auto& [bag, cells] : inventory->resource_bags)
                for (const auto& [slot, item] : cells)
                    append(item, "resource_bag:" + std::to_string(static_cast<unsigned>(bag)), slot, std::nullopt, bag);
            for (const auto& [slot, item] : inventory->quest) append(item, "quest", slot, std::nullopt, std::nullopt);
            const auto next = static_cast<size_t>(offset) + rows.size();
            CommandAnswer out;
            out.data = {{"character_id", character->identity.id}, {"name", character->identity.name},
                {"class", character->identity.class_name}, {"level", character->identity.level},
                {"revision", std::to_string(inventory->revision)}, {"source", "authoritative_inventory"},
                {"containers", std::move(containers)}, {"rows", std::move(rows)}, {"total", total},
                {"offset", offset}, {"limit", limit}, {"more", next < total}, {"next", next}};
            return out;
        } catch (const std::runtime_error&) {
            return CommandAnswer::refused("unavailable", "The current inventory or its item definitions could not be read");
        }
    }, kRead});
