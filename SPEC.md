# The Emerald Programming Language Specification

This document specifies only the Emerald language features currently exercised by the conformance suite.

## Modules

- An Emerald source module is a single file with the extension `.💎` or the ASCII alternative `.em`.
- A module contains top-level function declarations.
- The conformance entry point is a function named `main` with no parameters:

```emerald
fn main() {
  ...
}
```

- The language subset specified here has no explicit `module`, `import`, or `export` syntax.

## Prelude

- Every module is compiled with an implicit prelude in scope.
- In the currently specified subset, the prelude provides `print`.
- `print` is a normal function provided by the prelude, not a language keyword.
- The conformance hello-world program relies on this implicit prelude binding.

## Statements

- A function body is a block statement: `{ ... }`.
- A block contains zero or more statements.
- The only specified statement form in this subset is an expression statement:

```emerald
print("hello, world!\n")
```

- Semicolons are not required.

## Expressions

- Identifier expression: names such as `print`.
- String literal expression: double-quoted text, with `\n` supported.
- Call expression: an expression followed by `(` argument-list? `)`.
- The conformance example uses a call to the prelude function `print` with one string argument.

## Appendix: Grammar

The grammar below is intentionally minimal and covers only the currently used subset.
Prelude behavior is semantic in this version and introduces no additional syntax.

```ebnf
module            ::= { function_decl } ;

function_decl     ::= "fn" identifier "(" ")" block ;

block             ::= "{" { statement } "}" ;

statement         ::= expression_statement ;
expression_statement ::= expression ;

expression        ::= call_expression | primary_expression ;
call_expression   ::= primary_expression "(" [ argument_list ] ")" ;
argument_list     ::= expression { "," expression } ;

primary_expression ::= identifier | string_literal ;

identifier        ::= ident_start { ident_continue } ;
ident_start       ::= "_" | letter ;
ident_continue    ::= "_" | letter | digit ;

string_literal    ::= "\"" { string_char | escape } "\"" ;
escape            ::= "\\" "n" ;
```
