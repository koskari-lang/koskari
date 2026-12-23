# compile/let/cc
**Symbol:** `compile/let/cc`

**Syntax:** `(let/cc K BODY ...)`

**Use-case:** Koskari-specific undelimited continuation capture. Pushes a new
child namespace, captures the current continuation and binds it to the name `K`
inside that namespace, then evaluates the body forms sequentially. If the
continuation bound to `K` is invoked later, control resumes just after the
`compile/let/cc` form with the supplied value. This is the idiomatic way to
name a continuation for later use without wrapping the body in a lambda.
Invoked after the evaluation that captured it has returned, or while that
evaluation is suspended on an `await`, the continuation raises
`KoskariContinuationDead`; each top-level form of a module is its own
evaluation.

**Behaviour:** Emits `PUSH_CC`, then opens a child namespace that declares
`K` as a local. Inside the namespace: `CAPTURE_CC` captures the continuation
and pushes it; `VAR_STORE K` binds it to the declared name; the body is
compiled as a `begin`. Finally `POP_CC` closes the CC block outside the
namespace. `K` is not visible after the `compile/let/cc` form.

**Examples:**

```koskari
;; Bind escape continuation k, use it inside the body
(let/cc k
  (begin
    (do-step-one)
    (k "done")
    (never-reached)))

;; Separate top-level forms: by the try, the var form's evaluation has returned
(import-from koskari.lib KoskariContinuationDead)
(var k (let/cc c c))
(try (k 2)
  [[e KoskariContinuationDead] (str e)])
;; "continuation target context is no longer alive"
```

**Errors:** As for [`call/cc`](compile-call-cc.md): a continuation
captured inside a running `__enter__`, `__exit__`, before thunk or after
thunk can be called while that call runs, and finishes the call again
once it is over. When a transfer made the call, the continuation raises
`KoskariPromptUnreachable` naming the boundary once it is over. A
capture inside a generator succeeds.
