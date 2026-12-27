---
name: make-pull
description: >-
  Prepare a clean, bisectable commit series and open or update a pull
  request using ./tools/make-pull. Use when committing changes for a PR,
  splitting a branch into logical commits, or opening/updating a GitHub
  pull request in this repository.
---

# Make Pull

Use this workflow whenever preparing commits or opening/updating a pull
request. Follow [AGENTS.md](../../../AGENTS.md) and validate everything
deterministically with `./tools/make-pull`. Never run `gh pr create`
directly.

## Step 1: Audit Current Changes

Inspect what has changed relative to `origin/main` before committing or
rewriting history:

```bash
git status
git log --oneline origin/main..HEAD
git diff --stat origin/main
```

Ensure you are on a feature branch (not `main`) and rebased cleanly on
`origin/main` with no merge commits in `origin/main..HEAD`.

## Step 2: Plan Independent Logical Commits

Before staging anything, divide the diff into an ordered commit series:

1. **Cleanups and refactorings first (no functional changes).**
   - Put renames, helper extractions, formatting, or structural
     reorganizations in their own preparatory commits.
   - Do not mix behavioral changes, `LANGUAGE.md` changes, or conformance
     test expectation changes into a refactoring commit.
   - Explicitly write `No functional change.` in the commit body.
2. **One independent logical change per commit.**
   - Each commit does one cohesive thing and leaves the repository
     building cleanly with zero warnings (`make -C hc`) and passing
     `make test`.
   - Keep conformance tests with the behavioral change they verify so
     every commit is bisectable.
3. **Re-split tangled history if needed.**
   - If changes are currently lumped into one commit or the working
     tree, reset softly to the base (`git reset --soft origin/main` or
     `git reset origin/main`) and stage one logical unit at a time by
     file or patch hunk (never blind `git add -A` on a mixed diff).

## Step 3: Write Wrapped Commit Messages

Every commit message must satisfy [AGENTS.md](../../../AGENTS.md):

- **Subject**: `area: Imperative summary`, `<= 72` characters, no
  trailing period, names what changes (not intent).
- **Line 2**: blank.
- **Body**: wrapped at `<= 72` characters per line (URLs, fenced or
  indented code blocks, Markdown tables, and git trailers may exceed 72
  characters).
- **Content**: explain *why* the change is needed, note
  `No functional change.` on cleanup/refactoring commits, and include
  `Verified:` / `Not verified:` lines.

## Step 4: Draft the 4-Part PR Description

Write the PR description to a temporary file (for example
`/tmp/pr-body.md`) with these four sections in order:

```markdown
## Background

How the part being changed works today, in a few plain sentences.

## Problem

What is wrong or missing, why it matters, and the concrete case that
showed it.

## Solution

What the change does as a whole. When most files are plumbing, name the
files that carry the logic.

## Results

Measured numbers before and after (or note when a claim cannot be
measured), followed by what was verified and what was not.
```

Do not list commits or retell commit messages in the PR description.

## Step 5: Validate and Submit with `./tools/make-pull`

Run the deterministic checker first:

```bash
./tools/make-pull --check --title "area: Imperative summary" --body-file /tmp/pr-body.md
```

Fix every reported failure (subject format, 72-char body wrapping, mixed
refactor diffs, per-commit build warnings or test failures, missing PR
sections) and re-run until it reports `All checks passed.`

Then submit (or update an existing PR):

```bash
./tools/make-pull --title "area: Imperative summary" --body-file /tmp/pr-body.md
```

Pass `--force-with-lease` if you rebased an already-pushed branch, or
`--draft` to open a draft PR.
