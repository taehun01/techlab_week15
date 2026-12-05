# Issue tracker

Track issues and specs in [GitHub Issues for taehun01/techlab_week15](https://github.com/taehun01/techlab_week15/issues). Pass the repository explicitly to the GitHub connector. When using `gh`, pass `--repo taehun01/techlab_week15` on the issue command.

## Issues and specs

- Publish each spec or implementation ticket as a GitHub issue. When using `gh` for a multiline body, pass `--body-file`.
- Read an issue's title, body, state, labels, and relevant comments before acting on it.
- Apply the labels in [triage labels](triage-labels.md) when the workflow calls for them.
- Use a native sub-issue relationship when a ticket belongs to an existing parent issue. If the interface cannot set one, link the parent in the ticket body.
- Close a resolved issue with a comment that records the outcome and any relevant verification.

## Dependencies

Create tickets in dependency order. Add a native GitHub issue dependency for each direct blocker. If the interface cannot add one, link each blocker in a `Blocked by` section of the issue body. A ticket is ready to start when every listed blocker is closed.

## Wayfinding

Use an issue labeled `wayfinder:map` for the map and child issues labeled `wayfinder:<type>` for decision tickets. Start with the first open and unassigned child whose blockers are closed. Assign it to the person taking it on. Record the decision in the child, close it, and link the decision from the map.

## Pull requests as a request surface

**PRs as a request surface: no.**
