# Documentation integration handoff

> **Historical (2026-11-30). Superseded 2026-12-01.** These notes describe a draft handover
> applied when the docs were first synthesized. Do not follow steps 1–6 as instructions; the
> authoritative state is `PROJECT_STATE.md`, `ROADMAP.md`, `VERIFICATION.md` and `ISSUES.md`.
> Kept for provenance.

These drafts synthesize the supplied development reports. They are not generated from a direct checkout of the private repository. Before applying them, reconcile the current local and remote branch states.

1. Replace README.md and ROADMAP.md after checking each reported milestone against current source and evidence. Keep new research that appeared after this snapshot.
2. Integrate FIR_MANIFEST_ADDENDUM.md into the existing canonical FIR_MANIFEST.md without deleting the 12 verified entries. Do not publish the unfinished corrected candidate as a usable build.
3. Recalculate progress from the ROADMAP rows if statuses change. Each DONE row counts as one; all other rows count as zero. Count categories exactly once. Keep the distinction between design, offline completion and physical acceptance.
4. Check the reported handover commits: `593c2ce` (CF storage), `74e0b46` (recovery), `9238c85` (stack), `2eaca21` (integration/release-era snapshot), `da3b9ba` (memory audit). Review the actual documents before promoting conclusions. Recovery independence remains unproven; do not describe the bootflag as the only possible lockout or earlier volatile recovery as unconditional safety.
5. Reconcile the 109 vs 108 test counts with fixture and test configurations, and verify the latest photography branch remote ref. Do not force-push, merge unfinished code or stage unrelated changes.
6. Check all Markdown links against the current repository and run the existing documentation checks, if any. Commit only documentation. No deployment, no functional code changes, no subagents. Use bounded repository-local commands and terminate them before completion.

The dashboard is intentionally conservative. Its 23/62 count describes completed acceptance items as currently defined, not overall engineering effort. The original progress dashboard counted active work as half complete and used a different milestone inventory, so the percentages are not directly comparable.
