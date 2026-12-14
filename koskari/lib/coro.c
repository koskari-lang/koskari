/*
  This library is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 3 of the License, or
  (at your option) any later version.

  This library is distributed in the hope that it will be useful, but
  WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this library; if not, see <http://www.gnu.org/licenses/>.
*/


/**
   koskari/lib/coro.c

   KosCoroutine and KosCoroutine_NewFromCode. Run code as coroutine;
   calling returns a Coroutine or AsyncGenerator.

   :author: Christopher O'Brien <obriencj@preoccupied.net>
   :license: GNU General Public License v3
*/


#include "lib.h"
#include "debug.h"


static PyObject *coro_str_close = NULL;


/* === Run code as coroutine === */


static PyObject *gen_new_from_frame(
    PyTypeObject *type,
    PyObject *fn,
    KosDynFrame *frame) {

  KosCode *code = KosDynFrame_CODE(frame);
  PyObject *agen;

  /* An unstarted generator rests in the state's span as a suspended
     one does; the started flag, clear until the bootstrap install,
     tells the first drive to enter fresh code rather than resume. No
     context: the splice from Koskari never needs one, and a drive from
     Python creates the wrapper's at that moment. The frame keeps its
     fn tag, so its release at exhaustion offers it to the function's
     cache. */
  agen = KosPyAsyncGen_New(type, NULL, frame, fn);
  if (! agen)
    return NULL;

  Py_XINCREF(KosCode_NAME(code));
  ((KosPyAsyncGen *) agen)->code_name = KosCode_NAME(code);
  return agen;
}


PyObject *KosAsyncGen_NewFromFrame(PyObject *fn, KosDynFrame *frame) {

  return gen_new_from_frame(KOS_EVALUATED_PYTYPE(KosPyAsyncGenType), fn,
                            frame);
}


PyObject *KosGen_NewFromFrame(PyObject *fn, KosDynFrame *frame) {

  return gen_new_from_frame(KOS_EVALUATED_PYTYPE(KosPyGenType), fn, frame);
}


PyObject *KosAsyncGen_NewFromCodeAndNs(KosCode *code, PyObject *ns) {

  KosDynFrame *frame = kos_dynframe_new(NULL, code, ns);  /* steals ns */

  if (! frame)
    return NULL;
  return KosAsyncGen_NewFromFrame(NULL, frame);
}


/**
   The bound call: a prepared root frame, held as it is until Python
   drives it, when a context is built around it, or a Koskari await
   takes it onto its own chain. frame is stolen (freed on failure) and
   arrives tagged with fn by the ready-frame core, so it returns to
   fn's cache at completion; fn is borrowed and held by the record. The
   record itself is fn's stored dead coroutine when one is waiting,
   revived as a freelist entry is, else a fresh allocation.
*/
static PyObject *coroutine_new_bound(PyObject *fn, KosDynFrame *frame) {

  KosCoroutine *coro;

  if (fn && KosFunction_DEAD_RECORD(fn)) {
    coro = (KosCoroutine *) KosFunction_DEAD_RECORD(fn);
    KosFunction_DEAD_RECORD(fn) = NULL;
    KOS_TRACE_FL_ALLOC("coroutine", 1);
    _Py_NewReference((PyObject *) coro);
    kos_gc_clear_finalized((PyObject *) coro);
  } else {
    KOS_TRACE_FL_ALLOC("coroutine", 0);
    coro = PyObject_GC_New(KosCoroutine,
                           KOS_EVALUATED_PYTYPE(KosCoroutineType));
    if (! coro) {
      kos_dynframe_free(frame);
      return NULL;
    }
  }

#if KOS_TRACE_EVENTS
  /* the root bit tells the frame's release that a coroutine root is
     the one offered to the cache */
  if (fn)
    KosDynFrame_FLAGS(frame) |= KOS_FRAME_CORO_ROOT;
#endif

  coro->ctx = NULL;
  coro->state = KOS_CORO_NEW;
  coro->in_send = 0;
  coro->frame = frame;
  /* the creation-time cells; with no table anywhere the snapshot is
     NULL and the thread record is not resolved for it */
  coro->param_refs = kos_param_cells_possible()
      ? KosContext_Snapshot(kos_tls_current()) : NULL;
  coro->fn = Py_XNewRef(fn);
  coro->name = fn ? NULL
      : Py_NewRef(KosCode_NAME(KosDynFrame_CODE(frame)));

  PyObject_GC_Track((PyObject *) coro);
  return (PyObject *) coro;
}


PyObject *KosCoroutine_NewFromCode(PyObject *code, PyObject *ns) {

  if (! KosCode_Check(code)) {
    PyErr_Format(PyExc_TypeError, "expected Code, got %s",
                 Py_TYPE(code)->tp_name);
    return NULL;
  }

  if (! ns) {
    PyErr_SetString(PyExc_TypeError, "namespace is required");
    return NULL;
  }

  Py_INCREF(ns);
  if (KosCode_YIELDS((KosCode *) code))
    return KosAsyncGen_NewFromCodeAndNs((KosCode *) code, ns);

  {
    KosDynFrame *frame = kos_dynframe_new(NULL, (KosCode *) code, ns);

    if (! frame)
      return NULL;
    return coroutine_new_bound(NULL, frame);
  }
}


PyObject *KosCoroutine_NewFromFrame(PyObject *fn, KosDynFrame *frame) {
  return coroutine_new_bound(fn, frame);
}


static void coroutine_drop_record(KosCoroutine *coro);


/**
   Build the drive context for the first drive from Python: a context
   over the bound call's root frame, starting from the creation-time
   snapshot. A no-op once built. Returns -1 with an error set.
*/
static int coroutine_materialize(KosCoroutine *coro) {

  KosDynFrame *frame = coro->frame;
  KosContext *ctx;

  if (coro->ctx)
    return 0;
  if (! frame) {
    PyErr_SetString(PyExc_RuntimeError, "coroutine has no program");
    return -1;
  }

  coro->frame = NULL;
  ctx = KosContext_NewFromSnapshot(frame, coro->param_refs);
  coro->param_refs = NULL;
  if (! ctx) {
    /* half a record is no program: the coroutine is finished */
    kos_dynframe_free(frame);
    coro->state = KOS_CORO_DONE;
    return -1;
  }

  coro->ctx = ctx;
  return 0;
}


/**
   Drop the bound call of a coroutine closed before any drive: nothing
   has entered, so there is nothing to unwind. The frame's release
   offers it to its function's cache.
*/
static void coroutine_drop_record(KosCoroutine *coro) {

  KosDynFrame *frame = coro->frame;

  coro->frame = NULL;
  kos_dynframe_free(frame);
  Py_CLEAR(coro->param_refs);
}


/**
   Mark the coroutine done and release its context: nothing reads the
   context of a finished coroutine, and clearing it here frees the
   chain (the root frame offered to its function's cache) and returns
   the context to the freelist while the caller may still hold the
   coroutine.
*/
static void coroutine_finish(KosCoroutine *coro) {

  coro->state = KOS_CORO_DONE;
  Py_CLEAR(coro->ctx);
}


/* === KosCoroutine type === */


static PyObject *coroutine_close(PyObject *self);


/**
   Mark every frame on the suspended chain as a demand root, so the
   close that follows runs on the demand path: cleanup that completes
   synchronously runs, and cleanup that tries to suspend is refused
   in-eval with KoskariSyncViolation, which the remaining finally blocks
   still see. Child frames inherit the bit only at creation, and these
   frames already exist.
*/
static void coroutine_mark_demand(KosCoroutine *coro) {
  for (KosDynNode *node = KosContext_DYN_TOP(coro->ctx);
       node; node = KosDynNode_PARENT(node)) {
    if (KosDynNode_IS_FRAME(node))
      KosDynFrame_FLAGS(node) |= KOS_FRAME_DEMAND;
  }
}


/**
   A coroutine dropped with its bound call never entered warns as
   CPython's does: RuntimeWarning "coroutine '<qualname>' was never
   awaited", named by the function's __qualname__, or by the code's
   name for an Expression. A warning that raises (an "error" filter)
   is reported as unraisable; the pending exception is kept.
*/
static void coroutine_warn_unawaited(KosCoroutine *coro) {

  PyObject *typ, *val, *tb;
  PyObject *name;

  PyErr_Fetch(&typ, &val, &tb);

  if (coro->fn)
    name = KosFunction_GetQualname(coro->fn);
  else
    name = Py_NewRef(coro->name);

  if (! name ||
      PyErr_WarnFormat(PyExc_RuntimeWarning, 1,
                       "coroutine '%S' was never awaited", name) < 0)
    PyErr_WriteUnraisable((PyObject *) coro);

  Py_XDECREF(name);
  PyErr_Restore(typ, val, tb);
}


/**
   Finalizer: a coroutine dropped while suspended is closed before its
   context is torn down, the way CPython closes an abandoned coroutine,
   so its finally blocks, with exits, and wind after thunks run.
   GeneratorExit is thrown at the suspension point and whatever
   propagates back out is swallowed here; anything other than the close
   itself is reported as unraisable. The forced free in dealloc follows
   regardless of how the close went. A coroutine never started has
   entered nothing and only warns; a finished one has nothing left to
   unwind.
*/
static void coroutine_finalize(PyObject *self) {
  KosCoroutine *const coro = (KosCoroutine *) self;

  if (coro->state == KOS_CORO_NEW && coro->frame) {
    coroutine_warn_unawaited(coro);
    return;
  }

  if (! coro->ctx || coro->in_send || ! coro_str_close)
    return;
  if (coro->state != KOS_CORO_WAITING_PY && coro->state != KOS_CORO_YIELDED)
    return;

  PyObject *typ, *val, *tb;
  PyErr_Fetch(&typ, &val, &tb);

  coroutine_mark_demand(coro);
  PyObject *result = coroutine_close(self);
  if (result)
    Py_DECREF(result);
  else
    PyErr_WriteUnraisable(self);

  PyErr_Restore(typ, val, tb);
}


static void coroutine_dealloc(PyObject *self) {

  KosCoroutine *const coro = (KosCoroutine *) self;
  PyObject *fn;

  /* A chain of coroutines, each bound frame holding the previous one,
     releases one coroutine per link: a frame returning to its
     function's cache drops its locals in place, and a suspended link's
     close frees the next link from inside the finalizer. The trashcan
     wraps the finalizer too, as CPython's subtype_dealloc does, so
     that recursion is deferred off the C stack. It needs the
     coroutine untracked. */
  PyObject_GC_UnTrack(self);
  Py_TRASHCAN_BEGIN(self, coroutine_dealloc);

  /* Run the finalizer first. It may resurrect the coroutine, in which
     case the dealloc is abandoned here and happens on the next drop;
     a resurrected object must be tracked, so the finalizer runs
     tracked. A started coroutine has a context to close; one never
     started still holds its bound call, and warns. With neither (done)
     the finalizer has nothing to do, so the call is skipped. */
  if (coro->ctx || coro->frame) {
    PyObject_GC_Track(self);
    if (PyObject_CallFinalizerFromDealloc(self) < 0)
      goto done;
    PyObject_GC_UnTrack(self);
  }

  Py_CLEAR(coro->ctx);
  coroutine_drop_record(coro);
  Py_CLEAR(coro->name);

  /* A function's coroutine is stored on the function when its slot is
     free: untracked, every field clear, refcount zero, the next call
     revives it. The function's own release frees a stored one, so the
     reference dropped here may free both at once. */
  fn = coro->fn;
  coro->fn = NULL;
  if (fn) {
    if (! KosFunction_DEAD_RECORD(fn)) {
      KosFunction_DEAD_RECORD(fn) = self;
      KOS_TRACE_FL_RETURN("coroutine", 0);
      Py_DECREF(fn);
      goto done;
    }
    KOS_TRACE_FL_RETURN("coroutine", 1);
    Py_DECREF(fn);
  }

  Py_TYPE(self)->tp_free(self);

done:
  Py_TRASHCAN_END;
}


static int coroutine_traverse(
    PyObject *self,
    visitproc visit,
    void *arg) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  Py_VISIT(coro->ctx);
  Py_VISIT(coro->param_refs);
  Py_VISIT(coro->fn);
  if (coro->frame)
    return kos_dynnode_traverse((KosDynNode *) coro->frame, visit, arg);

  return 0;
}


static int coroutine_clear(PyObject *self) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  Py_CLEAR(coro->ctx);
  coroutine_drop_record(coro);
  Py_CLEAR(coro->fn);

  return 0;
}


static PyObject *coroutine_send(PyObject *self, PyObject *value);
static PyObject *coroutine_throw(PyObject *self, PyObject *args);


static PyObject *coroutine_await(PyObject *self) {

  KosCoroutine *coro = (KosCoroutine *) self;

  /* A coroutine suspended under one awaiter, on a Python awaitable or
     at a yield, is that awaiter's to advance: a second await is refused
     here, as CPython refuses one, rather than sending into the first
     awaiter's inner awaitable from another task. A running one,
     forwarding into its awaitable included, is given its iterator as
     CPython gives its own: the step that follows refuses it as
     already executing. */
  if (! coro->in_send &&
      (coro->state == KOS_CORO_WAITING_PY ||
       coro->state == KOS_CORO_YIELDED)) {
    PyErr_SetString(PyExc_RuntimeError,
                    "coroutine is being awaited already");
    return NULL;
  }

  return KosAwaitIter_New(self);
}


/**
   Settle a KosOpResult from driving the evaluator into the coroutine
   protocol's three outcomes, with the coroutine state updated to
   match: 0 for a return with *out the value (owned), 1 for a yield or
   an await with *out the payload (owned), -1 with an exception set and
   *out NULL. The two entry points report these their own way: the
   iterator protocol raises StopIteration for a return, the send slot
   hands the value back as PYGEN_RETURN.
*/
static int coroutine_settle(
    KosCoroutine *coro,
    KosOpResult res,
    PyObject **out) {

  *out = NULL;
  switch (res.kind) {
    case KOS_RES_RETURN:
      coroutine_finish(coro);
      *out = res.val ? res.val : Py_NewRef(Py_None);
      return 0;

    case KOS_RES_RAISE:
    case KOS_RES_FATAL:
      /* PEP 479: a StopIteration escaping the body is not a return;
         its value would otherwise read as the await's result. */
      if (PyErr_ExceptionMatches(PyExc_StopIteration))
        _PyErr_FormatFromCause(PyExc_RuntimeError,
                               "coroutine raised StopIteration");
      coroutine_finish(coro);
      return -1;

    case KOS_RES_YIELD:
      coro->state = KOS_CORO_YIELDED;
      *out = res.val;  /* transfer ownership to caller */
      return 1;

    case KOS_RES_AWAIT:
      if (! res.val) {
        PyErr_SetString(PyExc_RuntimeError,
                        "KOS_RES_AWAIT with NULL payload");
        coroutine_finish(coro);
        return -1;
      }
      /* Driver already stepped the awaitable in push_or_await and set
         ctx->py_await_iter. Just suspend and return the awaitable to
         the event loop. */
      coro->state = KOS_CORO_WAITING_PY;
      *out = res.val;  /* transfer ownership to caller (asyncio) */
      return 1;

    default:
      PyErr_SetString(PyExc_RuntimeError, "unexpected KosOpResult kind");
      coroutine_finish(coro);
      return -1;
  }
}


/**
   Report a settled step on the iterator protocol: the payload for a
   yield or await, a StopIteration raised by kos_raise_stop_iteration
   for a return, NULL with the error set otherwise.
*/
static PyObject *coroutine_report(int settled, PyObject *out) {

  if (settled == 1)
    return out;
  if (settled == 0)
    return kos_raise_stop_iteration(out);
  return NULL;
}


static PyObject *coroutine_result(KosCoroutine *coro, KosOpResult res) {
  PyObject *out;
  return coroutine_report(coroutine_settle(coro, res, &out), out);
}


/**
   The inner Python awaitable raised: clear the await iterator and
   re-enter the evaluator with the pending exception as a throw, so it
   is delivered at the await point and the frame's handler chain runs
   (mirror revive_await's EVAL_RAISE ingress).
*/
static KosOpResult coroutine_drive_await_error(KosCoroutine *coro) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;
  PyErr_Fetch(&typ, &val, &tb);
  PyErr_NormalizeException(&typ, &val, &tb);
  if (val && tb)
    PyException_SetTraceback(val, tb);

  coro->in_send = 1;
  KosContext_PythonAwaitClearIter(coro->ctx);

  coro->state = KOS_CORO_RUNNING;
  KosOpResult res = koskari_eval(coro->ctx, NULL, NULL, typ, val ? val : typ);
  coro->in_send = 0;

  Py_XDECREF(typ);
  Py_XDECREF(val);
  Py_XDECREF(tb);

  return res;
}


static PyObject *coroutine_raise_at_await(KosCoroutine *coro) {
  return coroutine_result(coro, coroutine_drive_await_error(coro));
}


/**
   One step of the coroutine, shared by the send method
   and the send slot: the reuse and re-entry guards, the forward into a
   Python awaitable the coroutine is waiting on, the drive, and the
   settle. Returns coroutine_settle's code with *out as it describes.

   A waiting coroutine forwards through kos_iter_send, so an awaitable
   with a send slot (a generator, a coroutine, a future's iterator)
   completes without building a StopIteration; its return value is the
   send value for the drive that follows.
*/
static int coroutine_step(
    KosCoroutine *coro,
    PyObject *value,
    PyObject **out) {

  *out = NULL;

  /* Re-entrancy guard */
  if (coro->in_send) {
    PyErr_SetString(PyExc_ValueError, "coroutine already executing");
    return -1;
  }

  /* Check state: a completed coroutine is single-shot, like CPython's */
  if (coro->state == KOS_CORO_DONE) {
    PyErr_SetString(PyExc_RuntimeError,
                    "cannot reuse already awaited coroutine");
    return -1;
  }

  /* the first drive from Python builds the context; it takes no value,
     as for a CPython coroutine */
  if (coro->state == KOS_CORO_NEW) {
    if (value && value != Py_None) {
      PyErr_SetString(PyExc_TypeError,
                      "can't send non-None value to a"
                      " just-started coroutine");
      return -1;
    }
    if (coroutine_materialize(coro) < 0)
      return -1;
  }

  /* If suspended on yield, pass value as send_val */
  PyObject *send_val = NULL;
  if (coro->state == KOS_CORO_YIELDED) {
    send_val = (value != NULL) ? value : Py_None;
    Py_INCREF(send_val);
    coro->state = KOS_CORO_RUNNING;
  }

  /* If waiting on Python awaitable, forward to it. The iterator is held
     across the forward, and in_send is set so close, send and throw
     from inside the step are refused: either can otherwise clear the
     context's reference to the iterator while it runs. The guard holds
     through the release of the iterator as well, which can run user
     code; it drops here only when the iterator yields and stays. */
  if (coro->state == KOS_CORO_WAITING_PY) {
    PyObject *await_iter = KosContext_PythonAwaitIter(coro->ctx);
    if (await_iter) {
      PyObject *await_result = NULL;
      PySendResult step;

      Py_INCREF(await_iter);
      coro->in_send = 1;
      /* the awaitable runs on this coroutine's behalf: its context is
         the active one for the step, so a parameterize or Domain block
         the Python code opened under it stays inner to it */
      kos_domain_push_scope(coro->ctx);
      step = kos_iter_send(await_iter, value ? value : Py_None,
                           &await_result);
      kos_domain_pop_scope(coro->ctx);
      Py_DECREF(await_iter);
      if (step == PYGEN_NEXT) {
        coro->in_send = 0;
        *out = await_result;   /* still yielding */
        return 1;
      }
      if (step == PYGEN_ERROR)
        return coroutine_settle(
            coro, coroutine_drive_await_error(coro), out);
      /* PYGEN_RETURN: await_result is the completion, owned, never NULL */
      /* Python awaitable completed: its value is the send value for
         the drive. await_result is uniformly owned; the XDECREF after
         the drive releases it. */
      KosContext_PythonAwaitClearIter(coro->ctx);
      coro->state = KOS_CORO_RUNNING;
      send_val = await_result;
    }
  }

  coro->in_send = 1;
  coro->state = KOS_CORO_RUNNING;

  KosOpResult res = koskari_eval(coro->ctx, NULL, send_val, NULL, NULL);
  Py_XDECREF(send_val);

  coro->in_send = 0;

  SAYF("[coroutine_step] koskari_eval -> kind=%d payload=%R\n",
        (int) res.kind, res.val);

  return coroutine_settle(coro, res, out);
}


static PyObject *coroutine_send(PyObject *self, PyObject *value) {
  PyObject *out;
  return coroutine_report(
      coroutine_step((KosCoroutine *) self, value, &out), out);
}


#if PY_MINOR_VERSION >= 10
/**
   The send slot asyncio's task step uses: the same step, reported as
   a code and a value, so a return never builds a StopIteration.
*/
static PySendResult coroutine_am_send(
    PyObject *self, PyObject *value, PyObject **result) {

  int settled = coroutine_step((KosCoroutine *) self, value, result);
  if (settled == 1)
    return PYGEN_NEXT;
  return settled == 0 ? PYGEN_RETURN : PYGEN_ERROR;
}
#endif


/**
   Drive a throw of the normalized (class, instance) pair into the
   coroutine. Borrows both; the caller releases them.
*/
static PyObject *coroutine_throw_pair(
    KosCoroutine *coro,
    PyObject *typ,
    PyObject *exc) {

  /* Re-entrancy guard, before the WAITING_PY arm below touches the
     stored await iterator: this ends in koskari_eval on the same
     context a drive already holds. */
  if (coro->in_send) {
    PyErr_SetString(PyExc_ValueError, "coroutine already executing");
    return NULL;
  }

  if (coro->state == KOS_CORO_DONE) {
    PyErr_SetString(PyExc_RuntimeError,
                    "cannot reuse already awaited coroutine");
    return NULL;
  }

  /* a throw into an unstarted coroutine is delivered at its start */
  if (coro->state == KOS_CORO_NEW && coroutine_materialize(coro) < 0)
    return NULL;

  /* If yielded, throw will inject exception and run (no special case) */
  /* If waiting on Python awaitable, forward throw; the iterator is held
     and in_send set across it, and through its release, as in
     coroutine_step */
  if (coro->state == KOS_CORO_WAITING_PY) {
    PyObject *await_iter = KosContext_PythonAwaitIter(coro->ctx);
    if (await_iter) {
      PyObject *await_result = NULL;
      PySendResult step;

      Py_INCREF(await_iter);
      coro->in_send = 1;
      kos_domain_push_scope(coro->ctx);
      step = kos_iter_throw(await_iter, exc, &await_result);
      kos_domain_pop_scope(coro->ctx);
      Py_DECREF(await_iter);

      if (step == PYGEN_NEXT) {
        coro->in_send = 0;
        return await_result;
      }

      if (step == PYGEN_RETURN) {
        /* await_result is uniformly owned; PythonResumeSet steals it.
           The send below checks the guard itself, so it drops first. */
        KosContext_PythonAwaitClearIter(coro->ctx);
        coro->state = KOS_CORO_RUNNING;
        KosContext_PythonResumeSet(coro->ctx, await_result);
        coro->in_send = 0;
        return coroutine_send((PyObject *) coro, Py_None);
      } else {
        return coroutine_raise_at_await(coro);
      }
    }
  }

  coro->in_send = 1;
  coro->state = KOS_CORO_RUNNING;
  KosOpResult res = koskari_eval(coro->ctx, NULL, NULL, typ, exc);
  coro->in_send = 0;

  return coroutine_result(coro, res);
}


static PyObject *coroutine_throw(PyObject *self, PyObject *args) {

  PyObject *typ = NULL, *exc = NULL;
  if (KosExc_NormalizeThrowArgs(args, "O|OO:throw", &typ, &exc) < 0)
    return NULL;

  PyObject *result = coroutine_throw_pair((KosCoroutine *) self, typ, exc);
  Py_DECREF(typ);
  Py_DECREF(exc);
  return result;
}


static PyObject *coroutine_close(PyObject *self) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  /* Refused here rather than at the throw below, which this reaches
     only after closing and clearing the stored await iterator. */
  if (coro->in_send) {
    PyErr_SetString(PyExc_ValueError, "coroutine already executing");
    return NULL;
  }

  if (coro->state == KOS_CORO_DONE) {
    Py_RETURN_NONE;
  }

  /* never started: nothing entered, nothing to unwind */
  if (coro->state == KOS_CORO_NEW) {
    coroutine_drop_record(coro);
    coro->state = KOS_CORO_DONE;
    Py_RETURN_NONE;
  }

  /* Close any pending Python awaitable. The iterator is held and
     in_send set across the call and through its release, as in
     coroutine_step: its close and its release can run user code that
     calls back into this coroutine. */
  {
    PyObject *await_iter = KosContext_PythonAwaitIter(coro->ctx);
    if (await_iter) {
      Py_INCREF(await_iter);
      coro->in_send = 1;
      kos_domain_push_scope(coro->ctx);
      kos_iter_close(await_iter);
      kos_domain_pop_scope(coro->ctx);
      Py_DECREF(await_iter);
      KosContext_PythonAwaitClearIter(coro->ctx);
      coro->in_send = 0;
    }
  }

  /* Throw GeneratorExit */
  PyObject *close_args = Py_BuildValue("(O)", PyExc_GeneratorExit);
  if (! close_args)
    return NULL;

  PyObject *result = coroutine_throw(self, close_args);
  Py_DECREF(close_args);

  if (result) {
    Py_DECREF(result);
    PyErr_SetString(PyExc_RuntimeError,
                    "coroutine ignored GeneratorExit");
    return NULL;
  }

  if (PyErr_ExceptionMatches(PyExc_StopIteration) ||
      PyErr_ExceptionMatches(PyExc_GeneratorExit)) {
    PyErr_Clear();
    coroutine_finish(coro);
    Py_RETURN_NONE;
  }

  return NULL;
}


static const char coroutine_demand_msg[] =
    "async suspension is not allowed in coroutine.demand()";


/**
   An awaitable that suspended again after a demand() threw the refusal
   into it: the coroutine is closed, as close() closes it, so its
   cleanup runs and the object is done, as if it had run and failed
   asynchronously. KoskariSyncViolation is raised; an error the close
   raised instead (a cleanup that raised, or one that ignored the
   GeneratorExit) is raised in its place, with the refusal as its
   context.
*/
static void coroutine_demand_close(KosCoroutine *coro) {

  PyObject *closed = coroutine_close((PyObject *) coro);
  PyObject *typ, *val, *tb;
  PyObject *refusal;

  if (closed) {
    Py_DECREF(closed);
    kos_demand_set_sync_violation(coroutine_demand_msg);
    return;
  }

  PyErr_Fetch(&typ, &val, &tb);
  PyErr_NormalizeException(&typ, &val, &tb);
  refusal = kos_demand_new_sync_violation(coroutine_demand_msg);
  if (refusal && val)
    PyException_SetContext(val, refusal);
  else
    Py_XDECREF(refusal);
  PyErr_Restore(typ, val, tb);
}


/**
   The suspension a demand() met on a Python awaitable: the refusal,
   KoskariSyncViolation, is thrown into the coroutine, which forwards
   it into the awaitable it waits on (coroutine_throw_pair), so the
   awaitable learns the wait was refused and may answer. A value it
   returns completes the await and the coroutine runs on; an error it
   raises, the refusal left uncaught included, is raised at the await
   in the coroutine's body. The same awaitable suspending again is
   closed with the coroutine (coroutine_demand_close).

   :return: 0 -- the coroutine returned, its value in *out; 1 -- it
     runs on and is suspended elsewhere; -1 -- PyErr set
*/
static int coroutine_demand_refuse(KosCoroutine *coro, PyObject **out) {

  PyObject *await_iter = KosContext_PythonAwaitIter(coro->ctx);
  PyObject *exc = kos_demand_new_sync_violation(coroutine_demand_msg);
  PyObject *yielded;

  *out = NULL;
  if (! exc)
    return -1;

  /* held to tell this awaitable suspending again from a later one */
  Py_XINCREF(await_iter);
  yielded = coroutine_throw_pair(coro, (PyObject *) Py_TYPE(exc), exc);
  Py_DECREF(exc);

  if (yielded) {
    const int again = coro->state == KOS_CORO_WAITING_PY
        && KosContext_PythonAwaitIter(coro->ctx) == await_iter;

    Py_XDECREF(await_iter);
    Py_DECREF(yielded);
    if (! again)
      return 1;
    coroutine_demand_close(coro);
    return -1;
  }

  Py_XDECREF(await_iter);
  if (! PyErr_ExceptionMatches(PyExc_StopIteration))
    return -1;
  return PyGen_FetchStopIterationValue(out) < 0 ? -1 : 0;
}


/*
   demand() -- run the coroutine to completion on the demand path (no
   asyncio), stepping it directly so the return is taken as a value and
   never built into a StopIteration. A suspension on a Python awaitable
   cannot be served here: the refusal is thrown into it, and the
   coroutine runs on with what it answers (coroutine_demand_refuse).
*/
static PyObject *coroutine_demand(PyObject *self) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  for (;;) {
    PyObject *out;
    int settled = coroutine_step(coro, Py_None, &out);

    if (settled < 0)
      return NULL;
    if (settled == 0) {
      if (! out)
        Py_RETURN_NONE;
      return out;
    }

    Py_DECREF(out);
    while (coro->state == KOS_CORO_WAITING_PY) {
      settled = coroutine_demand_refuse(coro, &out);
      if (settled < 0)
        return NULL;
      if (settled == 0)
        return out;
    }
  }
}


static PyMethodDef coroutine_methods[] = {
  { "send", (PyCFunction) coroutine_send, METH_O,
    "Send a value into the coroutine" },

  { "throw", (PyCFunction) coroutine_throw, METH_VARARGS,
    "Throw an exception into the coroutine" },

  { "close", (PyCFunction) coroutine_close, METH_NOARGS,
    "Close the coroutine" },

  { "demand", (PyCFunction) coroutine_demand, METH_NOARGS,
    "Run coroutine to completion from sync context on the demand path "
    "(no asyncio). A wait on a Python awaitable is refused: "
    "KoskariSyncViolation is thrown into the awaitable, which may "
    "answer with a value." },

  { NULL, NULL, 0, NULL },
};


static PyAsyncMethods coroutine_async_methods = {
  .am_await = coroutine_await,
#if PY_MINOR_VERSION >= 10
  .am_send = coroutine_am_send,
#endif
};


static PyObject *coroutine_repr(PyObject *self) {

  KosCoroutine *const coro = (KosCoroutine *) self;
  const char *state_str;

  switch (coro->state) {
    case KOS_CORO_NEW:
      state_str = "new";
      break;
    case KOS_CORO_RUNNING:
      state_str = "running";
      break;
    case KOS_CORO_WAITING_PY:
      state_str = "waiting";
      break;
    case KOS_CORO_YIELDED:
      state_str = "yielded";
      break;
    case KOS_CORO_DONE:
      state_str = "done";
      break;
    default:
      state_str = "unknown";
  }

  return PyUnicode_FromFormat("<koskari coroutine at %p [%s]>", self, state_str);
}


/**
   __name__: the function's __name__, or the code's name for an
   Expression.
*/
static PyObject *coroutine_get_name(PyObject *self, void *closure) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  (void) closure;

  if (coro->fn)
    return KosFunction_GetName(coro->fn);
  return Py_NewRef(coro->name);
}


/**
   __qualname__: the function's __qualname__, or the code's name for an
   Expression.
*/
static PyObject *coroutine_get_qualname(PyObject *self, void *closure) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  (void) closure;

  if (coro->fn)
    return KosFunction_GetQualname(coro->fn);
  return Py_NewRef(coro->name);
}


static PyGetSetDef coroutine_getsets[] = {
  { "__name__", (getter) coroutine_get_name, NULL, NULL, NULL },
  { "__qualname__", (getter) coroutine_get_qualname, NULL, NULL, NULL },
  { NULL, },
};


/**
   The await suite's kind. A coroutine not yet started is taken: its
   prepared frame replaces the await frame, as a tail call's does, and
   its return is delivered where the await's value would; the await
   frame was pushed uncounted, so the room for the program is checked
   here, at the frame's own depth, and a refusal releases the taken
   frame to its function's cache with the coroutine finished, as
   CPython's is when its first step cannot enter. The object is done
   from the take. A coroutine already started -- suspended under
   whoever stepped it, running, or done -- is awaited through its
   Python protocol, which refuses it: a suspended one with "coroutine
   is being awaited already", as CPython refuses a second awaiter, a
   running one with ValueError "coroutine already executing", as
   CPython refuses a running one, a done one as reused.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult coroutine_await_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosDynFrame *frame;

  /* a failed delivery, a signal taken by the poll ahead of the hop
     having dropped the staged awaitable: nothing to take, decline */
  if (! value)
    return EVAL_RAISE();

  if (KosCoroutine_TakeFresh(value, &frame)) {
    Py_DECREF(value);
    if (unlikely(kos_eval_check_frame_room(ctx, KosContext_FRAME(ctx), 0)
                 < 0)) {
      kos_dynframe_free(frame);
      RESULT_RAISE();
    }
    kos_dyn_swap_frame_for_tail(ctx, frame);
    RESULT_NEXT_POLL(ctx);
  }

  TAILCALL(kos_await_python, ctx, state, value);
}

KOS_RESUME_KIND_AS_IS(coroutine_await_kind, "await coroutine",
                      coroutine_await_resume, NULL, NULL);


KosEvaluatedTypeObject KosCoroutineType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.Coroutine",
    .tp_basicsize = sizeof(KosCoroutine),
    .tp_itemsize = 0,
    .tp_dealloc = coroutine_dealloc,
    .tp_finalize = coroutine_finalize,
    .tp_repr = coroutine_repr,
    .tp_as_async = &coroutine_async_methods,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    .tp_doc = "Koskari coroutine wrapper",
    .tp_traverse = coroutine_traverse,
    .tp_clear = coroutine_clear,
    .tp_methods = coroutine_methods,
    .tp_getset = coroutine_getsets,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_await = {
    .ka_install = &coroutine_await_kind,
    .ka_implicit_plain = 0,
  },
};


int KosCoroutine_TakeFresh(PyObject *self, KosDynFrame **frame) {

  KosCoroutine *const coro = (KosCoroutine *) self;

  if (coro->state != KOS_CORO_NEW || coro->in_send)
    return 0;

  /* the bound call itself: the frame moves to the caller, the
     snapshot is dropped -- the grafted frame runs under the awaiter's
     dynamic state */
  if (! coro->frame)
    return 0;
  *frame = coro->frame;
  coro->frame = NULL;
  Py_CLEAR(coro->param_refs);
  coro->state = KOS_CORO_DONE;
  return 1;
}


/* === KosAwaitIter: the iterator an __await__ returns === */


/**
   What a Python awaiter steps: the iterator a coroutine's and a
   defer's __await__ return. It holds its awaitable and carries
   nothing else: a step is a send into the awaitable, through its send
   slot where the version has one, and throw and close are the
   awaitable's methods of those names. The awaitable is the one that
   knows its state, so every refusal is its own. With the iterator a
   separate object, the awaitable has no next slot and is no iterator
   to anything that asks.
*/
typedef struct {
  PyObject_HEAD
  PyObject *awaitable;
} KosAwaitIter;


static PyTypeObject KosAwaitIterType;


PyObject *KosAwaitIter_New(PyObject *awaitable) {

  KosAwaitIter *self = PyObject_GC_New(KosAwaitIter, &KosAwaitIterType);

  if (! self)
    return NULL;
  self->awaitable = Py_NewRef(awaitable);
  PyObject_GC_Track((PyObject *) self);
  return (PyObject *) self;
}


static void await_iter_dealloc(PyObject *self) {

  PyObject_GC_UnTrack(self);
  Py_CLEAR(((KosAwaitIter *) self)->awaitable);
  PyObject_GC_Del(self);
}


static int await_iter_traverse(PyObject *self, visitproc visit, void *arg) {
  Py_VISIT(((KosAwaitIter *) self)->awaitable);
  return 0;
}


static int await_iter_clear(PyObject *self) {
  Py_CLEAR(((KosAwaitIter *) self)->awaitable);
  return 0;
}


/* One send into the awaitable, reported as an iterator reports it: a
   yield is the result, a return raises StopIteration carrying it. */
static PyObject *await_iter_send(PyObject *self, PyObject *value) {

  PyObject *awaitable = ((KosAwaitIter *) self)->awaitable;
  PyObject *result = NULL;

  if (! awaitable) {
    PyErr_SetNone(PyExc_StopIteration);
    return NULL;
  }

  switch (kos_iter_send(awaitable, value, &result)) {
    case PYGEN_NEXT:
      return result;
    case PYGEN_RETURN:
      return kos_raise_stop_iteration(result);
    default:
      return NULL;
  }
}


static PyObject *await_iter_iternext(PyObject *self) {

  return await_iter_send(self, Py_None);
}


#if PY_MINOR_VERSION >= 10
static PySendResult await_iter_am_send(
    PyObject *self,
    PyObject *value,
    PyObject **result) {

  PyObject *awaitable = ((KosAwaitIter *) self)->awaitable;

  if (! awaitable) {
    *result = Py_NewRef(Py_None);
    return PYGEN_RETURN;
  }
  return kos_iter_send(awaitable, value, result);
}
#endif


static PyObject *await_iter_throw(PyObject *self, PyObject *args) {

  PyObject *awaitable = ((KosAwaitIter *) self)->awaitable;
  PyObject *meth, *result;

  if (! awaitable) {
    PyErr_SetNone(PyExc_StopIteration);
    return NULL;
  }

  meth = PyObject_GetAttrString(awaitable, "throw");
  if (! meth)
    return NULL;
  result = PyObject_Call(meth, args, NULL);
  Py_DECREF(meth);
  return result;
}


static PyObject *await_iter_close(PyObject *self, PyObject *ignored) {

  PyObject *awaitable = ((KosAwaitIter *) self)->awaitable;

  (void) ignored;

  if (! awaitable)
    Py_RETURN_NONE;
  return PyObject_CallMethodNoArgs(awaitable, coro_str_close);
}


static PyMethodDef await_iter_methods[] = {
  { "send", (PyCFunction) await_iter_send, METH_O,
    "Send a value into the awaitable" },

  { "throw", (PyCFunction) await_iter_throw, METH_VARARGS,
    "Throw an exception into the awaitable" },

  { "close", (PyCFunction) await_iter_close, METH_NOARGS,
    "Close the awaitable" },

  { NULL, NULL, 0, NULL },
};


static PyAsyncMethods await_iter_async_methods = {
#if PY_MINOR_VERSION >= 10
  .am_send = await_iter_am_send,
#else
  0
#endif
};


static PyTypeObject KosAwaitIterType = {
  PyVarObject_HEAD_INIT(NULL, 0)

  .tp_name = "koskari.lib.await_iterator",
  .tp_basicsize = sizeof(KosAwaitIter),
  .tp_itemsize = 0,
  .tp_dealloc = await_iter_dealloc,
  .tp_as_async = &await_iter_async_methods,
  .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
  .tp_doc = "The iterator a Koskari awaitable's __await__ returns",
  .tp_traverse = await_iter_traverse,
  .tp_clear = await_iter_clear,
  .tp_iter = PyObject_SelfIter,
  .tp_iternext = await_iter_iternext,
  .tp_methods = await_iter_methods,
};


/* === Unit lifecycle === */


int koskari_coro_init(PyObject *mod) {

  PyObject *dict = PyModule_GetDict(mod);
  if (! dict)
    return -1;

  STR_CONST(coro_str_close, "close");

  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosCoroutineType))
      || PyType_Ready(&KosAwaitIterType))
    return -1;

  if (PyDict_SetItemString(dict, "Coroutine",
                           (PyObject *) KOS_EVALUATED_PYTYPE(KosCoroutineType)))
    return -1;

  return 0;
}


int koskari_coro_clear(PyObject *mod) {

  Py_CLEAR(coro_str_close);

  (void) mod;
  return 0;
}


// The end.
