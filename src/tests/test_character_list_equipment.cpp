#ifdef NDEBUG
#undef NDEBUG
#endif
// The character select screen is dressed from the stored inventory (issue #757). GetCharactersReply carries each
// character's worn items in field 101; they come from the inventory rows, so every character shows its gear whether or
// not it is loaded, was online last, or the server was just restarted.
//
// Needs AOC_DATABASE_URL and works in a database of its own (tests/pg_test_schema.h); skips without one.
#include "services/xclient/xclient_service.h"
#include "storage/postgres/inventory_repository.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <map>

using aoc::items::EquipSlot;
using aoc::items::InventorySnapshot;
using aoc::items::ItemInstance;

namespace {

struct Fixture {
    XClientServiceImpl service;
    std::unique_ptr<grpc::Server> server;
    std::unique_ptr<ics_xclient::XClientService::Stub> client;
    explicit Fixture(aoc::storage::pg::Database& database) : service({}, database) {
        grpc::ServerBuilder builder;
        int port = 0;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&service);
        server = builder.BuildAndStart();
        assert(server && port);
        client = ics_xclient::XClientService::NewStub(
            grpc::CreateChannel("127.0.0.1:" + std::to_string(port), grpc::InsecureChannelCredentials()));
    }
    ~Fixture() { server->Shutdown(); server->Wait(); }
    ics_common::MessageWrapper request(const std::string& type, const google::protobuf::Message& value) {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(10));
        auto stream = client->ProcessXClientMessage(&context);
        ics_common::MessageWrapper in;
        in.set_message_type_name(type);
        in.set_message_data(value.SerializeAsString());
        assert(stream->Write(in));
        stream->WritesDone();
        ics_common::MessageWrapper reply;
        assert(stream->Read(&reply));
        ics_common::MessageWrapper extra;
        while (stream->Read(&extra)) {}
        assert(stream->Finish().ok());
        return reply;
    }
    // What GetCharacters says each character wears: id -> (slot -> item id), from field 101 of the reply.
    std::map<std::string, std::map<uint64_t, uint64_t>> worn() {
        ics_xclient::GetCharactersRequest request_message;
        request_message.set_world_id("aoc-dev-minikube-minikube");
        const auto reply = request("ics_xclient.GetCharactersRequest", request_message);
        assert(reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS);
        ics_xclient::GetCharactersReply characters;
        assert(characters.ParseFromString(reply.message_data()));
        std::map<std::string, std::map<uint64_t, uint64_t>> result;
        for (const auto& raw : characters.characters_raw()) {
            std::string id;
            std::map<uint64_t, uint64_t> items;
            for (const auto& field : decode_raw_proto(raw)) {
                if (field.field_num != 101) continue;
                for (const auto& inner : decode_raw_proto(field.bytes_val)) {
                    if (inner.field_num == 1) id = inner.bytes_val;
                    if (inner.field_num != 2) continue;
                    // aoc_character.Inventory.equipment is an aoc_items.ItemList whose field 1 holds one ItemData per worn
                    // item (the client's descriptors, docs/character-select-equipment.md "Wire"); ItemData 1 is the slot,
                    // 2 the item record.
                    for (const auto& list : decode_raw_proto(inner.bytes_val)) {
                        if (list.field_num != 1 || list.wire_type != 2) continue;
                        uint64_t slot = 0, item = 0;
                        for (const auto& entry : decode_raw_proto(list.bytes_val)) {
                            if (entry.field_num == 1) slot = entry.varint_val;
                            if (entry.field_num == 2) item = entry.varint_val;
                        }
                        items[slot] = item;
                    }
                }
            }
            assert(!id.empty());
            result[id] = items;
        }
        return result;
    }
};

std::string create(Fixture& fixture, const std::string& name) {
    ics_xclient::CreateCharacterRequest request;
    request.set_character_name(name);
    request.set_world_id("aoc-dev-minikube-minikube");
    const auto reply = fixture.request("ics_xclient.CreateCharacterRequest", request);
    assert(reply.status_code() == ics_common::ICS_STATUS_CODE_SUCCESS);
    ics_xclient::CreateCharacterReply created;
    assert(created.ParseFromString(reply.message_data()));
    return created.character_id();
}

InventorySnapshot inventory_of(const std::string& id, const std::string& tag,
                               const std::map<EquipSlot, uint64_t>& equipment) {
    InventorySnapshot snapshot;
    snapshot.owner_id = id;
    snapshot.class_name = "Fighter";
    snapshot.backpack_capacity = 70;
    snapshot.starting_equipment_granted = true;
    int n = 0;
    for (const auto& [slot, item_id] : equipment) {
        char guid[40];
        std::snprintf(guid, sizeof guid, "%s%02x%s", tag.c_str(), ++n, "000000000000000000000000000000");
        snapshot.equipment[slot] = ItemInstance{std::string(guid).substr(0, 32), {item_id, 0}};
    }
    return snapshot;
}

}  // namespace

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_character_list_equipment: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_character_list_equipment");
    aoc::storage::pg::Database database(schema.url());
    aoc::storage::pg::apply_schema(database);

    Fixture fixture(database);
    const auto a = create(fixture, "ListerAlpha");
    const auto b = create(fixture, "ListerBravo");
    const auto c = create(fixture, "ListerCharlie");

    // No inventory rows yet: every entry is listed, undressed.
    {
        const auto worn = fixture.worn();
        assert(worn.size() == 3);
        assert(worn.at(a).empty() && worn.at(b).empty() && worn.at(c).empty());
    }

    // Three characters, different saved equipment. Nobody is online: the server holds no session and no cache.
    aoc::items::PostgresInventoryRepository repository(database);
    const std::map<uint64_t, uint64_t> want_a{{2, 1001}, {5, 1002}, {15, 1003}};
    const std::map<uint64_t, uint64_t> want_b{{1, 2001}, {6, 2002}};
    const std::map<uint64_t, uint64_t> want_c{{2, 3001}, {7, 3002}, {8, 3003}, {16, 3004}};
    auto as_slots = [](const std::map<uint64_t, uint64_t>& m) {
        std::map<EquipSlot, uint64_t> out;
        for (const auto& [slot, item] : m) out[static_cast<EquipSlot>(slot)] = item;
        return out;
    };
    repository.save(inventory_of(a, "aa", as_slots(want_a)));
    repository.save(inventory_of(b, "bb", as_slots(want_b)));
    repository.save(inventory_of(c, "cc", as_slots(want_c)));
    {
        Fixture restarted(database);   // a server restart keeps nothing in memory
        const auto worn = restarted.worn();
        assert(worn.at(a) == want_a);
        assert(worn.at(b) == want_b);
        assert(worn.at(c) == want_c);
    }

    // One character logs in, changes its gear and logs out; the other entries do not change.
    const auto before = fixture.worn();
    {
        repository.attach(a);
        auto live = repository.load(a);
        assert(live);
        live->equipment.erase(EquipSlot::Primary);
        live->equipment[EquipSlot::Helmet] = ItemInstance{"aa99000000000000000000000000000f", {1004, 0}};
        repository.save(*live);
        repository.detach(a);
    }
    const auto after = fixture.worn();
    assert(after.at(b) == before.at(b) && after.at(c) == before.at(c));
    const std::map<uint64_t, uint64_t> want_a2{{1, 1004}, {2, 1001}, {5, 1002}};
    assert(after.at(a) == want_a2);

    std::cout << "test_character_list_equipment: ok\n";
    return 0;
}
