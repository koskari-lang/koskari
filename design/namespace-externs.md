# Koskari Design: namespace externs

## Status

Implemented as of 2026-12-30, apart from what Open lists. First
recorded 2026-09-24 during the hygiene rework.

## The model

1. A name a template binds belongs to that expansion.
2. A name a template reads and does not bind means what it means in
   the module that defined the macro.
3. A name a template writes raw, `-'name` or `(datumq name)`, or one
   placed in a `datum`, means what it means where the macro is used.

Rule 1 is binder hygiene: a template's binders are gensyms and
`Resolver.choose` finds them. Rule 2 is this design. Before it, a
template's free name resolved at the use site, as a value and as a
macro head: a caller who bound the same name around a macro use
captured it, and a macro's module had to export every helper its
templates named.

The definition environment of a macro is a module and nothing
narrower. A template does not close over a `let` or a function body
around its definition; see Scopes.

## Origin on the gensym

`KosGensym` has an optional `origin`: the namespace of the module
whose template wrote the symbol, or None. It is the namespace object,
not a name. A module made by `new_module` is in `sys.modules` only
when asked, and the modules the test helpers and source loaders make
are not, so a name cannot find them. The name is taken from the
namespace only to write an extern entry into a `.kio`.

The reference is weak. A gensym is interned and is not tracked by the
collector, and a module namespace reaches gensyms through the quoted
data in its code, so a strong reference would keep discarded modules
alive. The gensym answers None once the namespace is gone;
`ModuleNamespace` supports weak references for it. A transformer
holds its origin strongly, so an origin lives as long as a macro
defined in it.

- `mark_atom` sets it when it first marks a plain symbol, from the
  expanding transformer, and copies it when it adds a mark to a
  gensym. The origin is therefore that of the oldest mark. In a
  macro-generating macro, `secret#outer#inner` was written in the
  outer macro's module, and that is where its free reference belongs.
- A mark belongs to one expansion, which has one transformer and one
  module. One spelling implies one origin, so interning under the
  derived spelling stays sound and the spelling does not change.
- `gensym_intern` checks base and marks on a hit. A gensym with no
  live origin adopts the one given; another live origin is refused,
  which only an explicit `marks:` construction can cause.
- The lowering of `syntax-rules` and its siblings (`emit_build`,
  `koskari/compile/specials/syntax.py`) passes the module namespace
  to the builder, which records it on each transform.
- `extend-syntax` lowers to `(+ compile/name (syntax-rules ...))`
  bound in the extending module. The new arm is built there and takes
  that module as origin, so origin is per transform.

Origin is None for:

- a hand-made `(gensym "t")`;
- a Syntax built from Python;
- a transformer installed in a compile-time overlay, by `let-syntax`
  or by `syntax` inside a body (`Syntax.without_origin`). See Scopes.

## Resolution of a value

A gensym records how a symbol was written: which expansion (marks)
and which module (origin). Its role is not a property of the atom.
The expander cannot tell a binder from a free reference; the resolver
decides once the declarations around the reference are final:

1. A visible scope declares a candidate spelling: the reference is
   that declaration. Origin is not consulted.
2. Nothing declares it and origin is set: the reference is an extern
   to the origin module, whether or not that module binds the base
   yet.
3. Origin is None: the bare name at the use site.

A template's free name is a closure over the macro's module: the
scope the template was written in, though it is not on the use site's
lexical chain. Every resolution pragma reads and writes a closure the
same way, with no declaration at the write, so step 2 holds for a
read and for a write under all three, and the use site's pragma is
not consulted. A template that wants a temporary declares it. Nothing
checks that the module declares the name: an unbound read fails at
the read, and a write creates the binding there.

When the origin is the module being compiled and nothing in the
fragment shadows the name, step 2 gives the bare name and no extern:
the name is the module's already. A function that writes such a name
takes it as a global, as `global var` declares one. Under `coffee`,
where a write with no declaration around it declares a local, a name
a template wrote is not placed that way.

Step 2 asks nothing of the origin module at compile time, so the
order of definitions in it, and an import cycle through it, change
nothing. The extern takes the module's cell for the name, filled or
not, and a name the module never binds raises NameError at the read.
The error gives the qualified name, `pizza.slices`.

There is no fallback from step 2 to the use site and no setting that
restores one. Of an implicit use-site fallback, independence from
definition order, and a decision made at compile time, only two can
hold; this rule gives up the first.

One gensym may take two roles in one expansion: declared inside a
template's `let`, and an extern in a sibling scope that `let` does
not reach.

Narrowing, to keep slot counts down: when origin is the module being
compiled and no visible scope declares the base, the reference is the
bare name, which reaches the same binding. When a visible scope does
declare it, the reference is an extern to this module, since one
scope cannot hold the local and the global under one spelling.
Shadowing is decided once per fragment.

A procedural macro that computes a name chooses by how it returns
it. A symbol returned bare is marked with the rest of the output and
takes the transformer's origin. A symbol returned inside a `datum` is
not marked and stays use-site.

### Formal names

A formal has two names. Its outer name is the plain spelling: the
signature, the repr, the listing, the errors, keyword matching, the
defaults, the annotations and `by_refs` use it. Its inner name is the
symbol as written, marks included: it is declared in the body and
names the formal's slot. A template's `(lambda [a b] (+ a b))` is
called with `a: 1 b: 2` and its frame holds `a#1a` and `b#1a`. The
marked spelling is not a keyword a caller can pass.

`FormalsSpec` holds the outer names in its groups and, only when some
formal's two names differ, `inner`: the inner names as one tuple in
slot order. A `Formals` shares that tuple. The layout of the frame is
derived from the inner names and compared against the Code's leading
locals by them. The binder stores by slot; a by-ref formal's Ref is
bound by slot, and the private Ref of an omitted one is labelled with
the inner name. `Formals.apply` from Python, which stores by name,
uses the inner names.

A defaulted formal written `(y 7)` reaches the spec as the keyword of
its symbol, which keeps a marked symbol (see `KosKeyword`), so its
inner name is the marked one.

Two formals with one outer name are duplicate formals, a compile
error, whichever expansion wrote each.

A procedural arm is a lambda over its pattern's slots, called with
the captures as keyword arguments. Its formals are written as
keywords built from each slot's whole spelling, marks included
(`slot_formals`), so the name it is passed by is the name the matcher
captures under, and two pattern variables that share a plain name are
two formals.

### Keyword formals

The expander marks a keyword a template writes: `mark_atom` gives the
keyword of the marked symbol, which is not interned and whose `str`
is the plain spelling. A template's `(lambda [y: 7] y)` therefore
declares `y#1a` as the formal's inner name, with outer name `y`, and
the body's `y#1a` finds it by the ordinary rule. A caller's keyword
formal is plain and captures nothing a template wrote.

Where a keyword is read as a label or a tag, the reader takes its
base: `strip_mark` at the compares against a known keyword, the
matcher's literal test, `compile_const`, `quote` and `quasiquote`, and
the rewrite cycle check (`equal_by_base`). A
call's argument names are the `str` of the keyword. `quote-syntax`
keeps a marked keyword as it keeps a gensym.

A by-ref `&acc:` is the keyword of the symbol `acc` under the same
marks (`strip_byref`), which is the symbol the body reads.

A parameter a template writes raw, `-'x`, is unmarked, and the
template reads it raw as well.

## Resolution of a head

Macros are module bindings spelled `compile/<name>`. A head a
template writes is a gensym like any other template symbol, and
`find_compiled` resolves one with an origin in this order:

1. The marked candidate spellings where the form is compiled, the
   compile-time overlay included. This finds a macro the same
   expansion defined.
2. `compile/<base>` in the origin module's namespace. The lookup
   passes through the module to its builtins, where the core forms
   live.
3. No macro: the form is an ordinary call. Its operator is a template
   reference, and the value rule makes it an extern to the origin's
   binding of the base. This step has no code of its own.

The bare spelling is not tried in the module being compiled, nor in
its overlay: a `let-syntax` or a module macro at the use site does
not capture a template's head. If the origin has not defined the
macro when the form expands, the form compiles as a call and fails at
the read with the NameError that names the origin.

A head with origin None keeps the use-site search: a caller's own
form, `datum` output, a raw `-'name`, and the template of a local
macro. A template that names an extension point another module
supplies writes the head raw.
The core `decorate` writes
`-'decorate-subject` for that reason: a module's `extend-syntax` arms
on it are bound in that module.

A core template is a template like any other: its heads resolve in
the builtins. A module's own macro under a core name changes the
forms written in that module, which includes what the reader and the
Python specials lower those forms to, and does not change a core
macro built on that name. With `cond` redefined in a module, its
`if x:` blocks and its own `(cond ...)` use the module's macro, and
`unless` still expands through the core `cond`. A core form meant to
be extended from other modules is written raw in the templates that
reach it.

`find_bare_compiled` and `symbol_is_variable` go through
`find_compiled` and follow it. This is compile time only: nothing in
the runtime or in a `.kio` records a head.

## How the information moves

A transformer records its origin and nothing else. A template cannot
tell which of its symbols are references, binders, labels, heads or
quoted data, so there is no list of refs to capture when it is
defined.

1. Definition: the transformer records its origin.
2. Expansion: each symbol the template writes is stamped with the
   expansion's mark and the origin.
3. Completion of the use-site fragment: the resolver finds the marked
   names nothing declared and writes each into the base spec as an
   extern entry.
4. Creation of the Function or the Expression that runs the Code: the
   runtime takes the Refs, once, into the namespace derived from the
   Code's spec.

A Code names its externs and holds no Ref. An extern's Ref is the
origin module's own Ref for the name: taking it means finding the
module and asking it for the Ref. No Ref records a module.

A macro expansion is a function body inlined into its caller, and
the extern entries are that body's closure cells, hoisted into the
caller's spec. Within a base fragment there is one extern per origin
and name, so every expansion that reads the same binding shares one
slot.

## Values: `extern_syms`

`NamespaceSpec` has a fourth list beside `local_syms`,
`closure_syms`, and `global_syms`: `extern_syms`, each entry the
local spelling the code reads under, the origin, the name in that
module, and whether the code writes it. The compiler emits ordinary
reads and writes of the local spelling. In a spec built by the
compiler the origin is the namespace itself, held weakly; a namespace
built after its origin is gone raises NameError.

The runtime binds an extern slot when a namespace is built from its
spec, in the pass that binds globals (`namespace.c`), with a cell from
the origin's namespace. The cell is the module's own, so a later
store is seen and a template's `set!` writes the module's binding. A
later rebind of the name in the origin is not seen: the slot keeps the
cell it took.
No read opcode and no per-site cache are needed. A function's
template namespace is built once and copied per call, so an extern
costs one lookup per function definition; inside a function it takes
the place of the closure slot the bare name would have had.

Which lookup supplies the cell depends on the written flag:

- An extern the code only reads takes `mdl_ns_borrow_ref`. A name the
  module binds answers with its cell. A name only the builtins hold
  answers with the module's ref for that builtin, which is kept apart
  from the module's bindings, so the module does not come to bind
  `+` because a template wrote it. If the module binds the name
  later, that same ref moves into its bindings and the slot sees the
  module's value.
- An extern the code writes takes `mdl_ns_claim_binding`, as an
  explicit global does: the name becomes a binding of the module.

An extern's sym, the name of its slot, is the qualified name
`<module name>.<name>`, as in `pizza.slices`. It holds no mark, so it
is the same in every compile of the source and in a `.kio`. The
reader turns a dotted atom into an attribute access, so source
cannot write it as a variable. When two different modules that share
a module name both supply the same name in one scope, the second sym
gets `~2`, the third `~3`; nothing reads the sym back apart. The ref
in the slot is the origin's own and keeps its name there. A read of
an empty ref is reported under the name the namespace holds it by,
so an unbound extern raises `Empty reference: pizza.slices`.

Externs are hoisted to the base spec, a function's or a root
expression's. An inline scope, whose `PUSH_NS` carries a spec of its
own, captures an extern from the base as it captures a closure name.
A function defined inside another carries its own extern entries and
captures none.

### Origins: a name or a namespace

An entry's origin is one of:

- a `str`, the module's name;
- a namespace, held weakly.

`ns_fill_externs` handles both. For a name it looks the module up
among the loaded modules with `PyImport_GetModule`, which imports
nothing, and requires its `__dict__` to be a `ModuleNamespace`. A
module that is not loaded, or is not a Koskari module, raises
ImportError naming the module and the extern. The lookup is made each
time Refs are taken; the entry is not rewritten.

The compiler gives the namespace. A module made by `new_module` is
often not in `sys.modules`, so a name could not find it. The codex
gives a name; see Serialization.

### Top-level expressions

A top-level expression runs on the module namespace, which is not
built from a spec. Its `Code` carries an `nspec` all the same, so the
extern list needs no new field on `Code`.

A root `Code` whose spec lists externs runs in an expression
namespace (`KosExpressionNamespaceType`): its parent is the namespace
the code was given, the module for a module's form, and its only
slots are the extern cells. Root code is not lowered to fast opcodes,
so the namespace is reached by name only.

`Code.expression(parent)` asks for it. `Expression(code, ns)` does
not: it runs the code in `ns` as given, and wraps `ns` only with
`inject_externs=True`. A caller that gives a namespace without the
extern cells gets the NameError of the first extern read.
`NamespaceSpec.get_expression_namespace(parent)` builds the namespace
by hand, to be given to `Expression`.

- A read of an extern spelling takes the slot. Every other read falls
  through to the module and its builtins.
- A store, a declaration, a clear, and a bind of any other name are
  the parent's. A top-level `var` binds the module, the
  bound-but-empty state included.
- Nothing is written into the module, so `globals()` shows no extern
  spellings.
- `(vars)` and `context.namespace` answer with the parent, and through
  the mapping protocol, its name list and its `refs` view the
  namespace answers as the parent. `ref(sym)` reaches an extern's
  cell.
- The namespace lives as long as the expression, and as long as a
  function or an inline scope the form created, which stores it as its
  parent.
- A root `Code` with no externs runs on the module directly.

### The builtins as an origin

The core macros are compiled into a module namespace named
`koskari.builtins`, and their templates take it as origin. It is an
ordinary origin: it stays alive, held by the functions and
transformers defined in it, and it binds every builtin name as its
own.

A module reads a builtin through a ref of its own, so a module that
binds `cons` changes `cons` for itself and for no other. A core
template's `cons` reads the bootstrap namespace's ref, which no user
module holds for writing, so a use-site module that binds `cons`
does not change what the template reads.

- The bootstrap namespace's refs are shared by every expansion of a
  core macro, so a core template that writes a builtin's name is a
  compile error.
- A builtin registered after the bootstrap is assembled is in the
  Python module's dict and not in this namespace. A core template
  that names one reads an empty ref.
- A core template that means the caller's module writes the name
  raw. `super` writes `-'__class__` and `-'self`; `pragma` and
  `package-pragma` write `-'__pragma__` and `-'__package_pragma__`;
  `when-main` writes `-'__name__`. Each is bound in the bootstrap
  namespace as well, so the plain spelling reads the wrong module
  without failing.

## Serialization

In code the compiler built, an origin is a namespace object. In a
`.kio`, and in code loaded from one, it is the module's name, as a
function holds its globals by identity and pickles by qualified name.
An extern entry serializes in the
`NamespaceSpec` pool record with its origin written as a name, None
for the module the file belongs to. On decode the codex gives:

- `None`: the `home` namespace, the module being loaded.
- `koskari.builtins`: the bootstrap namespace, from
  `builtins_namespace()`.
- any other name: the name, as a `str`.

Both namespaces given on decode exist without an import, and the
codex imports nothing. A name is looked up when the Refs are taken;
see Origins. The using module's own imports have run by the time a
Function or an Expression over the Code is created, so the origin is
loaded then, bound or not, and a cycle is no error. Nothing is
imported while a namespace is built: that runs inside the evaluator,
and an import there would nest an evaluation.

The name `koskari.builtins` maps to the bootstrap namespace. A module
whose name does not lead back to its namespace through `sys.modules`
is refused by the codex when the `.kio` is written
(`UnnamedOriginError`). Nothing handles the error; it leaves the
build.

A `.kio` holds a module and a name. It cannot hold a reference to a
binding cell, which is why an origin is never narrower than a module.

Gensyms are not serialized. A template in a `.kio` is stored unmarked
and marked afresh when it expands; see Open for the case that loses.

## Scopes

A template resolves in its module only. It does not close over a
scope around its definition:

```koskari
@let [[x 5]]
syntax foobar:
  syntax-rules []:
    case (_):
      x
```

`(foobar)` reads the module's `x`, and raises the NameError for the
module when there is none. The `let`'s `x` has no qualified name, so
no compiled use of `foobar` could name it in a `.kio`, and the model
does not offer in memory what it cannot store.

Referential transparency over a closure is a function's job. The
template names a module-level function and the function holds the
scope:

```koskari
@let [[x 5]]
def foobar-value []:
  x

syntax foobar:
  syntax-rules []:
    case (_):
      (foobar-value)
```

`(foobar)` is 5 in any module and under any use-site `x` or
`foobar-value`. A template that must assign such state calls a
setter, or the state is a module binding.

What does close over the scope is a procedural macro's body, which is
a function. State used while expanding works:

```koskari
@let [[count 0]]
syntax next-id:
  macro-rules []:
    case (_):
      (setq count (+ count 1))
      count
```

The line is between the code a macro runs and the code it emits.

`decorate` has arms for `syntax` and `define-syntax`: the transformer
is bound in the module and the decorators wrap the expression that
builds it. A decorated `syntax` inside a body is refused, since a
syntax there is not a binding.

A local macro, from `let-syntax` or from `syntax` inside a body, has
origin None and resolves at the use site. Its use is lexically inside
its definition scope, so that usually reaches the enclosing locals it
means; a scope opened between the definition and the use that
declares the same name captures it.

## Effect on existing code

- A template that means a use-site name writes it raw. Tests whose
  template reached a use-site local, or a binder the caller's form
  introduced, were changed to do so: the `inc-i` templates and the
  raw-parameter example in `tests/reproducers/test_mark_hygiene.py`,
  a `match` template in `tests/compile/specials/test_match.py`, and
  the two-module cycle in
  `tests/compile/specials/test_define_syntax.py`, which writes each
  head raw.
- Two `.kio` tests that expected a cross-module template's free name
  to read the use site expect the macro's module.
- A use site that rebinds a name a template reads free, to stub it,
  no longer affects the expansion.
- A name both the macro's module and the use site bind resolves to
  the macro's module without a diagnostic. `__name__` and `__file__`
  are the usual cases.
- `examples/scheduler`, by reading only: no break. The
  `default/<type>` slots are written raw, the dispatch heads are
  built inside `datum`, and the sub-item heads are the caller's
  forms, so all three stay use-site. The config and job classes
  become externs to the objects the use site imports today. The
  `configure-logging` wrapper, and the export of `with-subitems` and
  of classes named only by templates, become unnecessary. Its tests
  were not run.

## Rejected

Carriers for the origin:

- A field on every symbol. Plain symbols are interned by spelling and
  compared by identity; one `cons` is shared by every module's
  source, so a namespace on it is shared mutable state or it splits
  the atom.
- A second symbol subtype. It would need marks of its own to stay
  hygienic as a binder, and every gensym test and `candidates` would
  gain a second case.
- A table from mark to module. The same information, but it outlives
  the atoms it describes.
- The module's name in place of the namespace. A name has to be found
  in `sys.modules`, which unregistered modules are not in, and a
  reload would retarget every live gensym.
- The ref in place of the namespace. Nothing is known to be a
  reference when a symbol is marked, so every template symbol would
  fetch one, and a fetch for an unbound name leaves an empty ref in
  the module. A head needs `compile/<base>`, a `.kio` needs the
  owner, and a `Ref` records neither. Putting the ref in the extern
  entry when the resolver creates it remains possible and is not
  done.

Runtime shapes:

- Extern opcodes over a table on `Code`. Variable reads are fused
  into many opcodes, and a name is known to be an extern only at
  completion, after emission.
- Extern cells bound into the use-site module. They last as long as
  the module, hidden from the dict view or not.
- A root frame's namespace holding a Ref for every name its code
  uses. Each module binding gains a second holder: a bind is written
  twice, a star import and a name the spec does not list still reach
  the parent, and a name is taken when the expression is created, not
  when it runs.
- Importing each origin module while a `.kio` is decoded. An import
  cycle through a macro's module fails, and side effects run in a
  different order than from source.

Resolution:

- A use-site fallback for a name the origin does not bind, as a
  default or behind a pragma. It makes a name's meaning depend on
  definition order.
- Explicit markup for origin references, `$name`. It makes hygiene
  opt-in.

Closure capture by a template:

- The scope namespace as origin. The builder can be handed the `let`
  scope or the frame, and its chain lookup finds the right cells, but
  a use compiled into a `.kio` has no name for the scope. Addressing
  it through the transformer's module binding fails for a transformer
  no module binds and needs resolution to wait until the defining
  form has run.
- Capturing the cells at definition and binding them into the module
  under generated names. It serializes, at the cost of generated
  module names, a scan of every template for enclosing locals, and a
  wrong answer when two transformers from one definition site are
  live.

## Prior art

- Common Lisp interns a symbol in the package current when it is
  read, so a macro's free symbols name its own package's bindings,
  and binders use `gensym`. This is the field-on-every-symbol design,
  which works there because symbols are per package.
- Clojure's syntax-quote qualifies each symbol with the namespace it
  resolves in at read time and offers `name#` for fresh binders. A
  qualified symbol cannot be bound by `let`, which is what stops
  capture.
- Elixir's quoted variables carry the module that wrote them as a
  context, and aliases and imports inside `quote` resolve in the
  macro's module. This is the closest match to origin on the atom.
- Julia resolves a macro's free names in the macro's module and
  offers `esc` for the use site. Neither Julia nor Elixir lets a
  template close over a local scope.
- Explicit renaming (Clinger, "Hygienic macros through explicit
  renaming", 1991; Clinger and Rees, "Macros that work", 1991): a
  renamed identifier is an alias that reverts to the original name in
  the macro's definition environment when nothing in the expansion
  binds it. The value rule is this rule with a module as the
  environment.
- Marks come from Dybvig, Hieb, and Bruggeman, "Syntactic abstraction
  in Scheme" (1992). Racket's compiled modules refer to another
  module's variable by module path and name and link at
  instantiation, which is the `.kio` behaviour.
- Rust's `macro_rules!` is hygienic for locals and use-site for
  items, with `$crate` as the hand-written reference to the defining
  crate. That was Koskari's state before this change, with exported
  helpers in the role of `$crate`.

## Open

- Macro-generating macros across modules. A reference from another
  module to a marked module-level binding the outer expansion left
  reads the plain base in the macro's module: the resolver looks for
  marked spellings only in the module being compiled, and a marked
  module-level name is not stable across processes, so it could not
  be written as an extern.
- Templates in a `.kio`. A template is stored unmarked and marked
  afresh when it expands, so the inner template of a macro-generating
  macro takes the origin of the module that loaded it, not of the
  outer macro's module. Writing such a symbol module-qualified in the
  codex would keep it.
- Layout. A template's blocks are lowered when the macro's module is
  read, with that module's reader, so they take the origin's layouts
  already: a stored `syntax-rules` template for `if c:` is
  `(cond (c v) (else None))`. `_finalize_macro_output` also applies
  layout to an expansion, with the reader of the module being
  compiled, for a block form that survives into one. Which paths
  produce such a form is unchecked; for those the head takes the use
  site's layout.
- Forms the compiler and the reader write. A special implemented in
  Python that rewrites to a form (`begin`, `lambda`, `cond`, `call`
  and others in `koskari/compile/specials/`) and a layout handler
  that lowers a block (`if x:` to `(cond ...)`) both write plain
  symbols, which resolve where the form is compiled. A module that
  defines a macro named `cond` changes what its own `if x:` blocks
  mean. Not planned: a module that rebinds a core form has changed
  the language for itself, and that is how `extend-syntax` on a core
  form reaches the forms that module writes. It does not reach a core
  template, whose heads are marked.
- A macro defined in a module that is not loaded under its own name
  with that very namespace has externs a `.kio` cannot hold. Whether
  `__main__` and the REPL's module qualify is unchecked.
- Audited 2026-12-28: every dunder a core template or procedural
  macro writes is raw or quoted, and every template symbol the
  builtins do not bind is a binder, a quoted label or an import the
  template makes. The audit was a scan of the 218 `syntax-rules`
  arms and a reading of the 11 procedural macros.
- A template in a scope that names an enclosing local reads the
  module's binding of that name if there is one, without complaint. A
  check needs the transformer to remember the locals visible at its
  definition.
- Heads the caller writes. A DSL's sub-form heads that its users write
  are imported one by one; a scoped way to bring a set of them in is
  undecided.
- Literal matching in `syntax-rules` compares by base. Comparing by
  resolved binding is a separate question.
- The narrowing under Resolution of a value hands a template's name
  back to the use site's resolution as a bare name.
- A top-level `let` that writes a builtin's name it did not declare
  stores into the module's builtin Ref, and the module never sees the
  value. Present on master, and not an extern.
