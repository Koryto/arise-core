#include "features/gm_tools/storage/records_store.h"
#include "features/gm_tools/data/permissions.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace aoc::gm_tools {
namespace {
using Json = nlohmann::json;
constexpr uint32_t kMaxRecordsRows = 100;  // Bound work and live API reply size independently of table size.
constexpr size_t kMaxFilterBytes = 128;
bool plain(const std::string& text, size_t maximum) {
    return text.size() <= maximum && std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
int64_t number(const std::string& text) {
    if (text.empty()) return 0;
    int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value < 0)
        throw std::invalid_argument("cursor is a nonnegative integer");
    return value;
}
Json page(storage::pg::Result rows, uint32_t limit, const std::string& cursor_field) {
    Json values = Json::array();
    for (int i = 0; i < rows.rows() && i < static_cast<int>(limit); ++i) values.push_back(Json::parse(rows.text(i, 0)));
    return {{"rows", values}, {"more", rows.rows() > static_cast<int>(limit)},
            {"next", values.empty() ? "" : values.back().at(cursor_field).get<std::string>()}};
}
}

bool records_hex_id(const std::string& value) {
    return value.size() == 32 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return c >= '0' && c <= '9' || c >= 'a' && c <= 'f' || c >= 'A' && c <= 'F';
    });
}
void validate_records_query(const RecordsQuery& q) {
    const std::vector<std::string> views{"characters", "account_characters", "character", "inventory", "ledger", "discrepancies", "sessions", "audit"};
    if (std::find(views.begin(), views.end(), q.view) == views.end()) throw std::invalid_argument("Unknown records view");
    if (q.limit < 1 || q.limit > kMaxRecordsRows) throw std::invalid_argument("limit is 1-100");
    if ((!q.character.empty() && !records_hex_id(q.character)) || (!q.instance.empty() && !records_hex_id(q.instance)))
        throw std::invalid_argument("Character and item instance ids are 32 hexadecimal digits");
    if (!plain(q.search, kMaxFilterBytes) || !plain(q.kind, 64) || !plain(q.cursor, kMaxFilterBytes))
        throw std::invalid_argument("Filters are bounded plain text");
    if ((q.view == "account_characters" || q.view == "character" || q.view == "inventory" || q.view == "sessions") && q.character.empty())
        throw std::invalid_argument("Choose a character first");
    if (q.view == "characters" || q.view == "account_characters" || q.view == "inventory" || q.view == "discrepancies") {
        if (!q.cursor.empty() && !records_hex_id(q.cursor)) throw std::invalid_argument("cursor is a character or instance id");
    } else if (q.view != "character") (void)number(q.cursor);
}
RecordsStore::RecordsStore(storage::pg::Database& database) : database_(database) {}

Json RecordsStore::read(const RecordsQuery& q, const std::string& principal) {
    validate_records_query(q);
    auto session = database_.session();
    storage::pg::Transaction transaction(session);
    session.exec("set local statement_timeout = '2000ms'");
    session.exec("set local transaction read only");
    if (!principal.empty()) {
        const auto row = session.exec("select account.gm_permissions_of($1::uuid)", {principal});
        if (row.empty() || row.null(0, 0)) throw RecordsAccessDenied("This account cannot read records");
        const auto p = Json::parse(row.text(0, 0));
        PermissionPolicy policy;
        policy.role = p.at("role").get<std::string>();
        policy.allow = p.at("allow").get<std::vector<std::string>>();
        policy.deny = p.at("deny").get<std::vector<std::string>>();
        const auto caps = effective_capabilities(policy);
        if (std::find(caps.begin(), caps.end(), "investigate.records") == caps.end())
            throw RecordsAccessDenied("This account cannot read records");
    }
    const auto count = std::to_string(q.limit + 1);
    Json out;
    if (q.view == "characters") {
        out = page(session.exec(R"SQL(
select jsonb_build_object('id',c.id,'name',left(c.name,128),'class_name',left(c.class_name,128),
 'race_name',left(c.race_name,128),'level',c.level,'experience',c.experience::text,'game_master',c.game_master,
 'updated_at',c.updated_at,'world_id',left(coalesce(p.world_id,c.world_id),128),
 'held_stacks',(select count(*) from item.inventory_items i where i.character_id=c.id))
 from player.characters c left join player.character_positions p on p.character_id=c.id
 where c.id>$1 and ($2='' or position(lower($2) in lower(c.name))>0 or position(lower($2) in lower(c.id))>0)
 order by c.id limit $3::integer
)SQL", {q.cursor, q.search, count}), q.limit, "id");
    } else if (q.view == "account_characters") {
        // Resolve the owner from the selected character inside this one read. The caller cannot supply an account,
        // and neither its identifier nor any login/profile data leaves the store.
        out = page(session.exec(R"SQL(
select jsonb_build_object('id',c.id,'name',left(c.name,128),'class_name',left(c.class_name,128),
 'race_name',left(c.race_name,128),'level',c.level,'world_id',left(c.world_id,128),
 'updated_at',c.updated_at,'selected',c.id=$1)
 from player.characters c join player.characters selected on selected.id=$1 and c.account_id=selected.account_id
 where c.id>$2 order by c.id limit $3::integer
)SQL", {q.character, q.cursor, count}), q.limit, "id");
        out["target"] = q.character;
    } else if (q.view == "character") {
        const auto result = session.exec(R"SQL(
select jsonb_build_object('id',c.id,'name',left(c.name,128),'class_name',left(c.class_name,128),
 'race_name',left(c.race_name,128),'gender_name',left(c.gender_name,128),'world_id',left(c.world_id,128),
 'level',c.level,'experience',c.experience::text,'experience_debt',c.experience_debt::text,
 'game_master',c.game_master,'created_at_ms',c.created_at_ms::text,'updated_at',c.updated_at,
 'position',(select jsonb_build_object('world_id',left(p.world_id,128),'x',p.x,'y',p.y,'z',p.z,'updated_at',p.updated_at)
    from player.character_positions p where p.character_id=c.id),
 'preferences',(select jsonb_build_object('gm_tag',p.gm_tag,'helmet_visible',p.helmet_visible,'cape_visible',p.cape_visible)
    from player.character_preferences p where p.character_id=c.id),
 'leveling',coalesce((select jsonb_agg(x) from (select leveling_type::text,experience::text
    from player.character_leveling where character_id=c.id order by leveling_type limit 128) x),'[]'),
 'skills',coalesce((select jsonb_agg(x) from (select rank::text,rank_type::text,tree::text,tree_type::text,leveling::text,leveling_type::text
    from player.character_skills where character_id=c.id order by tree,rank limit 512) x),'[]'),
 'actionbar',coalesce((select jsonb_agg(x) from (select bank,slot,use_type,instigator::text,ability::text,skill_rank::text,
     pet_command::text,item::text,left(item_guid,32) as item_guid,rarity,quality,combo_button
    from player.character_actionbar where character_id=c.id order by bank,slot limit 256) x),'[]'),
 'detail_limits',jsonb_build_object('leveling',128,'skills',512,'actionbar',256))
 from player.characters c where c.id=$1
)SQL", {q.character});
        out = {{"character", result.empty() ? Json(nullptr) : Json::parse(result.text(0, 0))}};
    } else if (q.view == "inventory") {
        out = page(session.exec(R"SQL(
select jsonb_build_object('instance_id',i.instance_id,'item_id',i.item_id::text,'variation_id',i.variation_id::text,
 'quantity',i.quantity,'container',i.container,'bag_slot',i.bag_slot,'slot',i.slot,'quality',i.quality,
 'durability',i.durability,'enchantment',i.enchantment,'creation_time',i.creation_time::text)
 from item.inventory_items i where i.character_id=$1 and i.instance_id>$2 order by i.instance_id limit $3::integer
)SQL", {q.character, q.cursor, count}), q.limit, "instance_id");
    } else if (q.view == "ledger") {
        out = page(session.exec(R"SQL(
select jsonb_build_object('id',l.id::text,'at',l.at,'character_id',l.character_id,'instance_id',l.instance_id,
 'item_id',l.item_id::text,'variation_id',l.variation_id::text,'quantity',l.quantity::text,
 'moved_from',left(l.moved_from,128),'moved_to',left(l.moved_to,128),'reason',left(l.reason,256))
 from item.ledger_entries l where ($1='' or l.character_id=$1) and ($2='' or l.instance_id=$2)
 and ($3::bigint=0 or l.id<$3::bigint) and ($4='' or position(lower($4) in lower(coalesce(l.reason,'')))>0)
 order by l.id desc limit $5::integer
)SQL", {q.character, q.instance, std::to_string(number(q.cursor)), q.search, count}), q.limit, "id");
    } else if (q.view == "discrepancies") {
        // Scan a bounded set of candidate instances per page. No OFFSET and no silent partial aggregate:
        // each candidate's complete ledger is compared with its complete saved inventory ownership.
        auto scanned = page(session.exec(R"SQL(
with candidates as (
 select instance_id from item.instances where instance_id>$1 and ($2='' or instance_id=$2)
 union select instance_id from item.ledger_entries where instance_id>$1 and ($2='' or instance_id=$2)
), chosen as (select instance_id from candidates order by instance_id limit $4::integer)
select jsonb_build_object('instance_id',x.instance_id,'booked',coalesce(b.quantity,0)::text,'held',coalesce(h.quantity,0)::text,
 'places',coalesce(h.places,0),'characters',coalesce(h.characters,'[]'::jsonb),
 'registry_location',left(r.location,128),'mismatch',coalesce(b.quantity,0)<>coalesce(h.quantity,0) or coalesce(h.places,0)>1)
 from chosen x left join lateral (select sum(quantity) as quantity from item.ledger_entries
   where instance_id=x.instance_id and ($3='' or character_id=$3)) b on true
 left join lateral (select sum(quantity) as quantity,count(*) as places,jsonb_agg(character_id order by character_id) as characters
   from item.inventory_items where instance_id=x.instance_id and ($3='' or character_id=$3)) h on true
 left join item.instances r on r.instance_id=x.instance_id order by x.instance_id
)SQL", {q.cursor, q.instance, q.character, count}), q.limit, "instance_id");
        out = scanned;
        out["scanned"] = scanned.at("rows").size();
        out["rows"] = Json::array();
        for (const auto& row : scanned.at("rows")) if (row.at("mismatch").get<bool>()) out["rows"].push_back(row);
        out["note"] = "Saved inventory versus its inventory ledger. Other containers and historical imports can explain a mismatch; this is a lead, not proof.";
    } else {
        const auto result = session.exec("select account.gm_records_history($1::uuid,$2,$3,$4::bigint,$5::integer,$6::boolean,$7)",
            {principal.empty() ? storage::pg::Parameter{} : storage::pg::Parameter{principal}, q.view, q.character,
             std::to_string(number(q.cursor)), std::to_string(q.limit), q.include_addresses ? "true" : "false", q.kind});
        out = Json::parse(result.text(0, 0));
    }
    transaction.commit();
    out["view"] = q.view;
    return out;
}
void RecordsStore::audit(const std::string& principal, const std::string& character, const std::string& action,
                         const std::string& reason, const std::string& outcome, const Json& change) {
    auto session = database_.session();
    const auto row = session.exec("select account.gm_records_audit($1::uuid,$2,$3,$4,$5,$6::jsonb)",
        {principal.empty() ? storage::pg::Parameter{} : storage::pg::Parameter{principal}, character, action, reason, outcome, change.dump()});
    if (!row.boolean(0, 0)) throw std::invalid_argument("This account cannot edit that record");
}
}  // namespace aoc::gm_tools
