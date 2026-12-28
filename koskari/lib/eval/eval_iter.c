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
  koskari/lib/eval/eval_iter.c

  Python iteration from the evaluator: iterator acquire and close over
  both protocols, result classification, the OBJECT_NEXT / ITER_NEXT
  next paths, and the globals namespace lookup. Included into eval.c as
  a segment (see the eval/ includes there).

  :author: Christopher O'Brien <obriencj@preoccupied.net>
  :license: GNU General Public License v3
*/


/* === Python iter next (OBJECT_NEXT / ITER_NEXT opcodes) === */


/* defined later in eval.c; the deliver helper stores by name through it */
static int frame_ns_store(KosContext *ctx, PyObject *name, PyObject *val);


/**
   Report an error a close raised: there is no frame to propagate into,
   so it goes to sys.unraisablehook as a finalizer's error does. No-op
   when nothing is raised.
*/
static void iter_close_report(PyObject *iter) {

  if (PyErr_Occurred())
    PyErr_WriteUnraisable(iter);
}


/**
   Close what cannot be awaited, best-effort and exception-fenced: a
   provider through its suite's ki_close, anything else through its
   close() when it has one -- a sync iterator or generator, and a
   pending await, a native coroutine included. A missing close method
   is ignored; an error the close raises is reported as unraisable.
   Any pending exception is preserved. An async iterator's aclose is
   not this function's: a close that can be awaited is made by the
   delegation that holds the iterator.
*/
void kos_iter_close(PyObject *iter) {

  PyObject *ftyp, *fval, *ftb;
  KosIterSlots *islots;

  if (! iter)
    return;

  PyErr_Fetch(&ftyp, &fval, &ftb);

  if (KosIter_CheckSlots(iter, &islots))
    (void) islots->ki_close(iter);
  else
    (void) kos_iter_close_or_raise(iter);
  iter_close_report(iter);

  PyErr_Restore(ftyp, fval, ftb);
}


/* The error of a close whose iterator yielded, or tried to suspend, in
   place of ending. */
static void iter_raise_ignored_exit(PyObject *iter) {
  PyErr_Format(PyExc_RuntimeError, "%s ignored GeneratorExit",
               kos_gen_kind_name(iter));
}


/**
   Replace the refusal of a suspension, set and uncaught out of a close
   with no caller, by the error that close owes: the body met its
   GeneratorExit by trying to suspend. The refusal becomes the error's
   context.
*/
static void close_drive_ignored_exit(PyObject *closed) {

  PyObject *rtyp, *rval, *rtb;
  PyObject *typ, *val, *tb;

  PyErr_Fetch(&rtyp, &rval, &rtb);
  PyErr_NormalizeException(&rtyp, &rval, &rtb);
  if (rval && rtb)
    PyException_SetTraceback(rval, rtb);

  iter_raise_ignored_exit(closed);
  PyErr_Fetch(&typ, &val, &tb);
  PyErr_NormalizeException(&typ, &val, &tb);
  if (val && rval)
    PyException_SetContext(val, rval);  /* steals rval */
  else
    Py_XDECREF(rval);
  Py_XDECREF(rtyp);
  Py_XDECREF(rtb);
  PyErr_Restore(typ, val, tb);
}


/**
   Close the chain on ctx with GeneratorExit for a close with no caller
   to raise into, holding the error the close owes for the caller to
   report or raise once the chain is freed (see eval.h)
*/
int kos_close_drive(
    KosContext *ctx,
    PyObject *closed,
    PyObject **typ,
    PyObject **val,
    PyObject **tb) {

  PyObject *pending = KosContext_PY_AWAIT_ITER(ctx);
  PyObject *exc;
  KosOpResult res;
  int left = 0;

  *typ = NULL;
  *val = NULL;
  *tb = NULL;

  /* a context the collector cleared lost its chain without the
     cleanup; the throw cannot be made, and that is what is owed */
  if (KosContext_FLAGS(ctx) & KOS_CTX_CLEARED) {
    PyErr_SetString(PyExc_RuntimeError,
                    "close of a generator whose context was cleared");
    PyErr_Fetch(typ, val, tb);
    return 1;
  }

  if (pending) {
    Py_INCREF(pending);
    kos_iter_close(pending);
    Py_DECREF(pending);
    Py_CLEAR(KosContext_PY_AWAIT_ITER(ctx));
  }

  exc = PyObject_CallNoArgs(PyExc_GeneratorExit);
  if (! exc) {
    PyErr_Fetch(typ, val, tb);
    return 1;
  }

  /* A close with no caller cannot suspend, and says so as every such
     boundary does: each frame on the chain is marked, as the unwind
     surfaces them in turn, and a generator installed under the close
     inherits the mark. An await is then refused where it is made and
     the refusal unwinds, so the cleanup outside it runs. */
  {
    KosDynNode *node;

    for (node = KosContext_DYN_TOP(ctx); node; node = KosDynNode_PARENT(node))
      if (KosDynNode_IS_FRAME(node))
        KosDynFrame_FLAGS((KosDynFrame *) node) |=
            KOS_FRAME_DEMAND_INHERITED;
  }

  res = koskari_eval(ctx, NULL, NULL, PyExc_GeneratorExit, exc);
  Py_DECREF(exc);
  Py_XDECREF(res.val);

  switch (res.kind) {
    case KOS_RES_RETURN:
      break;

    case KOS_RES_YIELD:
      /* a yield under the close: cannot honor */
      iter_raise_ignored_exit(closed);
      left = 1;
      break;

    default:
      /* GeneratorExit or StopIteration coming back is the close
         completing; a refused suspension nothing caught is the close
         ignored; anything else is what the cleanup raised */
      if (PyErr_ExceptionMatches(PyExc_GeneratorExit)
          || PyErr_ExceptionMatches(PyExc_StopIteration)
          || PyErr_ExceptionMatches(PyExc_StopAsyncIteration))
        PyErr_Clear();
      else if (kos_demand_sync_violation_set())
        close_drive_ignored_exit(closed);
      break;
  }

  PyErr_Fetch(typ, val, tb);
  return left;
}


/**
   Report a close error held by kos_close_drive against obj; no-op when
   nothing is held
*/
void kos_close_report(
    PyObject *obj,
    PyObject *typ,
    PyObject *val,
    PyObject *tb) {

  if (! typ)
    return;

  PyErr_Restore(typ, val, tb);
  KOS_UNRAISABLE_CLOSING(obj);
}


int kos_iter_close_outcome(const KosIterRequest *req, PyObject *value) {

  if (req->islots)
    kos_iter_finish(req->iter, req->islots, 1);

  if (value) {
    Py_DECREF(value);
    if (req->kind != KOS_IREQ_KIND_PROVIDER)
      return 0;
    iter_raise_ignored_exit(req->iter);
    return -1;
  }

  /* a provider's close is a generator's: done on the GeneratorExit
     come back, or on the provider returning while closing; a close
     method's failure is its own */
  if (req->kind == KOS_IREQ_KIND_PROVIDER
      && (PyErr_ExceptionMatches(PyExc_GeneratorExit)
          || PyErr_ExceptionMatches(PyExc_StopIteration))) {
    PyErr_Clear();
    return 0;
  }
  return -1;
}


/**
   Classify a produced result under ambient async: a non-awaitable, a
   type whose await suite marks it plain at an implicit site (a
   Defer), or a future/task handle is a completed value; anything else
   awaitable must be awaited before use.
*/
int KosEval_ResultIsValue(PyObject *result) {

  PyTypeObject *typ = Py_TYPE(result);
  KosAwaitSlots *slots;

  if (! typ->tp_as_async || ! typ->tp_as_async->am_await)
    return 1;
  if (KosAwait_CheckSlots(result, &slots) && slots->ka_implicit_plain)
    return 1;
  return KosEval_IsFuture(result);
}

/* === The fetch: one next element, keyed by the iterator's kind ===

   Every site that asks an iterator for its next element asks through
   kos_iter_fetch with the iterator's kind (classified by
   kos_dyn_iter_request_set_iter or kos_iter_request_set_next): the
   for-each step reads the kind its region set once, the next
   request and a provider's in-step fetch classify on the way in. The
   sync arm calls tp_iternext through the type, as CPython's FOR_ITER
   does, and consults the error state only on a NULL result; a
   StopIteration there is exhaustion. A provider steps through its
   suite, a python async iterator through the eager __anext__ step,
   and a class whose method is a Koskari callable through a call in
   the running evaluator. The fetch records nothing: a step that
   defers leaves the caller's own record holding the iterator, and
   the resume that takes the delivery finishes it. */


/* The cold end of kos_iter_next_sync (evaluated.h): a sync step
   returned NULL. */
KOS_NOINLINE KosIterRequestStatus kos_iter_next_sync_ended(int had_next) {

  if (PyErr_Occurred()) {
    if (! PyErr_ExceptionMatches(PyExc_StopIteration))
      return KOS_IREQ_ERROR;
    PyErr_Clear();
  } else if (unlikely(! had_next)) {
    PyErr_SetString(PyExc_TypeError, "not an iterator");
    return KOS_IREQ_ERROR;
  }
  return KOS_IREQ_EXHAUSTED;
}


/* defined below */
static KosIterRequestStatus iter_python_sync_result(
    PyObject *res,
    PyObject **out);


/* The cold end of iter_next_sync for a step whose end keeps its
   payload: a StopIteration's value goes to *out. */
static KOS_NOINLINE KosIterRequestStatus iter_next_sync_ended_kept(
    int had_next,
    PyObject **out) {

  if (PyErr_Occurred())
    return iter_python_sync_result(NULL, out);
  return kos_iter_next_sync_ended(had_next);
}


/**
   kos_iter_next_sync for a fetch that takes keep: with it set the end
   is EXHAUSTED with *out the StopIteration's value, a new ref, for a
   request whose end raises at its caller. A loop passes 0 and gets
   no payload to release.
*/
KOS_OP_INLINE KosIterRequestStatus iter_next_sync(
    PyObject *iter,
    int keep,
    PyObject **out) {

  iternextfunc next = Py_TYPE(iter)->tp_iternext;

  *out = likely(next) ? next(iter) : NULL;
  if (likely(*out))
    return KOS_IREQ_DELIVERED;
  if (keep)
    return iter_next_sync_ended_kept(next != NULL, out);
  return kos_iter_next_sync_ended(next != NULL);
}


/**
   One awaitable of a python async iterator's step -- what __anext__,
   asend, athrow or aclose returned -- stepped once, eagerly. A
   completion is DELIVERED with *out its result; a suspension is EXIT
   with *out the value to suspend on, the result arriving at revive; a
   StopAsyncIteration is exhaustion. awaitable is consumed.
*/
static KosIterRequestStatus iter_step_awaitable(
    KosContext *ctx,
    PyObject *awaitable,
    PyObject **out) {

  PyObject *result, *yielded = NULL;
  int suspended = 0;

  result = KosContext_EagerStepAwaitable(ctx, awaitable, &suspended, &yielded);
  Py_DECREF(awaitable);

  if (suspended && yielded) {
    KosContext_MarkSuspendedNotRunning(ctx);
    *out = yielded;
    return KOS_IREQ_EXIT;
  }
  if (result) {
    *out = result;
    return KOS_IREQ_DELIVERED;
  }
  if (PyErr_ExceptionMatches(PyExc_StopAsyncIteration)) {
    PyErr_Clear();
    return KOS_IREQ_EXHAUSTED;
  }
  return KOS_IREQ_ERROR;
}


/* The async arm: __anext__'s awaitable stepped once, eagerly. A
   completion is the element; a suspension is EXIT with *out the
   awaitable to suspend on, the element arriving at revive; a
   StopAsyncIteration, synchronous or from the step, is exhaustion. */
static KosIterRequestStatus iter_fetch_async(
    KosContext *ctx,
    PyObject *iter,
    int keep,
    PyObject **out) {

  PyObject *awaitable = get_await_next(iter);

  if (! awaitable) {
    /* No error: the type lost its __anext__ since it was classified;
       take the sync step, which raises for an iterator with neither. */
    if (! PyErr_Occurred())
      return iter_next_sync(iter, keep, out);
    if (PyErr_ExceptionMatches(PyExc_StopAsyncIteration)) {
      PyErr_Clear();
      return KOS_IREQ_EXHAUSTED;
    }
    return KOS_IREQ_ERROR;
  }

  return iter_step_awaitable(ctx, awaitable, out);
}


/* === A Koskari method of an iterator, called in the running evaluator ===

   A class written in Koskari steps through methods that are Koskari
   callables: __next__ and __anext__ found on the type, and
   send, throw, close and their async twins found by name. The fetch
   and the verbs call one in the running evaluator with no frame of
   their own between: the method's frame is installed over the frame
   that asked, and what the method returns is delivered, as it is, to
   the resume that frame sets once the call is installed. Every kind
   set there takes its delivery as data, so an element is a value and
   never awaited. A method wrapped in Demand takes its demand state
   from the Demand's own call, which marks the frames it installs
   KOS_FRAME_DEMAND, so the sync methods refuse a suspension for a
   Koskari caller as they do for a Python one; any other method runs
   under the demand state of its caller. */


/* The exception that ends a step of the async protocol, or of the
   sync one. */
static inline PyObject *iter_step_end(int is_async) {
  return is_async ? PyExc_StopAsyncIteration : PyExc_StopIteration;
}


/**
   What a failure is to the step it ends, the error pending: a
   method's failure in hand, or a failure delivered to the frame that
   asked. EXHAUSTED when it is end, the step's end exception, with
   *out a StopIteration's value; ERROR for any other, and for every
   failure when end is NULL.
*/
static KOS_NOINLINE KosIterRequestStatus iter_method_failed(
    PyObject *end,
    PyObject **out) {

  if (! end || ! PyErr_ExceptionMatches(end))
    return KOS_IREQ_ERROR;
  if (end == PyExc_StopIteration)
    return PyGen_FetchStopIterationValue(out) < 0
        ? KOS_IREQ_ERROR : KOS_IREQ_EXHAUSTED;
  PyErr_Clear();
  return KOS_IREQ_EXHAUSTED;
}


/**
   Call meth, a KosCallable, as a method of iter with arg, or with
   nothing when arg is NULL, in the running evaluator. binds says
   whether iter is passed as the receiver. end is the exception that
   ends the step the call makes, or NULL for a call that is no step.
   The answer is the fetch's: CONTINUES with the call installed, its
   result or its failure reaching the resume the caller sets on its
   own frame; DELIVERED with *out a result in hand; EXIT with *out
   what the result suspended on. A call that fails in hand, nothing
   installed, is answered as iter_method_failed reads it. meth and
   iter are borrowed.
*/
static KosIterRequestStatus iter_method_call(
    KosContext *ctx,
    PyObject *meth,
    int binds,
    PyObject *iter,
    PyObject *arg,
    PyObject *end,
    PyObject **out) {

  KosDynFrame *caller = KosContext_FRAME(ctx);
  PyObject *argv[2];
  Py_ssize_t nargs = 0;
  KosOpResult r;

  if (binds)
    argv[nargs++] = iter;
  if (arg)
    argv[nargs++] = arg;

  *out = NULL;
  Py_INCREF(meth);
  r = KosContext_Call(ctx, meth, argv, nargs, NULL, 0, NULL, NULL);
  Py_DECREF(meth);

  switch (r.kind) {
    case KOS_RES_RETURN:
      *out = r.val;
      return KOS_IREQ_DELIVERED;

    case KOS_RES_AWAIT:
      *out = r.val;
      return KOS_IREQ_EXIT;

    case KOS_RES_RESUME:
      (void) KosContext_StageResume(ctx, r.val);
      return KOS_IREQ_CONTINUES;

    case KOS_RES_RAISE:
    case KOS_RES_FATAL:
      if (KosContext_FRAME(ctx) != caller)
        return KOS_IREQ_CONTINUES;
      return iter_method_failed(end, out);

    default:
      return KOS_IREQ_CONTINUES;
  }
}


/**
   Does a step of req, made from frame, take the sync method? A sync
   kind always does. An async kind does under demand when the iterator
   is a sync one too: a caller that cannot suspend prefers the method
   that will not ask it to. The demand test is kos_eval_in_demand's,
   read off the context and the frame that made the step.
*/
static inline int iter_request_steps_sync_at(
    KosContext *ctx,
    KosDynFrame *frame,
    const KosIterRequest *req) {

  if (! KOS_IREQ_KIND_IS_ASYNC(req->kind))
    return 1;
  return unlikely((KosContext_FLAGS(ctx) & KOS_CTX_DEMAND)
                  || (frame
                      && (KosDynFrame_FLAGS(frame) & KOS_FRAME_DEMAND_ANY)))
      && PyIter_Check(req->iter);
}


/* iter_request_steps_sync_at for a step made from the current frame. */
static inline int iter_request_steps_sync(
    KosContext *ctx,
    const KosIterRequest *req) {

  return iter_request_steps_sync_at(ctx, KosContext_FRAME(ctx), req);
}


PyObject *kos_iter_request_end(KosContext *ctx, const KosIterRequest *req) {
  return iter_request_steps_sync(ctx, req)
      ? PyExc_StopIteration : PyExc_StopAsyncIteration;
}


int kos_iter_request_ended(const KosIterRequest *req) {

  if (! KOS_IREQ_KIND_IS_ASYNC(req->kind))
    return PyErr_ExceptionMatches(PyExc_StopIteration);
  if (PyErr_ExceptionMatches(PyExc_StopAsyncIteration))
    return 1;
  return PyIter_Check(req->iter)
      && PyErr_ExceptionMatches(PyExc_StopIteration);
}


/**
   Did a fetch of req made from frame, which answered status, take the
   async protocol? Asked only of a step that did not deliver in hand,
   where the protocol decides which resume takes the answer and which
   end exhaustion raises; a delivered element needs neither.
*/
static inline int iter_request_stepped_async(
    KosContext *ctx,
    KosDynFrame *frame,
    const KosIterRequest *req,
    KosIterRequestStatus status) {

  return status != KOS_IREQ_DELIVERED
      && ! iter_request_steps_sync_at(ctx, frame, req);
}


/* defined below */
static KosIterRequestStatus iter_method_call_owned(
    KosContext *ctx,
    PyObject *meth,
    int binds,
    PyObject *iter,
    PyObject *arg,
    PyObject *end,
    PyObject **out);


/* The sync step of an iterator classified as async, taken under
   demand: the Koskari __next__ its type holds, bound to the iterator,
   or the slot. */
static KOS_NOINLINE KosIterRequestStatus iter_fetch_sync_preferred(
    KosContext *ctx,
    PyObject *iter,
    int keep,
    PyObject **out) {

  if (Py_TYPE(iter)->tp_flags & Py_TPFLAGS_HEAPTYPE) {
    PyObject *meth = kos_instance_iter_target(iter, KOS_INSTANCE_NEXT);

    if (meth) {
      PyObject *bound;
      int binds = bind_special_method(iter, meth, &bound);

      if (binds < 0)
        return iter_method_failed(PyExc_StopIteration, out);
      return iter_method_call_owned(
          ctx, bound, binds, iter, NULL, PyExc_StopIteration, out);
    }
  }
  return iter_next_sync(iter, keep, out);
}


/* defined in eval/eval_cache.c, included after this file */
static int is_plain_instance_method(PyObject *descr);
static int method_guard_ok(PyTypeObject *tp, KosCacheSlot *slot);
static int method_slot_keep(
    KosCacheSlot *slot,
    PyTypeObject *tp,
    uint64_t ver,
    KosMethodMode mode,
    PyObject *descr,
    uint8_t misses);


/**
   Does a site's method slot hold what it remembered for iter's type
   at the type's current version? The guard of every iteration site
   that remembers how its receiver is stepped.
*/
KOS_OP_INLINE int kos_iter_site_guard_ok(KosCacheSlot *slot, PyObject *iter) {

  return slot->kind == KOS_CACHE_METHOD
      && slot->u.method.mode != KOS_METHOD_MEGAMORPHIC
      && method_guard_ok(Py_TYPE(iter), slot);
}


/* What meth, the method a slot is to keep, is known to be. */
static uint8_t kos_method_call(PyObject *meth) {

  if (KosDemand_GetFunction(meth))
    return KOS_METHOD_CALL_DEMAND;
  if (! KosCallable_Check(meth) && ! KosInstanceCall_Check(meth))
    return KOS_METHOD_CALL_PYTHON;

  return KOS_METHOD_CALL_ANY;
}


/* Keep meth, the method a step of tp calls, or NULL, in a site's
   method slot, with how to call it. A method bound through its own
   __get__ is bound again at every step, so it is not kept; nor is one
   whose type can change, since tp's version does not move when the
   type of a method gains a __get__. */
static int iter_site_keep(
    KosCacheSlot *slot,
    PyTypeObject *tp,
    uint64_t ver,
    PyObject *meth) {

  if (meth
      && (! kos_type_is_immutable(Py_TYPE(meth))
          || (Py_TYPE(meth)->tp_descr_get
              && ! is_plain_instance_method(meth))))
    return 0;

  if (! method_slot_keep(
      slot, tp, ver, KOS_METHOD_DIRECT_OBJECT_GUARDED, meth, 0))
    return 0;
  if (meth)
    slot->u.method.call = kos_method_call(meth);

  return 1;
}


/* Install fn, a Koskari function a demand wraps, as a step of iter:
   what the demand's own install does, with nothing left to classify. */
static KosIterRequestStatus iter_function_call(
    KosContext *ctx,
    PyObject *fn,
    PyObject *iter,
    PyObject *end,
    PyObject **out) {

  KosOpResult r;

  Py_INCREF(fn);
  r = KosFunction_InstallCall(ctx, fn, 1, &iter, 1, NULL, 0);
  switch (r.kind) {
    case KOS_RES_NORMAL:
    case KOS_RES_POLL:
      KosDynFrame_FLAGS(KosContext_FRAME(ctx)) |= KOS_FRAME_DEMAND;
      return KOS_IREQ_CONTINUES;

    case KOS_RES_RETURN:
      *out = r.val;
      return KOS_IREQ_DELIVERED;

    default:
      return iter_method_failed(end, out);
  }
}


/* The instance kinds: the Koskari __next__ or __anext__, bound to the
   iterator (bind_special_method) and called in the running
   evaluator. A site with a method slot remembers the method for the
   iterator's type (iter_site_keep) and skips the lookup while the
   type is unchanged. A type that lost the method since it was
   classified is stepped through its slot. A method looked up is held
   across the site's refill: dropping the slot's old entry can run a
   finalizer that removes the method from its class. */
static KOS_NOINLINE KosIterRequestStatus iter_fetch_instance(
    KosContext *ctx,
    PyObject *iter,
    int is_async,
    KosCacheSlot *slot,
    int keep,
    PyObject **out) {

  uint64_t ver = 0;
  int binds;
  PyObject *meth;

  if (slot && kos_iter_site_guard_ok(slot, iter)
      && slot->u.method.resolved) {
    meth = slot->u.method.resolved;
    if (slot->u.method.call == KOS_METHOD_CALL_DEMAND) {
      /* read again: a demand can be initialized over another callable */
      PyObject *fn = KosDemand_GetFunction(meth);

      if (likely(fn))
        return iter_function_call(ctx, fn, iter, iter_step_end(is_async),
                                  out);
    }
    binds = is_plain_instance_method(meth);
    return iter_method_call(ctx, meth, binds, iter, NULL,
                            iter_step_end(is_async), out);
  }

  if (slot)
    ver = kos_type_version_assign(Py_TYPE(iter));
  meth = kos_instance_iter_target(
      iter, is_async ? KOS_INSTANCE_ANEXT : KOS_INSTANCE_NEXT);

  if (meth) {
    PyObject *bound;

    Py_INCREF(meth);
    if (slot)
      (void) iter_site_keep(slot, Py_TYPE(iter), ver, meth);
    binds = bind_special_method(iter, meth, &bound);
    Py_DECREF(meth);

    if (binds < 0)
      return iter_method_failed(iter_step_end(is_async), out);
    return iter_method_call_owned(ctx, bound, binds, iter, NULL,
                                  iter_step_end(is_async), out);
  }
  if (is_async)
    return iter_fetch_async(ctx, iter, keep, out);
  return iter_next_sync(iter, keep, out);
}


/* The fetch for every kind but a python sync iterator and a provider,
   out of line so those two keep the fetch to themselves: the async
   protocol, the instance kinds, and an object that is no iterator. */
static KOS_NOINLINE KosIterRequestStatus iter_fetch_other(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    int keep,
    PyObject **out) {

  switch (req->kind) {
    case KOS_IREQ_KIND_PY_ASYNC:
      if (unlikely(iter_request_steps_sync(ctx, req)))
        return iter_fetch_sync_preferred(ctx, req->iter, keep, out);
      return iter_fetch_async(ctx, req->iter, keep, out);

    case KOS_IREQ_KIND_INSTANCE_ASYNC:
      if (unlikely(iter_request_steps_sync(ctx, req)))
        return iter_fetch_sync_preferred(ctx, req->iter, keep, out);
      return iter_fetch_instance(ctx, req->iter, 1, slot, keep, out);

    case KOS_IREQ_KIND_INSTANCE_SYNC:
      return iter_fetch_instance(ctx, req->iter, 0, slot, keep, out);

    default:
      PyErr_SetString(PyExc_TypeError, "not an iterator");
      return KOS_IREQ_ERROR;
  }
}


/**
   The next element of the iterator req holds, by its kind, for a
   site that remembers a class's Koskari method between steps in a
   method slot: slot when the caller has it in hand, else the first
   slot of the instruction site, read only on the arm that uses it;
   both NULL for a caller with no site. keep is set by a request
   whose end raises at its caller: a python sync step's StopIteration
   then ends EXHAUSTED with *out its value, a new ref. A loop passes
   0 and gets no payload.
   *out is NULL on entry's behalf and set as KosIterRequestStatus says.
*/
KOS_OP_INLINE KosIterRequestStatus kos_iter_fetch_at(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    const KosOp *site,
    int keep,
    PyObject **out) {

  *out = NULL;

#if KOS_EVAL_SAFETYNET
  /* the provider case calls through the suite; the python cases read
     the iterator's type */
  if (unlikely(req->kind == KOS_IREQ_KIND_PROVIDER
               ? ! req->islots
               : (KOS_IREQ_KIND_HAS_METHODS(req->kind) && ! req->iter))) {
    PyErr_SetString(PyExc_SystemError,
                    "iteration request kind does not match its iterator");
    return KOS_IREQ_ERROR;
  }
#endif

  switch (req->kind) {
    case KOS_IREQ_KIND_PY_SYNC:
      return iter_next_sync(req->iter, keep, out);

    case KOS_IREQ_KIND_PROVIDER:
      /* one step through the suite; the end's payload is dropped,
         since a fetch has no use for it */
      switch (kos_iter_step_provider(ctx, req->iter, req->islots,
                                     req->send, out)) {
        case KOS_ITER_VALUE:
          return KOS_IREQ_DELIVERED;
        case KOS_ITER_EXHAUSTED:
          Py_CLEAR(*out);
          return KOS_IREQ_EXHAUSTED;
        case KOS_ITER_INSTALLED:
        case KOS_ITER_INSTALLED_VALUE:
          return KOS_IREQ_CONTINUES;
        case KOS_ITER_ERROR:
        default:
          return KOS_IREQ_ERROR;
      }

    default:
      return iter_fetch_other(
          ctx, req, (slot || ! site) ? slot : KosOp_SLOT(site), keep, out);
  }
}


/** kos_iter_fetch_at for a caller with no site of its own. */
KOS_OP_INLINE KosIterRequestStatus kos_iter_fetch(
    KosContext *ctx,
    const KosIterRequest *req,
    int keep,
    PyObject **out) {

  return kos_iter_fetch_at(ctx, req, NULL, NULL, keep, out);
}


/* === Send, throw and close into a python iterator ===

   A provider takes a sent value and a throw through its suite. A
   python iterator takes them through the methods its protocol names:
   send, throw and close for a sync one, asend, athrow and aclose for
   an async one, whose awaitable is stepped as the __anext__ one is.
   The answers are the fetch's, so every entry routes them alike. */


/* defined in eval/eval_cache.c, included after this file */
KOS_OP_INLINE int kos_resolve_named_attr(
    PyObject *obj,
    PyObject *name,
    KosCacheSlot *slot,
    PyObject **out);


/**
   The method of a python iterator that a verb calls, by name, through
   the site's method cache when slot is given: a type seen before
   answers with its method unbound and no bound method is built. A new
   reference, with *omit_self saying whether the call passes the
   iterator (0) or the method is already bound to it (1); NULL with no
   error set when the iterator has no such method.
*/
static PyObject *iter_python_method(
    PyObject *iter,
    PyObject *name,
    KosCacheSlot *slot,
    int *omit_self) {

  PyObject *meth = NULL;

  *omit_self = kos_resolve_named_attr(iter, name, slot, &meth);
  if (*omit_self < 0) {
    if (PyErr_ExceptionMatches(PyExc_AttributeError))
      PyErr_Clear();
    return NULL;
  }
  return meth;
}


/* Call a method iter_python_method resolved, with arg or with nothing
   when arg is NULL. meth is consumed. */
static PyObject *iter_python_call(
    PyObject *meth,
    int omit_self,
    PyObject *iter,
    PyObject *arg) {

  PyObject *argv[2] = { iter, arg };
  size_t nargs = arg ? 1 : 0;
  PyObject *res;

  if (omit_self)
    res = PyObject_Vectorcall(meth, argv + 1, nargs, NULL);
  else
    res = PyObject_Vectorcall(meth, argv, nargs + 1, NULL);
  Py_DECREF(meth);
  return res;
}


/**
   The method a verb calls on the python iterator req describes:
   sync_name when the step takes the sync family
   (iter_request_steps_sync), async_name otherwise, and the other name
   when the iterator has no method of that one, with *is_async saying
   which was found. The names are the author's: a class may write
   either, whichever dunders it steps through. The site's cache
   answers only for the family the request was classified by, so one
   slot never holds two names. A new reference and *omit_self as
   iter_python_method gives them; NULL with no error set when there is
   no method of either name.
*/
static PyObject *iter_verb_method(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    PyObject *sync_name,
    PyObject *async_name,
    int *is_async,
    int *omit_self) {

  int kind_async = KOS_IREQ_KIND_IS_ASYNC(req->kind);
  int first = ! iter_request_steps_sync(ctx, req);
  PyObject *meth;

  *is_async = first;
  meth = iter_python_method(
      req->iter, first ? async_name : sync_name,
      (first == kind_async) ? slot : NULL, omit_self);
  if (meth || PyErr_Occurred())
    return meth;

  meth = iter_python_method(
      req->iter, first ? sync_name : async_name,
      (first != kind_async) ? slot : NULL, omit_self);
  if (meth)
    *is_async = ! first;
  return meth;
}


/* iter_method_call for a method the caller holds a reference to: meth
   is consumed. */
static KosIterRequestStatus iter_method_call_owned(
    KosContext *ctx,
    PyObject *meth,
    int binds,
    PyObject *iter,
    PyObject *arg,
    PyObject *end,
    PyObject **out) {

  KosIterRequestStatus status = iter_method_call(
      ctx, meth, binds, iter, arg, end, out);

  Py_DECREF(meth);
  return status;
}


/**
   What a sync method's call returned, as a request status: DELIVERED
   with *out the result; a StopIteration is exhaustion with *out its
   value, the generator's return value; any other error propagates.
   res is consumed.
*/
static KosIterRequestStatus iter_python_sync_result(
    PyObject *res,
    PyObject **out) {

  if (res) {
    *out = res;
    return KOS_IREQ_DELIVERED;
  }
  if (! PyErr_ExceptionMatches(PyExc_StopIteration))
    return KOS_IREQ_ERROR;
  if (PyGen_FetchStopIterationValue(out) < 0)
    return KOS_IREQ_ERROR;
  return KOS_IREQ_EXHAUSTED;
}


/**
   Send req->send, a value that is not None, into the python iterator
   req describes. One with no method to take it is refused.
   *stepped_async says whether the method called was the async one,
   asend, whose end is StopAsyncIteration.
*/
static KosIterRequestStatus iter_send_python(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    PyObject **out,
    int *stepped_async) {

  int is_async;
  int omit_self;
  PyObject *meth = iter_verb_method(ctx, req, slot, str_send, str_asend,
                                    &is_async, &omit_self);
  PyObject *res;

  *out = NULL;
  *stepped_async = is_async;
  if (! meth) {
    if (! PyErr_Occurred())
      PyErr_Format(PyExc_TypeError,
                   "a \"%s\" iterator takes no sent value",
                   Py_TYPE(req->iter)->tp_name);
    return KOS_IREQ_ERROR;
  }

  if (KosCallable_Check(meth))
    return iter_method_call_owned(ctx, meth, ! omit_self, req->iter,
                                  req->send, iter_step_end(is_async), out);

  res = iter_python_call(meth, omit_self, req->iter, req->send);

  if (! is_async)
    return iter_python_sync_result(res, out);
  if (! res)
    return KOS_IREQ_ERROR;
  return iter_step_awaitable(ctx, res, out);
}


/**
   Throw exc into the python iterator req describes. One with no
   method to take it gets the exception raised at the caller, as
   Python's yield from raises it. *stepped_async says whether the
   method called was the async one, athrow.
*/
static KosIterRequestStatus iter_throw_python(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    PyObject *exc,
    PyObject **out,
    int *stepped_async) {

  int is_async;
  int omit_self;
  PyObject *meth;
  PyObject *res;

  *out = NULL;
  *stepped_async = 0;
  if (! KOS_IREQ_KIND_HAS_METHODS(req->kind)) {
    PyErr_SetString(PyExc_TypeError, "not an iterator");
    return KOS_IREQ_ERROR;
  }

  meth = iter_verb_method(ctx, req, slot, str_throw, str_athrow,
                          &is_async, &omit_self);
  *stepped_async = is_async;
  if (! meth) {
    if (! PyErr_Occurred())
      PyErr_SetObject((PyObject *) Py_TYPE(exc), exc);
    return KOS_IREQ_ERROR;
  }

  if (KosCallable_Check(meth))
    return iter_method_call_owned(ctx, meth, ! omit_self, req->iter, exc,
                                  iter_step_end(is_async), out);

  res = iter_python_call(meth, omit_self, req->iter, exc);

  if (! is_async)
    return iter_python_sync_result(res, out);
  if (! res)
    return KOS_IREQ_ERROR;
  return iter_step_awaitable(ctx, res, out);
}


/**
   Close the python iterator req describes through its close or aclose.
   DELIVERED with *out what the close returned, an async one's result
   arriving at revive when it suspends (EXIT); one with no method is
   left as it is, DELIVERED with None. Whatever the method raises is
   the close's failure, StopIteration and StopAsyncIteration among it,
   as CPython's close of a delegate that is no generator raises it:
   ERROR, or a failure delivered to the closed kind.
*/
static KosIterRequestStatus iter_close_python(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    PyObject **out) {

  int is_async;
  int omit_self;
  PyObject *meth;
  PyObject *res;

  *out = NULL;
  if (! KOS_IREQ_KIND_HAS_METHODS(req->kind)) {
    PyErr_SetString(PyExc_TypeError, "not an iterator");
    return KOS_IREQ_ERROR;
  }

  meth = iter_verb_method(ctx, req, slot, str_close, str_aclose,
                          &is_async, &omit_self);
  if (! meth) {
    if (PyErr_Occurred())
      return KOS_IREQ_ERROR;
    *out = Py_NewRef(Py_None);
    return KOS_IREQ_DELIVERED;
  }

  if (KosCallable_Check(meth))
    return iter_method_call_owned(ctx, meth, ! omit_self, req->iter, NULL,
                                  NULL, out);

  res = iter_python_call(meth, omit_self, req->iter, NULL);
  if (! res)
    return KOS_IREQ_ERROR;
  if (! is_async) {
    *out = res;
    return KOS_IREQ_DELIVERED;
  }

  {
    KosIterRequestStatus status = iter_step_awaitable(ctx, res, out);

    /* the step read the aclose's StopAsyncIteration as an end; to a
       close it is a failure */
    if (status != KOS_IREQ_EXHAUSTED)
      return status;
    PyErr_SetNone(PyExc_StopAsyncIteration);
    return KOS_IREQ_ERROR;
  }
}


/* === The for-each step: one entry, one resume per step instruction ===

   The step instructions ITER_NEXT, ITER_NEXT_STORE_FAST and
   ITER_NEXT_STORE_VAR each name a delivery and a resume and make the
   request through KOS_ITER_STEP, which fetches by the kind the region
   set. An element in hand is delivered by the handler itself: it
   finishes the region's request from the region it holds, runs the
   instruction's delivery (a push, a slot store, a named store) and
   threads on, with no cooperation point of its own, since CONTINUE,
   the back-edge every step follows, polls the breaker. A deferred
   element (a Koskari generator installed, a provider's invoke
   grafted, a python async step awaited) reaches the resume and
   nothing else: the resume is set on the loop's frame and the
   delivery that reaches the frame runs it, the element or its end.
   The resume finishes the region's request, since the region owns
   the iterator, runs the same delivery, then threads on. The resume's
   state is the step instruction, which carries the slot or name. The
   kinds take their delivery as it is: an element is data, never
   awaited. An end in hand never reaches the resume: the step finishes
   the request and jumps to the else target itself. A failure reaches
   the resume as a NULL with the error pending: the region's own end
   is the end of the iteration, anything else declines and the raise
   walk goes on. */


/* The step is over: finish the region's request, exhausted at the
   end, when the step was the frame's own (kos_dynframe_take_step). The
   region is at dyn_top when a delivery reaches the loop's frame. */
KOS_OP_INLINE void kos_iter_step_finish(KosContext *ctx, int ended) {
  KosDynNode *region = KosContext_DYN_TOP(ctx);

  if (kos_dynframe_take_step(KosContext_FRAME(ctx))
      && region && KosDynNode_IS_FOREACH(region))
    kos_dyn_iter_request_finish_req(KosDynForeach_REQ(region), ended);
}


/**
   A failure delivered to a step resume: NULL with the error pending.
   The region's own exhaustion exception (StopIteration from an
   installed step, StopAsyncIteration from an async source) is the
   end of the iteration, the same judgment the eager step makes: the
   region's request is finished and idle, the error cleared, and the
   resume goes to its else target. Anything else propagates: the
   resume finishes the request, since the step it waited on is over
   and nobody else holds that record, and declines; the raise walk
   goes on to the region. The region is at dyn_top, the frames above
   it already unwound.

   :return: 1 when the exception was the end, the request finished and
     the error cleared; 0 to decline, the request finished and the
     error still pending
*/
KOS_OP_INLINE int kos_iter_step_ended_by_exception(KosContext *ctx) {
  KosDynNode *region = KosContext_DYN_TOP(ctx);

  if (! region || ! KosDynNode_IS_FOREACH(region) || ! PyErr_Occurred()) {
    (void) kos_dynframe_take_step(KosContext_FRAME(ctx));
    return 0;
  }
  /* the region's own end: StopAsyncIteration from an async source,
     StopIteration from any other kind, either from a source of both
     protocols */
  if (! kos_iter_request_ended(KosDynForeach_REQ(region))) {
    kos_iter_step_finish(ctx, 0);
    return 0;
  }

  PyErr_Clear();
  kos_iter_step_finish(ctx, 1);
  return 1;
}


/* === The three deliveries: the element's destination by instruction.
   Each consumes value and answers 0, or -1 with the error set. The
   handler runs them for an element in hand, the resume for a deferred
   one. === */


/* ITER_NEXT: the element onto the stack. */
KOS_OP_INLINE int iter_next_push_deliver(
    KosContext *ctx,
    KosOp *insn,
    PyObject *value) {

  (void) insn;
  return KosContext_StackPUSH(ctx, value);
}


/* ITER_NEXT_STORE_FAST: the element into the fast slot the
   instruction names. */
KOS_OP_INLINE int iter_next_store_fast_deliver(
    KosContext *ctx,
    KosOp *insn,
    PyObject *value) {

  const KosExtra *row = KosOp_ROW(insn);

  return kos_ns_fast_store_steal(KosContext_NAMESPACE(ctx),
                                 (size_t) KosExtra_IMM(row, 0), value);
}


/* ITER_NEXT_STORE_VAR: the element under the name the instruction
   names. */
KOS_OP_INLINE int iter_next_store_var_deliver(
    KosContext *ctx,
    KosOp *insn,
    PyObject *value) {

  const KosExtra *row = KosOp_ROW(insn);
  int res = frame_ns_store(ctx, KosExtra_OBJ(row, 0), value);

  Py_DECREF(value);
  return res;
}


/* The element or a failure: push it and thread on, or jump to the
   instruction's else target. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_next_push_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosOp *insn = (KosOp *) state;

  if (unlikely(! value)) {
    if (! kos_iter_step_ended_by_exception(ctx))
      return EVAL_RAISE();
    KOS_THREAD_AT(ctx, KosOp_TARGET(insn));
  }
  kos_iter_step_finish(ctx, 0);
  if (unlikely(iter_next_push_deliver(ctx, insn, value) < 0))
    return EVAL_RAISE();
  KOS_THREAD_NEXT(ctx);
}


/* The element into the fast slot the instruction names, or a
   failure. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_next_store_fast_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosOp *insn = (KosOp *) state;

  if (unlikely(! value)) {
    if (! kos_iter_step_ended_by_exception(ctx))
      return EVAL_RAISE();
    KOS_THREAD_AT(ctx, KosExtra_TARGET(KosOp_ROW(insn), 1));
  }
  kos_iter_step_finish(ctx, 0);
  if (unlikely(iter_next_store_fast_deliver(ctx, insn, value) < 0))
    return EVAL_RAISE();
  KOS_THREAD_NEXT(ctx);
}


/* The element under the name the instruction names, or a failure. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_next_store_var_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosOp *insn = (KosOp *) state;

  if (unlikely(! value)) {
    if (! kos_iter_step_ended_by_exception(ctx))
      return EVAL_RAISE();
    KOS_THREAD_AT(ctx, KosExtra_TARGET(KosOp_ROW(insn), 1));
  }
  kos_iter_step_finish(ctx, 0);
  if (unlikely(iter_next_store_var_deliver(ctx, insn, value) < 0))
    return EVAL_RAISE();
  KOS_THREAD_NEXT(ctx);
}


/* No abandon: the region holds the iterator, and ends the step
   (kos_dynforeach_leave). */
static KOS_RESUME_KIND_STEP(kos_iter_next_resume_kind, "for-each-step",
                            iter_next_push_resume,
                            NULL, kos_resume_clone_shared, NULL, NULL);
static KOS_RESUME_KIND_STEP(kos_iter_next_store_fast_resume_kind,
                            "for-each-step", iter_next_store_fast_resume,
                            NULL, kos_resume_clone_shared, NULL, NULL);
static KOS_RESUME_KIND_STEP(kos_iter_next_store_var_resume_kind,
                            "for-each-step", iter_next_store_var_resume,
                            NULL, kos_resume_clone_shared, NULL, NULL);


/* A step instruction outside a FOREACH region. */
static KOS_NOINLINE void kos_iter_step_misplaced(const KosOp *insn) {
  PyErr_Format(PyExc_RuntimeError,
               "%s must be used inside a PUSH_FOREACH block",
               kos_opcode_name((KosOpCode) KosOp_OP(insn)));
}


/**
   KOS_ITER_STEP(ctx, insn, deliver, resume, else_target): one request
   for the next element of the FOREACH region at dyn_top, from the
   step instruction insn whose delivery is deliver and whose resume is
   resume, each outcome threaded to its destination. An element in
   hand finishes the region's request, is delivered by the handler
   and threads on; the end in hand finishes the region's request as
   exhausted and threads to else_target; a deferred step (the
   producer's frames installed, an async step awaiting) sets the
   resume on the loop's frame, the one that ran the step, and threads
   into the installed frame or leaves for the await; a step that
   fails before it defers raises at the frame with no resume set:
   nothing is in flight, the provider has undone its own step, and
   the raise walks as any instruction's does. The region is at
   dyn_top when a step runs: the step sits at the loop's continue
   target and every node the body pushes is gone before CONTINUE,
   whose poll is the loop's cooperation point. A step instruction has
   one cache slot, where the fetch remembers the method of an
   iterator written as a class (kos_iter_fetch_at). The calling handler
   must have the KosThreadFn prototype.
*/
#define KOS_ITER_STEP(ctx, insn, deliver, resume, else_target)          \
  do {                                                                  \
    KosDynNode *kos_is_region_ = KosContext_DYN_TOP(ctx);               \
    KosDynFrame *kos_is_frame_ = KosContext_FRAME(ctx);                 \
    KosIterRequest *kos_is_req_;                                        \
    PyObject *kos_is_out_;                                              \
    if (unlikely(! kos_is_region_                                       \
                 || ! KosDynNode_IS_FOREACH(kos_is_region_))) {         \
      kos_iter_step_misplaced((const KosOp *) (insn));                  \
      RESULT_RAISE();                                                   \
    }                                                                   \
    kos_is_req_ = KosDynForeach_REQ(kos_is_region_);                    \
    /* the iterator's type changed since the request was classified,   \
       a __next__ set on its class as the loop runs: classify again */ \
    if (unlikely(kos_is_req_->type_version                              \
                 != (uint32_t) kos_type_version(                        \
                     Py_TYPE(kos_is_req_->iter))))                      \
      kos_dyn_iter_request_set_iter(kos_is_req_, kos_is_req_->iter);    \
    switch (kos_iter_fetch_at((ctx), kos_is_req_,                       \
                              NULL, (const KosOp *) (insn), 0,          \
                              &kos_is_out_)) {                          \
      case KOS_IREQ_DELIVERED:                                          \
        if (kos_is_req_->islots)                                        \
          kos_iter_finish(kos_is_req_->iter, kos_is_req_->islots, 0);   \
        if (unlikely(deliver((ctx), (KosOp *) (insn), kos_is_out_) < 0))\
          RESULT_RAISE();                                               \
        KOS_THREAD_NEXT(ctx);                                           \
      case KOS_IREQ_EXHAUSTED:                                          \
        kos_iter_step_finish((ctx), 1);                                 \
        KOS_THREAD_AT((ctx), (else_target));                            \
      case KOS_IREQ_CONTINUES:                                          \
        KosDynFrame_RESUME_KIND(kos_is_frame_) = (resume);              \
        KosDynFrame_RESUME_STATE(kos_is_frame_) = (void *) (insn);      \
        KOS_ITER_INSTALLED_THREAD(ctx);                                 \
      case KOS_IREQ_EXIT:                                               \
        KosDynFrame_RESUME_KIND(kos_is_frame_) = (resume);              \
        KosDynFrame_RESUME_STATE(kos_is_frame_) = (void *) (insn);      \
        return EVAL_AWAIT(kos_is_out_);                                 \
      case KOS_IREQ_ERROR:                                              \
      default:                                                          \
        RESULT_RAISE();                                                 \
    }                                                                   \
  } while (0)


/* === The next request: the arity as kind ===

   OBJECT_NEXT and its fused twins VAR_NEXT and FAST_NEXT make their
   request (the next family, eval/eval_electors.c) with one of two
   pairs of kinds, the instruction's arity picking it:
   kos_next_resume_kind for the one-argument form,
   kos_next_default_resume_kind for the two-argument form, each with
   an async twin that the request sets when its step took the async
   protocol, so the kind records which end is the end. The iterator
   is the resume's owned state. The element reaches that resume and
   nothing else: in hand the handler hops into it through
   RESULT_ENTRY, deferred the delivery reaches it through the frame,
   and an in-hand end through the prologue with the protocol's end
   pending. The two-argument form's default stays on
   the operand stack under the halt and is the result at the end. A
   resume a live frame gives up without a delivery, as a transfer
   arriving at the frame makes it, finishes the step. */


/**
   The kind's abandon: the live frame gives up its step with no
   delivery, as when a transfer arriving at the frame clears the
   resume. The provider is finished as not exhausted so it can be
   stepped again.
*/
static void kos_next_state_abandon(void *state) {

  PyObject *iter = (PyObject *) state;
  KosIterSlots *islots;

  if (iter && KosIter_CheckSlots(iter, &islots))
    kos_iter_finish(iter, islots, 0);
}


/* The kind's clear: the one owned object is released. */
static void kos_next_state_clear(void *state) {
  Py_XDECREF((PyObject *) state);
}


/* The kind's traverse: the iterator is the state's one owned object. */
static int kos_next_state_traverse(void *state, visitproc visit, void *arg) {
  Py_VISIT((PyObject *) state);
  return 0;
}


/**
   The element, the end, or a failure, for a next instruction of arity
   n, iter being the resume's owned iterator and end the end exception
   of the protocol its step took, as the resume's kind records it. The
   step is finished and the iterator released first. An element
   replaces the default on the stack, when there is one, and the
   result is NORMAL for the calling resume to thread on. The end, end
   pending, leaves the default as the result for the two-argument
   form, also NORMAL, and raises StopIteration for the one-argument
   form, the pending StopIteration standing when it is one. Anything
   else, the other protocol's end among it, declines.
*/
static inline KosOpResult next_step_deliver(
    KosContext *ctx,
    PyObject *iter,
    unsigned n,
    PyObject *end,
    PyObject *value) {

  /* The step is over: the instruction's iterator, owned by the
     resume's state, is finished when it is a provider and released. */
  int ended = iter_frame_step_end(ctx, iter, value, end, "next resume");

  if (likely(value != NULL)) {
    if (n == 2) {
      PyObject *dflt = KosContext_StackPopRef(ctx);
      if (unlikely(! dflt)) {
        Py_DECREF(value);
        return EVAL_RAISE();
      }
      Py_DECREF(dflt);
    }
    if (unlikely(KosContext_StackPUSH(ctx, value) < 0))
      return EVAL_RAISE();
    return EVAL_NORMAL();
  }
  if (ended <= 0)
    return EVAL_RAISE();

  if (n == 2) {
    /* the default already sits where the result goes */
    PyErr_Clear();
    return EVAL_NORMAL();
  }
  /* the async protocol's end is restated as the one-argument form's */
  if (end == PyExc_StopAsyncIteration) {
    PyErr_Clear();
    PyErr_SetNone(PyExc_StopIteration);
  }
  return EVAL_RAISE();
}


/* A next resume for arity n whose kind takes end as the step's end. */
#define KOS_NEXT_STEP_RESUME(name, n, end)                              \
  static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult name(               \
      KosContext *ctx,                                                  \
      void *state,                                                      \
      PyObject *value) {                                                \
                                                                        \
    KosOpResult r = next_step_deliver(ctx, (PyObject *) state, (n),     \
                                      (end), value);                    \
                                                                        \
    if (likely(r.kind == KOS_RES_NORMAL))                               \
      KOS_THREAD_NEXT(ctx);                                             \
    return r;                                                           \
  }

/* The one-argument form's resumes: the end raises StopIteration. */
KOS_NEXT_STEP_RESUME(next_step_resume, 1, PyExc_StopIteration)
KOS_NEXT_STEP_RESUME(next_async_step_resume, 1, PyExc_StopAsyncIteration)

/* The two-argument form's resumes: the end leaves the default. */
KOS_NEXT_STEP_RESUME(next_default_step_resume, 2, PyExc_StopIteration)
KOS_NEXT_STEP_RESUME(next_default_async_step_resume, 2,
                     PyExc_StopAsyncIteration)

#undef KOS_NEXT_STEP_RESUME


/* The next kinds, a pair per arity: the first takes the end of a sync
   step, StopIteration, the second the end of an async one,
   StopAsyncIteration. The request picks the one its step's protocol
   names (KosContext_NextResumeRequest's async_resume). */
static KOS_RESUME_KIND_STEP(kos_next_resume_kind, "next",
                            next_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

static KOS_RESUME_KIND_STEP(kos_next_async_resume_kind, "next",
                            next_async_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

static KOS_RESUME_KIND_STEP(kos_next_default_resume_kind, "next",
                            next_default_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

static KOS_RESUME_KIND_STEP(kos_next_default_async_resume_kind, "next",
                            next_default_async_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);


/* === The acquire: OBJECT_ITER, its fused twins and PUSH_FOREACH ===

   Each makes its request through KosContext_IterResume. An iterator in
   hand is the handler's to deliver. A class whose __iter__ or
   __aiter__ is a Koskari callable has the method called in the
   running evaluator, and the iterator it returns reaches the resume:
   a push for the three iter instructions, the region's entry for
   PUSH_FOREACH, whose state is the instruction. */


/* What the method returned has to be an iterator, as Python requires
   of __iter__ and __aiter__. value is borrowed. */
static int iter_acquired_check(PyObject *value) {

  PyTypeObject *tp = Py_TYPE(value);

  if (KosIter_Check(value) || PyIter_Check(value)
      || (tp->tp_as_async && tp->tp_as_async->am_anext))
    return 0;

  PyErr_Format(PyExc_TypeError,
               "iter() returned non-iterator of type '%.100s'",
               tp->tp_name);
  return -1;
}


/* The iterator onto the stack, or a failure. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_acquire_push_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) state;

  if (unlikely(! value))
    return EVAL_RAISE();
  if (unlikely(iter_acquired_check(value) < 0)) {
    Py_DECREF(value);
    return EVAL_RAISE();
  }
  if (unlikely(KosContext_StackPUSH(ctx, value) < 0))
    return EVAL_RAISE();
  KOS_THREAD_NEXT(ctx);
}


/**
   Enter the FOREACH region of the PUSH_FOREACH instruction insn over
   iter: the region pushed, its break target the instruction after the
   POP_FOREACH that closes the extent and its continue target the one
   after insn, and its request set with the iterator. iter is consumed.
   Returns 0, or -1 with the error set.
*/
static int kos_foreach_enter(KosContext *ctx, KosOp *insn, PyObject *iter) {

  KosOp *pop;
  KosDynNode *region;

  if (kos_site_extent_close(ctx, insn, KOS_EXT_FOREACH, "PUSH_FOREACH",
                            &pop) < 0) {
    Py_DECREF(iter);
    return -1;
  }

  region = (KosDynNode *) kos_dyn_push_foreach(ctx, pop + 1, insn + 1);
  if (! region) {
    Py_DECREF(iter);
    PyErr_NoMemory();
    return -1;
  }

  /* the request record holds the iterator for the loop's lifetime */
  kos_dyn_iter_request_set_iter(KosDynForeach_REQ(region), iter);
  return 0;
}


/* The iterator into the region PUSH_FOREACH enters, or a failure. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult foreach_acquire_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (unlikely(! value))
    return EVAL_RAISE();
  if (unlikely(iter_acquired_check(value) < 0)) {
    Py_DECREF(value);
    return EVAL_RAISE();
  }
  if (unlikely(kos_foreach_enter(ctx, (KosOp *) state, value) < 0))
    return EVAL_RAISE();
  KOS_THREAD_NEXT(ctx);
}


KOS_RESUME_KIND_AS_IS(kos_iter_acquire_resume_kind, "iter",
                       iter_acquire_push_resume, NULL,
                       kos_resume_clone_shared);
KOS_RESUME_KIND_AS_IS(kos_foreach_acquire_resume_kind, "for-each",
                       foreach_acquire_resume, NULL,
                       kos_resume_clone_shared);


/* === The collector: an iterable into a tuple, by requests ===

   The instructions that take an iterable operand whole -- the UNPACK
   family, the star calls, the splices, COMBINE_ARGS, BUILD_LIST_EXTEND
   -- and apply hand an operand whose steps are not plain C
   (kos_collect_wanted) to the collector. It acquires the iterator as
   iter does and asks for one element after another, each a request on
   the frame that wants the sequence, so a step that is Koskari code
   runs in the running evaluator. At the end the elements are a tuple
   and the record's finish takes it. With no finish the tuple replaces
   the operand in its stack slot and the instruction is threaded into
   again, where it finds a tuple and takes its fast path. */


struct KosCollect {
  /* the elements so far (owned) */
  PyObject *list;
  /* the operand (owned), then the iterator acquired from it */
  PyObject *iter;
  /* an object the finish wants kept (owned), or NULL */
  PyObject *held;
  /* the instruction the operand belongs to, or NULL */
  KosOp *insn;
  /* what takes the tuple, or NULL for the slot and the instruction */
  KosThreadFn finish;
  /* the operand's stack slot, counted from the top, 1 the top */
  Py_ssize_t depth;
  /* an exact unpack's target count, or -1: one element past it is
     refused where it arrives */
  Py_ssize_t need;
  /* the end exception of the protocol the request in flight took
     (kos_iter_request_end), borrowed */
  PyObject *end;
};


/* kos_collect_wanted for an instance of a class, tp. */
static KOS_NOINLINE int collect_wanted_class(PyObject *obj, PyTypeObject *tp) {

  PyTypeObject *base = tp->tp_base;
  PyObject *meth;

  /* a class with no __iter__ is not iterable, whatever its __next__:
     the site refuses it in its own words */
  if (! tp->tp_iter)
    return 0;
  /* a class with a __next__ anywhere among its bases has the slot */
  if (tp->tp_iternext && kos_instance_iter_holds(obj, KOS_INSTANCE_NEXT))
    return 1;
  /* an __iter__ written for the class hands out an iterator nothing
     here can know: a Koskari one evaluates, a generator function's
     evaluates nothing but its generator's steps do, and a python one
     may return an iterator written as a Koskari class. Only a slot
     inherited from a builtin or an extension type is known to step in
     C. The nearest static base's own function in the slot says so
     with no lookup, since an __iter__ written anywhere among the
     bases replaces it; any other is looked up and found as its
     wrapper. */
  while (base->tp_flags & Py_TPFLAGS_HEAPTYPE)
    base = base->tp_base;
  if (tp->tp_iter == base->tp_iter)
    return 0;
  meth = kos_instance_iter_lookup(tp, KOS_INSTANCE_ITER);
  return meth && Py_TYPE(meth) != &PyWrapperDescr_Type;
}


int kos_collect_wanted(PyObject *obj) {

  PyTypeObject *tp = Py_TYPE(obj);

  if (KosIter_Check(obj))
    return 1;
  if (tp->tp_as_async
      && (tp->tp_as_async->am_anext || tp->tp_as_async->am_aiter))
    return 1;
  if (likely(! (tp->tp_flags & Py_TPFLAGS_HEAPTYPE)))
    return 0;
  return collect_wanted_class(obj, tp);
}


KosCollect *KosCollect_New(
    PyObject *source,
    KosOp *insn,
    Py_ssize_t depth,
    Py_ssize_t need,
    KosThreadFn finish,
    PyObject *held) {

  KosCollect *rec = PyMem_Malloc(sizeof(KosCollect));

  if (! rec) {
    PyErr_NoMemory();
    return NULL;
  }
  rec->list = PyList_New(0);
  if (! rec->list) {
    PyMem_Free(rec);
    return NULL;
  }
  rec->iter = Py_NewRef(source);
  rec->held = Py_XNewRef(held);
  rec->insn = insn;
  rec->finish = finish;
  rec->depth = depth;
  rec->need = need;
  rec->end = PyExc_StopIteration;
  return rec;
}


void KosCollect_Free(KosCollect *rec) {

  if (! rec)
    return;
  Py_XDECREF(rec->list);
  Py_XDECREF(rec->iter);
  Py_XDECREF(rec->held);
  PyMem_Free(rec);
}


KosOp *KosCollect_Insn(KosCollect *rec) {
  return rec->insn;
}


PyObject *KosCollect_TakeHeld(KosCollect *rec) {

  PyObject *held = rec->held;

  rec->held = NULL;
  return held;
}


int KosCollect_Store(KosContext *ctx, KosCollect *rec, PyObject *seq) {

  PyObject *const *slot = KosContext_StackTailPtr(ctx, (size_t) rec->depth);

  if (unlikely(! slot)) {
    Py_DECREF(seq);
    return -1;
  }
  Py_SETREF(*(PyObject **) slot, seq);
  return 0;
}


/* The element kind's abandon: the live frame gives up its step. */
static void collect_state_abandon(void *state) {

  KosCollect *rec = (KosCollect *) state;

  if (rec)
    kos_next_state_abandon(rec->iter);
}


/* The kinds' clear: the record is released. */
static void collect_state_clear(void *state) {
  KosCollect_Free((KosCollect *) state);
}


/* The kinds' clone: the elements so far are copied, so each
   application of a continuation captured during the collection goes
   on from the elements collected before the capture. The iterator is
   shared. NULL when the copy cannot be made, which the kinds raise
   as. */
static void *collect_state_clone(void *state) {

  KosCollect *rec = (KosCollect *) state;
  KosCollect *copy;

  if (! rec)
    return NULL;
  copy = PyMem_Malloc(sizeof(KosCollect));
  if (! copy)
    return NULL;
  *copy = *rec;
  copy->list = PyList_GetSlice(rec->list, 0, PyList_GET_SIZE(rec->list));
  if (! copy->list) {
    PyErr_Clear();
    PyMem_Free(copy);
    return NULL;
  }
  Py_INCREF(copy->iter);
  Py_XINCREF(copy->held);
  return copy;
}


static int collect_state_traverse(void *state, visitproc visit, void *arg) {

  KosCollect *rec = (KosCollect *) state;

  if (! rec)
    return 0;
  Py_VISIT(rec->list);
  Py_VISIT(rec->iter);
  Py_VISIT(rec->held);
  return 0;
}


static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_start_resume(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_acquired_resume(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_element_resume(
    KosContext *ctx, void *state, PyObject *value);

/* The first delivery to a frame installed to collect: nothing. */
KOS_RESUME_KIND_AS_IS_OWNING(kos_collect_start_kind, "collect",
                             collect_start_resume, collect_state_clear,
                             collect_state_clone, collect_state_traverse);

/* The wait on the operand's iterator, from __iter__ or __aiter__. */
KOS_RESUME_KIND_AS_IS_OWNING(kos_collect_acquired_kind, "collect",
                             collect_acquired_resume, collect_state_clear,
                             collect_state_clone, collect_state_traverse);

/* The wait on an element or the end. */
static KOS_RESUME_KIND_STEP(kos_collect_element_kind, "collect",
                            collect_element_resume,
                            collect_state_clear, collect_state_clone,
                            collect_state_traverse,
                            collect_state_abandon);


/* The request kind of iter, an instance of the class slot remembers
   (KosContext_NextSiteElect): the method kept is a Koskari callable
   or a python function, and a class stepped through its type's own
   slot keeps none. */
static inline unsigned collect_kept_kind(KosCacheSlot *slot, PyObject *iter) {

  PyTypeObject *tp = Py_TYPE(iter);
  PyObject *meth = slot->u.method.resolved;
  int is_async = tp->tp_as_async && tp->tp_as_async->am_anext;

  if (! meth || slot->u.method.call == KOS_METHOD_CALL_PYTHON)
    return is_async ? KOS_IREQ_KIND_PY_ASYNC : KOS_IREQ_KIND_PY_SYNC;

  return is_async ? KOS_IREQ_KIND_INSTANCE_ASYNC : KOS_IREQ_KIND_INSTANCE_SYNC;
}


/* One step of rec's iterator, an instance of a class. The last cache
   slot of the instruction remembers the class and its method, and no
   lookup is made while the class is the one it holds. */
static KOS_NOINLINE KosOpResult collect_class_request(
    KosContext *ctx,
    KosCollect *rec) {

  KosCacheSlot *slot = rec->insn ? KosOp_SLOT(rec->insn) : NULL;
  KosIterRequest req;

  if (slot)
    slot += kos_opcode_cache_count((KosOpCode) KosOp_OP(rec->insn)) - 1;

  if (slot && kos_iter_site_guard_ok(slot, rec->iter)) {
    req.iter = rec->iter;
    req.kind = (uint8_t) collect_kept_kind(slot, rec->iter);
    rec->end = kos_iter_request_end(ctx, &req);
    return KosContext_NextResumeSite(ctx, rec->iter, slot, req.kind,
                                     &kos_collect_element_kind, NULL, rec);
  }

  kos_iter_request_set_next(&req, rec->iter);
  rec->end = kos_iter_request_end(ctx, &req);
  if (slot)
    (void) KosContext_NextSiteElect(slot, rec->iter, req.kind);
  return KosContext_NextResumeRequest(
      ctx, &req, &kos_collect_element_kind, NULL, rec);
}


/* Ask rec's iterator for its next element, the answer reaching the
   element kind, with the protocol the step takes recorded in rec. A
   thread function's tail. */
#define KOS_COLLECT_STEP(ctx, rec)                                      \
  do {                                                                  \
    KosIterRequest kos_cs_req_;                                         \
    KosOpResult kos_cs_r_;                                              \
                                                                        \
    if (Py_TYPE((rec)->iter)->tp_flags & Py_TPFLAGS_HEAPTYPE) {         \
      kos_cs_r_ = collect_class_request((ctx), (rec));                  \
    } else {                                                            \
      kos_iter_request_set_next(&kos_cs_req_, (rec)->iter);             \
      (rec)->end = kos_iter_request_end((ctx), &kos_cs_req_);           \
      kos_cs_r_ = KosContext_NextResumeRequest(                         \
          (ctx), &kos_cs_req_, &kos_collect_element_kind, NULL, (rec)); \
    }                                                                   \
    /* a request that failed before it deferred set no resume */        \
    if (kos_cs_r_.kind == KOS_RES_RAISE)                                \
      KosCollect_Free(rec);                                             \
    if (kos_cs_r_.kind == KOS_RES_REPROLOGUE)                           \
      RESULT_REPROLOGUE(ctx);                                           \
    RESULT_ENTRY((ctx), kos_cs_r_, &kos_collect_element_kind, (rec));   \
  } while (0)


/* A delivery with no record: a clone that could not be made. */
static KOS_NOINLINE void collect_no_state(PyObject *value) {
  Py_XDECREF(value);
  if (! PyErr_Occurred())
    PyErr_NoMemory();
}


/**
   Begin: the operand is asked for its iterator as iter and for-each
   ask (KosContext_IterResume), an operand that is already an iterator
   included, as Python's tuple asks; a method that is a Koskari
   callable is called in the running evaluator.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_start_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosCollect *rec = (KosCollect *) state;
  KosOpResult r;

  if (unlikely(! rec)) {
    collect_no_state(value);
    RESULT_RAISE();
  }
  if (unlikely(value || PyErr_Occurred())) {
    /* a failure delivered before the collection began */
    Py_XDECREF(value);
    KosCollect_Free(rec);
    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_SystemError, "collect start with a delivery");
    RESULT_RAISE();
  }

  r = KosContext_IterResume(ctx, rec->iter, &kos_collect_acquired_kind, rec);
  if (r.kind == KOS_RES_RAISE)
    KosCollect_Free(rec);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &kos_collect_acquired_kind, rec);
}


/* The operand's iterator, delivered: it takes the operand's place in
   the record and is stepped. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_acquired_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosCollect *rec = (KosCollect *) state;

  if (unlikely(! rec)) {
    collect_no_state(value);
    RESULT_RAISE();
  }
  if (unlikely(! value)) {
    KosCollect_Free(rec);
    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_SystemError, "collect acquire with no delivery");
    RESULT_RAISE();
  }
  if (unlikely(iter_acquired_check(value) < 0)) {
    Py_DECREF(value);
    KosCollect_Free(rec);
    RESULT_RAISE();
  }

  Py_SETREF(rec->iter, value);
  KOS_COLLECT_STEP(ctx, rec);
}


/**
   An element, the end, or a failure. An element is appended and the
   next one asked for. The end, the end of the protocol the step took
   (rec->end), hands the elements, as a tuple, to the
   record's finish; with none the tuple replaces the operand in its
   stack slot and the instruction is threaded into again. A failure
   propagates with the record released.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_element_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosCollect *rec = (KosCollect *) state;
  PyObject *seq;
  int ended = 0;

  if (unlikely(! rec)) {
    (void) kos_dynframe_take_step(KosContext_FRAME(ctx));
    collect_no_state(value);
    RESULT_RAISE();
  }

  if (! value) {
    if (unlikely(! PyErr_Occurred())) {
      (void) kos_dynframe_take_step(KosContext_FRAME(ctx));
      KosCollect_Free(rec);
      PyErr_SetString(PyExc_SystemError, "collect with no delivery");
      RESULT_RAISE();
    }
    /* the end of the protocol the step took; the other's propagates */
    ended = PyErr_ExceptionMatches(rec->end);
  }

  kos_frame_step_over(ctx, rec->iter, ended);

  if (value) {
    int rc = PyList_Append(rec->list, value);

    Py_DECREF(value);
    if (unlikely(rc < 0)) {
      KosCollect_Free(rec);
      RESULT_RAISE();
    }
    if (unlikely(rec->need >= 0
                 && PyList_GET_SIZE(rec->list) > rec->need)) {
      PyErr_Format(PyExc_ValueError,
                   "too many values to unpack (expected %zd)", rec->need);
      KosCollect_Free(rec);
      RESULT_RAISE();
    }
    KOS_COLLECT_STEP(ctx, rec);
  }

  if (! ended) {
    KosCollect_Free(rec);
    RESULT_RAISE();
  }
  PyErr_Clear();

  seq = PyList_AsTuple(rec->list);
  if (unlikely(! seq)) {
    KosCollect_Free(rec);
    RESULT_RAISE();
  }
  if (rec->finish)
    TAILCALL(rec->finish, ctx, rec, seq);

  {
    KosOp *insn = rec->insn;
    int rc = KosCollect_Store(ctx, rec, seq);

    KosCollect_Free(rec);
    if (unlikely(rc < 0))
      RESULT_RAISE();
    KOS_THREAD_AT(ctx, insn);
  }
}


/**
   The return half of KosContext_CollectCall: the result of its call,
   settled, is returned from the collecting frame. A failed delivery
   propagates. The kind holds nothing.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_call_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) state;

  if (unlikely(! value))
    return EVAL_RAISE();
  RESULT_FRAME_RETURN(ctx, value, NULL);
}


KOS_RESUME_KIND(collect_call_resume_kind, "apply",
                collect_call_resume, NULL, kos_resume_clone_shared);


/* The finish of KosContext_CollectCall: the held pair's callable is
   called with the tuple, in the collecting frame's place. The resume
   is set before the call. A callee that takes the frame's place clears
   it with the frame; any other leaves the frame waiting on it, for a
   value in hand or one a frame above returns. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult collect_call_finish(
    KosContext *ctx,
    void *state,
    PyObject *seq) {

  KosCollect *rec = (KosCollect *) state;
  PyObject *held = KosCollect_TakeHeld(rec);
  PyObject *kwds = PyTuple_GET_ITEM(held, 1);
  KosDynFrame *frame = KosContext_FRAME(ctx);
  KosOpResult r;

  KosCollect_Free(rec);
  KosDynFrame_RESUME_KIND(frame) = &collect_call_resume_kind;
  KosDynFrame_RESUME_STATE(frame) = NULL;
  r = KosContext_CallArgs(ctx, PyTuple_GET_ITEM(held, 0), seq,
                          kwds == Py_None ? NULL : kwds, 1, NULL, NULL);
  Py_DECREF(seq);
  Py_DECREF(held);
  if (r.kind == KOS_RES_RETURN)
    TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
  RESULT_RELAY(ctx, r);
}


KosOpResult KosContext_CollectCall(
    KosContext *ctx,
    PyObject *callable,
    PyObject *source,
    PyObject *kwds,
    int tail_call) {

  PyObject *held = PyTuple_Pack(2, callable, kwds ? kwds : Py_None);
  KosCollect *rec;

  if (! held)
    return EVAL_RAISE();
  rec = KosCollect_New(source, NULL, 0, -1, collect_call_finish, held);
  Py_DECREF(held);
  if (! rec)
    return EVAL_RAISE();

  if (! KosContext_InstallNativeFrame(ctx, &kos_collect_start_kind, rec, 0,
                                      NULL, tail_call)) {
    KosCollect_Free(rec);
    return EVAL_RAISE();
  }
  return EVAL_RESUME(NULL);
}


/* A record for the operand depth slots from the top of the stack,
   the rest as KosCollect_New takes it. held is consumed. */
static KosCollect *collect_operand_new(
    KosContext *ctx,
    KosOp *insn,
    Py_ssize_t depth,
    Py_ssize_t need,
    KosThreadFn finish,
    PyObject *held) {

  PyObject *const *slot = KosContext_StackTailPtr(ctx, (size_t) depth);
  KosCollect *rec = NULL;

  if (slot)
    rec = KosCollect_New(*slot, insn, depth, need, finish, held);
  Py_XDECREF(held);
  return rec;
}


/* Collect the operand depth slots from the top of the stack for the
   instruction insn, need as KosCollect_New takes it, then run finish
   with held (consumed), or the instruction again when finish is NULL.
   The tail of a handler, which has made its KOS_SYNC_PC. */
#define KOS_COLLECT_OPERAND(ctx, insn, depth, need, finish, held)       \
  do {                                                                  \
    KosCollect *kos_co_rec_ = collect_operand_new(                      \
        (ctx), (KosOp *) (insn), (depth), (need), (finish), (held));    \
                                                                        \
    if (unlikely(! kos_co_rec_))                                        \
      RESULT_RAISE();                                                   \
    TAILCALL(collect_start_resume, (ctx), kos_co_rec_, NULL);           \
  } while (0)


/**
   Settle the operands an instruction read before one it hands to the
   collector. The instruction holds count operands on the stack and
   has read the first before of them into built, a list. The first
   slot takes the tuple of built and the others before the collected
   one an empty tuple, so the instruction, run again, reads what it
   read the first time whatever the collection does to the objects
   that were there. Returns 0, or -1 with the error set.
*/
static int kos_collect_settle_before(
    KosContext *ctx,
    size_t count,
    size_t before,
    PyObject *built) {

  PyObject **slots = (PyObject **) KosContext_StackTailPtr(ctx, count);
  PyObject *seq;

  if (unlikely(! slots))
    return -1;
  if (! before)
    return 0;

  seq = PyList_AsTuple(built);
  if (unlikely(! seq))
    return -1;
  Py_SETREF(slots[0], seq);

  for (size_t i = 1; i < before; i++) {
    seq = PyTuple_New(0);
    if (unlikely(! seq))
      return -1;
    Py_SETREF(slots[i], seq);
  }
  return 0;
}


/* KosContext_PopUnpackSequence answered NULL: raise its error, or,
   with none set, collect the subject it left on the stack. need is
   the target count of an exact unpack, or -1. A handler's tail. */
#define KOS_UNPACK_REFUSED(ctx, insn, need)                             \
  do {                                                                  \
    if (PyErr_Occurred())                                               \
      RESULT_RAISE();                                                   \
    KOS_COLLECT_OPERAND((ctx), (insn), 1, (need), NULL, NULL);          \
  } while (0)


/* === The awaited step: anext, asend, athrow, aclose on the await frame ===

   An awaited stepper's await kind (iterate.c) makes a next or throw
   request on the await frame with one of these kinds as the resume.
   The element or end reaches the resume on that frame and the resume
   completes the frame: a yield of the provider returns to whoever
   awaited. The state is the owned provider, as for a next, so the
   next kinds' clear and traverse serve. */


/**
   The anext, asend and athrow kinds' resume: an element is returned
   from the frame; the end, the provider's StopIteration pending,
   since a provider steps the sync protocol, raises StopAsyncIteration
   carrying the payload, as the async generator protocol answers; any
   other failure declines.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult astep_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  int ended = iter_frame_step_end(ctx, (PyObject *) state, value,
                                  PyExc_StopIteration, "awaited step");

  if (value)
    RESULT_FRAME_RETURN(ctx, value, NULL);
  if (ended > 0)
    iter_frame_raise_async_end();
  return EVAL_RAISE();
}


/**
   The aclose kind's resume: the provider's end, or a GeneratorExit the
   body let through, returns None from the frame; an element means the
   body
   yielded under GeneratorExit, which the protocol refuses; any other
   failure declines.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult aclose_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (! iter_frame_close_end(ctx, (PyObject *) state, value, "awaited close",
                             "async generator ignored GeneratorExit"))
    return EVAL_RAISE();

  RESULT_FRAME_RETURN(ctx, Py_NewRef(Py_None), NULL);
}


KOS_RESUME_KIND_STEP(kos_astep_resume_kind, "anext", astep_resume,
                     kos_next_state_clear, kos_resume_clone_object,
                     kos_next_state_traverse, kos_next_state_abandon);

KOS_RESUME_KIND_STEP(kos_aclose_resume_kind, "aclose", aclose_resume,
                     kos_next_state_clear, kos_resume_clone_object,
                     kos_next_state_traverse, kos_next_state_abandon);


/* === The called step: send, throw, close, __next__ by name ===

   A native method's install (callable.c) puts a native frame on the
   calling chain with one of the entry kinds as its resume, the
   receiver as the resume's owned state, and what the call carries
   delivered to it at once. The entry makes a next or throw request on
   the receiver, any iterator, from that frame, with one of the
   finishing kinds as the request's resume, the step kind's async twin
   when the step takes the async protocol. The element or the end
   reaches that resume on the frame and it completes the frame in the
   sync iterator protocol, so the frame's return is the call's result.
   The provider's body runs above the frame, under the caller's own
   demand state. */


/**
   The send and __next__ finishing kinds' resume, end being the end of
   the protocol the step took as the kind records it: an element is
   returned from the frame; the end raises StopIteration as it
   arrived, carrying the provider's return value when the end came
   through the chain, an async step's StopAsyncIteration rendered as
   StopIteration; any other failure, the other protocol's end among
   it, declines.
*/
#define KOS_CALLED_STEP_RESUME(name, end)                               \
  static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult name(               \
      KosContext *ctx,                                                  \
      void *state,                                                      \
      PyObject *value) {                                                \
                                                                        \
    int ended = iter_frame_step_end(ctx, (PyObject *) state, value,     \
                                    (end), "called step");              \
                                                                        \
    if (value)                                                          \
      RESULT_FRAME_RETURN(ctx, value, NULL);                            \
                                                                        \
    if (ended > 0 && (end) == PyExc_StopAsyncIteration) {               \
      PyErr_Clear();                                                    \
      PyErr_SetNone(PyExc_StopIteration);                               \
    }                                                                   \
    return EVAL_RAISE();                                                \
  }

KOS_CALLED_STEP_RESUME(called_step_resume, PyExc_StopIteration)
KOS_CALLED_STEP_RESUME(called_async_step_resume, PyExc_StopAsyncIteration)

#undef KOS_CALLED_STEP_RESUME


/* The close finishing kind's resume: as the aclose kind's, in the
   sync protocol's words. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult called_close_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (! iter_frame_close_end(ctx, (PyObject *) state, value, "called close",
                             "generator ignored GeneratorExit"))
    return EVAL_RAISE();

  RESULT_FRAME_RETURN(ctx, Py_NewRef(Py_None), NULL);
}


static KOS_RESUME_KIND_STEP(kos_called_step_resume_kind, "send",
                            called_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

static KOS_RESUME_KIND_STEP(kos_called_async_step_resume_kind, "send",
                            called_async_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

static KOS_RESUME_KIND_STEP(kos_called_close_resume_kind, "close",
                            called_close_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);


/**
   The closed kind's resume, the answer of a close that is not a throw
   into a provider: whatever a python iterator's close or aclose
   returned is the close done, and None is returned from the frame;
   whatever it raised, StopIteration and StopAsyncIteration among it,
   declines, as CPython's close of a delegate that is no generator
   raises it. No step of a provider is in flight under this kind, so
   the iterator is only released.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult called_closed_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  Py_DECREF((PyObject *) state);

  if (! value)
    return EVAL_RAISE();
  Py_DECREF(value);

  RESULT_FRAME_RETURN(ctx, Py_NewRef(Py_None), NULL);
}


KOS_RESUME_KIND_AS_IS_OWNING(kos_called_closed_resume_kind, "close",
                             called_closed_resume,
                             kos_next_state_clear,
                             kos_resume_clone_object,
                             kos_next_state_traverse);


/* === The close request: OBJECT_CLOSE ===

   The instruction makes its request on its own frame
   (KosContext_CloseResumeRequest) with these two kinds, as the close
   entry does with the called pair: the close kind takes a provider's
   answer to the GeneratorExit, the closed kind a python iterator's
   close. Each pushes nothing and threads on. */


/* The close kind's resume: the provider's end or the GeneratorExit
   coming back completes the close; an element is a refused close. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult close_step_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (! iter_frame_close_end(ctx, (PyObject *) state, value, "close",
                             "generator ignored GeneratorExit"))
    return EVAL_RAISE();

  KOS_THREAD_NEXT(ctx);
}


/* The closed kind's resume: whatever a python iterator's close or
   aclose returned is released; whatever it raised declines, as the
   called closed kind's does. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult closed_step_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  Py_DECREF((PyObject *) state);

  if (! value)
    return EVAL_RAISE();
  Py_DECREF(value);

  KOS_THREAD_NEXT(ctx);
}


static KOS_RESUME_KIND_STEP(kos_close_resume_kind, "close",
                            close_step_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            kos_next_state_abandon);

KOS_RESUME_KIND_AS_IS_OWNING(kos_closed_resume_kind, "close",
                             closed_step_resume, kos_next_state_clear,
                             kos_resume_clone_object,
                             kos_next_state_traverse);


/* The state of a next with a default: the pair (iterator, default). */


/* The kind's abandon: as the next kinds', for the pair's iterator. */
static void called_next_default_state_abandon(void *state) {

  PyObject *pair = (PyObject *) state;

  if (pair)
    kos_next_state_abandon(PyTuple_GET_ITEM(pair, 0));
}


/**
   The finishing kinds of a next with a default, a pair whose second
   takes the end of an async step: an element is returned from the
   frame, and so is the default at the end, end pending; any other
   failure, the other protocol's end among it, declines.
*/
#define KOS_CALLED_NEXT_DEFAULT_RESUME(name, end)                       \
  static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult name(               \
      KosContext *ctx,                                                  \
      void *state,                                                      \
      PyObject *value) {                                                \
                                                                        \
    PyObject *pair = (PyObject *) state;                                \
    PyObject *iter = PyTuple_GET_ITEM(pair, 0);                         \
    int ended = ! value && PyErr_ExceptionMatches(end);                 \
                                                                        \
    kos_frame_step_over(ctx, iter, ended);                              \
                                                                        \
    if (ended) {                                                        \
      PyErr_Clear();                                                    \
      value = Py_NewRef(PyTuple_GET_ITEM(pair, 1));                     \
    }                                                                   \
    Py_DECREF(pair);                                                    \
                                                                        \
    if (! value)                                                        \
      return EVAL_RAISE();                                              \
    RESULT_FRAME_RETURN(ctx, value, NULL);                              \
  }

KOS_CALLED_NEXT_DEFAULT_RESUME(called_next_default_resume,
                               PyExc_StopIteration)
KOS_CALLED_NEXT_DEFAULT_RESUME(called_next_default_async_resume,
                               PyExc_StopAsyncIteration)

#undef KOS_CALLED_NEXT_DEFAULT_RESUME


static KOS_RESUME_KIND_STEP(kos_called_next_default_resume_kind, "next",
                            called_next_default_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            called_next_default_state_abandon);

static KOS_RESUME_KIND_STEP(kos_called_next_default_async_resume_kind,
                            "next", called_next_default_async_resume,
                            kos_next_state_clear, kos_resume_clone_object,
                            kos_next_state_traverse,
                            called_next_default_state_abandon);


/**
   The next entry: one step of the iterator. The delivery is the
   default to return at the end, or NULL with nothing pending when the
   end raises StopIteration.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_next_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  PyObject *iter = (PyObject *) state;
  const KosResumeKind *kind = &kos_called_step_resume_kind;
  const KosResumeKind *async_kind = &kos_called_async_step_resume_kind;
  void *held = iter;
  KosIterRequest req;
  KosOpResult r;

  if (! value && PyErr_Occurred()) {
    Py_DECREF(iter);
    return EVAL_RAISE();
  }

  if (value) {
    PyObject *pair = PyTuple_Pack(2, iter, value);

    Py_DECREF(value);
    Py_DECREF(iter);
    if (! pair)
      return EVAL_RAISE();
    iter = PyTuple_GET_ITEM(pair, 0);
    kind = &kos_called_next_default_resume_kind;
    async_kind = &kos_called_next_default_async_resume_kind;
    held = pair;
  }

  kos_iter_request_set_next(&req, iter);
  r = KosContext_NextResumeRequest(ctx, &req, kind, async_kind, held);

  /* a request that failed before it deferred set no resume, so the
     state has no owner but this frame */
  if (r.kind == KOS_RES_RAISE)
    Py_DECREF((PyObject *) held);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, kind, held);
}


/**
   The send and __next__ entry: one step of the iterator with the
   delivery as the value sent, None when the call carried none.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_send_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  PyObject *iter = (PyObject *) state;
  KosIterRequest req;
  KosOpResult r;

  /* a failure taken before the request was made is not the caller's
     to send; a call that carries no value sends None */
  if (! value) {
    if (PyErr_Occurred()) {
      Py_DECREF(iter);
      return EVAL_RAISE();
    }
    value = Py_NewRef(Py_None);
  }

  kos_iter_request_set_next(&req, iter);
  req.send = value;
  r = KosContext_SendResumeRequest(ctx, &req, NULL,
                                   &kos_called_step_resume_kind,
                                   &kos_called_async_step_resume_kind, iter);
  Py_DECREF(value);

  if (r.kind == KOS_RES_RAISE)
    Py_DECREF(iter);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &kos_called_step_resume_kind, iter);
}


/**
   The throw entry: the delivery, an exception instance, thrown into
   the iterator. A provider already finished took nothing, and what
   was thrown is raised in place of its end.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_throw_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  PyObject *iter = (PyObject *) state;
  KosIterRequest req;
  KosOpResult r;

  if (! value) {
    Py_DECREF(iter);
    return EVAL_RAISE();
  }

  kos_iter_request_set_next(&req, iter);
  r = KosContext_ThrowResumeRequest(ctx, &req, (PyObject *) Py_TYPE(value),
                                    value, &kos_called_step_resume_kind,
                                    &kos_called_async_step_resume_kind, iter);
  if (req.kind == KOS_IREQ_KIND_PROVIDER
      && r.kind == KOS_RES_RESUME && ! r.val
      && PyErr_ExceptionMatches(PyExc_StopIteration)) {
    PyErr_Clear();
    PyErr_SetObject((PyObject *) Py_TYPE(value), value);
  }
  Py_DECREF(value);

  if (r.kind == KOS_RES_RAISE)
    Py_DECREF(iter);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &kos_called_step_resume_kind, iter);
}


/**
   The close entry: the iterator closed by its kind, None returned
   from the frame when it is.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_close_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  PyObject *iter = (PyObject *) state;
  const KosResumeKind *used = &kos_called_closed_resume_kind;
  KosIterRequest req;
  KosOpResult r;

  if (! value && PyErr_Occurred()) {
    Py_DECREF(iter);
    return EVAL_RAISE();
  }
  Py_XDECREF(value);

  kos_iter_request_set_next(&req, iter);
  r = KosContext_CloseResumeRequest(ctx, &req, NULL,
                                  &kos_called_close_resume_kind,
                                  &kos_called_closed_resume_kind, iter,
                                  &used);

  if (r.kind == KOS_RES_RAISE)
    Py_DECREF(iter);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, used, iter);
}


/**
   The finishing kind of iter: the iterator, in hand or returned by a
   class's __iter__ or __aiter__ called in the running evaluator, is
   returned from the frame. It has to be an iterator. The kind holds
   nothing.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult called_acquire_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) state;

  if (unlikely(! value))
    return EVAL_RAISE();
  if (unlikely(iter_acquired_check(value) < 0)) {
    Py_DECREF(value);
    return EVAL_RAISE();
  }
  RESULT_FRAME_RETURN(ctx, value, NULL);
}


KOS_RESUME_KIND_AS_IS(kos_called_acquire_resume_kind, "iter",
                       called_acquire_resume, NULL,
                       kos_resume_clone_shared);


/**
   The iter entry: the iterable asked for its iterator as OBJECT_ITER
   asks (KosContext_IterResume), with no site to remember anything.
   The call carries nothing to deliver.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_acquire_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  PyObject *iterable = (PyObject *) state;
  KosOpResult r;

  if (! value && PyErr_Occurred()) {
    Py_DECREF(iterable);
    return EVAL_RAISE();
  }
  Py_XDECREF(value);

  /* the acquire borrows the iterable; a method it calls holds its own */
  r = KosContext_IterResume(ctx, iterable, &kos_called_acquire_resume_kind,
                            NULL);
  Py_DECREF(iterable);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &kos_called_acquire_resume_kind, NULL);
}


const KosResumeKind kos_iter_acquire_entry_kind = {
  "iter", iter_acquire_entry_resume, kos_next_state_clear,
  kos_resume_clone_object, NULL, 0, kos_next_state_traverse };

const KosResumeKind kos_iter_next_entry_kind = {
  "next", iter_next_entry_resume, kos_next_state_clear,
  kos_resume_clone_object, NULL, 0, kos_next_state_traverse };

const KosResumeKind kos_iter_send_entry_kind = {
  "send", iter_send_entry_resume, kos_next_state_clear,
  kos_resume_clone_object, NULL, 0, kos_next_state_traverse };

const KosResumeKind kos_iter_throw_entry_kind = {
  "throw", iter_throw_entry_resume, kos_next_state_clear,
  kos_resume_clone_object, NULL, 0, kos_next_state_traverse };

const KosResumeKind kos_iter_close_entry_kind = {
  "close", iter_close_entry_resume, kos_next_state_clear,
  kos_resume_clone_object, NULL, 0, kos_next_state_traverse };


/**
  Globals
*/
static inline PyObject *KosContext_GlobalsNamespace(KosContext *ctx) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *ns;

  if (! frame) {
    PyErr_SetString(PyExc_RuntimeError, "no frame for globals lookup");
    return NULL;
  }

  ns = KosDynFrame_NS(frame);
  if (! ns || ! KosNamespace_Check(ns)) {
    PyErr_SetString(PyExc_RuntimeError,
                    "frame has no namespace for globals lookup");
    return NULL;
  }

  while (KosNamespace_PARENT(ns))
    ns = KosNamespace_PARENT(ns);

  return ns;
}


// The end.
