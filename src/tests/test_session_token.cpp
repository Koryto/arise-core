// Session tokens (features/accounts/data/session_token.h, docs/accounts.md): mint, format,
// parse, the uuid and the hash the database stores (SHA-256 of 32 zero bytes), every malformed or truncated form
// refused.
#include "features/accounts/data/base64.h"
#include "features/accounts/data/session_token.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

using namespace aoc::accounts;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

}  // namespace

int main() {
    try {
        // base64: RFC 4648 section 10 vectors, unpadded, and the strictness the tokens rely on.
        check(b64_encode("", false) == "" && b64_encode("f", false) == "Zg" && b64_encode("fo", false) == "Zm8" &&
                  b64_encode("foo", false) == "Zm9v" && b64_encode("foob", false) == "Zm9vYg" && b64_encode("fooba", false) == "Zm9vYmE" &&
                  b64_encode("foobar", false) == "Zm9vYmFy",
              "RFC 4648 vectors");
        check(b64_encode(std::string("\xfb\xff", 2), false) == "+/8" && b64_encode(std::string("\xfb\xff", 2), true) == "-_8", "the two alphabets");
        check(b64_decode("Zm9vYmE", false) == "fooba" && b64_decode("", false) == "", "decode");
        check(!b64_decode("Zg==", false) && !b64_decode("Zh", false) && !b64_decode("Z", false) && !b64_decode("Zm9v\n", false) &&
                  !b64_decode("-_8", false) && !b64_decode("+/8", true) && !b64_decode("Zm 9", false),
              "padding, leftover bits, a lone character, whitespace and the wrong alphabet are refused");
        std::cout << "  [ok] base64\n";

        // Mint and format.
        const auto token = mint_token();
        const auto text = to_string(token);
        check(text.size() == kTokenChars && text[22] == '.', "66 characters, the dot after 22: " + text);
        const auto parsed = parse_token(text);
        check(parsed && parsed->id == token.id && parsed->secret == token.secret, "a token parses back to itself");
        std::set<std::string> seen;
        for (int i = 0; i < 200; ++i) seen.insert(to_string(mint_token()));
        check(seen.size() == 200, "200 tokens, 200 different");
        const auto next = with_new_secret(token);
        check(next.id == token.id && next.secret != token.secret, "a rotated token keeps its session id and changes its secret");
        std::cout << "  [ok] mint, format, parse, rotate\n";

        // The uuid and the hash the database stores.
        SessionToken fixed;
        for (size_t i = 0; i < 16; ++i) fixed.id[i] = static_cast<uint8_t>(0x10 + i);
        check(session_uuid(fixed) == "10111213-1415-1617-1819-1a1b1c1d1e1f", "uuid text: " + session_uuid(fixed));
        const SessionToken zeros;  // a zero secret: SHA-256 of 32 zero bytes is a well-known value
        check(secret_hash_bytea(zeros) == "\\x66687aadf862bd776c8fc18b8e9f8e20089714856ee233b3902a591d0d5f2925",
              "SHA-256 of 32 zero bytes: " + secret_hash_bytea(zeros));
        check(sha256_bytea("abc") == "\\xba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" && sha256_bytea("") ==
                  "\\xe3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "FIPS 180-2 vector for \"abc\", and the empty string (invite codes)");
        check(secret_hash_bytea(token).size() == 2 + 64 && secret_hash_bytea(token) != secret_hash_bytea(next), "the hash follows the secret alone");
        std::cout << "  [ok] uuid text and the stored hash\n";

        // Malformed and truncated: nothing parses.
        check(!parse_token("") && !parse_token(".") && !parse_token(text.substr(0, 65)) && !parse_token(text + "A") && !parse_token(text.substr(1)),
              "wrong lengths");
        for (size_t cut = 0; cut < text.size(); ++cut) check(!parse_token(text.substr(0, cut)), "a truncated token at " + std::to_string(cut));
        check(!parse_token(text.substr(0, 22) + "-" + text.substr(23)) && !parse_token(text.substr(0, 22) + "A" + text.substr(23)),
              "the dot must be a dot");
        std::string wrong_alphabet = text;
        wrong_alphabet[3] = '+';
        check(!parse_token(wrong_alphabet), "'+' is not base64url");
        wrong_alphabet[3] = '=';
        check(!parse_token(wrong_alphabet), "padding is not allowed");
        std::string noncanonical = text;  // the last character of the id carries 2 spare bits: they must be zero
        noncanonical[21] = 'B';  // a valid last character is one of A, Q, g, w
        check(!parse_token(noncanonical), "spare bits must be zero, one token has one spelling");
        check(!parse_token(text.substr(0, 22) + "." + text.substr(23, 42)) && !parse_token(text.substr(0, 21) + "." + text.substr(22, 43) + "A"),
              "a part of the wrong length");
        check(!parse_token(std::string(text).replace(10, 1, std::string(1, '\0'))), "a NUL byte");
        std::cout << "  [ok] malformed and truncated tokens\n";

        // The game token: the shape of auth_service.cpp generate_jwt, the session token in `jti`, a random signature.
        {
            const std::string uuid = "00000000-0000-0000-0000-000000000001";
            const auto game = make_game_token(token, "Alice", uuid, 1000, 1000 + 12 * 3600);
            check(game.size() <= kMaxGameTokenChars && std::count(game.begin(), game.end(), '.') == 2, "three parts: " + game);
            const auto first = game.find('.'), second = game.find('.', first + 1);
            check(b64_decode(game.substr(0, first), true) == R"({"alg":"HS256","typ":"JWT"})", "the header is generate_jwt's");
            check(b64_decode(game.substr(second + 1), true)->size() == 32, "a 32-byte signature");
            const auto payload = nlohmann::json::parse(*b64_decode(game.substr(first + 1, second - first - 1), true));
            check(payload["iss"] == "ics_go" && payload["sub"] == "auth" && payload["exp"] == 1000 + 12 * 3600 && payload["iat"] == 1000 &&
                      payload["jti"] == text,
                  "the claims, and the session token as jti: " + payload.dump());
            const auto& user = payload["User"];
            check(user["token_type"] == "auth" && user["username"] == "Alice" && user["account_id"] == "00000000000000000000000000000001" &&
                      user["auth0_access_token"] == "" && user["auth0_refresh_token"] == "" && user["auth0_expire_time"] == payload["exp"] &&
                      user["is_steam_login"] == true,
                  "the User block as the generated tokens carry it: " + user.dump());
            const auto back = parse_game_token(game);
            check(back && back->id == token.id && back->secret == token.secret, "a game token parses back to its session token");
            check(make_game_token(token, "Alice", uuid, 1000, 2000) != make_game_token(token, "Alice", uuid, 1000, 2000), "the signature is random");
            // A name that needs escaping stays one valid JSON string.
            check(parse_game_token(make_game_token(token, "a\"b\\c\n", uuid, 1, 2)).has_value(), "an awkward username is escaped");
            std::cout << "  [ok] game token: shape and round trip\n";

            // Garbage: nothing parses, and nothing reads past the bounds.
            check(!parse_game_token("") && !parse_game_token(".") && !parse_game_token("..") && !parse_game_token("a.b") && !parse_game_token("a.b.c.d") &&
                      !parse_game_token(text) && !parse_game_token("emulator-ics-token-deadbeef"),
                  "not three parts");
            check(!parse_game_token(game.substr(0, first) + "." + std::string(game.substr(second))) && !parse_game_token(game.substr(0, second + 1)) &&
                      !parse_game_token("." + game.substr(first + 1)),
                  "an empty part");
            for (size_t cut = 0; cut < game.size(); ++cut)
                check(!parse_game_token(game.substr(0, cut)) || cut > second, "a token cut inside its payload never parses (" + std::to_string(cut) + ")");
            check(!parse_game_token(game + std::string(kMaxGameTokenChars, 'A')) && !parse_game_token(std::string(kMaxGameTokenChars + 1, '.')),
                  "longer than the bound");
            const auto with_payload = [&](const std::string& json) {
                return game.substr(0, first + 1) + b64_encode(json, true) + game.substr(second);
            };
            check(!parse_game_token(with_payload("[]")) && !parse_game_token(with_payload("{}")) && !parse_game_token(with_payload(R"({"jti":5})")) &&
                      !parse_game_token(with_payload(R"({"jti":"x"})")) && !parse_game_token(with_payload("not json")) &&
                      !parse_game_token(with_payload(R"({"jti":")" + text.substr(0, 65) + R"("})")),
                  "a payload that is no object with a session token as jti");
            check(parse_game_token(with_payload(R"({"jti":")" + text + R"("})")).has_value(), "and the minimal valid payload does");
            check(!parse_game_token(game.substr(0, first) + ".+" + game.substr(first + 2)) && !parse_game_token(game.substr(0, second + 1) + "="),
                  "a character outside base64url");
            check(!parse_game_token(game.substr(0, 10) + std::string(1, '\0') + game.substr(11)), "a NUL byte");
            std::cout << "  [ok] game token: garbage and bounds\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "test_session_token: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_session_token: ok\n";
    return 0;
}
