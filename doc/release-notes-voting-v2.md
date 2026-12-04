Asset voting: payload version 2 is the default
----------------------------------------------

- `createvoteproposal` makes version 2 proposals by default once `assets_v2`
  is active for the next block. Version 2 counts token-controlled (P2AH)
  addresses as holders and reads P2SH outputs as `assets_v2` does (see
  `doc/asset-voting.md`, section 10). Before `assets_v2` the default stays
  version 1, and version 2 is refused.
- Version 1 is still available on request: pass `"version": 1` to
  `createvoteproposal`, or untick the "version 2" box on the wallet's voting
  page (ticked by default).
- `getvotesnapshot` uses the same default when no version is given.
- A ballot counts only with the version of its proposal. Software that builds
  ballots itself must take the version from the proposal.
