# citizenship

Becoming, being and ceasing to be a citizen of a node, through the Citizenship Manager NPC.
Wire format and rules: docs/citizenship.md.

- wire/citizenship_rpc_codec.{h,cpp} — CitizenshipRpcCodec: 836/778/522 read; 261/263/264/133/135/132/134 written (OwnerInfo h4/h6/h84 is OwnerInfoCodec::citizenship_properties; the citizen's 209 is CitizenshipWindowCodec::citizen_window)
- data/citizenship_rules.{h,cpp} — CitizenshipRules: config/citizenship.json (fee, ids, minimum level, renounce cooldown, the dues formula and its two-week Thursday schedule, every value sourced in the file's "_sources")
- net/citizenship_service.{h,cpp} — CitizenshipService: the Manager's ActionResponses (261/263), 836 become, 778 renounce, 522 dues, the citizen's 862 -> 209, through ICitizenshipSink; one town per account (account_refusal, AOC_CITIZENSHIP_PER_ACCOUNT, docs/citizenship.md section 8)

Fixtures: src/protocol/tools/captured_citizenship_*, written by tools/re/extract_citizenship_fixtures.py.
