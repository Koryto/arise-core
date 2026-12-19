// Username and password rules (features/accounts/data/username_rules.h, plan decisions D5 and D6).
#include "features/accounts/data/username_rules.h"

#include <iostream>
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
        // Names: the boundaries of 3-16, the first character, the alphabet.
        check(check_username("abc") == NameCheck::Ok && check_username("Abc_123") == NameCheck::Ok && check_username("A" + std::string(15, 'z')) == NameCheck::Ok,
              "valid names, 3 and 16 characters");
        check(check_username("") == NameCheck::Length && check_username("ab") == NameCheck::Length && check_username(std::string(17, 'a')) == NameCheck::Length,
              "2 and 17 characters are the wrong length");
        for (const char* bad : {"1abc", "_abc", "ab c", "ab-c", "ab.c", "abc!", "ab\tc", "ab\nc", "ab\xc3\xa4" "c", "caf\xc3\xa9", "abc\n"})
            check(check_username(bad) == NameCheck::Format, std::string("bad format: ") + bad);
        check(check_username(std::string("ab\0c", 4)) == NameCheck::Format, "a NUL byte");
        // Reserved names, whatever the case: exact, at the start, or anywhere in the name.
        for (const char* reserved : {"admin", "Admin", "ADMINISTRATOR", "Gm_Bob", "GMbob", "moderator", "mod", "MoD", "Model", "Support", "SupportMe",
                                     "staff", "xStaffx", "system", "Server", "root", "Root", "arise", "ProjectArise", "Arisen", "OFFICIAL", "TheOfficial",
                                     "intrepid", "IntrepidFan", "Emu_Player", "Admin1", "xx_admin_xx", "SysTemUser", "Badminton"}) {
            check(check_username(reserved) == NameCheck::Reserved, std::string("reserved: ") + reserved);
        }
        check(check_username("gm") == NameCheck::Length, "gm is under 3 characters: the length rule answers first");
        for (const char* free_name : {"roots", "Magma", "The_gm", "mymod", "Pigment", "serverless", "Alice", "Bob_42", "emu_players", "Sysop"})
            check(check_username(free_name) == NameCheck::Ok, std::string("free: ") + free_name);
        std::cout << "  [ok] usernames\n";

        // Passwords: 10-128 code points, valid UTF-8, not the name.
        const std::string name = "Alice_1";
        check(check_password(std::string(10, 'a'), name) == PasswordCheck::Ok && check_password(std::string(128, 'a'), name) == PasswordCheck::Ok,
              "10 and 128 characters");
        check(check_password(std::string(9, 'a'), name) == PasswordCheck::TooShort && check_password("", name) == PasswordCheck::TooShort &&
                  check_password(std::string(129, 'a'), name) == PasswordCheck::TooLong && check_password(std::string(100000, 'a'), name) == PasswordCheck::TooLong,
              "9 and 129 characters");
        // Code points, not bytes: 10 two-byte characters are enough, 9 of them are not; 128 four-byte ones are the limit.
        std::string two_byte, nine, four_byte, four_over;
        for (int i = 0; i < 10; ++i) two_byte += "\xc3\xa4";
        for (int i = 0; i < 9; ++i) nine += "\xc3\xa4";
        for (int i = 0; i < 128; ++i) four_byte += "\xf0\x9f\x94\x91";
        four_over = four_byte + "\xf0\x9f\x94\x91";
        check(check_password(two_byte, name) == PasswordCheck::Ok && check_password(nine, name) == PasswordCheck::TooShort &&
                  check_password(four_byte, name) == PasswordCheck::Ok && check_password(four_over, name) == PasswordCheck::TooLong,
              "length is counted in code points");
        check(check_password("\xff" "aaaaaaaaaa", name) == PasswordCheck::NotText && check_password("aaaaaaaaa\xc3", name) == PasswordCheck::NotText &&
                  check_password("aaaaaaaaaa\xc0\x80", name) == PasswordCheck::NotText && check_password("aaaaaaaaaa\xed\xa0\x80", name) == PasswordCheck::NotText &&
                  check_password("aaaaaaaaaa\xf4\x90\x80\x80", name) == PasswordCheck::NotText && check_password("aaaaaaaaaa\xe2\x28\xa1", name) == PasswordCheck::NotText,
              "invalid UTF-8: a stray byte, a cut sequence, an overlong form, a surrogate, past U+10FFFF, a bad continuation");
        check(check_password("ABCDEFGHIJKLMNOP", "abcdefghijklmnop") == PasswordCheck::EqualsUsername, "the password equals the username, ignoring case");
        check(check_password("ABCDEFGHIJKLMNOPQ", "abcdefghijklmnop") == PasswordCheck::Ok, "containing the username is fine");
        check(check_password("password1234", name) == PasswordCheck::Ok, "no composition rules (decision D6)");
        check(check_password(std::string("pass\0word12", 11), name) == PasswordCheck::Ok, "a NUL is a character like another");
        std::cout << "  [ok] passwords\n";

        for (const auto check_value : {NameCheck::Length, NameCheck::Format, NameCheck::Reserved})
            check(std::string(message(check_value)).size() > 10, "a sentence for every name refusal");
        for (const auto check_value : {PasswordCheck::TooShort, PasswordCheck::TooLong, PasswordCheck::NotText, PasswordCheck::EqualsUsername})
            check(std::string(message(check_value)).size() > 10, "a sentence for every password refusal");
        check(std::string(message(NameCheck::Ok)).empty() && std::string(message(PasswordCheck::Ok)).empty(), "none for ok");
    } catch (const std::exception& error) {
        std::cerr << "test_username_rules: " << error.what() << "\n";
        return 1;
    }
    std::cout << "test_username_rules: ok\n";
    return 0;
}
