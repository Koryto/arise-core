// Included inside GameServer::install_dev_api.
// Read-only live item catalog queries backed by the server's loaded DesignCatalogs.
api.add({"items.catalog", "search and browse the server's decoded item database",
         {{"search", Type::Text, false, "literal text matching display name, record name, hex/dec id, or description"},
          {"category", Type::Text, false, "category or inventory filter (Weapon, Armor, Caravan, Ship, Crate, Quest, ...)"},
          {"sub_category", Type::Text, false, "sub-category filter (Sword, Medium, Wheels, Cargo, ...)"},
          {"slot", Type::Integer, false, "EEquipSlot index 0-82"},
          {"include_dev", Type::Boolean, false, "include GM_/TEST_/DEBUG_/NOTUSED_/RETIRED_ records (default true)"},
          {"offset", Type::Integer, false, "pagination offset (default 0)"},
          {"limit", Type::Integer, false, "1-200 rows (default 50)"}}, "items",
         [this](const Params& p, const std::string&) {
             aoc::gm_tools::ItemCatalogQuery::Filter filter;
             filter.search = p.value("search", std::string());
             if (filter.search.size() > 128)
                 return CommandAnswer::refused("bad_params", "search is at most 128 bytes");
             filter.category = p.value("category", std::string());
             filter.sub_category = p.value("sub_category", std::string());
             filter.include_dev = p.value("include_dev", true);
             if (p.contains("slot")) {
                 const auto slot = p.at("slot").get<int64_t>();
                 if (slot < 0 || slot > 82)
                     return CommandAnswer::refused("bad_params", "slot is 0-82");
                 filter.equip_slot = static_cast<uint8_t>(slot);
             }
             if (p.contains("offset")) {
                 const auto offset = p.at("offset").get<int64_t>();
                 if (offset < 0)
                     return CommandAnswer::refused("bad_params", "offset must be nonnegative");
                 filter.offset = static_cast<uint32_t>(offset);
             }
             if (p.contains("limit")) {
                 const auto limit = p.at("limit").get<int64_t>();
                 if (limit < 1 || limit > static_cast<int64_t>(aoc::gm_tools::ItemCatalogQuery::kMaxLimit))
                     return CommandAnswer::refused("bad_params", "limit is 1-200");
                 filter.limit = static_cast<uint32_t>(limit);
             }
             CommandAnswer out;
             out.data = aoc::gm_tools::ItemCatalogQuery(design_catalogs().definitions).search(filter);
             return out;
         }, kRead});

api.add({"items.get", "full decoded record for one item by hex/dec item_id or exact record name",
         {{"item_id", Type::Text, true, "hex 0x..., decimal item id, or exact record name"}}, "items",
         [this](const Params& p, const std::string&) {
             const auto query = p.at("item_id").get<std::string>();
             const auto found = aoc::gm_tools::ItemCatalogQuery(design_catalogs().definitions).get(query);
             if (!found)
                 return CommandAnswer::refused("not_found", "no item record " + query);
             CommandAnswer out;
             out.data = *found;
             return out;
         }, kRead});
