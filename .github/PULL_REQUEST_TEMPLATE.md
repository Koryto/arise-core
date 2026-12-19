## Summary

<!-- Describe what is now true and why this change is needed. -->

## Verification

- [ ] `python3 scripts/audit_public_core.py --strict-re` exits `0`
- [ ] Standalone build (`-DAOC_ENABLE_PRIVATE_MODULES=OFF`) compiles cleanly
- [ ] Relevant unit tests added/updated and passing (`ctest`)
- [ ] No proprietary game files, captures, dumps, secrets, or internal hostnames included

## Test Output / Notes

<!-- Paste key test counts or verification notes here. -->
