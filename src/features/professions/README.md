# professions

Profession certification: the tier (Novice .. Grandmaster) a character holds per profession and when it may change.
Gate and wire: docs/gathering-wire.md "Certification gate" and "Promotion and demotion".

- data/certification_rules.{h,cpp} — promotion, demotion and cumulative cap-audit rules (`audit_caps`) from `design/profession-certifications.json`; UNVERIFIED assumptions marked in the header
- net/certification_replication.h — what a client holds of the XPTracker's Certifications (the key a delta stands on), pending over-cap login reset notice, and the Demote it was asked to confirm
- net/certification_trainer.h — a trainer's decisions as pure functions (Promote / Demote choice, the client's confirmation); GameServer's glue is net/game_server/certifications.{inl,cpp} (including over-cap login reset keeping XP intact)
- wire/certification_codec.h — the 267 confirmation, ServerDemoteCertification (field 9) and the field-5 delta, bit-exact to the protocol observations
- storage/certification_store.h — CertificationStore: a character's tier above Novice, player.character_certifications (migration 85); the cache and the commit are CharacterPersistence's (`certification`, `save_certification`)
