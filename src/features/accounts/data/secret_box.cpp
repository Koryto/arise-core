#include "features/accounts/data/secret_box.h"

#include "util/secure_random.h"

#include <openssl/evp.h>

#include <memory>
#include <stdexcept>

namespace aoc::accounts {
namespace {

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::optional<std::string> unhex(std::string_view hex) {
    if (hex.size() % 2 != 0) return std::nullopt;
    std::string out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = hex_value(hex[i]), low = hex_value(hex[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        out.push_back(static_cast<char>((high << 4) | low));
    }
    return out;
}

using Cipher = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

}  // namespace

std::optional<SecretBox> SecretBox::from_hex(std::string_view hex) {
    if (hex.size() != 2 * kKeyBytes) return std::nullopt;
    const auto bytes = unhex(hex);
    if (!bytes) return std::nullopt;
    std::array<uint8_t, kKeyBytes> key{};
    for (size_t i = 0; i < kKeyBytes; ++i) key[i] = static_cast<uint8_t>((*bytes)[i]);
    return SecretBox(key);
}

std::string SecretBox::seal(std::string_view plain) const {
    std::string out(kNonceBytes + plain.size() + kTagBytes, '\0');
    auto* nonce = reinterpret_cast<uint8_t*>(out.data());
    aoc::util::secure_random(nonce, kNonceBytes);
    Cipher ctx(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    int written = 0;
    const bool ok = ctx && EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key_.data(), nonce) == 1 &&
                    EVP_EncryptUpdate(ctx.get(), reinterpret_cast<uint8_t*>(out.data()) + kNonceBytes, &written,
                                      reinterpret_cast<const uint8_t*>(plain.data()), static_cast<int>(plain.size())) == 1 &&
                    static_cast<size_t>(written) == plain.size() &&
                    EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<uint8_t*>(out.data()) + kNonceBytes + plain.size(), &written) == 1 &&
                    EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, static_cast<int>(kTagBytes),
                                        out.data() + kNonceBytes + plain.size()) == 1;
    if (!ok) throw std::runtime_error("OpenSSL cannot seal with AES-256-GCM");
    return out;
}

std::optional<std::string> SecretBox::open(std::string_view sealed) const {
    if (sealed.size() < kNonceBytes + kTagBytes) return std::nullopt;
    const size_t length = sealed.size() - kNonceBytes - kTagBytes;
    std::string plain(length, '\0');
    std::string tag(sealed.substr(kNonceBytes + length, kTagBytes));
    Cipher ctx(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    int written = 0;
    const bool ok = ctx &&
                    EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key_.data(), reinterpret_cast<const uint8_t*>(sealed.data())) == 1 &&
                    EVP_DecryptUpdate(ctx.get(), reinterpret_cast<uint8_t*>(plain.data()), &written,
                                      reinterpret_cast<const uint8_t*>(sealed.data()) + kNonceBytes, static_cast<int>(length)) == 1 &&
                    static_cast<size_t>(written) == length &&
                    EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, static_cast<int>(kTagBytes), tag.data()) == 1 &&
                    EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<uint8_t*>(plain.data()) + length, &written) == 1;
    if (!ok) return std::nullopt;  // altered, or another key: the tag does not verify
    return plain;
}

std::string SecretBox::to_bytea(std::string_view bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out = "\\x";
    for (const unsigned char byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0F]);
    }
    return out;
}

std::optional<std::string> SecretBox::from_bytea(std::string_view text) {
    if (text.size() < 2 || text[0] != '\\' || text[1] != 'x') return std::nullopt;
    return unhex(text.substr(2));
}

}  // namespace aoc::accounts
