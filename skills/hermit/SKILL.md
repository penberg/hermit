---
name: hermit
description: Write, build, and verify Hermit code. Use for `.hm` files, `*_spec.hm` property specs, `hermit build`/`verify`/`diff`, linear types, lexical regions, effects, Z3 contracts, or C FFI with `import C`.
---

# Hermit

Statically typed systems language (`*.hm`) with linear types, lexical regions, handleable effects, strict module boundaries, and Z3-verified contracts.

- **No upfront dump:** don't read all of `LANGUAGE.md`; grep one section when stuck.
- **Inner loop:** `hermit build <file.hm> -o <out>` to compile; `hermit verify <path>` to check contracts and `*_spec.hm` properties (use `--fn <name>`, `--prop <name>`, or `--no-z3` while iterating).
- **Repo / compiler work:** read `AGENTS.md`; run `make test` or `make check`.

## Write this

| Write | Not |
|---|---|
| `let x = 1;` (immutable), `var y = 2;` (mutable) | `let mut y = 2;` |
| `fn f() uses Fs -> bool` (`uses` before `->`) | `fn f() -> bool uses Fs` |
| `fn main()` (omit return type for void) | `fn main() -> ()` |
| `struct S : Linear`, `enum E : Free + Eq` | `#[derive(Eq)]`, `linear struct` |
| `self: Ref<Self>`, `self: Mut<Self>`, `self: Ref<Self, R>` | `&self`, `&mut self` |
| `f(&x)` for `Ref<T>`, `f(&!x)` for `Mut<T>` | `f(&mut x)`, `f(mut x)` |
| `with r = &xs { let s = r.as_slice(); }` | `let s = &xs[..];` |
| `with m = &!xs { var s = m.as_mut_slice(); ... MutSlice.release(s); }` | leaving `MutSlice` unconsumed |
| `with SystemFs.new(), SystemProcess.new() { ... }` | implicit global I/O |
| `Option.Some { value: x }`, `Color.Red` | `Option::Some(x)`, `.Some(x)` |
| `match s { Circle { radius } => { ... } }` (bare variant) | `Shape.Circle { radius } => ...` |
| `match s { Circle { radius as r, .. } => ... }` | `Circle { radius: r }` or omitting `..` |
| `while i < n { i = i + 1; }` | `for i in 0..n`, `i += 1` |
| `return x;` (explicit `return`, trailing `;`) | implicit tail return expression |
| `x as u64`, `usize.MAX`, `i64.MIN` | implicit widening, `usize::MAX` |
| `export { Foo, Foo.new, Foo.bar }` | `pub fn`, `pub struct` |
| `unsafe C.malloc(n)` / `unsafe p.read(i)` (with `import unsafe`) | `unsafe { ... }` blocks |
| `-> n: usize ensures n == self.len` | unnamed return in `ensures` |

## First-try rules

- **Universes (`Free` vs `Linear`):** `Free` values copy and discard silently. `Linear` values (anything marked `: Linear` or containing a `Linear` field/variant) move, never drop implicitly, and must be consumed on *every* path (`if`/`match`/early `return`/`break`/`continue`). Consume a `Linear` value by passing it by value (`Vec.free(xs)`, `Fs.close(f)`, `MutSlice.release(s)`) or destructuring it with `match`. Never borrow an unbound `Linear` temporary—bind it to a local first. Reading a `Linear` field via `e.f` is an error (destructure with `match` or borrow `&e.f` / `&!e.f`).
- **Borrows & regions:** `Ref<T>` and `Mut<T>` (and `Ref<T, R>` / `Mut<T, R>`) are parameter modes only—never struct fields, locals, or return types. Method receivers (`x.m(...)`) and `==`/`!=` borrow implicitly; function arguments need `&e` (`Ref`) or `&!e` (`Mut`) unless the binding is already a matching borrow (`&b` downgrades `Mut` to `Ref`). Inside `with r = &x`, `x` cannot be mutated or moved; inside `with m = &!x`, `x` is inaccessible and calling a regional method like `m.as_mut_slice()` consumes `m`. Views (`Slice<T, R>`, `MutSlice<T, R>`) cannot escape their `with` block.
- **Effects:** Pure by default. Declare `uses E1, E2` before `-> T`; supply handlers with `with h { ... }` or `with h as E1 + E2 { ... }`. Handler types declare `: E` (or `: E1 + E2`). `main` may not have `uses` or `unsafe`. A `Linear` handler must be bound to a local variable (not a temporary) so it can be consumed after `with`.
- **Modules & privacy:** One `export { ... }` block per file; private by default; no re-exports; acyclic imports (`import a.b` resolves `a/b.hm` relative to the compiled file). Methods must be exported explicitly as `Type.method` alongside `Type`. Structs **with methods** have private fields outside their module; structs **without methods** have public fields and cannot be exported with `: Linear`.
- **`unsafe`:** Opt in per module with `import unsafe;`. Prefix every `unsafe` call with `unsafe` (exact: required even inside `unsafe fn`, forbidden on safe calls).
- **Numbers & operators:** Primitives are `bool`, `i8..i64`, `isize`, `u8..u64`, `usize` (no native floats—use `C.Float`/`C.Double` via `import C`). No implicit integer conversions; `as` casts and wraps. `+`, `-`, `*`, unary `-` wrap; `/` and `%` abort on zero; shifts never UB. Byte literals (`'a'`, `'\n'`) are integer literals. String literals have type `Slice<u8, Static>`.
- **Contracts & specs:** `requires` / `ensures` / `invariant` must be `bool`, pure, safe, and read-only. Struct `invariant expr;` goes after fields and before methods; loop `invariant expr` goes between `while cond` and `{`. Put behavioral `prop` / `spec Type { prop ... }` checks in `<module>_spec.hm` (shares module visibility, omitted from `hermit build`).
- **Syntax gotchas:** Parenthesize struct literals in `if`/`while`/`match`/`with` headers and contracts: `with (FakeClock { t: 100 }) { ... }`. User identifiers may not contain `__` (except after `C.`). `==`/`!=` require `: Eq` (and `!=` is always `!(a == b)`).

## Prelude & `std` signatures

```text
Built-ins: print(s: Slice<u8, R>) (hosted only)  |  assert(cond: bool)
Prelude (auto-imported except `unsafe`):
  Eq: interface Eq { fn eq(self: Ref<Self>, other: Ref<Self>) -> bool; }
  Slice<T: Free, R: Region> : Free (string literals are Slice<u8, Static>):
    .len()->usize .is_empty()->bool .get(usize)->T .slice(usize,usize)->Slice<T,R>
    unsafe Slice.from_raw_parts(Ptr<T>,usize)->Slice<T,R>  unsafe .as_ptr()->Ptr<T>
    slice_eq(a,b)->bool  slice_starts_with(s,prefix)->bool  slice_ends_with(s,suffix)->bool
  MutSlice<T: Free, R: Region> : Linear:
    .len()->usize .is_empty()->bool .get(usize)->T .set(usize,T)
    MutSlice.slice(s,start,end)->MutSlice<T,R>  MutSlice.into_slice(s)->Slice<T,R>
    MutSlice.split_at(s,mid)->SplitMut<T,R> { left, right }  MutSlice.release(s)
  Memory : Linear + Allocator:
    Memory.nil()->Memory .size()->usize .swap(Mut<Memory>)
    unsafe: .as_raw()->RawPtr  Memory.into_raw(Memory)->RawPtr  .replace_raw(RawPtr,usize)
    interface Allocator { fn resize(self:Mut<Self>, mem:Mut<Memory>, new_size:usize, align:usize)->bool; fn free(self:Mut<Self>, mem:Memory); }
  import unsafe:
    unsafe bitcast<A,B>(A)->B  unsafe forget<T>(T)
    RawPtr / ConstRawPtr: .null() .is_null() .eq() .addr() .as_const() | unsafe: .from_addr() .copy(dst,src,len) .add(off) .read_u8(off) .write_u8(off,u8) .cast_mut()
    Ptr<T> / ConstPtr<T>: .null() .from_raw() .of(&!x / &x) .to_raw() .as_const() .is_null() .eq() .elem_size() .elem_align() | unsafe: .read(i) .write(i,v) .cast_mut()

std.alloc (hosted): SystemAllocator : Allocator -> SystemAllocator.new()
std.vec: Vec<T: Free, A: Allocator> : Linear
  Vec.new(alloc: A)->Vec<T,A>  Vec.free(v)->A
  .len() .capacity() .is_empty() .reserve(add)->bool .push(v)->bool .pop()->T .get(i)->T .set(i,v)
  .resize(n,v)->bool .truncate(n) .clear() .as_slice<R>(Ref<Self,R>)->Slice<T,R> .as_mut_slice<R>(Mut<Self,R>)->MutSlice<T,R> .as_ptr() .as_const_ptr()
std.fs (hosted): effect Fs + struct SystemFs : Fs (SystemFs.new()) + struct File : Linear
  OpenMode.{Read,Write,ReadWrite,CreateNew}  SeekFrom.{Start,Current,End}  IoError.{NotFound,PermissionDenied,InvalidInput,AlreadyExists,Other}
  OpenResult.{Ok{file},Err{err}} (Linear)  IoResult.{Ok{count},Err{err}}  SeekResult.{Ok{pos},Err{err}}
  Fs.{open(path,mode), read(&!f,&!buf), write(&!f,data), seek(&!f,off,from), close(f)->bool, exists(path)->bool, remove(path)->bool}
  File methods: .read(&!buf) .write(data) .seek(off,from) File.close(f)
  Helpers (uses Fs): read_all(&!f,&!vec)->bool  write_all(&!f,data)->bool  read_file(path,&!vec)->bool  write_file(path,data)->bool
std.process (hosted): effect Process + struct SystemProcess : Process (SystemProcess.new()) + struct Child : Linear
  EnvResult.{Found{value: Slice<u8,Static>}, NotSet}  SpawnResult.{Ok{child}, Err} (Linear)  Os.{Linux,Darwin,Other}  target_os()->Os
  Process.{arg_count()->usize, arg(i)->Slice<u8,Static>, env(name)->EnvResult, run(argv,input)->i32, spawn(argv)->SpawnResult, write(&!c,data)->i64, read(&!c,&!buf)->i64, wait(c)->i32, exit(code)}
  Child methods: .write(data) .write_all(data)->bool .read(&!buf) Child.wait(c)->i32
std.strconv (freestanding-safe):
  ParseIntError.{Empty,InvalidDigit,Overflow}  ParseIntResult<T>.{Ok{value},Err{err}}
  parse_{u64,u32,usize,i64,i32,isize}(s)->ParseIntResult<T>  format_{u64,i64}(val, &!vec)->bool
std.tempfile (hosted): struct TempFile : Linear + TempFileResult.{Ok{file},Err{err}} (Linear)
  trim_temp_dir(dir)->Slice<u8,R>  temp_dir(&!vec) uses Process -> bool
  TempFile.create(prefix) / create_temp_file(prefix) uses Fs, Process -> TempFileResult
  .path<R>(Ref<Self,R>)->Slice<u8,R>  TempFile.remove(f) uses Fs -> bool  TempFile.persist(f)->Vec<u8,SystemAllocator>

C FFI: import C "<header.h>"; (or "local.h") + import unsafe; -> unsafe C.fn(...), C.Struct.zeroed(), C.Struct { ... }, C.CONST
```

## CLI & Install

Install from source into `$HOME/bin`: `make install` (override with `BINDIR=...`).

| Task | Command |
|---|---|
| Build executable | `hermit build <file.hm> [-o <out>] [-O0\|-O1\|-O2\|-O3\|-Os\|-Oz] [--emit-llvm] [--no-strip] [-I<dir>] [-D<def>] [-L<dir>] [-l<lib>] [--pkg-config <pkg>]` |
| Verify contracts & specs | `hermit verify [--fn <name>] [--prop <name>] [--seed <n>] [--runs <n>] [--timeout <ms>] [--no-z3] [--no-pbt] [--check-overflow] [--all] [--json] [-v] <path>...` |
| Semantic diff | `hermit diff [--staged\|--stat\|--name-only\|--exit-code] [<commit>...] [--] [<path>...]` |
| Inspect C header sigs | `hc --inspect-c "<header.h>" [--filter <substr>]` |

## Where to read next

| Need | Read |
|---|---|
| Moves, borrows, regions | `LANGUAGE.md` — `### Move semantics`, `### Regions`, `### With statement` |
| Exports, structs, enums, methods | `LANGUAGE.md` — `### Export declarations`, `### Methods`, `### Match statement` |
| Generics, interfaces, effects | `LANGUAGE.md` — `## Generics`, `## Interfaces`, `## Effects` |
| Contracts, `*_spec.hm`, `prop` | `LANGUAGE.md` — `## Contracts` |
| C FFI & freestanding builds | `LANGUAGE.md` — `### C ABI types and C header imports`, `### Freestanding mode` |
| Exact stdlib / prelude code | `prelude/{eq,allocator,slice,unsafe}.hm`, `std/{alloc,vec,fs,process,strconv,tempfile}.hm` |
| Contributing / PR workflow | `AGENTS.md`, `.agents/skills/make-pull/SKILL.md` |
