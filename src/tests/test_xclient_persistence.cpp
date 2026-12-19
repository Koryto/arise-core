#ifdef NDEBUG
#undef NDEBUG
#endif
// The lobby's character list survives a restart, and a character it could not
// store is never published (docs/persistence.md). The lobby keeps no list of its own: every
// reply is read from the database for the caller's account, so "published" means "stored".
//
// Needs the operator's database: set AOC_DATABASE_URL to run it. The failure
// path used to be forced by blocking the store's temporary file. The Postgres
// equivalent is a schema whose `characters` is a view that Postgres cannot
// update: the lobby reads its list through it exactly as before and every
// write fails, which is the shape the contract cares about — a character that
// could not be stored must not be published. Like the other database tests it
// works in a database of its own (tests/pg_test_schema.h), so it always starts
// with no characters and never touches the operator's.
#include "services/xclient/xclient_service.h"
#include "storage/postgres/schema.h"
#include "tests/pg_test_schema.h"
#include <functional>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <optional>

struct ServiceFixture {
    XClientServiceImpl service;
    std::unique_ptr<grpc::Server> server;
    std::unique_ptr<ics_xclient::XClientService::Stub> client;
    explicit ServiceFixture(aoc::storage::pg::Database& database):service({},database) {
        grpc::ServerBuilder builder;int port=0;
        builder.AddListeningPort("127.0.0.1:0",grpc::InsecureServerCredentials(),&port);
        builder.RegisterService(&service);server=builder.BuildAndStart();assert(server && port);
        client=ics_xclient::XClientService::NewStub(grpc::CreateChannel("127.0.0.1:"+std::to_string(port),grpc::InsecureChannelCredentials()));
    }
    ~ServiceFixture(){server->Shutdown();server->Wait();}
    // Every reply to one request, until the stream ends.
    std::vector<ics_common::MessageWrapper> request_all(const std::string& type,const google::protobuf::Message& value) {
        grpc::ClientContext context;context.set_deadline(std::chrono::system_clock::now()+std::chrono::seconds(10));
        auto stream=client->ProcessXClientMessage(&context);
        ics_common::MessageWrapper request;request.set_message_type_name(type);request.set_message_data(value.SerializeAsString());
        assert(stream->Write(request));stream->WritesDone();
        std::vector<ics_common::MessageWrapper> replies;ics_common::MessageWrapper reply;
        while(stream->Read(&reply))replies.push_back(reply);
        assert(stream->Finish().ok());return replies;
    }
    ics_common::MessageWrapper request(const std::string& type,const google::protobuf::Message& value) {
        grpc::ClientContext context;context.set_deadline(std::chrono::system_clock::now()+std::chrono::seconds(5));
        auto stream=client->ProcessXClientMessage(&context);
        ics_common::MessageWrapper request;request.set_message_type_name(type);request.set_message_data(value.SerializeAsString());
        assert(stream->Write(request));stream->WritesDone();ics_common::MessageWrapper reply;assert(stream->Read(&reply));
        ics_common::MessageWrapper extra;while(stream->Read(&extra)){}assert(stream->Finish().ok());return reply;
    }
};

// A connection on which every transaction is read-only (default_transaction_read_only), so the player.character_create the store calls
// fails (25006) while the list still reads. It is a URL, so the case never needs a setup the database might refuse.
static std::string read_only_url(const std::string& url) {
    return url + (url.find('?')==std::string::npos ? "?" : "&") + "options=-cdefault_transaction_read_only%3Don";
}

int main() {
    const char* url = std::getenv("AOC_DATABASE_URL");
    if (!url || !*url) {
        std::cout << "test_xclient_persistence: skipped (set AOC_DATABASE_URL to run it)\n";
        return 0;
    }
    const aoc::test::OwnDatabase schema(url, "aoc_test_xclient_persistence");
    aoc::storage::pg::Database database(schema.url());
    aoc::storage::pg::apply_schema(database);
    // The lobby's list is the whole table, so this test only runs against a
    // database that holds no characters — it must never delete the
    // operator's own.
    aoc::storage::pg::CharacterStore characters(database);
    const std::string dev(aoc::accounts::kDevAccountId);   // a lobby without AOC_AUTH serves the development account
    if (!characters.list_for(dev).empty()) {
        std::cout << "test_xclient_persistence: skipped (the database already holds characters)\n";
        return 0;
    }
    struct Cleanup {
        aoc::storage::pg::CharacterStore& store;
        ~Cleanup(){ for (const auto& c : store.list_for(std::string(aoc::accounts::kDevAccountId))) store.remove(c.id); }
    } cleanup{characters};

    std::string id;
    {
        ServiceFixture fixture(database);ics_xclient::CreateCharacterRequest create;
        create.set_character_name("PersistentBard");create.set_world_id("aoc-dev-minikube-minikube");   // a world the lobby advertises
        auto reply=fixture.request("ics_xclient.CreateCharacterRequest",create);
        assert(reply.status_code()==ics_common::ICS_STATUS_CODE_SUCCESS);
        ics_xclient::CreateCharacterReply result;assert(result.ParseFromString(reply.message_data()));
        id=result.character_id();assert(!id.empty());
        const auto stored=characters.owned(id,dev);
        assert(stored && stored->name=="PersistentBard" && stored->account==dev);   // written for the caller's account
    }
    { // a character that could not be stored is never published
        aoc::storage::pg::Database broken(read_only_url(schema.url()));
        ServiceFixture fixture(broken);
        assert(characters.list_for(dev).size()==1); // the list still reads
        ics_xclient::CreateCharacterRequest create;
        create.set_character_name("MustNotExist");create.set_world_id("aoc-dev-minikube-minikube");
        const auto reply=fixture.request("ics_xclient.CreateCharacterRequest",create);
        assert(reply.status_code()==ics_common::ICS_STATUS_CODE_ERROR_REQUEST_FAILED);
        assert(characters.list_for(dev).size()==1);                      // and nothing was written
    }
    {
        ServiceFixture reloaded(database);
        assert(characters.owned(id,dev));                                 // read back from the database
        {   // Play: a ticket for a character the lobby has, none for one it does not.
            ics_xclient::PlayRequest unknown;unknown.set_character_id("00000000000000000000000000000000");unknown.set_world_id("na-east-live-01");
            const auto refused=reloaded.request_all("ics_xclient.PlayRequest",unknown);
            assert(refused.size()==1 && refused[0].status_code()==ics_common::ICS_STATUS_CODE_ERROR_CHARACTER_REC_NOT_FOUND);
            assert(reloaded.service.entry_tickets().size()==0);
            ics_xclient::PlayRequest play;play.set_character_id(id);play.set_world_id("na-east-live-01");
            const auto replies=reloaded.request_all("ics_xclient.PlayRequest",play);
            assert(replies.size()==3);   // ACKNOWLEDGED, the queue report, the final PlayReply
            assert(replies[2].status_code()==ics_common::ICS_STATUS_CODE_SUCCESS);
            ics_xclient::PlayReply granted;assert(granted.ParseFromString(replies[2].message_data()));
            const auto token=aoc::net::parse_token(granted.game_connection_token());
            assert(token && reloaded.service.entry_tickets().size()==1);
            using aoc::net::EntryTickets;
            assert(reloaded.service.entry_tickets().challenge(*token,id,aoc::net::kLocalAccount)==EntryTickets::Check::Ok);
            assert(reloaded.service.entry_tickets().challenge(*token,"another",aoc::net::kLocalAccount)==EntryTickets::Check::WrongCharacter);
        }
        const auto stored=characters.list_for(dev);
        assert(stored.size()==1 && stored[0].id==id && stored[0].name=="PersistentBard");
        // The world is told before the delete and runs its follow-up only after the deletion is stored.
        std::string told;bool followed=false;
        reloaded.service.set_character_deleting_hook([&](const std::string& deleting) {
            told=deleting;
            return std::function<void()>([&] { followed=characters.list_for(dev).empty(); });
        });
        ics_xclient::DeleteCharacterRequest remove;remove.set_character_id(id);
        const auto reply=reloaded.request("ics_xclient.DeleteCharacterRequest",remove);
        assert(reply.status_code()==ics_common::ICS_STATUS_CODE_SUCCESS);
        assert(told==id && followed);
    }
    {
        ServiceFixture deleted(database);
        assert(characters.list_for(dev).empty());
    }
    std::cout << "test_xclient_persistence: ok\n";
    return 0;
}
