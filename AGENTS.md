## Commits and Pull Requests

- Split work into independent logical commits. Each commit does one
  thing, builds cleanly with zero warnings, and passes tests on its
  own.
- Put cleanups and refactorings in their own commits with no
  functional changes, separate from behavioral changes. Note
  `No functional change.` in the body.
- A subject is `area: What changes`, as in `hc: Remove built-in Stdio
  effect`: the area is the directory or module (`hc`, `spec`,
  `testing`, `tools`, `ci`, `agents`), the rest imperative, no
  trailing period, all within 72 characters.
- It names the things that change, not the intent: `hc: Track moves
  across operands in source order`, not `Fix move tracking behavior`.
- Separate the subject and body with a blank line. Wrap body prose at
  72 characters (URLs, code blocks, tables, and trailers may exceed
  72 characters).
- The body says why, and what was and was not verified.
- A pull request's title is a capitalized, imperative summary: no
  trailing period, all within 72 characters, and no forbidden prefix
  (WIP, fixup!, squash!, amend!, Merge). It does not need a subject
  area prefix; the `area:` prefix applies to commit subjects only.
- Always validate and submit pull requests with `./tools/make-pull`
  (do not run `gh pr create` directly).
- Pass the PR description to `./tools/make-pull` via stdin (`--body-file -`)
  or a private temporary file (e.g. `mktemp`). Never write it to a fixed
  path like `/tmp/pr-body.md`: parallel runs would clobber each other.

A pull request's description is mandatory and is written for a reader
who has not seen the code or the commits, and does not know how the
part being changed works. It stands on its own, in four parts:

1. **Background**: how the part being changed works today, as far as
   the problem needs it. A few sentences.
2. **Problem**: what is wrong or missing, and why it matters, with the
   case that showed it.
3. **Solution**: what the change does about it, as a whole. When most
   of the files changed are plumbing, say which have the logic.
4. **Results**: numbers for the claims, such as a benchmark, timings,
   sizes, or tokens, measured before and after where there is a before.
   Then what was verified and what was not. Say so when a claim cannot
   be measured.

Write it as it would be explained aloud: short sentences, plain words,
a number or an example for a claim, a table for before and after.

Leave the details of each change to the commits. A description does not
list the commits, retell their messages, or list every flag and fix. When
a pull request changes, rewrite its description to match.
