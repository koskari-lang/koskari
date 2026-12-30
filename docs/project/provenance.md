# Development and provenance

Koskari is developed with help from various AI coding agents. The project
treats the practice as a matter of transparency rather than something to
obscure.

---

## The short version

Koskari is designed, reviewed, and maintained by a human author. AI coding
agents -- across more than one tool (Cursor, Claude Code) and several
models -- are used as leverage: to draft changes, generate boilerplate, and
help maintain supporting material. Every contribution is read, judged, and
accepted or rejected by the author. Nothing is merged on faith.

Agent involvement is **not** tracked per file. Earlier revisions carried a
per-module `:ai-assistant:` field, but that field drifted into a dozen stale,
inconsistent values and claimed a precision it never actually had. It has been
removed.

---

## Where the work is human, and where agents help

The **core of the language is human-crafted**: the evaluator and its virtual
machine, delimited continuations, dynamic wind/unwind, macro hygiene, and the
compiler semantics, and native types. These carry invariants that have to be
held in one head to be correct, and they are.

Agents contribute most in the areas around that core:

- Editor support and the LSP. I had no familiarity in this space, and Cursor
  was able to put something together for emacs and textmate very quickly.
- The lexer support for repl_toolkit
- Extras for Pygments and a lot of the setuptools integration.
- Large portions of the unit-test suite (always under review, because tests are
  what assert the core is correct).
- Upkeep of internal design documentation. Many of these are generated entirely
  after changes are made. eg. "ensure design docs reflect the changes"
- User-facing documentation. While I fully intend to give all docs an eventual
  "human touch" I needed an initial set to get me off of the ground. After a
  few revisions I'm happy with the starting set, but a lot of it is generated.
- "Make x copies of this" was used for a number of opcodes. I'd create some
  form of ADD for example, then have an agent create the other ops.
- Boilerplate and mechanical refactors. Move this to there, change this
  signature, identify and update all callers, etc.
- Commit messages as a whole. My commit messages are usually short and
  bordering on useless, eg. "wip," "damnit why won't it work," or "yay it's
  fixed" and not much else. I have gotten into the habit of having agents
  write every commit message, because they actually put in detail as to what
  changed.
- Debugging the dynnode chain. The unwinding and transfer mechanisms are
  really easy to end up in an infinite loop. I still feel it is the right
  architecture, but it's nowhere near the perfect generalization I dreamt
  it would be, and the complexity of tracking down where an exception failed
  to propagate has gotten to the point where I rely on an agent helping me
  hunt through the code a lot.

The dividing line is deliberate. Judgment over what defines correct behavior
stays with the author, as does a finnicky sense of aesthetic.

I've had some really good successes with agents doing targeted refactors.
I've also had some really insane-making experiences that needed a lot of
manual cleanup. Overall it's been a fantastic accelerator though it has
definitely been the cause of unhealthy episodes of rage as well.

---

## Why disclose this

Two reasons. First, honesty: readers deserve an accurate picture of how the
software they are evaluating was built. Second, calibration: Koskari is an early
`0.x` project (see [release-and-versioning](release-and-versioning.md)), and
knowing how it is produced is part of judging what to rely on. The disclosure is
a statement of practice, not a limitation of liability.

---

## Code derived from other projects

Koskari is licensed under the GNU General Public License v3 or later. Some
of its source is derived from CPython, under that project's own license.

### CPython

Portions of Koskari are derived from CPython and are used under the Python
Software Foundation License Version 2:

> Copyright (c) 2001 Python Software Foundation; All Rights Reserved

The full text of that license agreement is the file
[LICENSE-PSF](https://github.com/koskari-lang/koskari/blob/master/LICENSE-PSF)
at the root of the source tree, and it is included in every source and
binary distribution of Koskari.

Each derived function or declaration carries a comment naming the CPython
file, the function, and the CPython version it follows. The derived files,
and what Koskari changed in each:

| Koskari file | CPython source | Changes |
|---|---|---|
| `koskari/lib/operator.h` | `Objects/floatobject.c`: `float_rem`, `_float_div_mod` (3.14) | Takes two C doubles. A zero divisor is left to the general operator, which raises. Floor division keeps only the quotient. |
| `koskari/lib/eval/eval_drive.c` | `Python/ceval.c`: `unpack_iterable` (3.14) | Only the case with no starred target. The items are collected into a tuple. |
| `koskari/lib/exception.c` | `Objects/genobject.c`: `_gen_throw` (3.12) | Only the normalisation of the thrown exception and its two messages. The traceback argument is dropped, and the result is returned to the caller. |
| `koskari/lib/compat.c` | `Python/errors.c`: `_PyErr_FormatFromCause`, `_PyErr_FormatVFromCause` (3.13) | Written on the public C API, as one function, without the assertions. |
| `koskari/lib/async_loop.c` | `Lib/asyncio/runners.py`: `run`, `_cancel_all_tasks` (3.10) | Rewritten in C. No signal handling. The tasks to gather are listed again after cancelling, and the first failure during shutdown is the one raised. |
| `koskari/lib/partial.c` | `Modules/_functoolsmodule.c`: `partial_new`, `partial_reduce`, `partial_setstate`, and the member docstrings (3.13) | A separate type with its own call paths and its own repr. A nested partial is always flattened, and state is always copied. |
| `koskari/lib/object.c` | `Python/bltinmodule.c`: `update_bases`; `Objects/typeobject.c`: `_PyType_CalculateMetaclass` (3.12) | The metaclass calculation skips bases that are not types and starts from `type`. |
| `koskari/lib/compat.h`, `koskari/lib/compat_39.h` through `koskari/lib/compat_315.h` | The internal headers of each CPython version from 3.9 to 3.15, under `Include/internal/` and `Include/cpython/`: the leading fields of the interpreter, thread, frame, dictionary-keys and instance-values structures, the recursion check, and the garbage collector's tracked and finalized bits; and `Objects/abstract.c`: `PyIter_Send` (3.10) | Only the leading fields Koskari reads are declared, under Koskari's own type names. The recursion check raises through the public API. `PyIter_Send` is provided for versions that lack it, without its `am_send` branch. |
| `koskari/compile/specials/object.py` | `Python/ast_opt.c`: `MAX_INT_SIZE`, `MAX_COLLECTION_SIZE`, `MAX_STR_SIZE`, `safe_multiply` (3.13) | Rewritten in Python. Only the three size caps and the multiplication check are kept, and every folded result is checked against the caps as well. |

### Cython

Koskari adds a traceback entry for each of its frames with the technique
Cython's `__Pyx_AddTraceback` uses: an empty code object, a frame over it,
and `PyTraceBack_Here`. No Cython source is included.
