# Security Policy

## Reporting a Vulnerability

If you discover a security vulnerability in **Arise Core** (for example: remote crashes via malformed network packets, memory corruption in wire readers, authentication/session bypasses, or SQL injection):

1. **Do not open a public GitHub issue or pull request.**
2. Report it privately using **GitHub Security Advisories** ("Report a vulnerability" in the repository's **Security** tab).
3. Include as much detail as possible:
   - Affected component/file and commit SHA
   - Steps to reproduce or a minimal synthetic packet/input sample
   - Expected vs. actual behavior and potential impact

## Scope

In scope:
- Network packet parsers, bit readers, RPC codecs, and actor replication handlers (`src/protocol/`, `src/net/`)
- Authentication/session primitives and rate-limiting helpers (`src/features/accounts/`)
- PostgreSQL query construction and schema migrations (`src/storage/postgres/`)
- Server stability / denial-of-service vulnerabilities in `aoc_server` and `tether_server`

Out of scope:
- Issues requiring privileged local/database administrator access
- Third-party private modules or deployment-specific configurations not contained in this repository

## Response Process

Maintainers will acknowledge private reports as quickly as possible, work on a fix privately, and coordinate disclosure once a patch is available.
