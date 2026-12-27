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
   koskari/lib/iterate.c

   Python-surface adapters over the KosIter suite: the shared async
   stepper (anext/asend/athrow/aclose awaitable) and KosPyIter, the
   CPython iterator, generic over any KosIter provider.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


#include "lib.h"


static PyObject *iterate_str_name = NULL;


/* === Shared helpers === */


/**
   Provider display name for reprs: its __name__ when it has one, else
   NULL (no error left pending)
*/
static PyObject *iterate_display_name(PyObject *provider) {

  PyObject *name = PyObject_GetAttr(provider, iterate_str_name);
  if (! name) {
    PyErr_Clear();
    return NULL;
  }
  if (! PyUnicode_Check(name)) {
    Py_DECREF(name);
    return NULL;
  }
  return name;
}


/**
   Acquire the context the step runs on: the provider's durable
   ki_pyctx when its suite has the slot (context-level state persists
   across steps there), else a lazily created adapter-owned context.
   A suite with the slot is stepped on that context or not at all: a
   NULL return is the provider's failure, left set, and the step fails
   with it. Either way the adapter holds a reference of its own, so a
   provider cleared out from under a mid-step adapter cannot take the
   context with it. *owned reports which kind was taken: only an
   adapter-owned context is recycled or dropped between steps; a
   durable one keeps the provider's lifecycle.

   :return: 0, or -1 with the error set
*/
static int iterate_acquire_context(
    KosIterSlots *islots,
    PyObject *provider,
    KosContext **ctx_slot,
    uint8_t *owned) {

  if (*ctx_slot)
    return 0;

  if (islots->ki_pyctx) {
    KosContext *ctx = islots->ki_pyctx(provider);
    if (! ctx)
      return -1;
    Py_INCREF(ctx);
    *ctx_slot = ctx;
    *owned = 0;
    return 0;
  }

  *ctx_slot = KosContext_NewFromSnapshot(NULL, NULL);
  if (! *ctx_slot)
    return -1;
  *owned = 1;
  return 0;
}


/**
   Step the provider under a drive on the adapter's context. Each step
   is a boundary into that context and takes the snapshot in force
   here, as a call from Python into Koskari does. The provider's busy
   check (ki_busy) runs before the drive begins: the context may be the
   provider's durable one, shared with a drive in flight through another
   adapter, and beginning a drive on it would replace that drive's
   breaker and terminal flag, and ending one would flush registers into
   its frame and move its staged delivery. method names the Python method driving, for the
   refusal's wording, or is NULL. s is the calling thread's record.
*/
static KosIterStepResult iterate_suite_step(
    KosTlsState *s,
    KosContext **ctx_slot,
    uint8_t *ctx_owned,
    KosIterSlots *islots,
    PyObject *provider,
    PyObject *send_val,
    const char *method,
    PyObject **out) {

  if (iterate_acquire_context(islots, provider, ctx_slot, ctx_owned) < 0)
    return KOS_ITER_ERROR;

  if (islots->ki_busy && islots->ki_busy(provider, method))
    return KOS_ITER_ERROR;

  {
    KosIterStepResult r;

    KosContext_TakeSnapshot(*ctx_slot, s);
    KosContext_EvalEnter(*ctx_slot, kos_tls_thread_state(s));
    r = islots->ki_step(*ctx_slot, provider, send_val, out);
    KosContext_EvalExit(*ctx_slot);
    return r;
  }
}


/**
   Throw into the provider under a drive on the adapter's context, with
   the snapshot and the busy check ahead of the drive for the reasons
   iterate_suite_step gives, worded for method when it is given
*/
static KosIterStepResult iterate_suite_throw(
    KosTlsState *s,
    KosContext **ctx_slot,
    uint8_t *ctx_owned,
    KosIterSlots *islots,
    PyObject *provider,
    PyObject *throw_typ,
    PyObject *throw_exc,
    const char *method,
    PyObject **out) {

  if (iterate_acquire_context(islots, provider, ctx_slot, ctx_owned) < 0)
    return KOS_ITER_ERROR;

  if (islots->ki_busy && islots->ki_busy(provider, method))
    return KOS_ITER_ERROR;

  {
    KosIterStepResult r;

    KosContext_TakeSnapshot(*ctx_slot, s);
    KosContext_EvalEnter(*ctx_slot, kos_tls_thread_state(s));
    r = islots->ki_throw(*ctx_slot, provider, throw_typ, throw_exc, out);
    KosContext_EvalExit(*ctx_slot);
    return r;
  }
}


/**
   Make the drive context reusable after a completion at its root
   (KosContext_Recycle), so the next step reuses the same context
   instead of freeing and reallocating one per element. An owned context
   the recycle cannot account for is freed instead. A durable provider
   context is recycled only when its suite declares it stateless
   between steps (ki_pyctx_recyclable); otherwise it is left alone --
   its lifecycle belongs to the provider.
*/
static void iterate_reset_context(
    KosIterSlots *islots,
    KosContext **ctx_slot,
    uint8_t *owned) {

  KosContext *ctx = *ctx_slot;

  if (! ctx)
    return;

  if (! *owned) {
    if (islots->ki_pyctx_recyclable)
      (void) KosContext_Recycle(ctx);
    return;
  }

  if (KosContext_Recycle(ctx) < 0) {
    Py_CLEAR(*ctx_slot);
    *owned = 0;
  }
}


/* === KosIterStepper === */


/**
   The awaitable returned by the anext/asend/athrow/aclose adapters.
   Each drive steps the provider through its suite, running grafted
   frames on the stepper's own context and rendering outcomes into the
   Python coroutine protocol.
*/
typedef struct {
  PyObject_HEAD
  PyObject *provider;     /* KosIter provider; NULL once spent */
  KosIterSlots *islots;   /* provider's suite; resolved once (static) */
  KosContext *ctx;        /* drive context, a reference of our own
                             (see iterate_acquire_context) */
  PyObject *send_value;   /* value to send into the provider */
  PyObject *throw_typ;
  PyObject *throw_exc;

  /* the yes/no state, a byte each, after the pointers: the object
     stays within one cache line. TODO: is_throw, closing, awaiting,
     running and started describe one lifecycle (primed, running,
     awaiting, spent) and belong in a state enumeration or a flags
     byte; ctx_owned and drive_mode are the two independent bits. */
  uint8_t ctx_owned;      /* ctx is adapter-owned: recycled between
                             steps, not the provider's durable one */
  uint8_t is_throw;       /* made by athrow or aclose: first drive
                             delivers the throw pair */
  uint8_t thrown;         /* the pair came through throw() instead */
  uint8_t closing;        /* aclose result mapping at terminal outcomes */
  uint8_t awaiting;       /* mid-step await in flight: this stepper
                             resumes it by driving ctx->py_await_iter;
                             dropped, it leaves the step and the busy
                             mark to the provider */
  uint8_t drive_mode;     /* in-flight work on ctx: 0 provider-flavor
                             (yield is the element, return is
                             exhaustion), 1 value graft (the frame
                             return is the element) */
  /* a drive or a close is on the C stack: a re-entrant drive or close
     from the body or its cleanup is refused */
  uint8_t running;
  uint8_t started;        /* the first drive has run: a send now feeds
                             the step in flight, not the primed state */
  PyObject **ret;         /* an am_send caller's result slot while its
                             drive runs, else NULL: a yielded element
                             is stored there instead of being wrapped
                             in a StopIteration */
} KosIterStepper;


static KosEvaluatedTypeObject KosIterStepperType;


/**
   End a mid-await step without running anything of it: mark the
   provider finished-exhausted, clear the awaiting mark, and free what
   is left of the chain on the stepper's context, memory only, as a
   context's clear frees it. No eval.
*/
static void stepper_spend(KosIterStepper *st) {

  KosIterSlots *islots;

  if (st->provider && KosIter_CheckSlots(st->provider, &islots))
    islots->ki_finish(st->provider, 1);
  st->awaiting = 0;

  /* the step is over: a continuation captured in it is dead, as at a
     yield to Python. The finish recycles a generator's context only
     while the chain is on it, and a close whose cleanup yielded froze
     the span off. */
  Py_CLEAR(KosContext_TOKEN(st->ctx));

  /* a context the finish did not recycle still holds what the step
     left */
  KosContext_ReleaseChain(st->ctx);
}


/**
   Mid-await abandonment: the live chain sits on the stepper's context,
   so the provider's own close cannot reach it. Close the chain through
   that context (kos_close_drive) so finally/with cleanup runs, then
   spend the step (stepper_spend). An explicit close of the stepper
   comes here (CPython 3.13 asend.close semantics); a drop does not.
   The error the close owes is held in the out-params, for the caller
   to raise; none is left set.
*/
static void stepper_abandon_drive(
    KosIterStepper *st,
    PyObject **typ,
    PyObject **val,
    PyObject **tb) {

  *typ = NULL;
  *val = NULL;
  *tb = NULL;

  /* A context whose chain is gone has nothing to close: its recycle
     released the chain already, and the pending awaitable goes with
     the context. One the collector cleared lost the chain without its
     cleanup, which the close drive refuses and reports. */
  if (KosContext_DYN_TOP(st->ctx)
      || (KosContext_FLAGS(st->ctx) & KOS_CTX_CLEARED))
    (void) kos_close_drive(st->ctx, st->provider, typ, val, tb);

  stepper_spend(st);
}


/**
   Drop what the stepper holds; the clear, the dealloc and a finished
   step all come here, and nothing here runs the provider. A stepper
   dropped mid-await releases only its claim, as CPython's asend
   awaitable does: the step stays in flight on the provider's durable
   context, the provider still busy, and the provider's own finalizer
   closes it. The context goes before the provider, so a provider
   whose last reference this is finds no claim of ours on its context
   when its finalizer runs. Only a context of the stepper's own, which
   dies with it, has its step spent here (stepper_spend),
   exception-fenced: nothing else could reach that chain.
*/
static void stepper_release_state(KosIterStepper *st) {

  if (st->awaiting && st->ctx && st->ctx_owned) {
    PyObject *fence_typ, *fence_val, *fence_tb;

    PyErr_Fetch(&fence_typ, &fence_val, &fence_tb);
    stepper_spend(st);
    PyErr_Restore(fence_typ, fence_val, fence_tb);
  }
  st->awaiting = 0;

  Py_CLEAR(st->ctx);
  st->ctx_owned = 0;

  Py_CLEAR(st->provider);
  Py_CLEAR(st->send_value);
  Py_CLEAR(st->throw_typ);
  Py_CLEAR(st->throw_exc);
  st->drive_mode = 0;
}


static void stepper_dealloc(PyObject *self) {

  PyObject_GC_UnTrack(self);
  stepper_release_state((KosIterStepper *) self);
  Py_TYPE(self)->tp_free(self);
}


static int stepper_traverse(PyObject *self, visitproc visit, void *arg) {

  KosIterStepper *st = (KosIterStepper *) self;

  Py_VISIT(st->provider);
  Py_VISIT(st->send_value);
  Py_VISIT(st->throw_typ);
  Py_VISIT(st->throw_exc);
  Py_VISIT(st->ctx);

  return 0;
}


static int stepper_clear(PyObject *self) {

  stepper_release_state((KosIterStepper *) self);
  return 0;
}


/* The iterator a Python awaiter steps (KosAwaitIter, coro.h): the
   stepper is an awaitable and no iterator, with no iter or next slot
   of its own. */
static PyObject *stepper_await(PyObject *self) {

  return KosAwaitIter_New(self);
}


/**
   Terminal result mapping shared by the eval-driven and step-shortcut
   completions: exhaustion becomes StopIteration for throw/close
   flavored drives and StopAsyncIteration (with payload rules) for
   send-flavored ones. payload is consumed.
*/
static PyObject *stepper_finish_exhausted(
    KosIterStepper *st,
    PyObject *payload,
    int quiet_throw) {

  if (st->closing || quiet_throw || ! payload || payload == Py_None) {
    Py_XDECREF(payload);
    if (st->closing || quiet_throw)
      PyErr_SetNone(PyExc_StopIteration);
    else
      PyErr_SetNone(PyExc_StopAsyncIteration);
    return NULL;
  }

  {
    PyObject *exc = koskari_StopAsyncIteration_FromValue(payload);
    Py_DECREF(payload);
    if (exc) {
      PyErr_SetObject((PyObject *) Py_TYPE(exc), exc);
      Py_DECREF(exc);
    } else if (! PyErr_Occurred()) {
      PyErr_SetNone(PyExc_StopAsyncIteration);
    }
  }
  return NULL;
}


/**
   Complete an __anext__ step. An am_send caller takes the yielded
   element through its result slot, reported as PYGEN_RETURN with no
   exception. For a send method caller the element, None included, is
   carried by a StopIteration instance built here and raised by
   kos_raise_stop_instance, as CPython's async_gen_unwrap_value raises
   every yielded element through _PyGen_SetStopIterationValue. val
   consumed.

   Passing a bare value instead, to let CPython defer building the
   exception instance, was measured and does not help: the await
   machinery normalizes it downstream, so the instance is built either
   way.
*/
static PyObject *stepper_finish_yield(KosIterStepper *st, PyObject *val) {

  if (st->ret) {
    *st->ret = val;
    return NULL;
  }

  {
    PyObject *exc = PyObject_CallOneArg(PyExc_StopIteration,
                                        val ? val : Py_None);
    Py_XDECREF(val);
    if (exc)
      kos_raise_stop_instance(exc);
    return NULL;
  }
}


/**
   Resume the context's in-flight __await__ iterator with the sent value.
   Outcomes: 1 with *still set -- the awaitable yielded again (hand
   *still to the event loop); 0 -- completed or failed, awaiting
   cleared, with the completion in *hsend or the failure in the
   httyp/htexc pair for the eval ingress. send_val is consumed.
*/
static int stepper_resume_await(
    KosIterStepper *st,
    PyObject *send_val,
    PyObject **still,
    PyObject **hsend,
    PyObject **httyp,
    PyObject **htexc) {

  PyObject *it = KosContext_PY_AWAIT_ITER(st->ctx);
  PyObject *step;

  if (! it) {
    /* stale flag with no iterator in flight */
    st->awaiting = 0;
    Py_XDECREF(send_val);
    return 0;
  }

  {
    PySendResult r;

    /* the awaitable runs on the provider's behalf: its context is the
       active one for the step */
    Py_INCREF(it);
    kos_domain_push_scope(st->ctx);
    r = kos_iter_send(it, send_val ? send_val : Py_None, &step);
    kos_domain_pop_scope(st->ctx);
    Py_DECREF(it);
    Py_XDECREF(send_val);

    if (r == PYGEN_NEXT) {
      *still = step;
      return 1;
    }

    if (r == PYGEN_ERROR) {
      /* the awaitable failed: deliver the exception into the provider
         at the await point (raise-at-await shape) */
      PyObject *tb = NULL;
      PyErr_Fetch(httyp, htexc, &tb);
      PyErr_NormalizeException(httyp, htexc, &tb);
      if (*htexc && tb)
        PyException_SetTraceback(*htexc, tb);
      Py_XDECREF(tb);
      Py_CLEAR(KosContext_PY_AWAIT_ITER(st->ctx));
      st->awaiting = 0;
      return 0;
    }

    /* PYGEN_RETURN: the completion, owned, never NULL */
    Py_CLEAR(KosContext_PY_AWAIT_ITER(st->ctx));
    st->awaiting = 0;
    *hsend = step;
    return 0;
  }
}


/**
   Drive one step of the provider and render the outcome into the
   Python coroutine protocol. Suite entries run against the provider's
   durable context when its suite has one, else the adapter-owned context;
   installed work runs there via koskari_eval, and mid-work awaits are
   resumed by driving that context's in-flight await iterator.

   The two provider arrangements differ only at the marked points: a
   durable-context provider's suspended work receives sends and throws
   through the eval entry ingress and treats every root return as
   exhaustion, while a fresh-step provider receives throws through
   ki_throw, marks a value graft's root return as the element
   (drive_mode 1), and converts a root StopIteration to exhaustion.
   send_val, throw_typ, and throw_exc are owned and consumed.
*/
static PyObject *stepper_drive(
    KosIterStepper *st,
    KosIterSlots *islots,
    int durable,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc);


/**
   A mapped function's StopIteration truncates THIS drive -- never a
   fabricated None element through the coroutine surface -- but does
   not close the provider: builtins.map resumes from the next source
   element, and so does the sync surface, where the StopIteration
   rides the iteration protocol untouched. A thrown StopIteration
   (athrow) is not a truncation and propagates.

   :return: 1 when the pending error was a truncation, with *out set
            to the drive's result; 0 to leave the error to the caller
*/
static int stepper_take_truncation(
    KosIterStepper *st,
    KosIterSlots *islots,
    int durable,
    PyObject **out) {

  if (durable || st->is_throw || st->thrown || ! PyErr_Occurred()
      || ! PyErr_ExceptionMatches(PyExc_StopIteration))
    return 0;

  PyErr_Clear();
  islots->ki_finish(st->provider, 0);
  iterate_reset_context(islots, &st->ctx, &st->ctx_owned);
  *out = stepper_finish_exhausted(st, NULL, st->is_throw);
  return 1;
}


/**
   Map a pending exception onto the async-generator surface: a close
   that reached its GeneratorExit completes, and a StopIteration
   escaping into the await machinery would read as a clean return of
   its value, so the protocol wraps it with the cause preserved.
*/
static void stepper_map_pending_error(KosIterStepper *st) {

  if (st->closing && PyErr_Occurred()
      && PyErr_ExceptionMatches(PyExc_GeneratorExit)) {
    PyErr_Clear();
    PyErr_SetNone(PyExc_StopIteration);
    return;
  }

  if (PyErr_Occurred() && PyErr_ExceptionMatches(PyExc_StopIteration))
    _PyErr_FormatFromCause(PyExc_RuntimeError,
                           "async generator raised StopIteration");
}


/**
   Whether exc, given to a step that found its provider already
   finished, is owed back to the caller: it came through throw(), and
   is not one a close completes on, GeneratorExit or
   StopAsyncIteration.
*/
static inline int stepper_throw_unanswered(
    KosIterStepper *st,
    PyObject *exc) {

  return st->thrown && exc
      && ! (st->closing
            && (PyErr_GivenExceptionMatches(exc, PyExc_GeneratorExit)
                || PyErr_GivenExceptionMatches(
                    exc, PyExc_StopAsyncIteration)));
}


static PyObject *stepper_drive(
    KosIterStepper *st,
    KosIterSlots *islots,
    int durable,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc) {

  PyObject *hsend = NULL;        /* owned; eval ingress */
  PyObject *httyp = NULL;
  PyObject *htexc = NULL;
  int eval_pending = 0;          /* enter the eval without a suite step */
  KosTlsState *s = NULL;         /* the step's, passed on to its eval */

  if (st->awaiting && st->ctx) {
    /* Mid-work await: drive the context's in-flight awaitable; its
       completion re-enters the eval, its failure enters through
       the eval throw ingress. */
    if (! throw_typ) {
      PyObject *still = NULL;
      int rr = stepper_resume_await(
          st, send_val, &still, &hsend, &httyp, &htexc);
      send_val = NULL;
      if (rr) {
        Py_XDECREF(throw_exc);
        return still;
      }
      eval_pending = 1;
    } else {
      /* throw into a mid-work await: eval ingress delivers it */
      st->awaiting = 0;
      httyp = throw_typ;
      htexc = throw_exc;
      throw_typ = NULL;
      throw_exc = NULL;
      Py_XDECREF(send_val);
      send_val = NULL;
      eval_pending = 1;
    }
  }

  if (! eval_pending) {
    PyObject *out = NULL;
    KosIterStepResult r;
    /* the method a refusal answers, worded as CPython's: an asend
       is refused as anext() is */
    const char *method = st->closing ? "aclose"
        : st->is_throw ? "athrow" : "anext";

    s = kos_tls_current();

    if (throw_exc && ! durable) {
      r = iterate_suite_throw(s, &st->ctx, &st->ctx_owned, islots,
                              st->provider, throw_typ, throw_exc, method,
                              &out);
      Py_CLEAR(throw_typ);
      Py_CLEAR(throw_exc);
    } else {
      /* A durable provider's throw pair rides the eval ingress below,
         delivered at the suspended point inside its chain. */
      r = iterate_suite_step(s, &st->ctx, &st->ctx_owned, islots,
                             st->provider, send_val, method, &out);
    }

    switch (r) {
      case KOS_ITER_VALUE:
        Py_XDECREF(send_val);
        Py_XDECREF(throw_typ);
        Py_XDECREF(throw_exc);
        return stepper_finish_yield(st, out);

      case KOS_ITER_EXHAUSTED:
        /* Already-finished shortcut, as CPython has it: an exception
           given to throw() is raised as it is, an athrow completes
           quietly, a send-flavored drive raises StopAsyncIteration. */
        Py_XDECREF(send_val);
        if (stepper_throw_unanswered(st, throw_exc)) {
          Py_XDECREF(out);
          PyErr_Restore(throw_typ, throw_exc,
                        PyException_GetTraceback(throw_exc));
          return NULL;
        }
        Py_XDECREF(throw_typ);
        Py_XDECREF(throw_exc);
        return stepper_finish_exhausted(st, out, st->is_throw);

      case KOS_ITER_ERROR: {
        PyObject *truncated = NULL;

        Py_XDECREF(send_val);
        Py_XDECREF(throw_typ);
        Py_XDECREF(throw_exc);
        if (stepper_take_truncation(st, islots, durable, &truncated))
          return truncated;
        stepper_map_pending_error(st);
        return NULL;
      }

      case KOS_ITER_INSTALLED:
        st->drive_mode = 0;
        break;

      case KOS_ITER_INSTALLED_VALUE:
        st->drive_mode = 1;
        break;

      default:
        Py_XDECREF(out);
        Py_XDECREF(send_val);
        Py_XDECREF(throw_typ);
        Py_XDECREF(throw_exc);
        PyErr_SetString(PyExc_SystemError,
                        "provider returned an unexpected step result");
        return NULL;
    }

    if (durable) {
      hsend = send_val;
      httyp = throw_typ;
      htexc = throw_exc;
      send_val = NULL;
      throw_typ = NULL;
      throw_exc = NULL;
    } else {
      Py_CLEAR(send_val);
    }
  }

  {
    KosOpResult res = koskari_eval(st->ctx, s, hsend, httyp, htexc);
    Py_CLEAR(hsend);
    Py_CLEAR(httyp);
    Py_CLEAR(htexc);

    if (res.kind == KOS_RES_AWAIT) {
      st->awaiting = 1;   /* drive_mode persists across the await */
      return res.val;
    }
    st->awaiting = 0;

    switch (res.kind) {
      case KOS_RES_RETURN:
        if (st->drive_mode == 1) {
          st->drive_mode = 0;
          islots->ki_finish(st->provider, 0);
          iterate_reset_context(islots, &st->ctx, &st->ctx_owned);
          return stepper_finish_yield(st, res.val);
        }
        islots->ki_finish(st->provider, 1);
        iterate_reset_context(islots, &st->ctx, &st->ctx_owned);
        return stepper_finish_exhausted(st, res.val, 0);

      case KOS_RES_YIELD:
        st->drive_mode = 0;
        /* the step is one evaluation: a continuation captured in it
           is dead once the step is back in Python, with its value or
           with a close it ignored */
        Py_CLEAR(KosContext_TOKEN(st->ctx));
        if (st->closing) {
          islots->ki_finish(st->provider, 1);
          Py_XDECREF(res.val);
          PyErr_SetString(PyExc_RuntimeError,
                          "async generator ignored GeneratorExit");
          return NULL;
        }
        islots->ki_finish(st->provider, 0);
        return stepper_finish_yield(st, res.val);

      case KOS_RES_RAISE:
      case KOS_RES_FATAL:
      default: {
        PyObject *truncated = NULL;

        st->drive_mode = 0;
        /* Exhaustion surfacing at the context root: the provider's step
           ended its iteration. */
        if (stepper_take_truncation(st, islots, durable, &truncated))
          return truncated;

        {
          /* The teardown runs Python code; fence the surfaced
             exception across it. */
          PyObject *ftyp, *fval, *ftb;
          PyErr_Fetch(&ftyp, &fval, &ftb);
          islots->ki_finish(st->provider, durable ? 1 : 0);
          iterate_reset_context(islots, &st->ctx, &st->ctx_owned);
          PyErr_Restore(ftyp, fval, ftb);
        }

        stepper_map_pending_error(st);
        if (! PyErr_Occurred())
          PyErr_SetNone(PyExc_StopAsyncIteration);
        return NULL;
      }
    }
  }
}


/**
   Refuse a second await of the stepper with CPython's wording for its
   method: "cannot reuse already awaited __anext__()/asend()", or the
   aclose()/athrow() form for a throw or a close.
*/
static void stepper_set_reuse_error(KosIterStepper *st) {
  PyErr_SetString(PyExc_RuntimeError,
                  (st->is_throw || st->closing)
                  ? "cannot reuse already awaited aclose()/athrow()"
                  : "cannot reuse already awaited __anext__()/asend()");
}


static PyObject *stepper_iternext(PyObject *self) {

  KosIterStepper *st = (KosIterStepper *) self;
  KosIterSlots *islots = st->islots;

  if (! st->provider) {
    stepper_set_reuse_error(st);
    return NULL;
  }

  /* The body being driven can reach this stepper and drive it again;
     refused as CPython refuses a running generator, before anything
     the outer drive still uses could be released. */
  if (st->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }

  {
    PyObject *send_val = st->send_value;
    PyObject *throw_typ = st->throw_typ;
    PyObject *throw_exc = st->throw_exc;
    PyObject *res;
    /* Durable here means generator-style: suspended state lives in
       the provider's context between steps. A provider whose durable
       context is recyclable is stateless between steps and keeps the
       fresh-step drive semantics (ki_throw ingress, StopIteration
       exhaustion, value-graft returns). A durable context that cannot
       be had fails the step with the provider's error. */
    int durable = 0;

    if (islots->ki_pyctx && ! islots->ki_pyctx_recyclable) {
      if (! islots->ki_pyctx(st->provider))
        return NULL;
      durable = 1;
    }

    st->send_value = NULL;
    st->throw_typ = NULL;
    st->throw_exc = NULL;

    st->running = 1;
    st->started = 1;
    res = stepper_drive(st, islots, durable, send_val, throw_typ,
                        throw_exc);
    st->running = 0;
    /* The step ended, in a value, exhaustion or an error: the
       awaitable is spent, and a second await meets the guard above. A
       mid-step await keeps the state for its resume. */
    if (! st->awaiting) {
      PyObject *ftyp, *fval, *ftb;

      PyErr_Fetch(&ftyp, &fval, &ftb);
      stepper_release_state(st);
      PyErr_Restore(ftyp, fval, ftb);
    }
    return res;
  }
}


/**
   The coroutine protocol's send. Before the first drive the stepper
   holds what asend, athrow or aclose primed it with, and the starting
   send(None) leaves that in place, as CPython's awaitables do: an
   asend takes a non-None value in place of its own, while an athrow
   or aclose refuses one. After the first drive a send feeds the await
   in flight.
*/
static PyObject *stepper_send(PyObject *self, PyObject *value) {

  KosIterStepper *st = (KosIterStepper *) self;

  /* A send from the body this stepper is driving: refused before the
     fields are written, since the drive has already taken what they
     held and a value left here would be the next resume's send. */
  if (st->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }

  /* A spent awaitable refuses from the state it was primed with,
     before a send could overwrite it. */
  if (! st->provider)
    return stepper_iternext(self);

  if (! st->started) {
    if (st->is_throw) {
      if (value && value != Py_None) {
        PyErr_SetString(PyExc_RuntimeError,
                        "can't send non-None value to a just-started"
                        " coroutine");
        return NULL;
      }
      return stepper_iternext(self);
    }
    if (! value || value == Py_None)
      return stepper_iternext(self);
  }

  Py_XINCREF(value);
  Py_CLEAR(st->send_value);
  st->send_value = value;
  st->thrown = 0;
  Py_CLEAR(st->throw_typ);
  Py_CLEAR(st->throw_exc);

  return stepper_iternext(self);
}


/* The coroutine protocol's throw: typ and exc are the normalized
   pair, both consumed. */
static PyObject *stepper_throw(PyObject *self, PyObject *typ, PyObject *exc) {

  KosIterStepper *st = (KosIterStepper *) self;

  /* A throw from the body this stepper is driving: refused before the
     fields are written, as in stepper_send. */
  if (st->running) {
    Py_DECREF(typ);
    Py_DECREF(exc);
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }

  st->thrown = 1;
  Py_CLEAR(st->send_value);
  Py_CLEAR(st->throw_typ);
  Py_CLEAR(st->throw_exc);
  st->throw_typ = typ;
  st->throw_exc = exc;

  return stepper_iternext(self);
}


#if PY_MINOR_VERSION >= 10
/**
   The send slot asyncio's task step and PyIter_Send use: the same
   drive as send, with a yielded element reported as a value through
   the result slot instead of a StopIteration.
*/
static PySendResult stepper_am_send(
    PyObject *self, PyObject *value, PyObject **result) {

  KosIterStepper *st = (KosIterStepper *) self;
  PyObject *ret = NULL;
  PyObject *res;

  st->ret = &ret;
  res = stepper_send(self, value);
  st->ret = NULL;
  if (res) {
    *result = res;
    return PYGEN_NEXT;
  }
  if (ret) {
    *result = ret;
    return PYGEN_RETURN;
  }

  /* A step that completed by raising StopIteration, as an athrow or
     aclose awaitable does, is a return to a send-slot caller: the
     slot's contract reports the value, never the exception, which a
     coroutine awaiting through this slot would otherwise turn into
     "coroutine raised StopIteration". */
  if (PyErr_ExceptionMatches(PyExc_StopIteration)) {
    if (PyGen_FetchStopIterationValue(&ret) < 0) {
      *result = NULL;
      return PYGEN_ERROR;
    }
    *result = ret;
    return PYGEN_RETURN;
  }
  *result = NULL;
  return PYGEN_ERROR;
}
#endif


static PyObject *stepper_close(PyObject *self) {

  KosIterStepper *st = (KosIterStepper *) self;

  /* A close from the body this stepper is driving, or from the cleanup
     a close of it is running: refused before the state the outer call
     still uses is released. */
  if (st->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }

  /* Close cascades are terminal (loop shutdown, task destruction, GC
     of an abandoned chain), so closing a step's awaitable closes the
     provider too -- CPython 3.13+ semantics, applied uniformly. A
     stepper abandoned mid-await closes through its context (the live
     chain sits there) and raises what the close owes to this caller,
     once its state is released; otherwise the provider's own close
     runs its teardown (a provider another stepper is actively driving
     declines internally). Both run the provider's cleanup, which can
     reach this stepper, so the running mark is held across each as a
     drive holds it: a send, throw or close arriving from the cleanup
     is refused, and the context and provider the close is using stay
     the stepper's until it is done with them. */
  if (st->awaiting && st->ctx) {
    PyObject *typ, *val, *tb;

    st->running = 1;
    stepper_abandon_drive(st, &typ, &val, &tb);
    st->running = 0;
    stepper_release_state(st);
    if (typ) {
      PyErr_Restore(typ, val, tb);
      return NULL;
    }
    Py_RETURN_NONE;
  }

  if (st->provider) {
    KosIterSlots *islots;
    if (KosIter_CheckSlots(st->provider, &islots)) {
      PyObject *ftyp, *fval, *ftb;
      PyErr_Fetch(&ftyp, &fval, &ftb);
      st->running = 1;
      (void) islots->ki_close(st->provider);
      st->running = 0;
      PyErr_Clear();
      PyErr_Restore(ftyp, fval, ftb);
    }
  }

  stepper_release_state(st);
  Py_RETURN_NONE;
}


/* The names the native methods take in the type's dict
   (stepper_native_methods). */
static PyMethodDef stepper_methods[] = {
  KOS_NATIVE_RESERVE("send"),
  KOS_NATIVE_RESERVE("throw"),
  KOS_NATIVE_RESERVE("close"),
  { NULL, NULL, 0, NULL },
};


static PyAsyncMethods stepper_async_methods = {
  .am_await = stepper_await,
#if PY_MINOR_VERSION >= 10
  .am_send = stepper_am_send,
#endif
};


static PyObject *stepper_repr(PyObject *self) {

  return PyUnicode_FromFormat("<async_generator_asend at %p>", self);
}


/**
   Take the step of a stepper not yet started as a request on the live
   frame, with kind as the request's resume: a next, or a throw of what
   the stepper was primed with. The provider reference moves to the
   resume's state, returned in *provider, and the stepper is spent, so
   a later use of it meets the reuse guard. A caller answers the
   result through RESULT_ENTRY with kind and *provider, after
   RESULT_REPROLOGUE for a REPROLOGUE.
*/
static inline KosOpResult stepper_request_step(
    KosContext *ctx,
    KosIterStepper *st,
    const KosResumeKind *kind,
    PyObject **provider) {

  KosIterRequest req;
  KosOpResult r;

  *provider = st->provider;
  st->provider = NULL;
  kos_iter_request_set_next(&req, *provider);
  req.send = st->send_value;

  if (st->is_throw || st->thrown) {
    r = KosContext_ThrowResumeRequest(ctx, &req, st->throw_typ,
                                      st->throw_exc, kind, NULL, *provider);
    /* A throw that found the provider already finished did nothing:
       the end is in hand, StopIteration pending for the resume set on
       the frame. An exception given to throw() is raised as it is, with
       no resume to judge it. An athrow completes quietly with None, as
       CPython's does, staged for that resume; a provider that took the
       throw and then ended raises StopAsyncIteration through it; aclose
       answers at either end through its own kind. */
    if (r.kind == KOS_RES_RESUME
        && stepper_throw_unanswered(st, st->throw_exc)
        && PyErr_ExceptionMatches(PyExc_StopIteration)) {
      KosDynFrame *frame = KosContext_FRAME(ctx);

      KosDynFrame_RESUME_KIND(frame) = NULL;
      KosDynFrame_RESUME_STATE(frame) = NULL;
      PyErr_Restore(st->throw_typ, st->throw_exc,
                    PyException_GetTraceback(st->throw_exc));
      st->throw_typ = NULL;
      st->throw_exc = NULL;
      r = EVAL_RAISE();

    } else if (! st->closing && r.kind == KOS_RES_RESUME
        && PyErr_ExceptionMatches(PyExc_StopIteration)) {
      PyErr_Clear();
      KosContext_StageDelivery(ctx, Py_NewRef(Py_None));
      r = EVAL_REPROLOGUE();
    }
    /* A close refused before it deferred with the GeneratorExit come
       back: a provider with no body to take it, a transform, closed
       itself in answer. It reaches the close kind as a generator's
       does, a failed delivery its resume reads as the close done. */
    if (st->closing && r.kind == KOS_RES_RAISE
        && PyErr_ExceptionMatches(PyExc_GeneratorExit)) {
      KosDynFrame *frame = KosContext_FRAME(ctx);

      KosDynFrame_RESUME_KIND(frame) = kind;
      KosDynFrame_RESUME_STATE(frame) = *provider;
      r = EVAL_RESUME(NULL);
    }
  } else {
    r = KosContext_NextResumeRequest(ctx, &req, kind, NULL, *provider);
  }

  Py_CLEAR(st->send_value);
  Py_CLEAR(st->throw_typ);
  Py_CLEAR(st->throw_exc);

  /* a request that failed before it deferred (the provider busy, a
     throw into no provider) set no resume, so the provider reference
     that moved here has no owner but this frame: release it */
  if (r.kind == KOS_RES_RAISE)
    Py_DECREF(*provider);
  return r;
}


/**
   The await suite's kind. A stepper not yet started stands for one
   step of its provider, taken here as a next or throw request on the
   await frame, with the resume the adapter's priming chose completing
   the frame with the element, the end, or the close's None; the
   provider reference moves to the resume's state and the stepper is
   spent, so a later await from Python meets the reuse guard. A
   stepper already started -- its step running, or suspended under
   whoever stepped it -- is refused here with the reuse error CPython
   gives a second await of its method, and is left to that stepper's
   owner. A spent one is awaited through its protocol, which refuses
   it the same way.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_await_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosIterStepper *st = (KosIterStepper *) value;
  const KosResumeKind *kind;
  PyObject *provider;
  KosOpResult r;

  if (! value)
    return EVAL_RAISE();

  /* started: its step is in flight under whoever stepped it */
  if (st->provider && (st->started || st->awaiting || st->running)) {
    stepper_set_reuse_error(st);
    Py_DECREF(value);
    RESULT_RAISE();
  }

  /* spent: its protocol refuses the reuse */
  if (! st->provider)
    TAILCALL(kos_await_python, ctx, state, value);

  kind = st->closing ? &kos_aclose_resume_kind : &kos_astep_resume_kind;
  r = stepper_request_step(ctx, st, kind, &provider);
  Py_DECREF(value);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, kind, provider);
}

KOS_RESUME_KIND_AS_IS_DUD(stepper_await_kind, "await step",
                          stepper_await_resume);


/* === The stepper's methods called by name ===

   send, throw and close are native methods (callable.h).
   Called from Koskari each puts its entry on the calling evaluator
   with the stepper as its state: a stepper not yet started has its
   step taken there as the await kind takes it, with a kind that
   answers in the coroutine protocol, so an await in the provider
   suspends the caller and the call completes when the step does.
   Called from Python each is the stepper's own drive, which hands the
   caller what the step awaits. */


/**
   Refuse an entry on a stepper that has no step to give: one whose
   step is on the C stack, as CPython refuses a running generator; one
   already spent, or started and left in flight under whoever stepped
   it, with the reuse error. Returns 1 with the error set.
*/
static int stepper_entry_refused(KosIterStepper *st) {

  if (st->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return 1;
  }
  if (! st->provider || st->started || st->awaiting) {
    stepper_set_reuse_error(st);
    return 1;
  }
  return 0;
}


/**
   The step kind of an entry: the answer of the awaited step's kind in
   the coroutine protocol's words. An element raises StopIteration
   carrying it; the end, the provider's StopIteration, raises
   StopAsyncIteration; any other failure declines. The state is the
   owned provider.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_stepped_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  int ended = iter_frame_step_end(ctx, (PyObject *) state, value,
                                  PyExc_StopIteration, "stepped");

  if (value) {
    PyObject *exc = PyObject_CallOneArg(PyExc_StopIteration, value);

    Py_DECREF(value);
    if (exc)
      kos_raise_stop_instance(exc);
  } else if (ended > 0) {
    iter_frame_raise_async_end();
  }
  return EVAL_RAISE();
}


/**
   The close-step kind of an entry: the answer of the awaited close's
   kind in the coroutine protocol's words. The end, or a GeneratorExit
   the body let through, raises StopIteration; an element is a refused
   close; any other failure declines.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_closed_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (iter_frame_close_end(ctx, (PyObject *) state, value, "stepped close",
                           "async generator ignored GeneratorExit"))
    PyErr_SetNone(PyExc_StopIteration);
  return EVAL_RAISE();
}


/**
   The two kinds' abandon: the live frame gives up its step with no
   delivery. The provider is finished as not exhausted, so it can be
   stepped again.
*/
static void stepper_stepped_state_abandon(void *state) {

  PyObject *iter = (PyObject *) state;
  KosIterSlots *islots;

  if (iter && KosIter_CheckSlots(iter, &islots))
    kos_iter_finish(iter, islots, 0);
}


/* Every stepper kind's clear: the one owned object is released. */
static void stepper_state_clear(void *state) {
  Py_XDECREF((PyObject *) state);
}


/* Every stepper kind's traverse: the state is one owned object. */
static int stepper_state_traverse(void *state, visitproc visit, void *arg) {
  Py_VISIT((PyObject *) state);
  return 0;
}


static KOS_RESUME_KIND_STEP(stepper_stepped_kind, "send",
                            stepper_stepped_resume,
                            stepper_state_clear, kos_resume_clone_object,
                            stepper_state_traverse,
                            stepper_stepped_state_abandon);

static KOS_RESUME_KIND_STEP(stepper_closed_kind, "send",
                            stepper_closed_resume,
                            stepper_state_clear, kos_resume_clone_object,
                            stepper_state_traverse,
                            stepper_stepped_state_abandon);


/**
   The send entry. The delivery is the value sent, NULL
   with nothing pending for none; the priming rules are stepper_send's.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_send_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosIterStepper *st = (KosIterStepper *) state;
  const KosResumeKind *kind;
  PyObject *provider;
  KosOpResult r;

  if ((! value && PyErr_Occurred()) || stepper_entry_refused(st)) {
    Py_XDECREF(value);
    Py_DECREF(st);
    return EVAL_RAISE();
  }

  if (value && value != Py_None) {
    if (st->is_throw) {
      Py_DECREF(value);
      Py_DECREF(st);
      PyErr_SetString(PyExc_RuntimeError,
                      "can't send non-None value to a just-started"
                      " coroutine");
      return EVAL_RAISE();
    }
    Py_XSETREF(st->send_value, value);
  } else {
    Py_XDECREF(value);
  }

  kind = st->closing
      ? &stepper_closed_kind : &stepper_stepped_kind;
  r = stepper_request_step(ctx, st, kind, &provider);
  Py_DECREF(st);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, kind, provider);
}


/* The throw entry: the delivery, an exception instance, takes the
   place of what the stepper was primed with. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_throw_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosIterStepper *st = (KosIterStepper *) state;
  const KosResumeKind *kind;
  PyObject *provider;
  KosOpResult r;

  if (! value || stepper_entry_refused(st)) {
    Py_XDECREF(value);
    Py_DECREF(st);
    return EVAL_RAISE();
  }

  st->thrown = 1;
  Py_CLEAR(st->send_value);
  Py_XSETREF(st->throw_typ, Py_NewRef((PyObject *) Py_TYPE(value)));
  Py_XSETREF(st->throw_exc, value);

  kind = st->closing
      ? &stepper_closed_kind : &stepper_stepped_kind;
  r = stepper_request_step(ctx, st, kind, &provider);
  Py_DECREF(st);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, kind, provider);
}


/**
   The close entry. A stepper not yet started is spent and its
   provider closed from the calling frame, as the close entry of any
   iterator closes it; a spent one answers None. One started under
   another owner holds its chain on that owner's context and is
   refused with the reuse error.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult stepper_close_entry_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosIterStepper *st = (KosIterStepper *) state;
  PyObject *provider;

  if (! value && PyErr_Occurred()) {
    Py_DECREF(st);
    return EVAL_RAISE();
  }
  Py_XDECREF(value);

  if (! st->provider && ! st->running) {
    Py_DECREF(st);
    RESULT_FRAME_RETURN(ctx, Py_NewRef(Py_None), NULL);
  }
  if (stepper_entry_refused(st)) {
    Py_DECREF(st);
    return EVAL_RAISE();
  }

  provider = st->provider;
  st->provider = NULL;
  Py_CLEAR(st->send_value);
  Py_CLEAR(st->throw_typ);
  Py_CLEAR(st->throw_exc);
  Py_DECREF(st);

  RESUME_HOP(&kos_iter_close_entry_kind, ctx, provider, NULL);
}


static const KosResumeKind stepper_send_entry_kind = {
  "send", stepper_send_entry_resume, stepper_state_clear,
  kos_resume_clone_object, NULL, 0, stepper_state_traverse };

static const KosResumeKind stepper_throw_entry_kind = {
  "throw", stepper_throw_entry_resume, stepper_state_clear,
  kos_resume_clone_object, NULL, 0, stepper_state_traverse };

static const KosResumeKind stepper_close_entry_kind = {
  "close", stepper_close_entry_resume, stepper_state_clear,
  kos_resume_clone_object, NULL, 0, stepper_state_traverse };


/**
   The receiver of a native method called from Python: the count is
   checked against the definition and the receiver against owner, as a
   method descriptor checks them. Returns NULL with the error set.
*/
static PyObject *iterate_py_receiver(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    PyTypeObject *owner) {

  if (KosNative_CheckArgs(callable, nargs, kwnames) < 0)
    return NULL;
  if (! PyObject_TypeCheck(args[0], owner)) {
    PyErr_Format(PyExc_TypeError,
                 "descriptor \"%U\" for \"%s\" objects does not apply to a"
                 " \"%s\" object",
                 KosNative_Name(callable), owner->tp_name,
                 Py_TYPE(args[0])->tp_name);
    return NULL;
  }
  return args[0];
}


static PyObject *stepper_py_send(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames,
      KOS_EVALUATED_PYTYPE(KosIterStepperType));

  return self ? stepper_send(self, args[1]) : NULL;
}


static PyObject *stepper_py_throw(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames,
      KOS_EVALUATED_PYTYPE(KosIterStepperType));
  PyObject *typ = NULL, *exc = NULL;

  if (! self)
    return NULL;
  if (KosExc_NormalizeThrow(args[1], nargs > 2 ? args[2] : NULL,
                            nargs > 3 ? args[3] : NULL, &typ, &exc) < 0)
    return NULL;
  return stepper_throw(self, typ, exc);
}


static PyObject *stepper_py_close(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames,
      KOS_EVALUATED_PYTYPE(KosIterStepperType));

  return self ? stepper_close(self) : NULL;
}


static KosEvaluatedTypeObject KosIterStepperType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.async_generator_asend",
    .tp_basicsize = sizeof(KosIterStepper),
    .tp_itemsize = 0,
    .tp_dealloc = stepper_dealloc,
    .tp_repr = stepper_repr,
    .tp_as_async = &stepper_async_methods,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    .tp_doc = "KosIter provider step awaitable",
    .tp_traverse = stepper_traverse,
    .tp_clear = stepper_clear,
    .tp_methods = stepper_methods,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_await = {
    .ka_install = &stepper_await_kind,
    .ka_implicit_plain = 0,
  },
};


/**
   Build a stepper primed to send or throw on its first drive.
   throw_typ / throw_exc are optional borrowed references; when given,
   is_throw is set and the first drive delivers them through the
   evaluator's throw ingress. closing selects the aclose result mapping
   at terminal outcomes.
*/
static PyObject *stepper_new_ex(
    PyObject *provider,
    PyObject *send_value,
    PyObject *throw_typ,
    PyObject *throw_exc,
    int closing) {

  KosIterStepper *st = PyObject_GC_New(
      KosIterStepper, KOS_EVALUATED_PYTYPE(KosIterStepperType));
  if (! st)
    return NULL;

  Py_INCREF(provider);
  st->provider = provider;
  if (! KosIter_CheckSlots(provider, &st->islots)) {
    Py_DECREF(provider);
    PyObject_GC_Del(st);
    PyErr_SetString(PyExc_TypeError, "not a KosIter provider");
    return NULL;
  }
  st->ctx = NULL;
  st->ctx_owned = 0;
  st->running = 0;
  st->started = 0;
  st->ret = NULL;

  Py_XINCREF(send_value);
  st->send_value = send_value;

  st->is_throw = (throw_typ != NULL);
  st->thrown = 0;
  st->closing = closing;
  Py_XINCREF(throw_typ);
  st->throw_typ = throw_typ;
  Py_XINCREF(throw_exc);
  st->throw_exc = throw_exc;

  st->awaiting = 0;
  st->drive_mode = 0;

  PyObject_GC_Track((PyObject *) st);
  return (PyObject *) st;
}


/* === KosPyIter === */


/**
   What a step from Python of a provider works on: the adapter's for
   its whole life (KosPyIter), or one call's when the provider is its
   own CPython iterator (the sync generator, KosIterAdapt_Next and the
   own methods below).
*/
typedef struct {
  PyObject *provider;      /* KosIter provider; NULL once closed */
  KosIterSlots *islots;    /* provider's suite; resolved once (static) */
  KosContext *ctx;         /* drive context, a reference of our own
                              (see iterate_acquire_context) */
  uint8_t ctx_owned;       /* ctx is adapter-owned: recycled between
                              steps, not the provider's durable one */
  uint8_t running;         /* a step is on the C stack: a re-entrant
                              step or close from the body is refused */
} KosPyIterView;


/**
   The CPython iterator over a KosIter provider, filling a provider's
   tp_iter. A drive from Python (next, send, throw, close) is a
   boundary drive: it forces the inherited demand mark onto the
   grafted frame, so real suspension denies in-eval as
   KoskariSyncViolation; YIELD surfaces as iteration. To the evaluator
   the adapter is its provider: its iter suite forwards, so a Koskari
   drive flattens and carries only its own invoking frame's demand
   state.
*/
typedef struct {
  PyObject_HEAD
  KosPyIterView view;
  PyObject *display_name;  /* provider __name__ for repr; may be NULL */
} KosPyIter;


static KosEvaluatedTypeObject KosPyIterType;


/**
   Drop the view without closing the provider: dealloc and GC-clear of
   a KosPyIter abandon this view, but the underlying provider may
   still be referenced and iterable elsewhere (e.g. iter(agen) used
   once, agen driven on afterward).
*/
static void pyiter_drop_state(KosPyIter *gen) {

  /* the context before the provider: a chain left on it names the
     provider through its GEN node and must go while the provider is
     alive */
  Py_CLEAR(gen->view.ctx);
  gen->view.ctx_owned = 0;

  Py_CLEAR(gen->view.provider);
}


static void pyiter_release_state(KosPyIterView *v) {

  if (v->provider) {
    KosIterSlots *islots;
    if (KosIter_CheckSlots(v->provider, &islots)) {
      /* Runs from dealloc paths where an exception may be pending
         (e.g. inside a CPython slot that just raised); fence it so the
         close's own failures are swallowed without touching it. */
      PyObject *ftyp, *fval, *ftb;
      PyErr_Fetch(&ftyp, &fval, &ftb);
      (void) islots->ki_close(v->provider);
      PyErr_Clear();
      PyErr_Restore(ftyp, fval, ftb);
    }
  }

  /* the context before the provider, as in pyiter_drop_state */
  Py_CLEAR(v->ctx);
  v->ctx_owned = 0;

  Py_CLEAR(v->provider);
}


static void pyiter_dealloc(PyObject *self) {

  PyObject_GC_UnTrack(self);

  KosPyIter *gen = (KosPyIter *) self;

  pyiter_drop_state(gen);
  Py_CLEAR(gen->display_name);

  Py_TYPE(self)->tp_free(self);
}


static int pyiter_traverse(PyObject *self, visitproc visit, void *arg) {

  KosPyIter *gen = (KosPyIter *) self;

  Py_VISIT(gen->view.provider);
  Py_VISIT(gen->display_name);
  Py_VISIT(gen->view.ctx);

  return 0;
}


static int pyiter_clear(PyObject *self) {

  KosPyIter *gen = (KosPyIter *) self;

  pyiter_drop_state(gen);
  Py_CLEAR(gen->display_name);

  return 0;
}


/**
   Render exhaustion into the sync generator protocol: release the
   view and raise StopIteration carrying the payload. payload consumed
   (may be NULL).
*/
static PyObject *pyiter_finish_exhausted(
    KosPyIterView *v,
    PyObject *payload) {

  pyiter_release_state(v);
  return kos_raise_stop_iteration(payload);
}


/**
   One demand-path step of the provider. Suite entries run against the
   provider's durable context when its suite has one, else the
   adapter-owned context; installed work runs there via koskari_eval under
   the inherited demand mark, so genuine suspension denies in-eval as
   KoskariSyncViolation. The provider arrangements differ at the same
   points as the async stepper: a durable-context provider receives
   sends and throws through the eval ingress, exhausts on every root
   return, and releases on error; a fresh-step provider receives
   throws through ki_throw, marks a value graft's root return as the
   element, stays open after a step's root StopIteration and is
   finished by a throw's, and stays iterable after other errors.
   send_val and the throw pair are borrowed.
*/
static PyObject *pyiter_step_run(
    KosPyIterView *v,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc) {

  KosIterSlots *islots = v->islots;
  KosTlsState *s = kos_tls_current();
  int durable = 0;
  int drive_mode = 0;   /* 1: value graft (frame return is element) */

  /* a durable context that cannot be had fails the step with the
     provider's error */
  if (islots->ki_pyctx && ! islots->ki_pyctx_recyclable) {
    if (! islots->ki_pyctx(v->provider))
      return NULL;
    durable = 1;
  }

  {
    PyObject *out = NULL;
    KosIterStepResult r;
    int thrown = (throw_exc != NULL);

    if (throw_exc && ! durable) {
      r = iterate_suite_throw(s, &v->ctx, &v->ctx_owned, islots,
                              v->provider, throw_typ, throw_exc, NULL,
                              &out);
    } else {
      /* A durable provider's throw pair rides the eval ingress below. */
      r = iterate_suite_step(s, &v->ctx, &v->ctx_owned, islots,
                             v->provider, send_val, NULL, &out);
    }

    switch (r) {
      case KOS_ITER_VALUE:
        return out;

      case KOS_ITER_EXHAUSTED:
        if (thrown) {
          /* the provider was already finished: a throw into a finished
             generator raises what was thrown, not StopIteration */
          Py_XDECREF(out);
          pyiter_release_state(v);
          PyErr_SetObject(throw_typ, throw_exc);
          return NULL;
        }
        return pyiter_finish_exhausted(v, out);

      case KOS_ITER_ERROR:
        return NULL;

      case KOS_ITER_INSTALLED:
        drive_mode = 0;
        break;

      case KOS_ITER_INSTALLED_VALUE:
        drive_mode = 1;
        break;

      default:
        Py_XDECREF(out);
        PyErr_SetString(PyExc_SystemError,
                        "provider returned an unexpected step result");
        return NULL;
    }
  }

  /* Demand intent, embodied: force the inherited mark onto the
     installed frame, so AWAIT denies in-eval as KoskariSyncViolation
     -- catchable by the body for sync fallback; uncaught, it unwinds
     and exits as KOS_RES_RAISE. YIELD is untouched: it surfaces as
     iteration. */
  {
    KosDynFrame *frame = KosContext_FRAME(v->ctx);
    if (frame)
      KosDynFrame_FLAGS(frame) |= KOS_FRAME_DEMAND_INHERITED;
  }

  {
    KosOpResult res = koskari_eval(v->ctx, s,
                                   durable ? send_val : NULL,
                                   durable ? throw_typ : NULL,
                                   durable ? throw_exc : NULL);

    switch (res.kind) {
      case KOS_RES_YIELD:
        islots->ki_finish(v->provider, 0);
        /* the step is one evaluation: a continuation captured in it
           is dead once Python has the value */
        Py_CLEAR(KosContext_TOKEN(v->ctx));
        return res.val;

      case KOS_RES_RETURN:
        if (drive_mode == 1) {
          islots->ki_finish(v->provider, 0);
          iterate_reset_context(islots, &v->ctx, &v->ctx_owned);
          return res.val;
        }
        islots->ki_finish(v->provider, 1);
        iterate_reset_context(islots, &v->ctx, &v->ctx_owned);
        return pyiter_finish_exhausted(v, res.val);

      case KOS_RES_AWAIT:
        /* Unreachable: the frame carries the demand mark (forced
           above), and every await that leaves the evaluator has been
           through eval_event_await, an await from a leave an unwind
           ran included, which raises KoskariSyncViolation in its
           place under demand. Kept defensively. */
        islots->ki_finish(v->provider, 1);
        pyiter_release_state(v);
        Py_XDECREF(res.val);
        kos_demand_set_sync_violation(
            "async suspension is not allowed in demand generator");
        return NULL;

      case KOS_RES_RAISE:
      case KOS_RES_FATAL:
      default:
        if (! durable && PyErr_Occurred()
            && PyErr_ExceptionMatches(PyExc_StopIteration)) {
          /* A throw answered with StopIteration finished the
             provider. */
          if (throw_exc) {
            islots->ki_finish(v->provider, 1);
            iterate_reset_context(islots, &v->ctx, &v->ctx_owned);
            pyiter_release_state(v);
            return NULL;
          }

          /* A step's StopIteration surfacing at the context root ends
             this iteration and not the provider, as it does for the
             async adapter (stepper_take_truncation): a mapped
             function's StopIteration is a truncation the provider
             goes on from, and a provider at its own end has closed
             itself, which its next step reports. */
          islots->ki_finish(v->provider, 0);
          iterate_reset_context(islots, &v->ctx, &v->ctx_owned);
          return NULL;
        }
        {
          /* The teardown and context free below run Python code; fence
             the surfaced exception across them. */
          PyObject *ftyp, *fval, *ftb;
          PyErr_Fetch(&ftyp, &fval, &ftb);
          islots->ki_finish(v->provider, durable ? 1 : 0);
          iterate_reset_context(islots, &v->ctx, &v->ctx_owned);
          if (durable)
            pyiter_release_state(v);
          PyErr_Restore(ftyp, fval, ftb);
        }
        return NULL;
    }
  }
}


/**
   The step entry: a finished adapter raises StopIteration, and a step
   from inside the step being run -- the body reaching its own adapter
   through next, send, throw or close -- is refused as CPython refuses
   a running generator, before an inner exhaustion or close could
   release the provider and context the outer step is still driving.
*/
static PyObject *pyiter_step(
    KosPyIterView *v,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc) {

  PyObject *res;

  if (! v->provider) {
    PyErr_SetNone(PyExc_StopIteration);
    return NULL;
  }

  if (v->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }

  v->running = 1;
  res = pyiter_step_run(v, send_val, throw_typ, throw_exc);
  v->running = 0;
  return res;
}


static PyObject *pyiter_iternext(PyObject *self) {

  return pyiter_step(&((KosPyIter *) self)->view, NULL, NULL, NULL);
}


static PyObject *pyiter_iter(PyObject *self) {

  Py_INCREF(self);
  return self;
}


static PyObject *pyiter_repr(PyObject *self) {

  KosPyIter *gen = (KosPyIter *) self;

  if (gen->display_name)
    return PyUnicode_FromFormat(
        "<koskari iterator %U at %p>", gen->display_name, (void *) self);
  return PyUnicode_FromFormat("<koskari iterator at %p>", (void *) self);
}


/* The names the native methods take in the type's dict
   (pyiter_native_methods); __next__ is there from the slot. */
static PyMethodDef pyiter_methods[] = {
  KOS_NATIVE_RESERVE("send"),
  KOS_NATIVE_RESERVE("throw"),
  KOS_NATIVE_RESERVE("close"),
  { NULL, NULL, 0, NULL },
};


/* The iter suite: the adapter is its provider to the evaluator. Each
   entry forwards to the provider's suite and adds nothing -- a
   Koskari drive through the adapter carries whatever demand state its
   own invoking frame carries, as a drive of the bare provider does. */


/**
   A request reaching the adapter while one of its Python methods has
   a step of it on the C stack, the body stepping its own iterator, is
   refused as CPython refuses a running generator: the provider and
   the context are that step's. Returns 1 with the error set.
*/
static int pyiter_ki_running(KosPyIter *gen) {

  if (! gen->view.running)
    return 0;
  PyErr_SetString(PyExc_ValueError, "generator already executing");
  return 1;
}


static KosIterStepResult pyiter_ki_step(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out) {

  KosPyIter *gen = (KosPyIter *) self;

  if (pyiter_ki_running(gen))
    return KOS_ITER_ERROR;

  if (! gen->view.provider) {
    *out = NULL;
    return KOS_ITER_EXHAUSTED;
  }
  return gen->view.islots->ki_step(ctx, gen->view.provider, send_val,
                                   out);
}


static KosIterStepResult pyiter_ki_throw(
    KosContext *ctx,
    PyObject *self,
    PyObject *throw_typ,
    PyObject *throw_exc,
    PyObject **out) {

  KosPyIter *gen = (KosPyIter *) self;

  if (pyiter_ki_running(gen))
    return KOS_ITER_ERROR;

  if (! gen->view.provider) {
    PyErr_SetObject(throw_typ, throw_exc);
    return KOS_ITER_ERROR;
  }
  return gen->view.islots->ki_throw(ctx, gen->view.provider, throw_typ,
                                    throw_exc, out);
}


static int pyiter_ki_close(PyObject *self) {

  KosPyIter *gen = (KosPyIter *) self;

  return gen->view.provider
      ? gen->view.islots->ki_close(gen->view.provider) : 0;
}


static int pyiter_ki_busy(PyObject *self, const char *method) {

  KosPyIter *gen = (KosPyIter *) self;

  if (gen->view.provider && gen->view.islots->ki_busy)
    return gen->view.islots->ki_busy(gen->view.provider, method);
  return 0;
}


/**
   The request's finish applies the recyclable rule against this
   adapter's suite, which is not recyclable; apply the provider's own
   rule here so a wrapped provider finishes as a bare one does.
*/
static void pyiter_ki_finish(PyObject *self, int exhausted) {

  KosPyIter *gen = (KosPyIter *) self;

  if (gen->view.provider)
    kos_iter_finish(gen->view.provider, gen->view.islots, exhausted);
}


static KosEvaluatedTypeObject KosPyIterType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.Iterator",
    .tp_basicsize = sizeof(KosPyIter),
    .tp_itemsize = 0,
    .tp_dealloc = pyiter_dealloc,
    .tp_repr = pyiter_repr,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    .tp_doc = "CPython iterator over a KosIter provider",
    .tp_traverse = pyiter_traverse,
    .tp_clear = pyiter_clear,
    .tp_iter = pyiter_iter,
    .tp_iternext = pyiter_iternext,
    .tp_methods = pyiter_methods,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_iter = {
    .ki_step = pyiter_ki_step,
    .ki_throw = pyiter_ki_throw,
    .ki_close = pyiter_ki_close,
    .ki_finish = pyiter_ki_finish,
    .ki_pyctx = NULL,
    .ki_busy = pyiter_ki_busy,
  },
};


/* === Adapters === */


PyObject *KosIterAdapt_Anext(PyObject *self) {

  return stepper_new_ex(self, NULL, NULL, NULL, 0);
}


PyObject *KosIterAdapt_Asend(PyObject *self, PyObject *value) {

  return stepper_new_ex(self, value, NULL, NULL, 0);
}


PyObject *KosIterAdapt_Athrow(PyObject *self, PyObject *args) {

  PyObject *typ = NULL, *exc = NULL;

  if (KosExc_NormalizeThrowArgs(args, "O|OO:athrow", &typ, &exc) < 0)
    return NULL;

  PyObject *st = stepper_new_ex(self, NULL, typ, exc, 0);
  Py_DECREF(typ);
  Py_DECREF(exc);
  return st;
}


PyObject *KosIterAdapt_Aclose(PyObject *self, PyObject *ignored) {

  (void) ignored;

  PyObject *exc = PyObject_CallNoArgs(PyExc_GeneratorExit);
  if (! exc)
    return NULL;

  PyObject *st = stepper_new_ex(self, NULL, PyExc_GeneratorExit, exc, 1);
  Py_DECREF(exc);
  return st;
}


PyObject *KosIterAdapt_PyIter(PyObject *self) {

  KosIterSlots *islots;

  if (! KosIter_CheckSlots(self, &islots)) {
    PyErr_SetString(PyExc_TypeError, "not a KosIter provider");
    return NULL;
  }

  KosPyIter *gen = PyObject_GC_New(
      KosPyIter, KOS_EVALUATED_PYTYPE(KosPyIterType));
  if (! gen)
    return NULL;

  Py_INCREF(self);
  gen->view.provider = self;
  gen->view.islots = islots;
  gen->view.ctx = NULL;
  gen->view.ctx_owned = 0;
  gen->view.running = 0;
  gen->display_name = iterate_display_name(self);

  PyObject_GC_Track((PyObject *) gen);
  return (PyObject *) gen;
}


/* === The native iteration methods and verbs ===

   send, throw, close and __next__ of the adapter, and iter, iter-next,
   iter-send, iter-throw and iter-close, are native functions
   (callable.h): each puts its entry resume on the calling evaluator
   with the iterator as its state, and the entry makes its request
   from there. Called from Python a verb is that same install
   evaluated under demand, and an adapter method is the step the
   adapter's tp_iternext makes (pyiter_step). */


/**
   The install of a throw: the exception the call carries, as a
   generator's throw takes it or as the one value iter-throw takes, is
   made an instance and delivered to the definition's resume.
*/
static KosOpResult iterate_throw_install(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  PyObject *typ = NULL, *exc = NULL;

  if (KosNative_CheckArgs(callable, nargs, kwnames) < 0)
    return EVAL_RAISE();
  if (KosExc_NormalizeThrow(args[1], nargs > 2 ? args[2] : NULL,
                            nargs > 3 ? args[3] : NULL, &typ, &exc) < 0)
    return EVAL_RAISE();
  Py_DECREF(typ);

  return KosNative_StartResume(ctx, KosNative_DEF(callable)->resume,
                               args[0], exc, tail_call);
}


/* The adapter's methods called from Python: each is the step the
   slot makes (pyiter_step), on the adapter's own context under
   demand. */


static PyObject *pyiter_py_send(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames, KOS_EVALUATED_PYTYPE(KosPyIterType));

  if (! self)
    return NULL;
  return pyiter_step(&((KosPyIter *) self)->view,
                     nargs > 1 ? args[1] : NULL, NULL, NULL);
}


/* throw called from Python, args the method's own with the receiver
   first. A throw into a closed view raises what was thrown. */
static PyObject *pyiter_view_throw(
    KosPyIterView *v,
    PyObject *const *args,
    Py_ssize_t nargs) {

  PyObject *typ = NULL, *exc = NULL;
  PyObject *res;

  if (KosExc_NormalizeThrow(args[1], nargs > 2 ? args[2] : NULL,
                            nargs > 3 ? args[3] : NULL, &typ, &exc) < 0)
    return NULL;

  if (! v->provider) {
    PyErr_SetObject(typ, exc);
    res = NULL;
  } else {
    res = pyiter_step(v, NULL, typ, exc);
  }
  Py_DECREF(typ);
  Py_DECREF(exc);
  return res;
}


static PyObject *pyiter_py_throw(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  KosPyIter *gen = (KosPyIter *) iterate_py_receiver(
      callable, args, nargs, kwnames, KOS_EVALUATED_PYTYPE(KosPyIterType));

  return gen ? pyiter_view_throw(&gen->view, args, nargs) : NULL;
}


/**
   close called from Python. Unlike the close a Koskari caller makes on
   its own evaluator, this one owns the adapter's state: a generator
   that yields in answer to GeneratorExit has ignored the close and is
   released with its cleanup unfinished, and a closed adapter holds
   its provider no longer.
*/
static PyObject *pyiter_view_close(KosPyIterView *v) {

  if (! v->provider)
    Py_RETURN_NONE;

  /* A close from the body being stepped: refused before the state the
     outer step still uses is released. */
  if (v->running) {
    PyErr_SetString(PyExc_ValueError, "generator already executing");
    return NULL;
  }
  /* the same for a step a Koskari caller has in flight, which marks
     the provider and not the view: the step's finish reaches the
     provider, so nothing is let go of */
  if (v->islots->ki_busy && v->islots->ki_busy(v->provider, "close"))
    return NULL;

  /* Generator close semantics: throw GeneratorExit through the step.
     A body that yields in response has ignored the close; a return or
     an escaping GeneratorExit/StopIteration is the success shape. */
  {
    PyObject *exc = PyObject_CallNoArgs(PyExc_GeneratorExit);
    if (! exc)
      return NULL;

    PyObject *step = pyiter_step(v, NULL, PyExc_GeneratorExit, exc);
    Py_DECREF(exc);

    if (step) {
      Py_DECREF(step);
      pyiter_release_state(v);
      PyErr_SetString(PyExc_RuntimeError,
                      "generator ignored GeneratorExit");
      return NULL;
    }

    if (PyErr_ExceptionMatches(PyExc_GeneratorExit)
        || PyErr_ExceptionMatches(PyExc_StopIteration))
      PyErr_Clear();
    else if (PyErr_Occurred()) {
      pyiter_release_state(v);
      return NULL;
    }
  }

  pyiter_release_state(v);
  Py_RETURN_NONE;
}


static PyObject *pyiter_py_close(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  KosPyIter *gen = (KosPyIter *) iterate_py_receiver(
      callable, args, nargs, kwnames, KOS_EVALUATED_PYTYPE(KosPyIterType));

  return gen ? pyiter_view_close(&gen->view) : NULL;
}


/* === A provider that is its own CPython iterator ===

   The sync generator (KosPyGenType) is stepped from Python with no
   adapter over it: each call works on a view of its own, the
   generator its provider and the generator's durable context the one
   the step runs on. The generator's own busy mark refuses a step or a
   close made from inside a step, so the view's running mark, which
   ends with the call, is not what guards it. */


/* A view of self for one call; own_view_drop lets go of it. */
static void own_view_take(KosPyIterView *v, PyObject *self) {

  v->provider = Py_NewRef(self);
  (void) KosIter_CheckSlots(self, &v->islots);
  v->ctx = NULL;
  v->ctx_owned = 0;
  v->running = 0;
}


/* The context before the provider, as in pyiter_drop_state. A step
   that ended the provider has let go of both already. */
static void own_view_drop(KosPyIterView *v) {

  Py_CLEAR(v->ctx);
  Py_CLEAR(v->provider);
}


PyObject *KosIterAdapt_Next(PyObject *self) {

  KosPyIterView v;
  PyObject *res;

  own_view_take(&v, self);
  res = pyiter_step(&v, NULL, NULL, NULL);
  own_view_drop(&v);
  return res;
}


static PyObject *own_py_send(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames, KosNative_Owner(callable));
  KosPyIterView v;
  PyObject *res;

  if (! self)
    return NULL;
  own_view_take(&v, self);
  res = pyiter_step(&v, nargs > 1 ? args[1] : NULL, NULL, NULL);
  own_view_drop(&v);
  return res;
}


static PyObject *own_py_throw(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames, KosNative_Owner(callable));
  KosPyIterView v;
  PyObject *res;

  if (! self)
    return NULL;
  own_view_take(&v, self);
  res = pyiter_view_throw(&v, args, nargs);
  own_view_drop(&v);
  return res;
}


static PyObject *own_py_close(
    PyObject *callable,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *self = iterate_py_receiver(
      callable, args, nargs, kwnames, KosNative_Owner(callable));
  KosPyIterView v;
  PyObject *res;

  if (! self)
    return NULL;
  own_view_take(&v, self);
  res = pyiter_view_close(&v);
  own_view_drop(&v);
  return res;
}


/**
   iter-next's install: the default is the second positional or the
   keyword named default, and is delivered to the entry resume; with
   neither, nothing is delivered and the end raises StopIteration.
*/
static KosOpResult iterate_next_install(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  static const char *const names[] = { "", "default", NULL };
  PyObject *given[2];

  if (KosArgs_Parse(args, nargs, kwnames, "iter-next", names, 1, given) < 0)
    return EVAL_RAISE();

  return KosNative_StartResume(ctx, KosNative_DEF(callable)->resume,
                               given[0], Py_XNewRef(given[1]), tail_call);
}


static const KosNativeDef pyiter_native_methods[] = {
  KOS_NATIVE_DEF("send", KosNative_InstallResume, &kos_iter_send_entry_kind,
                 2, 2, pyiter_py_send,
                 "Send a value into the generator"),
  KOS_NATIVE_DEF("throw", iterate_throw_install, &kos_iter_throw_entry_kind,
                 2, 4, pyiter_py_throw,
                 "Throw an exception into the generator"),
  KOS_NATIVE_DEF("close", KosNative_InstallResume,
                 &kos_iter_close_entry_kind, 1, 1, pyiter_py_close,
                 "Close the generator"),
  KOS_NATIVE_DEF("__next__", KosNative_InstallResume,
                 &kos_iter_send_entry_kind, 1, 1, pyiter_py_send,
                 "Implement next(self)"),
  { NULL },
};


/* The methods of a provider that is its own CPython iterator (the
   sync generator, the demand iterator): the Koskari entries the
   adapter's have, since each takes any iterator as its state. */
static const KosNativeDef own_native_methods[] = {
  KOS_NATIVE_DEF("send", KosNative_InstallResume, &kos_iter_send_entry_kind,
                 2, 2, own_py_send,
                 "Send a value into the generator"),
  KOS_NATIVE_DEF("throw", iterate_throw_install, &kos_iter_throw_entry_kind,
                 2, 4, own_py_throw,
                 "Throw an exception into the generator"),
  KOS_NATIVE_DEF("close", KosNative_InstallResume,
                 &kos_iter_close_entry_kind, 1, 1, own_py_close,
                 "Close the generator"),
  KOS_NATIVE_DEF("__next__", KosNative_InstallResume,
                 &kos_iter_send_entry_kind, 1, 1, own_py_send,
                 "Implement next(self)"),
  { NULL },
};


static const KosNativeDef stepper_native_methods[] = {
  KOS_NATIVE_DEF("send", KosNative_InstallResume, &stepper_send_entry_kind,
                 2, 2, stepper_py_send, "Send a value"),
  KOS_NATIVE_DEF("throw", iterate_throw_install, &stepper_throw_entry_kind,
                 2, 4, stepper_py_throw, "Throw an exception"),
  KOS_NATIVE_DEF("close", KosNative_InstallResume,
                 &stepper_close_entry_kind, 1, 1, stepper_py_close,
                 "Close"),
  { NULL },
};


static const KosNativeDef iterate_native_functions[] = {
  KOS_NATIVE_RESUME("iter", &kos_iter_acquire_entry_kind, 1, 1,
                    "iter(iterable)\n\n"
                    "An iterator over iterable"),
  KOS_NATIVE_DEF("iter-next", iterate_next_install,
                 &kos_iter_next_entry_kind, 1, 2, NULL,
                 "iter-next(iterator[, default])\n\n"
                 "The next element of iterator, or default at its end"),
  KOS_NATIVE_RESUME("iter-send", &kos_iter_send_entry_kind, 2, 2,
                    "iter-send(iterator, value)\n\n"
                    "Send value into iterator and return its next element"),
  KOS_NATIVE_DEF("iter-throw", iterate_throw_install,
                 &kos_iter_throw_entry_kind, 2, 2, NULL,
                 "iter-throw(iterator, exception)\n\n"
                 "Raise exception inside iterator and return its next"
                 " element"),
  KOS_NATIVE_RESUME("iter-close", &kos_iter_close_entry_kind, 1, 1,
                    "iter-close(iterator)\n\n"
                    "Close iterator"),
  { NULL },
};


int KosIterAdapt_AddOwnMethods(PyTypeObject *owner) {

  return KosNative_AddMethods(owner, own_native_methods);
}


int KosIterAdapt_RemoveOwnMethods(PyTypeObject *owner) {

  return KosNative_RemoveMethods(owner, own_native_methods);
}


/* === Unit lifecycle === */


int koskari_iterate_init(PyObject *mod) {

  STR_CONST(iterate_str_name, "__name__");

  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosIterStepperType)) ||
      PyType_Ready(KOS_EVALUATED_PYTYPE(KosPyIterType)))
    return -1;

  if (KosNative_AddMethods(KOS_EVALUATED_PYTYPE(KosIterStepperType),
                           stepper_native_methods) ||
      KosNative_AddMethods(KOS_EVALUATED_PYTYPE(KosPyIterType),
                           pyiter_native_methods) ||
      KosNative_AddMethods(KOS_EVALUATED_PYTYPE(KosPyGenType),
                           own_native_methods) ||
      KosNative_AddFunctions(mod, iterate_native_functions))
    return -1;

  return 0;
}


int koskari_iterate_clear(PyObject *mod) {

  if (KosNative_RemoveMethods(KOS_EVALUATED_PYTYPE(KosIterStepperType),
                              stepper_native_methods) ||
      KosNative_RemoveMethods(KOS_EVALUATED_PYTYPE(KosPyIterType),
                              pyiter_native_methods) ||
      KosNative_RemoveMethods(KOS_EVALUATED_PYTYPE(KosPyGenType),
                              own_native_methods))
    return -1;

  Py_CLEAR(iterate_str_name);

  (void) mod;
  return 0;
}


// The end.
