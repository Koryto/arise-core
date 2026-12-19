// Holds the bodies moved out of item_definition_catalog.h.
// The header's own file comment explains the thing.
#include "items/item_definition_catalog.h"
#include "items/item_rarity.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace aoc::items {

uint32_t ResourceBagDefinition::usable_cells() const {
    uint32_t cells=0;
    for(uint32_t y=0;y<static_cast<uint32_t>(height);++y) for(uint32_t x=0;x<static_cast<uint32_t>(width);++x) if(!blocked(x,y)) ++cells;
    return cells;
}

void ResourceBagDefinition::validate() const {
    if(!std::isfinite(width) || !std::isfinite(height) || width<1 || height<1 || width>64 || height>64 ||
       width!=std::floor(width) || height!=std::floor(height))
        throw std::invalid_argument("Invalid resource bag dimension");
    if(custom) {
        if(matrix.size()!=static_cast<size_t>(width)) throw std::invalid_argument("Bag matrix does not match the width");
        for(const auto& column:matrix) {
            if(column.size()!=static_cast<size_t>(height)) throw std::invalid_argument("Bag matrix column does not match the height");
            for(const auto cell:column) if(cell!=-1 && cell!=-2) throw std::invalid_argument("Unknown bag matrix cell");
        }
    }
}

// A worn resource bag takes every resource, whatever its own profession. Kal Torhum's three worn bags (pkt494: slots 23
// and 25 a T2 Mining bag, 24 a T1 Lumberjacking bag) held fish, a herb, carcasses, an emblem and Glint, each put there by
// the server and none a Mining or Lumberjacking resource (docs/resource-bag-wire.md "Which resources a bag takes"). What
// is a resource is the client's grant rule, ItemDefinition::is_resource: GameplayTags item.resource, a small crate never
// (docs/item-deconstruction.md:338-343). Not InventoryFilterType Material, which also holds the commodity certificates,
// the siege declarations and the relics, none of them tagged a resource.
bool ItemDefinition::bag_accepts(const ItemDefinition& item) const {
    return resource_bag && item.is_resource();
}

// OUR order, not retail's: where a walk picks a bag for a resource (EquipmentService::accepting_slots). A profession
// bag of the item's own profession first (the stack bonus is the bag's, resource-bag-wire.md "Shapes, stack limits and
// swaps"), then a bag without a profession, then the other profession bags. Until #157 a bag without a profession
// ranked with the profession bag, so a Sanctus bag in a lower slot took the wood a worn Lumberjacking bag was for.
// Retail's order is NOT IN THE SOURCES (docs/resource-bag-wire.md "Which resources a bag takes" names the probe).
int ItemDefinition::bag_rank(const ItemDefinition& item) const {
    const auto profession=gathering_profession();
    if(!profession) return 1;
    const auto own=item.gathering_profession();
    return (own ? own : item.made_from_profession)==profession ? 0 : 2;
}

size_t ItemDefinitionCatalog::mark_recipe_professions(const nlohmann::json& document) {
    const auto id_of=[](const nlohmann::json& entry) -> uint64_t {
        const auto item=entry.find("item");
        if(item==entry.end() || !item->is_string()) return 0;  // a tag cost names no item
        try { return hex_id(*item); } catch(const std::invalid_argument&) { return 0; }
    };
    std::map<uint64_t,std::set<std::string>> found;
    for(const auto& record:document.at("records")) {
        std::set<std::string> professions;
        for(const auto& cost:record.at("costs"))
            if(const auto it=items_.find(id_of(cost)); it!=items_.end())
                if(auto profession=it->second.gathering_profession()) professions.insert(std::move(*profession));
        if(professions.size()!=1) continue;
        for(const auto& output:record.at("outputs"))
            if(const auto it=items_.find(id_of(output)); it!=items_.end() && it->second.is_resource() &&
               !it->second.gathering_profession())
                found[it->first].insert(*professions.begin());
    }
    size_t marked=0;
    for(const auto& [id,professions]:found)
        if(professions.size()==1) { items_.at(id).made_from_profession=*professions.begin(); ++marked; }
    return marked;
}

ItemDefinitionCatalog ItemDefinitionCatalog::from_json(const nlohmann::json& document) {
    ItemDefinitionCatalog catalog;
    const auto& records=document.at("items");
    if (!records.is_array() || records.empty()) throw std::invalid_argument("Empty item definitions");
    for (const auto& record:records) {
        const auto id=hex_id(record.at("item_id"));
        ItemDefinition item;
        const auto& quality=record.at("default_quality");
        if (!quality.is_number_integer()) throw std::invalid_argument("Item integer is invalid");
        item.default_quality=quality.get<int64_t>()<0 ? 1u : integer(quality,INT32_MAX);
        if(record.contains("level")) item.level=std::max(1u,integer(record.at("level"),1000));
        item.rarity_min=integer(record.at("rarity_min"),6);
        item.rarity_max=integer(record.at("rarity_max"),6);
        if (record.contains("quality_thresholds")) {
            const auto& thresholds=record.at("quality_thresholds");
            if (!thresholds.is_array() || thresholds.size()!=13)
                throw std::invalid_argument("Unsupported quality thresholds");
            std::array<double,13> bands{};
            for(size_t i=0;i<13;++i) {
                bands[i]=number(thresholds[i]);
                if(i && bands[i]<bands[i-1]) throw std::invalid_argument("Unordered quality thresholds");
            }
            item.quality_thresholds=bands;
        }
        const auto& stats=record.at("stats");
        if (!stats.is_array()) throw std::invalid_argument("Invalid item stats");
        for(const auto& stat:stats) {
            const auto& values=stat.at("rarity_min_max");
            if (!values.is_array() || values.size()!=14) throw std::invalid_argument("Invalid stat ranges");
            std::array<float,14> ranges{};
            for(size_t i=0;i<14;++i) {
                ranges[i]=static_cast<float>(number(values[i]));
                if (!std::isfinite(ranges[i])) throw std::invalid_argument("Stat range overflow");
            }
            // A reversed range is not refused: one record ships with one
            // ("Fishing Pole", MaxDurability 300..200 at Legendary), and
            // interpolating it backwards is what the client's own
            // arithmetic does with those two numbers.
            if (!item.stats.emplace(hex_id(stat.at("stat_id")),ranges).second)
                throw std::invalid_argument("Duplicate item stat");
        }
        if (record.contains("equip_slots")) {
            const auto& slots=record.at("equip_slots");
            if (!slots.is_array()) throw std::invalid_argument("Invalid equip slots");
            for (const auto& slot:slots) item.equip_slots.push_back(static_cast<uint8_t>(integer(slot,82)));
        }
        if (record.contains("inventory_dimension")) {
            const auto& dimension=record.at("inventory_dimension");
            if (!dimension.is_array() || dimension.size()!=2) throw std::invalid_argument("Invalid inventory dimension");
            const double w=number(dimension[0]),h=number(dimension[1]);
            if (w<1 || h<1 || w>16 || h>16 || w!=std::floor(w) || h!=std::floor(h))
                throw std::invalid_argument("Invalid inventory dimension");
            item.footprint={static_cast<uint32_t>(w),static_cast<uint32_t>(h)};
        }
        if (record.contains("name") && record.at("name").is_string()) item.name=record.at("name").get<std::string>();
        if (record.contains("display_name") && record.at("display_name").is_string()) item.display_name=record.at("display_name").get<std::string>();
        if (record.contains("display_icon") && record.at("display_icon").is_string()) item.display_icon=record.at("display_icon").get<std::string>();
        if (record.contains("item_type_tags")) {
            const auto& tags=record.at("item_type_tags");
            if (!tags.is_array()) throw std::invalid_argument("Invalid item type tags");
            for (const auto& tag:tags) {
                if (!tag.is_string() || tag.get<std::string>().empty()) throw std::invalid_argument("Invalid item type tag");
                item.item_type_tags.push_back(tag.get<std::string>());
            }
        }
        if (record.contains("max_stack_size")) {
            item.max_stack_size=integer(record.at("max_stack_size"),1000000);
            if (!item.max_stack_size) throw std::invalid_argument("Invalid max stack size");
        }
        if (record.contains("max_stack_size_affected_by_stats")) {
            const auto& flag=record.at("max_stack_size_affected_by_stats");
            if (!flag.is_boolean()) throw std::invalid_argument("Invalid stack stat flag");
            item.max_stack_size_affected_by_stats=flag.get<bool>();
        }
        if (record.contains("resource_bag")) {
            const auto& bag_record=record.at("resource_bag");
            const auto& dimension=bag_record.at("dimension");
            if (!dimension.is_array() || dimension.size()!=2) throw std::invalid_argument("Invalid resource bag dimension");
            ResourceBagDefinition bag{number(dimension[0]),number(dimension[1])};
            if (bag_record.contains("custom_dimension")) {
                if (!bag_record.at("custom_dimension").is_boolean()) throw std::invalid_argument("Invalid bag custom flag");
                bag.custom=bag_record.at("custom_dimension").get<bool>();
            }
            if (bag_record.contains("matrix")) {
                const auto& matrix=bag_record.at("matrix");
                if (!matrix.is_array()) throw std::invalid_argument("Invalid bag matrix");
                for (const auto& column:matrix) {
                    if (!column.is_array()) throw std::invalid_argument("Invalid bag matrix column");
                    std::vector<int32_t> cells;
                    for (const auto& cell:column) {
                        if (!cell.is_number_integer()) throw std::invalid_argument("Invalid bag matrix cell");
                        cells.push_back(cell.get<int32_t>());
                    }
                    bag.matrix.push_back(std::move(cells));
                }
            }
            bag.validate();
            item.resource_bag=bag;
        }
        if (!catalog.items_.emplace(id,std::move(item)).second)
            throw std::invalid_argument("Duplicate item definition");
    }
    return catalog;
}

const ItemDefinition& ItemDefinitionCatalog::at(uint64_t id) const {
    const auto it=items_.find(id);
    if(it==items_.end()) throw std::invalid_argument("Unknown item definition");
    return it->second;
}

bool ItemDefinitionCatalog::is_gear(uint64_t id) const {
    const auto it=items_.find(id);
    if(it==items_.end()) return false;
    const auto& tags=it->second.item_type_tags;
    return std::any_of(tags.begin(),tags.end(),[](const std::string& tag){ return tag.rfind("Item.Gear",0)==0; });
}

std::vector<uint64_t> ItemDefinitionCatalog::find_by_display_name(std::string_view query) const {
    const auto needle=lower(std::string(query));
    if(needle.empty()) return {};
    std::vector<uint64_t> exact,partial;
    for(const auto& [id,item]:items_) {
        if(item.display_name.empty()) continue;
        const auto name=lower(item.display_name);
        if(name==needle) exact.push_back(id);
        else if(name.find(needle)!=std::string::npos) partial.push_back(id);
    }
    return exact.size()==1?exact:exact.empty()?partial:exact;
}

std::vector<uint64_t> ItemDefinitionCatalog::rank_by_display_name(std::string_view query,size_t limit) const {
    const auto needle=lower(std::string(query));
    if(needle.empty()) return {};
    std::vector<std::pair<int,uint64_t>> scored; // rank, id
    for(const auto& [id,item]:items_) {
        if(item.display_name.empty()) continue;
        const auto name=lower(item.display_name);
        const auto at=name.find(needle);
        if(at==std::string::npos) continue;
        const int rank=name==needle ? 0 : at==0 ? 1 : name[at-1]==' ' ? 2 : 3;
        scored.push_back({rank,id});
    }
    std::sort(scored.begin(),scored.end(),[&](const auto& a,const auto& b){
        if(a.first!=b.first) return a.first<b.first;
        const auto& x=items_.at(a.second).display_name;
        const auto& y=items_.at(b.second).display_name;
        if(x.size()!=y.size()) return x.size()<y.size();
        if(x!=y) return x<y;
        return a.second<b.second; // equal names (620 records share one) fall to the id, so the same query always numbers and pages the same way
    });
    std::vector<uint64_t> best;
    for(const auto& [rank,id]:scored) { if(best.size()>=limit) break; best.push_back(id); }
    return best;
}

std::optional<uint64_t> ItemDefinitionCatalog::find_by_any_name(std::string_view query) const {
    const auto needle=lower(std::string(query));
    if(needle.empty()) return std::nullopt;
    for(const auto& [id,item]:items_) if(lower(item.name)==needle) return id;
    const auto shown=find_by_display_name(query);
    if(shown.size()==1) return shown[0];
    return std::nullopt;
}

size_t ItemDefinitionCatalog::count_by_display_name(std::string_view query) const {
    const auto needle=lower(std::string(query));
    if(needle.empty()) return 0;
    size_t total=0;
    for(const auto& [id,item]:items_)
        if(!item.display_name.empty() && lower(item.display_name).find(needle)!=std::string::npos) ++total;
    return total;
}

uint8_t ItemDefinitionCatalog::rarity(uint64_t id,uint32_t quality) const {
    if(quality>INT32_MAX) throw std::invalid_argument("Quality out of range");
    const auto& item=at(id);
    // Two quest records carry rarity_min 6 above rarity_max 5. That is the
    // client's own data, so it is kept rather than refused, but the bounds
    // are ordered before they are used: std::clamp with a reversed range
    // is undefined behaviour.
    const auto low=std::min(item.rarity_min,item.rarity_max);
    const auto high=std::max(item.rarity_min,item.rarity_max);
    if(!item.quality_thresholds) return low; // no curve: no band to find
    const auto& bands=*item.quality_thresholds;
    uint8_t result=0;
    for(uint8_t i=0;i<6;++i)
        if(quality>=bands[i*2] && quality<=bands[i*2+1]) {
            result=i;return std::clamp(result,low,high);
        }
    if(quality>=bands[12]) result=6;
    return std::clamp(result,low,high);
}

bool ItemDefinitionCatalog::stacks_at_qualities(uint64_t id,uint32_t left,uint32_t right) const {
    const auto it=items_.find(id);
    if(it==items_.end() || it->second.max_stack_size<=1) return false;
    if(left==right) return true;
    // A record with its own curve uses that curve, clamped to its rarity bounds (rarity()). A record
    // with no curve has no per-item bands, so the standard floors decide, the same way same_stack does
    // when it has no catalog.
    if(!it->second.quality_thresholds) return rarity_tier_of_quality(left)==rarity_tier_of_quality(right);
    return rarity(id,left)==rarity(id,right);
}

std::optional<uint32_t> ItemDefinitionCatalog::quality_at_rarity(uint64_t id,uint8_t tier) const {
    const auto it=items_.find(id);
    if(it==items_.end() || !it->second.quality_thresholds || tier>6) return std::nullopt;
    return static_cast<uint32_t>(std::lround((*it->second.quality_thresholds)[tier*2]));
}

std::optional<ItemStatRange> ItemDefinitionCatalog::stat_range(uint64_t id,uint64_t stat_id,uint32_t quality) const {
    const auto& item=at(id);const auto tier=rarity(id,quality);
    const auto stat=item.stats.find(stat_id);
    if(stat==item.stats.end()) return std::nullopt;
    return ItemStatRange{stat->second[tier*2],stat->second[tier*2+1]};
}

std::optional<float> ItemDefinitionCatalog::stat_value(uint64_t id,uint64_t stat_id,uint32_t quality) const {
    const auto range=stat_range(id,stat_id,quality);
    if(!range) return std::nullopt;
    const auto& item=at(id);const auto tier=rarity(id,quality);
    // A definition with stats always names a curve; the guard keeps the
    // two independent of each other rather than assuming it.
    if(!item.quality_thresholds) return range->minimum;
    const auto& bands=*item.quality_thresholds;
    const double low=bands[std::min<size_t>(tier*2,12)];
    const double high=tier<6?bands[tier*2+1]:low;
    double position=0;
    if(high>low) position=std::clamp((static_cast<double>(quality)-low)/(high-low),0.0,1.0);
    const float value=static_cast<float>(range->minimum+(range->maximum-range->minimum)*position);
    // FItemInstance::GetStatValue skips its rounding branch for bDisplayAsPercentage,
    // even with integral endpoints (protocol-ref-protocol-ref, docs/enchanting.md section 7).
    // The native branch also rounds fractional endpoints, including the Crude tools' 37.5 durability.
    return percentage_stats_.contains(stat_id) ? value
        : static_cast<float>(std::floor(static_cast<double>(value)+0.5));
}

std::optional<float> ItemDefinitionCatalog::common_stat_value(uint64_t id,uint64_t stat_id) const {
    const auto& item=at(id);
    const auto stat=item.stats.find(stat_id);
    if(stat==item.stats.end()) return std::nullopt;
    const float value=stat->second[0];
    return percentage_stats_.contains(stat_id) ? value
        : static_cast<float>(std::floor(static_cast<double>(value)+0.5));
}

size_t ItemDefinitionCatalog::mark_percentage_stats(const nlohmann::json& document) {
    std::set<uint64_t> percentages;
    const auto& records=document.at("records");
    if(!records.is_array()) throw std::invalid_argument("Invalid percentage stat records");
    for(const auto& record:records) {
        const auto& flag=record.at("display_as_percentage");
        if(!flag.is_boolean()) throw std::invalid_argument("Invalid percentage stat flag");
        const auto id=hex_id(record.at("stat_id"));
        if(flag.get<bool>()) percentages.insert(id);
    }
    percentage_stats_=std::move(percentages);
    return percentage_stats_.size();
}

size_t ItemDefinitionCatalog::mark_equipped_effects(const nlohmann::json& document) {
    const auto& records=document.at("items");
    if(!records.is_array()) throw std::invalid_argument("Invalid equipped effect records");
    std::map<uint64_t,std::vector<ItemEquippedEffect>> listed;
    for(const auto& record:records) {
        const auto id=hex_id(record.at("item_id"));
        const auto& effects=record.at("effects");
        if(!effects.is_array()) throw std::invalid_argument("Invalid equipped effect list");
        std::vector<ItemEquippedEffect> entries;
        for(const auto& row:effects) {
            ItemEquippedEffect effect;
            effect.effect_id=hex_id(row.at("effect_id"));
            effect.minimum_rarity=static_cast<uint8_t>(integer(row.at("minimum_rarity"),6));
            effect.maximum_rarity=static_cast<uint8_t>(integer(row.at("maximum_rarity"),6));
            effect.stacks=integer(row.at("stacks"),INT32_MAX);
            if(effect.minimum_rarity>effect.maximum_rarity || !effect.stacks)
                throw std::invalid_argument("Invalid equipped effect gate or stacks");
            entries.push_back(effect);
        }
        if(!listed.emplace(id,std::move(entries)).second)
            throw std::invalid_argument("Duplicate equipped effect item");
    }
    // Validate the entire replacement before touching any definition. A bad late row must not clear good metadata.
    size_t marked=0;
    for(auto& [id,item]:items_) {
        item.equipped_effects.clear();
        const auto found=listed.find(id);
        if(found==listed.end()) continue;
        item.equipped_effects=std::move(found->second);
        if(!item.equipped_effects.empty()) ++marked;
    }
    return marked;
}

bool ItemDefinitionCatalog::has_equipped_effect(uint64_t item_id,uint64_t effect_id,uint32_t quality) const {
    const auto item=items_.find(item_id);
    if(item==items_.end() || !effect_id || item->second.equipped_effects.empty()) return false;
    const auto tier=rarity(item_id,quality);
    return std::any_of(item->second.equipped_effects.begin(),item->second.equipped_effects.end(),
        [&](const auto& effect) {
            return effect.effect_id==effect_id && effect.stacks && tier>=effect.minimum_rarity && tier<=effect.maximum_rarity;
        });
}

uint32_t ItemDefinitionCatalog::integer(const nlohmann::json& value,uint32_t maximum) {
    if(!value.is_number_integer() || (!value.is_number_unsigned() && value.get<int64_t>()<0))
        throw std::invalid_argument("Invalid item integer");
    const auto number=value.get<uint64_t>();
    if(number>maximum) throw std::invalid_argument("Item integer out of range");
    return static_cast<uint32_t>(number);
}

double ItemDefinitionCatalog::number(const nlohmann::json& value) {
    if(!value.is_number()) throw std::invalid_argument("Invalid item number");
    const auto result=value.get<double>();
    if(!std::isfinite(result)) throw std::invalid_argument("Non-finite item number");
    return result;
}

uint64_t ItemDefinitionCatalog::hex_id(const nlohmann::json& value) {
    const auto text=value.get<std::string>();uint64_t result=0;
    if(text.size()<3 || text.substr(0,2)!="0x") throw std::invalid_argument("Invalid design ID");
    const auto [end,error]=std::from_chars(text.data()+2,text.data()+text.size(),result,16);
    if(error!=std::errc{} || end!=text.data()+text.size() || !result)
        throw std::invalid_argument("Invalid design ID");
    return result;
}

void ItemDefinitionCatalog::merge(ItemDefinitionCatalog other) {
    percentage_stats_.insert(other.percentage_stats_.begin(),other.percentage_stats_.end());
    for(auto& [id,definition]:other.items_) {
        const bool quest=definition.quest_item;
        const auto at=items_.find(id);
        if(at!=items_.end()) {
            for(const auto slot:definition.equip_slots)
                if(std::find(at->second.equip_slots.begin(),at->second.equip_slots.end(),slot)==at->second.equip_slots.end())
                    at->second.equip_slots.push_back(slot);
            if(at->second.display_icon.empty()) at->second.display_icon=std::move(definition.display_icon);
            if(at->second.equipped_effects.empty()) at->second.equipped_effects=std::move(definition.equipped_effects);
            continue;
        }
        items_.emplace(id,std::move(definition));
        if(quest) ++quest_items_;
    }
}

size_t ItemDefinitionCatalog::mark_listed(const nlohmann::json& document,bool ItemDefinition::*flag) {
    size_t marked=0;
    for(const auto& entry:document.at("items")) {
        const auto it=items_.find(hex_id(entry.at("item_id")));
        if(it==items_.end()) continue;
        if(!(it->second.*flag)) ++marked;
        it->second.*flag=true;
    }
    return marked;
}

size_t ItemDefinitionCatalog::mark_quest_items(const nlohmann::json& document) {
    const size_t marked=mark_listed(document,&ItemDefinition::quest_item);
    quest_items_+=marked;
    return marked;
}

size_t ItemDefinitionCatalog::mark_untradeable_items(const nlohmann::json& document) {
    return mark_listed(document,&ItemDefinition::untradeable);
}

size_t ItemDefinitionCatalog::mark_unvendorable_items(const nlohmann::json& document) {
    return mark_listed(document,&ItemDefinition::unvendorable);
}

}  // namespace aoc::items
