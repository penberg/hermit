#!/usr/bin/env python3
"""
fuzz: tiny Hermit random program generator for grammar fuzzing.

This intentionally targets only the currently implemented Hermit subset:
  - top-level struct declarations with primitive fields
  - top-level const declarations (i32 and struct constants)
  - top-level fn declarations with no params
  - block bodies
  - let and var declarations (with shadowing)
  - assignment statements (to var-bound names)
  - expression statements
  - identifiers, string literals, integer literals, boolean literals, call expressions
  - arithmetic expressions: unary +/-, binary + - * / %
  - bitwise and shift expressions: unary ~, binary & | ^ << >>
  - logical expressions: !, &&, ||
  - struct literal expressions and field-access expressions
  - type methods (S.m()) and instance methods (s.m()) on structs
  - mutating instance methods with Mut<Self> receivers
"""

from __future__ import annotations

import argparse
import random
import sys
from dataclasses import dataclass

def random_string_literal(rng: random.Random) -> str:
    parts = [
        "hello",
        "hermit",
        "fuzz",
        "test",
        "ok",
        "random",
        "print",
        "seed",
    ]
    word_count = rng.randint(1, 4)
    payload = " ".join(rng.choice(parts) for _ in range(word_count))
    if rng.random() < 0.5:
        payload += "\\n"
    return f"\"{payload}\""


def add_digit_separators(rng: random.Random, digits: str) -> str:
    if len(digits) < 2 or rng.random() < 0.5:
        return digits
    out = [digits[0]]
    for i in range(1, len(digits)):
        if rng.random() < 0.25:
            out.append("_")
        out.append(digits[i])
    return "".join(out)


def random_integer_literal(rng: random.Random, max_val: int = (1 << 32) - 1) -> str:
    value = rng.randint(0, max_val)
    kind = rng.choices(
        population=["dec", "hex", "oct", "bin"],
        weights=[50, 20, 15, 15],
        k=1,
    )[0]

    if kind == "dec":
        return add_digit_separators(rng, str(value))
    if kind == "hex":
        return "0x" + add_digit_separators(rng, format(value, "x"))
    if kind == "oct":
        return "0o" + add_digit_separators(rng, format(value, "o"))
    return "0b" + add_digit_separators(rng, format(value, "b"))


def random_bool_literal(rng: random.Random) -> str:
    return "true" if rng.random() < 0.5 else "false"


@dataclass
class FunctionSpec:
    name: str
    body: list[str]


@dataclass
class MethodSpec:
    name: str
    has_self: bool
    self_mut: bool = False


@dataclass
class StructSpec:
    name: str
    fields: list[str]
    methods: list[MethodSpec]


@dataclass
class ConstSpec:
    name: str
    ty: str
    expr: str
    struct_spec: StructSpec | None = None


@dataclass
class FuncScope:
    """Per-function name scope tracked while generating statements.

    `let_names` and `var_names` hold the user-defined locals introduced by
    earlier statements in this function. Same surface name may appear in
    both after shadowing — we use the concatenation as the candidate pool
    for "what can I reference?", and `var_names` alone for "what can I
    assign to?". Duplicates in the reference pool are harmless: the random
    pick weights repeated names slightly higher, but every pick still
    resolves to an in-scope binding.
    """
    let_names: list[str]
    var_names: list[str]
    next_id: int

    @classmethod
    def empty(cls) -> "FuncScope":
        return cls(let_names=[], var_names=[], next_id=0)

    def fresh_name(self) -> str:
        name = f"v{self.next_id}"
        self.next_id += 1
        return name

    def all_names(self) -> list[str]:
        return self.let_names + self.var_names


class ProgramGenerator:
    def __init__(self, rng: random.Random, max_functions: int, max_statements: int, max_structs: int = 3):
        self.rng = rng
        self.max_functions = max_functions
        self.max_statements = max_statements
        self.max_structs = max_structs
        self.structs: list[StructSpec] = []
        self.consts: list[ConstSpec] = []
        self.int_const_names: list[str] = []
        self.struct_consts: list[ConstSpec] = []

    def _gen_call_expr(self, available_callables: list[str]) -> str:
        # Keep output semantically valid for C codegen:
        # - print always takes one string literal
        # - user functions are zero-arg
        callee = self.rng.choice(available_callables)
        if callee == "print":
            return f'print({random_string_literal(self.rng)})'
        return f"{callee}()"

    def _gen_nonzero_small_int(self) -> str:
        return str(self.rng.randint(1, 9))

    def _gen_arith_atom(self, scope: FuncScope | None = None) -> str:
        population = ["small", "literal"]
        weights = [60, 40]
        if scope is not None and scope.all_names():
            population.append("ident")
            weights.append(30)
        if scope is not None and self.int_const_names:
            population.append("const")
            weights.append(20)
        kind = self.rng.choices(population=population, weights=weights, k=1)[0]
        if kind == "small":
            return str(self.rng.randint(0, 9))
        if kind == "literal":
            return random_integer_literal(self.rng)
        if kind == "const":
            return self.rng.choice(self.int_const_names)
        return self.rng.choice(scope.all_names())

    def _gen_arith_expr(self, depth: int = 0, scope: FuncScope | None = None) -> str:
        if depth >= 2:
            return self._gen_arith_atom(scope)

        kind = self.rng.choices(
            population=["atom", "unary", "binary"],
            weights=[30, 20, 50],
            k=1,
        )[0]

        if kind == "atom":
            return self._gen_arith_atom(scope)
        if kind == "unary":
            op = self.rng.choice(["+", "-", "~"])
            return f"{op}({self._gen_arith_expr(depth + 1, scope)})"

        op = self.rng.choice(["+", "-", "*", "/", "%", "&", "|", "^", "<<", ">>"])
        left = self._gen_arith_expr(depth + 1, scope)
        if op in ["/", "%"]:
            # Keep rhs simple and non-zero to avoid undefined behavior.
            right = self._gen_nonzero_small_int()
        else:
            right = self._gen_arith_expr(depth + 1, scope)
        return f"({left} {op} {right})"

    def _gen_cmp_atom(self, scope: FuncScope | None = None) -> str:
        population = ["small", "literal"]
        weights = [40, 20]
        if scope is not None and scope.all_names():
            population.append("ident")
            weights.append(30)
        if scope is not None and self.int_const_names:
            population.append("const")
            weights.append(30)
        kind = self.rng.choices(population=population, weights=weights, k=1)[0]
        if kind == "small":
            return str(self.rng.randint(0, 9))
        if kind == "literal":
            return random_integer_literal(self.rng, max_val=(1 << 31) - 1)
        if kind == "const":
            return self.rng.choice(self.int_const_names)
        return self.rng.choice(scope.all_names())

    def _gen_cmp_expr(self, scope: FuncScope | None = None) -> str:
        op = self.rng.choice(["==", "!=", "<", "<=", ">", ">="])
        left = self._gen_cmp_atom(scope)
        right = self._gen_cmp_atom(scope)
        return f"({left} {op} {right})"

    def _gen_logical_atom(self, scope: FuncScope | None = None) -> str:
        kind = self.rng.choices(
            population=["bool", "int", "arith", "cmp"],
            weights=[45, 15, 15, 25],
            k=1,
        )[0]
        if kind == "bool":
            return random_bool_literal(self.rng)
        if kind == "arith":
            return self._gen_arith_expr(scope=scope)
        if kind == "cmp":
            return self._gen_cmp_expr(scope=scope)
        # Keep integer atoms simple for truthiness checks.
        return str(self.rng.randint(0, 3))

    def _gen_logical_expr(self, depth: int = 0, scope: FuncScope | None = None) -> str:
        if depth >= 2:
            return self._gen_logical_atom(scope)

        kind = self.rng.choices(
            population=["atom", "unary", "binary"],
            weights=[35, 20, 45],
            k=1,
        )[0]

        if kind == "atom":
            return self._gen_logical_atom(scope)
        if kind == "unary":
            operand = self._gen_logical_expr(depth + 1, scope)
            return f"!({operand})"

        op = "&&" if self.rng.random() < 0.5 else "||"
        left = self._gen_logical_expr(depth + 1, scope)
        right = self._gen_logical_expr(depth + 1, scope)
        return f"({left} {op} {right})"

    def _gen_struct_literal(self) -> str:
        spec = self.rng.choice(self.structs)
        parts = [f"{name}: {self._gen_arith_atom()}" for name in spec.fields]
        return f"{spec.name} {{ {', '.join(parts)} }}"

    def _gen_field_access(self) -> str:
        spec = self.rng.choice(self.structs)
        parts = [f"{name}: {self._gen_arith_atom()}" for name in spec.fields]
        field = self.rng.choice(spec.fields)
        return f"({spec.name} {{ {', '.join(parts)} }}).{field}"

    def _callable_methods(self, spec: StructSpec) -> list[MethodSpec]:
        # A `Mut<Self>` method requires an lvalue receiver with a mutable root.
        # The fuzz currently uses struct-literal receivers (rvalues), so we
        # filter those methods out at call sites; their definitions still
        # exercise the compiler.
        return [m for m in spec.methods if not m.self_mut]

    def _structs_with_callable_methods(self) -> list[StructSpec]:
        return [s for s in self.structs if self._callable_methods(s)]

    def _gen_method_call(self) -> str:
        candidates = self._structs_with_callable_methods()
        spec = self.rng.choice(candidates)
        method = self.rng.choice(self._callable_methods(spec))
        if not method.has_self:
            return f"{spec.name}.{method.name}()"
        parts = [f"{name}: {self._gen_arith_atom()}" for name in spec.fields]
        return f"({spec.name} {{ {', '.join(parts)} }}).{method.name}()"

    def _gen_expr_stmt(self, available_callables: list[str], available_idents: list[str],
                        scope: FuncScope) -> str:
        population = ["call", "string", "integer", "bool", "arith", "logical", "ident"]
        weights = [42, 12, 12, 7, 7, 10, 10]
        if self.structs:
            population += ["struct_literal", "field_access"]
            weights += [8, 8]
        if self.struct_consts:
            population += ["const_struct_field"]
            weights += [8]
        if self._structs_with_callable_methods():
            population += ["method_call"]
            weights += [10]

        kind = self.rng.choices(population=population, weights=weights, k=1)[0]

        if kind == "call":
            expr = self._gen_call_expr(available_callables)
        elif kind == "string":
            expr = random_string_literal(self.rng)
        elif kind == "integer":
            expr = random_integer_literal(self.rng)
        elif kind == "bool":
            expr = random_bool_literal(self.rng)
        elif kind == "arith":
            expr = self._gen_arith_expr(scope=scope)
        elif kind == "logical":
            expr = self._gen_logical_expr(scope=scope)
        elif kind == "struct_literal":
            expr = self._gen_struct_literal()
        elif kind == "field_access":
            expr = self._gen_field_access()
        elif kind == "const_struct_field":
            cs = self.rng.choice(self.struct_consts)
            assert cs.struct_spec is not None
            field = self.rng.choice(cs.struct_spec.fields)
            expr = f"{cs.name}.{field}"
        elif kind == "method_call":
            expr = self._gen_method_call()
        else:
            # Bare identifier expression statement over an in-scope let/var
            # name. A function name is not a value, so with no binding in
            # scope fall back to an integer literal.
            pool = scope.all_names()
            expr = self.rng.choice(pool) if pool else self._gen_nonzero_small_int()

        # Always terminate with ';' so randomized statement boundaries do not
        # accidentally merge into a postfix call on the next line.
        return expr + ";"

    def _gen_let_stmt(self, scope: FuncScope) -> str:
        name = scope.fresh_name()
        rhs = self._gen_arith_expr(scope=scope)
        scope.let_names.append(name)
        return f"let {name} = {rhs};"

    def _gen_var_stmt(self, scope: FuncScope) -> str:
        name = scope.fresh_name()
        rhs = self._gen_arith_expr(scope=scope)
        scope.var_names.append(name)
        return f"var {name} = {rhs};"

    def _gen_assign_stmt(self, scope: FuncScope) -> str:
        target = self.rng.choice(scope.var_names)
        rhs = self._gen_arith_expr(scope=scope)
        return f"{target} = {rhs};"

    def _gen_statement(self, scope: FuncScope, available_callables: list[str],
                        available_idents: list[str]) -> str:
        population = ["expr", "let", "var"]
        weights = [60, 15, 15]
        if scope.var_names:
            population.append("assign")
            weights.append(15)
        kind = self.rng.choices(population=population, weights=weights, k=1)[0]
        if kind == "let":
            return self._gen_let_stmt(scope)
        if kind == "var":
            return self._gen_var_stmt(scope)
        if kind == "assign":
            return self._gen_assign_stmt(scope)
        return self._gen_expr_stmt(available_callables, available_idents, scope)

    def _gen_function(self, name: str, available_callables: list[str], available_idents: list[str]) -> FunctionSpec:
        stmt_count = self.rng.randint(1, self.max_statements)
        scope = FuncScope.empty()
        body = [self._gen_statement(scope, available_callables, available_idents)
                for _ in range(stmt_count)]
        if name == "main" and self.rng.random() < 0.35:
            body.append("if false { return; }")
        return FunctionSpec(name=name, body=body)

    def _gen_const_int_expr(self, earlier: list[str], depth: int = 0) -> str:
        if depth >= 2:
            if earlier and self.rng.random() < 0.4:
                return self.rng.choice(earlier)
            return str(self.rng.randint(0, 64))
        kind = self.rng.choices(["atom", "unary", "binary"], weights=[35, 20, 45], k=1)[0]
        if kind == "atom":
            if earlier and self.rng.random() < 0.4:
                return self.rng.choice(earlier)
            return str(self.rng.randint(0, 64))
        if kind == "unary":
            op = self.rng.choice(["+", "-", "~"])
            return f"{op}({self._gen_const_int_expr(earlier, depth + 1)})"
        op = self.rng.choice(["+", "-", "*", "&", "|", "^", "<<", ">>"])
        left = self._gen_const_int_expr(earlier, depth + 1)
        if op in ["<<", ">>"]:
            right = str(self.rng.randint(0, 12))
        else:
            right = self._gen_const_int_expr(earlier, depth + 1)
        return f"({left} {op} {right})"

    def _gen_consts(self) -> None:
        count = self.rng.randint(0, 3)
        for i in range(count):
            name = f"C{i}"
            if self.structs and self.rng.random() < 0.35:
                spec = self.rng.choice(self.structs)
                parts = [f"{f}: {self.rng.randint(0, 100)}" for f in spec.fields]
                expr = f"{spec.name} {{ {', '.join(parts)} }}"
                cs = ConstSpec(name=name, ty=spec.name, expr=expr, struct_spec=spec)
                self.consts.append(cs)
                self.struct_consts.append(cs)
            else:
                expr = self._gen_const_int_expr(self.int_const_names)
                cs = ConstSpec(name=name, ty="i32", expr=expr)
                self.consts.append(cs)
                self.int_const_names.append(name)

    def _gen_structs(self) -> None:
        count = self.rng.randint(0, self.max_structs)
        for i in range(count):
            field_count = self.rng.randint(1, 3)
            fields = [f"f{j}" for j in range(field_count)]
            method_count = self.rng.randint(0, 2)
            methods = []
            for j in range(method_count):
                has_self = self.rng.random() < 0.6
                self_mut = has_self and fields and self.rng.random() < 0.4
                methods.append(MethodSpec(name=f"m{j}", has_self=has_self, self_mut=self_mut))
            self.structs.append(StructSpec(name=f"S{i}", fields=fields, methods=methods))

    def generate(self) -> str:
        self._gen_structs()
        self._gen_consts()

        helper_count = self.rng.randint(0, self.max_functions)
        helper_names = [f"f{i}" for i in range(helper_count)]

        funcs: list[FunctionSpec] = []
        known_idents: list[str] = []

        # Define helpers first. Each helper may call print or previously-defined helpers.
        for name in helper_names:
            callable_names = ["print"] + known_idents
            # Ensure at least one callable exists.
            if not callable_names:
                callable_names = ["print"]
            funcs.append(self._gen_function(name, callable_names, known_idents or [name]))
            known_idents.append(name)

        # main is last so it can call all helpers without forward declarations.
        main_callables = ["print"] + known_idents
        main_idents = known_idents or ["main"]
        funcs.append(self._gen_function("main", main_callables, main_idents))

        lines: list[str] = []
        for s in self.structs:
            lines.append(f"struct {s.name} {{")
            for f in s.fields:
                lines.append(f"  {f}: u64,")
            for m in s.methods:
                if m.has_self and m.self_mut:
                    field = self.rng.choice(s.fields)
                    lines.append(f"  fn {m.name}(self: Mut<Self>) -> u64 {{")
                    lines.append(f"    self.{field} = self.{field} + 1;")
                    lines.append(f"    return self.{field};")
                    lines.append("  }")
                elif m.has_self:
                    lines.append(f"  fn {m.name}(self: Ref<Self>) -> u64 {{")
                    if s.fields:
                        lines.append(f"    return self.{self.rng.choice(s.fields)};")
                    else:
                        lines.append("    return 0;")
                    lines.append("  }")
                else:
                    lines.append(f"  fn {m.name}() -> u64 {{")
                    lines.append("    return 0;")
                    lines.append("  }")
            lines.append("}")
            lines.append("")
        for c in self.consts:
            lines.append(f"const {c.name}: {c.ty} = {c.expr};")
        if self.consts:
            lines.append("")
        for fn in funcs:
            if fn.name == "main":
                lines.append("fn main() {")
            else:
                lines.append(f"fn {fn.name}() -> u64 {{")
            for stmt in fn.body:
                lines.append(f"  {stmt}")
            if fn.name != "main":
                # A function with a return type returns on every path.
                lines.append("  return 0;")
            lines.append("}")
            lines.append("")
        return "\n".join(lines).rstrip() + "\n"


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Generate random Hermit programs.")
    parser.add_argument("--seed", type=int, default=None, help="RNG seed for reproducible generation.")
    parser.add_argument(
        "--max-functions",
        type=int,
        default=5,
        help="Maximum number of helper functions (excluding main).",
    )
    parser.add_argument(
        "--max-statements",
        type=int,
        default=8,
        help="Maximum number of statements per function.",
    )
    parser.add_argument(
        "-o",
        "--output",
        default="-",
        help="Output file path (default: stdout).",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    rng = random.Random(args.seed)
    generator = ProgramGenerator(
        rng=rng,
        max_functions=max(0, args.max_functions),
        max_statements=max(1, args.max_statements),
    )
    program = generator.generate()

    if args.output == "-":
        sys.stdout.write(program)
    else:
        with open(args.output, "w", encoding="utf-8") as f:
            f.write(program)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
