# fuzz

`fuzz` is a small Csmith-like random generator for the currently implemented Hermit grammar.

It generates random Hermit modules using only the supported subset:

- `fn name() { ... }`
- `let` and `var` declarations (with shadowing)
- assignment statements (targeting var-bound names)
- expression statements
- identifier expressions
- string literal expressions
- integer literal expressions (decimal, `0x`, `0o`, `0b`, with optional `_` separators)
- boolean literal expressions (`true`, `false`)
- arithmetic expressions (`+`, `-`, `*`, `/`, `%`, unary `+`/`-`)
- logical expressions (`!`, `&&`, `||`)
- call expressions
- structs with fields and methods (type methods, `self: Ref<Self>`, and `self: Mut<Self>` mutating methods)
- struct literal and field-access expressions
- method-call expressions

## Usage

Generate one random program:

```bash
python3 testing/fuzz/fuzz.py --seed 123 -o /tmp/case.hm
```

Run compile+execute fuzzing:

```bash
./testing/fuzz/run.sh
./testing/fuzz/run.sh 1000 42
```

or:

```bash
make fuzz
```

`run.sh` now chooses a random base seed by default and prints it at startup.
For reproducible runs, pass an explicit seed as the second argument.
`max_functions` and `max_statements` are derived from each case seed (not fixed constants).

If a failure occurs, `run.sh` prints the failing seed and a reproduction recipe.
