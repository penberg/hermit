# esmith

`esmith` is a small Csmith-like random generator for the currently implemented Emerald grammar.

It generates random Emerald modules using only the supported subset:

- `fn name() { ... }`
- expression statements
- identifier expressions
- string literal expressions
- integer literal expressions (decimal, `0x`, `0o`, `0b`, with optional `_` separators)
- boolean literal expressions (`true`, `false`)
- arithmetic expressions (`+`, `-`, `*`, `/`, `%`, unary `+`/`-`)
- logical expressions (`!`, `&&`, `||`)
- call expressions

## Usage

Generate one random program:

```bash
python3 testing/esmith/esmith.py --seed 123 -o /tmp/case.em
```

Run compile+execute fuzzing:

```bash
./testing/esmith/run.sh
./testing/esmith/run.sh 1000 42
```

or:

```bash
make esmith
```

`run.sh` now chooses a random base seed by default and prints it at startup.
For reproducible runs, pass an explicit seed as the second argument.
`max_functions` and `max_statements` are derived from each case seed (not fixed constants).

If a failure occurs, `run.sh` prints the failing seed and a reproduction recipe.
