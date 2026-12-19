#pragma once
// The machine identifiers a device ban rests on (docs/accounts.md "Devices (migration 114)"). Three signals, one table (account.devices):
//   ue_machine_id    the 32 hex digits at the end of NMT_Login's UniqueId, "<host>-<32hex>" (docs/nmt-login-wire.md); the host name in front is
//                    thrown away here and never stored or logged
//   win_machine_guid the Windows MachineGuid, which the launcher sends as the X-Arise-Machine header
//   tpm_ek           the TPM's RSA endorsement key (docs/accounts.md "The TPM check (migration 121)"): the launcher proves it holds the key
//                    (MakeCredential / ActivateCredential, data/optional hardware attestation.h) and the hash of its 256-byte modulus is noted
// Only a hash is kept: sha256("<kind>:" + lower(id)). No pepper: the machine ids are 128 random bits and an EK modulus is 2048. Neither id is ever logged.
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

enum class DeviceKind { UeMachineId, WinMachineGuid, TpmEk };

// The kind as account.devices.kind spells it (migration 114's check, 121's for tpm_ek).
const char* device_kind_name(DeviceKind kind);

// The 32 hex digits (lower case) of a UniqueId string: the text after its last '-', with or without a leading "NULL:" (the client's log shows
// that prefix, the wire string has none). nullopt when there is no '-', the tail is not exactly 32 hex digits, or they are all zeros.
std::optional<std::string> ue_machine_id_of(std::string_view unique_id);

// A Windows MachineGuid as the registry spells it: 8-4-4-4-12 hex digits (HKLM\SOFTWARE\Microsoft\Cryptography, MachineGuid). No braces, and not the nil GUID.
bool valid_machine_guid(std::string_view text);

// sha256(kind_name + ":" + lower(id)) as the bytea text a libpq parameter takes ("\x" and 64 hex digits, session_token.h sha256_bytea).
std::string device_hash(DeviceKind kind, std::string_view id);

}  // namespace aoc::accounts
