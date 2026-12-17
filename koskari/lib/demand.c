/*
  This library is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 3 of the License, or
  (at your option) any later version.

  This library is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this library; if not, see <http://www.gnu.org/licenses/>.
*/


/**
   koskari/lib/demand.c

   Demand path and KoskariSyncViolation. demand_call invokes a Koskari
   callable from Python without suspension.

   The demand core is the Python boundary's entry into Koskari: a
   KosCallable of any kind is called through KosContext_Call from a
   code-less root frame marked KOS_FRAME_DEMAND, on the boundary's own
   context. A Python callable is called as it is, under an entry on
   the thread's stack that puts a context entered from it in demand
   (kos_tls_enter_demand). A Demand wrapper keeps that root frame,
   stripped inert, for its next call, as it keeps the context. A simple
   call of a non-yielding KosFunction instead installs the function's
   frame as the root frame, marked the same.
   Any attempt to suspend (KOS_RES_AWAIT or KOS_RES_YIELD) under
   the mark is converted into an in-eval KoskariSyncViolation at the deny
   site so TRY/finally can run; uncaught, the exception surfaces as
   KOS_RES_RAISE.

   A generator function's call evaluates none of its body, so demand
   has nothing to refuse at the call. A demand call of one, through a
   Demand, demand-call or demand-apply, makes the sync generator
   (KosPyGenType) in place of the AsyncGenerator the function's own
   call makes, and that generator's frame takes
   the inherited demand mark at every entry, whoever steps it
   (KosGenState.demand). A generator made with no Demand is stepped
   from Python through a KosPyIter, which forces the bit onto its
   frame at each entry. Either way AWAIT denies in-eval exactly as in
   demand functions -- catchable by the generator body for sync
   fallback; uncaught, it unwinds and exits as KOS_RES_RAISE. YIELD is
   untouched: it surfaces as iteration. For a generator with no demand
   of its own the bit is drive-state: kos_dyn_gen_install assigns it
   from the frame below the splice at every entry, so flattened
   iteration -- over a KosPyIter too -- inherits the consumer's demand
   state and async node drives force it off.

   :author: Christopher O'Brien <obriencj@preoccupied.net>
   :license: GNU General Public License v3
*/


#include "lib.h"
#include "debug.h"


/* === KoskariSyncViolation === */


static PyObject *KoskariSyncViolation = NULL;



PyObject *kos_demand_new_sync_violation(const char *msg) {
  return PyObject_CallFunction(KoskariSyncViolation, "s", msg);
}


void kos_demand_set_sync_violation(const char *msg) {
  PyObject *exc = kos_demand_new_sync_violation(msg);
  if (! exc)
    return;
  PyErr_SetObject(KoskariSyncViolation, exc);
  Py_DECREF(exc);
}


int kos_demand_sync_violation_set(void) {
  return PyErr_Occurred() && PyErr_ExceptionMatches(KoskariSyncViolation);
}


PyObject *kos_demand_refuse_await(PyObject *await_iter) {

  PyObject *out = NULL;

  for (;;) {
    PyObject *exc = kos_demand_new_sync_violation(
        "async suspension is not allowed in demand");
    PySendResult step;

    if (! exc)
      return NULL;
    step = kos_iter_throw(await_iter, exc, &out);
    Py_DECREF(exc);
    if (step == PYGEN_RETURN)
      return out;
    if (step == PYGEN_ERROR)
      return NULL;

    /* suspended again: refused again */
    Py_CLEAR(out);
  }
}


static int register_koskari_sync_exception(PyObject *mod,
    const char *full_name,
    const char *attr_name,
    PyObject *base,
    PyObject **out_exc) {

  PyObject *bases = PyTuple_Pack(1, base);
  if (! bases)
    return -1;

  *out_exc = PyErr_NewException(full_name, bases, NULL);
  Py_DECREF(bases);
  if (! *out_exc)
    return -1;

  return PyModule_AddObject(mod, attr_name, *out_exc);
}


/* === Demand core === */


/**
   The resume on a demand code-less frame: completes the frame with the
   called callable's result, returning the frame to the state's slot.
   The state is the Demand wrapper's root-frame slot (KosDynFrame **),
   or NULL when there is no wrapper and the frame frees normally. A
   continuation clone of the frame shares the slot; an occupied slot
   refuses the frame and it frees normally. A reentrant call of the
   same wrapper from its own callee finds the slot emptied by the outer
   install and allocates. A failed delivery propagates, with the frame
   set to return to the slot when the raise walk frees it.

   The slot is not referenced: the Python caller's reference to the
   wrapper keeps it alive, since the call's context is private and
   released before KosDemand_CallVector returns. A frame that resumes
   after its call returned would write into a freed wrapper.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  if (! value) {
    KosNativeFrame_CacheOnFree(ctx, (KosDynFrame **) state);
    return EVAL_RAISE();
  }

  RESULT_FRAME_RETURN(ctx, value, (KosDynFrame **) state);
}


KOS_RESUME_KIND(demand_resume_kind, "demand",
                demand_resume, NULL, kos_resume_clone_shared);


/**
   Run ctx, holding an entry call or a frame installed under the demand
   mark, to completion, and release it. The deny guards convert AWAIT
   and YIELD under the mark into KoskariSyncViolation, so koskari_eval
   answers RETURN, RAISE, or FATAL. s is the thread record. ctx is
   consumed. Returns a new reference, or NULL with PyErr set.
*/
static PyObject *demand_run_context(KosContext *ctx, KosTlsState *s) {

  KosOpResult r = koskari_eval(ctx, s, NULL, NULL, NULL);

  KosContext_ENTRY_CALL(ctx) = NULL;
  Py_DECREF(ctx);

  switch (r.kind) {
    case KOS_RES_RETURN:
      return r.val;

    case KOS_RES_RAISE:
    case KOS_RES_FATAL:
      return NULL;

    case KOS_RES_AWAIT:
    case KOS_RES_YIELD:
      Py_XDECREF(r.val);
      PyErr_SetString(PyExc_RuntimeError,
                      "demand: unexpected suspension "
                      "(missing deny guard)");
      return NULL;

    default:
      PyErr_SetString(PyExc_RuntimeError, "unexpected KosOpResult kind");
      return NULL;
  }
}


/**
   Settle a Koskari awaitable on a context of its own: the root frame
   is the await frame its suite names, marked KOS_FRAME_DEMAND, with
   the awaitable left on its stack as the delivery. awaitable is
   borrowed. Returns a new reference, or NULL with PyErr set.
*/
static PyObject *demand_settle(PyObject *awaitable, KosAwaitSlots *slots) {

  KosTlsState *s = kos_tls_current();
  KosContext *ctx = KosContext_New(NULL, s);

  if (! ctx)
    return NULL;

  if (! KosContext_InstallNativeFrame(ctx, slots->ka_install, NULL,
                                      KOS_FRAME_DEMAND, NULL, 0)
      || KosContext_StackPushRef(ctx, awaitable) < 0) {
    Py_DECREF(ctx);
    return NULL;
  }
  return demand_run_context(ctx, s);
}


/**
   Settle a Python awaitable under demand, on no context: the first
   step, and a refusal of each wait it makes (kos_demand_refuse_await),
   run under an entry on the thread's stack, so a context entered from
   the awaitable is in demand. awaitable is borrowed. Returns a new
   reference, or NULL with PyErr set.
*/
static PyObject *demand_settle_python(PyObject *awaitable) {

  KosTlsState *s = kos_tls_current();
  PyObject *await_iter = NULL;
  PyObject *yielded = NULL;
  PyObject *value;

  kos_tls_enter_demand(s);
  value = kos_await_first_step(awaitable, &await_iter, &yielded);
  if (await_iter) {
    Py_DECREF(yielded);
    value = kos_demand_refuse_await(await_iter);
    Py_DECREF(await_iter);
  }
  kos_tls_leave_demand(s);

  return value;
}


/**
   Finish a result at the demand boundary, a Python callable's or a
   Koskari return that left the eval as the root frame's own. A plain
   value passes through, and so does a Defer or a future, both exempt
   from ambient await (KosEval_ResultIsValue). A Koskari awaitable is
   settled by the evaluator (demand_settle), any other by its own steps
   (demand_settle_python), both under demand. The result is not settled
   again.

   Steals value. Returns a new reference, or NULL with PyErr set.
*/
static PyObject *demand_finish_value(PyObject *value) {

  KosAwaitSlots *slots;

  switch (KosEval_ResultIsValue(value)) {
    case 1:
      return value;

    case 0: {
      PyObject *settled = KosAwait_CheckSlots(value, &slots)
          ? demand_settle(value, slots) : demand_settle_python(value);

      Py_DECREF(value);
      return settled;
    }

    default:
      Py_DECREF(value);
      return NULL;
  }
}


/**
   Run a KosCallable to completion from the Python boundary: record the
   call on a context of its own, taken fresh from the context freelist
   by KosContext_New with the dynamic state in force at this call and
   released after the call, and koskari_eval installs it at entry
   through KosContext_Call from a code-less root frame marked
   KOS_FRAME_DEMAND, which is the caller frame every install delivers
   into, then runs it to its return. The root frame is taken from
   cached_frame when it holds one and returned to it by demand_resume.
   A simple call of a non-yielding KosFunction is installed as the root
   frame itself, marked KOS_FRAME_DEMAND, and its return ends the
   drive. A generator function is not run at all: its call completes
   here with the sync generator its ready frame becomes
   (KosGen_NewFromFrame), as the function's own call makes it the
   async one. Any KosCallable is accepted. A Koskari return that left
   the eval as the root frame's own is finished by the one rule every
   refusal follows (demand_finish_value). The thread record is resolved
   once here and serves both the context's snapshot and the eval.

   cached_frame is the wrapper's slot, NULL when there is no wrapper.
   args and kwnames are borrowed. Returns a new reference, or NULL with
   PyErr set.
*/
static PyObject *demand_run_koskari(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    KosDynFrame **cached_frame) {

  KosEntryCall call = {
    callable, args, nargs, kwnames, &demand_resume_kind, KOS_FRAME_DEMAND,
    cached_frame,
  };
  KosTlsState *s;
  KosContext *ctx;
  PyObject *result;

  /* a generator function's call evaluates nothing, so it takes no
     context: its ready frame becomes the sync generator */
  if (unlikely(KosDemand_WrapsGenerator(callable))) {
    KosDynFrame *frame = KosFunction_ReadyFrameVector(
        callable, 0, args, nargs, kwnames);

    return frame ? KosGen_NewFromFrame(callable, frame) : NULL;
  }

  s = kos_tls_current();
  ctx = KosContext_New(NULL, s);
  if (! ctx)
    return NULL;

  KosContext_ENTRY_CALL(ctx) = &call;
  result = demand_run_context(ctx, s);
  return result ? demand_finish_value(result) : NULL;
}


/**
   Call a Python callable under demand and finish its result. The call
   runs on no context: its entry on the thread's stack is what a
   context entered from it takes demand from. args and kwnames are
   borrowed. Returns a new reference, or NULL with PyErr set.
*/
static PyObject *demand_run_python(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  KosTlsState *s = kos_tls_current();
  PyObject *result;

  kos_tls_enter_demand(s);
  result = PyObject_Vectorcall(callable, args, (size_t) nargs, kwnames);
  kos_tls_leave_demand(s);

  return result ? demand_finish_value(result) : NULL;
}


/**
   The demand core over a vectorcall-shaped argument vector: a
   KosCallable runs on a fresh context of its own (demand_run_koskari),
   any other callable on none (demand_run_python). cached_frame is the
   wrapper's slot, NULL when there is no wrapper. args and kwnames are
   borrowed. Returns a new reference, or NULL with PyErr set.
*/
static PyObject *demand_sync_vector(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    KosDynFrame **cached_frame) {

  SAYF("[demand_sync] callable = %p", callable);

  if (! KosCallable_Check(callable))
    return demand_run_python(callable, args, nargs, kwnames);

  return demand_run_koskari(callable, args, nargs, kwnames, cached_frame);
}


PyObject *Koskari_DemandSyncVector(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  return demand_sync_vector(callable, args, nargs, kwnames, NULL);
}


/**
   The demand core over a tuple and a dict, spread once to a vector for
   demand_sync_vector. No buffer: this frame sits on the C stack of every
   boundary re-entry, and keyword calls here are rare enough to take
   the heap.
*/
PyObject *Koskari_DemandSync(
    PyObject *callable,
    PyObject *args,
    PyObject *kwargs) {

  KosArgSpread spread;
  PyObject *result;

  if (KosArgSpread_Init(&spread, args, kwargs, NULL, 0) < 0)
    return NULL;
  result = demand_sync_vector(callable, spread.argv, spread.nargs,
                              spread.kwnames, NULL);
  KosArgSpread_Clear(&spread);
  return result;
}


/* === KosDemand (wrapper) === */


int KosDemand_WrapsGenerator(PyObject *wrapped) {

  KosCode *code;

  if (! KosFunction_CheckExact(wrapped))
    return 0;
  code = (KosCode *) KosFunction_CODE(wrapped);
  return code && KosCode_YIELDS(code);
}


PyObject *KosDemand_CallVector(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  KosDemandObject *d = (KosDemandObject *) self;
  PyObject *wrapped = KosDemand_GetWrapped(self);

  if (! wrapped) {
    PyErr_Format(PyExc_TypeError, "%s object is not initialized",
                 Py_TYPE(self)->tp_name);
    return NULL;
  }
  if (kwnames && ! PyTuple_GET_SIZE(kwnames))
    kwnames = NULL;
  return demand_sync_vector(wrapped, args, PyVectorcall_NARGS(nargsf),
                            kwnames, &d->cached_frame);
}


/**
   The Python vectorcall entry, and the type's tp_call through
   PyVectorcall_Call. A method-descriptor call from CPython arrives
   here unbound with self first in args.
*/
static PyObject *demand_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  return KosDemand_CallVector(self, args, nargsf, kwnames);
}



static PyObject *demand_new(
    PyTypeObject *type,
    PyObject *args,
    PyObject *kwds) {

  PyObject *wrapped = NULL;

  if (PyTuple_GET_SIZE(args) == 1 && (! kwds || ! PyDict_Size(kwds))) {
    wrapped = PyTuple_GET_ITEM(args, 0);
    if (PyObject_TypeCheck(wrapped, type)) {
      Py_INCREF(wrapped);
      return wrapped;
    }

  } else if (kwds && PyDict_Size(kwds) == 1 && PyTuple_GET_SIZE(args) == 0) {
    wrapped = PyDict_GetItemString(kwds, "wrapped");
    if (wrapped && PyObject_TypeCheck(wrapped, type)) {
      Py_INCREF(wrapped);
      return wrapped;
    }
  }

  KosDemandObject *self = (KosDemandObject *) type->tp_alloc(type, 0);
  KosCallSlots *slots;

  if (! self)
    return NULL;

  self->wrapped = NULL;
  self->cached_frame = NULL;
  self->generator = 0;
  self->vectorcall = KosCallable_CheckSlots((PyObject *) self, &slots)
      ? slots->kc_pyvectorcall : NULL;
  return (PyObject *) self;
}


static int demand_init(PyObject *self, PyObject *args, PyObject *kwds) {

  KosDemandObject *d = (KosDemandObject *) self;
  PyObject *wrapped = NULL;
  static char *kwlist[] = {"wrapped", NULL};

  if (kwds && PyDict_Size(kwds)) {
    if (! PyArg_ParseTupleAndKeywords(args, kwds, "O:Demand", kwlist, &wrapped))
      return -1;

  } else {
    if (! PyArg_ParseTuple(args, "O", &wrapped))
      return -1;
  }

  if (self == wrapped)
    return 0;

  Py_CLEAR(d->wrapped);
  Py_INCREF(wrapped);
  d->wrapped = wrapped;
  d->generator = (uint8_t) KosDemand_WrapsGenerator(wrapped);
  return 0;
}


PyObject *KosDemand_GetWrapped(PyObject *obj) {

  KosDemandObject *const d = (KosDemandObject *) obj;

  return d->wrapped;
}


PyObject *KosDemand_GetFunction(PyObject *obj) {

  KosDemandObject *const d = (KosDemandObject *) obj;

  if (Py_TYPE(obj) != KOS_EVALUATED_PYTYPE(KosDemandCallableType)
      || d->generator || ! d->wrapped
      || Py_TYPE(d->wrapped) != KOS_EVALUATED_PYTYPE(KosFunctionType))
    return NULL;

  return d->wrapped;
}


PyObject *KosDemand_New(PyObject *wrapped) {

  return PyObject_CallOneArg(
      (PyObject *) KOS_EVALUATED_PYTYPE(KosDemandCallableType), wrapped);
}


static PyObject *demand_descr_get(
    PyObject *self,
    PyObject *obj,
    PyObject *owner) {

  KosDemandObject *const d = (KosDemandObject *) self;

  (void) owner;

  if (! d->wrapped) {
    PyErr_SetString(PyExc_TypeError, "Demand object is not initialized");
    return NULL;
  }

  if (obj == NULL) {
    Py_INCREF(self);
    return self;
  }

  return KosBoundMethod_New(self, obj);
}


static PyObject *demand_get_wrapped_attr(PyObject *self, const void *closure) {

  const char *name = (const char *) closure;
  KosDemandObject *d = (KosDemandObject *) self;

  if (! d->wrapped) {
    PyErr_Format(PyExc_AttributeError,
                 "'Demand' object has no attribute '%s'", name);
    return NULL;
  }
  return PyObject_GetAttrString(d->wrapped, name);
}


static PyMemberDef demand_members[] = {
  {"__wrapped__", T_OBJECT, offsetof(KosDemandObject, wrapped), READONLY, NULL},
  {NULL},
};


static PyGetSetDef demand_getset[] = {
  {"__doc__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__doc__"},
  {"__name__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__name__"},
  {"__qualname__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__qualname__"},
  {"__module__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__module__"},
  {"__annotations__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__annotations__"},
  {"__isabstractmethod__", (getter) demand_get_wrapped_attr, NULL, NULL,
   (void *) "__isabstractmethod__"},
  {NULL},
};




static PyObject *demand_repr(PyObject *self) {
  KosDemandObject *d = (KosDemandObject *) self;
  PyObject *name = NULL;
  PyObject *quoted = NULL;
  PyObject *result = NULL;

  if (! d->wrapped)
    return PyUnicode_FromString("<koskari demand ?>");

  name = PyObject_GetAttrString(d->wrapped, "__name__");
  if (! name) {
    PyErr_Clear();
    return PyUnicode_FromString("<koskari demand <lambda>>");
  }

  quoted = KosUtils_QuoteName(name);
  Py_DECREF(name);
  if (! quoted)
    return NULL;

  result = PyUnicode_FromFormat("<koskari demand %U>", quoted);
  Py_DECREF(quoted);
  return result;
}


static void demand_dealloc(PyObject *self) {
  PyObject_GC_UnTrack(self);
  KosDemandObject *d = (KosDemandObject *) self;

  Py_CLEAR(d->wrapped);
  if (d->cached_frame) {
    kos_dynframe_free(d->cached_frame);
    d->cached_frame = NULL;
  }
  Py_TYPE(self)->tp_free(self);
}


static int demand_traverse(PyObject *self, visitproc visit, void *arg) {
  KosDemandObject *d = (KosDemandObject *) self;

  if (d->wrapped)
    Py_VISIT(d->wrapped);
  return 0;
}


static int demand_clear(PyObject *self) {
  KosDemandObject *d = (KosDemandObject *) self;

  Py_CLEAR(d->wrapped);
  /* an inert frame holds no Python references, so traverse does not
     visit it; it is released here and in dealloc */
  if (d->cached_frame) {
    kos_dynframe_free(d->cached_frame);
    d->cached_frame = NULL;
  }
  return 0;
}


/**
   Ready the chain for a call of callable under demand. A function's
   one frame takes the mark itself (demand_outcome). Any other
   evaluated callable may install several, a continuation's copy among
   them, and they take the mark from the frame they go on. In tail
   position that is the caller's own, marked here, which runs nothing
   more. Returns 1 when it has to be a frame pushed for the call, else
   0.
*/
static inline int demand_wants_frame(
    KosContext *ctx,
    PyObject *callable,
    int tail_call) {

  if (Py_TYPE(callable) == KOS_EVALUATED_PYTYPE(KosFunctionType)
      || ! KosCallable_Check(callable))
    return 0;
  if (! tail_call)
    return 1;
  KosDynFrame_FLAGS(KosContext_FRAME(ctx)) |= KOS_FRAME_DEMAND;
  return 0;
}


/**
   Put the outcome of a call made through the call entry under demand.
   A settled value the call completed in hand passes; an awaitable
   settles under a code-less frame marked KOS_FRAME_DEMAND; an
   installed callee's frame is marked the same, so the in-eval deny
   guards fire under either.
*/
static KosOpResult demand_outcome(KosContext *ctx, KosOpResult r) {

  switch (r.kind) {
    case KOS_RES_RETURN:
      switch (KosEval_ResultIsValue(r.val)) {
        case 1:
          return r;
        case 0:
          /* an awaitable in hand settles under a demand-marked frame,
             so a suspension is denied in-eval at the guard */
          return KosContext_SettleInto(
              ctx, r.val, &demand_resume_kind, NULL, KOS_FRAME_DEMAND);
        default:
          Py_DECREF(r.val);
          return EVAL_RAISE();
      }

    case KOS_RES_NORMAL:
    case KOS_RES_POLL:
    case KOS_RES_REPROLOGUE:
    case KOS_RES_RESUME: {
      KosDynFrame *frame = KosContext_FRAME(ctx);
      if (frame)
        KosDynFrame_FLAGS(frame) |= KOS_FRAME_DEMAND;
      return r;
    }

    default:
      return r;
  }
}


/**
   A generator function called under demand on the running evaluator,
   for the install of each demand entrance: the call completes in hand
   with the sync generator its ready frame becomes, and no frame on the
   chain is touched, in tail position or not. fn is an exact
   generator KosFunction (KosDemand_WrapsGenerator). args and kwnames
   are borrowed.
*/
static KosOpResult demand_generator_install(
    PyObject *fn,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  KosDynFrame *frame;
  PyObject *gen;

  frame = KosFunction_ReadyFrameVector(fn, 0, args, nargs, kwnames);
  if (! frame)
    return EVAL_RAISE();
  gen = KosGen_NewFromFrame(fn, frame);
  return gen ? EVAL_RETURN(gen) : EVAL_RAISE();
}


/**
   Evaluator install: call the inner through the call entry, whatever
   it is, under demand. A generator function's call completes in hand
   with the sync generator (demand_generator_install).
*/
static KosOpResult demand_kos_vinstall(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  KosDemandObject *d = (KosDemandObject *) callable;
  PyObject *inner = d->wrapped;

  if (! inner) {
    PyErr_SetString(PyExc_TypeError, "Demand object is not initialized");
    return EVAL_RAISE();
  }

  if (unlikely(d->generator))
    return demand_generator_install(inner, args, nargs, kwnames);
  if (demand_wants_frame(ctx, inner, tail_call))
    return KosContext_CallInto(
        ctx, inner, args, nargs, kwnames, &demand_resume_kind, NULL,
        KOS_FRAME_DEMAND, NULL, 0);

  return demand_outcome(
      ctx, KosContext_Call(ctx, inner, args, nargs, kwnames, tail_call,
                           NULL, NULL));
}


KosEvaluatedTypeObject KosDemandCallableType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.demand",
    .tp_basicsize = sizeof(KosDemandObject),
    .tp_itemsize = 0,
    .tp_dealloc = demand_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC
        | Py_TPFLAGS_HAVE_VECTORCALL | Py_TPFLAGS_METHOD_DESCRIPTOR,
    .tp_vectorcall_offset = KosDemand_VECTORCALL_OFFSET,
    .tp_doc = "Callable adapter that runs its wrapped callable on the demand path",
    .tp_traverse = demand_traverse,
    .tp_clear = demand_clear,
    .tp_members = demand_members,
    .tp_getset = demand_getset,
    .tp_repr = demand_repr,
    .tp_call = PyVectorcall_Call,
    .tp_descr_get = demand_descr_get,
    .tp_new = demand_new,
    .tp_init = demand_init,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
    .kc_vinstall = demand_kos_vinstall,
    .kc_pycall = NULL,
    .kc_pyvectorcall = demand_vectorcall,
  },
};


/* === demand-call and demand-apply ===

   Native functions (callable.h). Called from Koskari each makes its
   call on the calling evaluator under the demand mark, as a Demand
   wrapper's install does, a generator function's call making the
   sync generator as it does there. Each has a Python call of its own,
   which
   hands the callable itself to the demand core: a function is then
   the root frame of the new context, with no frame of the native's
   between. */


/**
   demand-call's install: the first argument called with the rest,
   keywords included, under demand.
*/
static KosOpResult demand_call_install(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  (void) callable;

  if (nargs < 1) {
    PyErr_SetString(PyExc_TypeError,
                    "demand_call() requires at least 1 argument (callable)");
    return EVAL_RAISE();
  }

  if (unlikely(KosDemand_WrapsGenerator(args[0])))
    return demand_generator_install(args[0], args + 1, nargs - 1, kwnames);
  if (demand_wants_frame(ctx, args[0], tail_call))
    return KosContext_CallInto(
        ctx, args[0], args + 1, nargs - 1, kwnames, &demand_resume_kind,
        NULL, KOS_FRAME_DEMAND, NULL, 0);

  return demand_outcome(
      ctx, KosContext_Call(ctx, args[0], args + 1, nargs - 1, kwnames,
                           tail_call, NULL, NULL));
}


static PyObject *demand_call_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);

  (void) self;

  if (nargs < 1) {
    PyErr_SetString(PyExc_TypeError,
                    "demand_call() requires at least 1 argument (callable)");
    return NULL;
  }
  if (kwnames && ! PyTuple_GET_SIZE(kwnames))
    kwnames = NULL;
  return demand_sync_vector(args[0], args + 1, nargs - 1, kwnames, NULL);
}


/**
   Check demand-apply's argument tuple and keyword dict. *call_kw is
   NULL for None. A dict subclass is passed as it is: what spreads it
   reads it as its type does (KosArgSpread_Init). Returns 0, or -1
   with TypeError set.
*/
static int demand_apply_check(
    PyObject *call_args,
    PyObject **call_kw) {

  if (! PyTuple_Check(call_args)) {
    PyErr_SetString(PyExc_TypeError, "demand_apply: args must be a tuple");
    return -1;
  }
  if (*call_kw == Py_None)
    *call_kw = NULL;
  if (*call_kw && ! PyDict_Check(*call_kw)) {
    PyErr_SetString(PyExc_TypeError,
                    "demand_apply: kwargs must be a dict or None");
    return -1;
  }
  return 0;
}


/* demand-apply's parameters, each by position or by name. */
static const char *const demand_apply_names[] = {
  "callable", "args", "kwargs", NULL };


/**
   demand-apply's install: the callable called with a tuple of
   positionals and an optional dict of keywords, under demand.
*/
static KosOpResult demand_apply_install(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  PyObject *given[3];
  KosOpResult r;
  int generator;

  (void) callable;

  if (KosArgs_Parse(args, nargs, kwnames, "demand-apply",
                    demand_apply_names, 2, given) < 0
      || demand_apply_check(given[1], &given[2]) < 0)
    return EVAL_RAISE();

  generator = KosDemand_WrapsGenerator(given[0]);
  if (generator || demand_wants_frame(ctx, given[0], tail_call)) {
    PyObject *small[8];
    KosArgSpread spread;

    if (KosArgSpread_Init(&spread, given[1], given[2], small, 8) < 0)
      return EVAL_RAISE();
    if (generator)
      r = demand_generator_install(given[0], spread.argv, spread.nargs,
                                   spread.kwnames);
    else
      r = KosContext_CallInto(
          ctx, given[0], spread.argv, spread.nargs, spread.kwnames,
          &demand_resume_kind, NULL, KOS_FRAME_DEMAND, NULL, 0);
    KosArgSpread_Clear(&spread);
    return r;
  }

  r = KosContext_CallArgs(ctx, given[0], given[1], given[2], tail_call,
                          NULL, NULL);
  return demand_outcome(ctx, r);
}


static PyObject *demand_apply_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  PyObject *given[3];

  (void) self;

  if (KosArgs_Parse(args, PyVectorcall_NARGS(nargsf), kwnames,
                    "demand-apply", demand_apply_names, 2, given) < 0)
    return NULL;
  if (demand_apply_check(given[1], &given[2]) < 0)
    return NULL;

  return Koskari_DemandSync(given[0], given[1], given[2]);
}


/* === demand-iter ===

   The value form converts an iterator; the decorated form makes a
   callable, a Demand whose result is converted the same way. */


PyObject *KosDemand_ConvertIterator(PyObject *value, int strict) {

  PyTypeObject *tp = Py_TYPE(value);
  KosIterSlots *islots;
  PyObject *wrapped;

  if (tp == KOS_EVALUATED_PYTYPE(KosPyGenType)
      || KosDemandIterator_CheckExact(value))
    return value;

  if (! KosIter_CheckSlots(value, &islots)
      && ! (tp->tp_as_async && tp->tp_as_async->am_anext)) {
    /* a sync iterator already, or nothing the decorated form
       converts; what is left is the value form's iterable, which the
       demand iterator acquires, or its TypeError */
    if (PyIter_Check(value) || ! strict)
      return value;
  }

  wrapped = KosDemandIterator_New(value);
  Py_DECREF(value);
  return wrapped;
}


/**
   The Python vectorcall entry of the decorated form: the Demand call
   over the vector, its result converted.
*/
static PyObject *demand_iter_callable_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  PyObject *result = KosDemand_CallVector(self, args, nargsf, kwnames);

  return result ? KosDemand_ConvertIterator(result, 0) : NULL;
}


/**
   The resume on the decorated form's code-less frame: receives the
   wrapped callable's return and completes the frame with it
   converted. A failed delivery propagates.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) state;

  if (! value)
    return EVAL_RAISE();

  value = KosDemand_ConvertIterator(value, 0);
  if (! value)
    return EVAL_RAISE();

  RESULT_FRAME_RETURN(ctx, value, NULL);
}


KOS_RESUME_KIND(demand_iter_resume_kind, "demand-iter",
                demand_iter_resume, NULL, kos_resume_clone_shared);


/**
   Evaluator install of the decorated form: call the wrapped callable
   from a native frame carrying demand_iter_resume and marked as the
   demand root, so the call runs in this evaluator and cannot suspend;
   in tail position that frame is the caller's, reused.
*/
static KosOpResult demand_iter_callable_vinstall(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  PyObject *wrapped = KosDemand_GetWrapped(callable);

  if (! wrapped) {
    PyErr_SetString(PyExc_TypeError,
                    "DemandIter object is not initialized");
    return EVAL_RAISE();
  }

  return KosContext_CallInto(
      ctx, wrapped, args, nargs, kwnames, &demand_iter_resume_kind, NULL,
      KOS_FRAME_DEMAND, NULL, tail_call);
}


static PyObject *demand_iter_callable_repr(PyObject *self) {

  PyObject *wrapped = KosDemand_GetWrapped(self);
  PyObject *name;
  PyObject *quoted;
  PyObject *result;

  if (! wrapped)
    return PyUnicode_FromString("<koskari demand-iter ?>");

  name = PyObject_GetAttrString(wrapped, "__name__");
  if (! name) {
    PyErr_Clear();
    return PyUnicode_FromString("<koskari demand-iter <lambda>>");
  }

  quoted = KosUtils_QuoteName(name);
  Py_DECREF(name);
  if (! quoted)
    return NULL;

  result = PyUnicode_FromFormat("<koskari demand-iter %U>", quoted);
  Py_DECREF(quoted);
  return result;
}


/* Kept out of the module dict: demand-iter makes it. Construction,
   binding and attribute forwarding are inherited from Demand. */
static KosEvaluatedTypeObject KosDemandIterCallableType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.DemandIter",
    .tp_basicsize = 0,  /* inherited from Demand by PyType_Ready */
    .tp_itemsize = 0,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_VECTORCALL
        | Py_TPFLAGS_METHOD_DESCRIPTOR,
    .tp_vectorcall_offset = KosDemand_VECTORCALL_OFFSET,
    .tp_doc = "A Demand whose result, when it is an iterator that can "
              "wait, is made a demand iterator",
    .tp_repr = demand_iter_callable_repr,
    .tp_call = PyVectorcall_Call,
    .tp_base = KOS_EVALUATED_PYTYPE(KosDemandCallableType),
  },
  .kos_call = {
    .kc_vinstall = demand_iter_callable_vinstall,
    .kc_pycall = NULL,
    .kc_pyvectorcall = demand_iter_callable_vectorcall,
  },
};


/* demand-iter's parameters: the subject by position, decorate by
   position or by name. */
static const char *const demand_iter_names[] = { "", "decorate", NULL };


/**
   Both calls of demand-iter, which runs no Koskari code itself. The
   value form converts the subject (KosDemand_ConvertIterator). The
   decorated form makes a callable: the plain Demand for a generator
   function, whose call already makes the sync generator, and the
   converting one for any other callable. A Demand given as the
   subject is read through to what it wraps, and is itself the answer
   when that is a generator function.
*/
static PyObject *demand_iter_make(
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  PyObject *given[2];
  PyObject *subject;
  int decorate;

  if (KosArgs_Parse(args, nargs, kwnames, "demand-iter", demand_iter_names,
                    1, given) < 0)
    return NULL;

  decorate = given[1] ? PyObject_IsTrue(given[1]) : 0;
  if (decorate < 0)
    return NULL;
  if (! decorate)
    return KosDemand_ConvertIterator(Py_NewRef(given[0]), 1);

  subject = given[0];
  if (KosDemand_CheckExact(subject) && KosDemand_GetWrapped(subject))
    subject = KosDemand_GetWrapped(subject);

  if (! PyCallable_Check(subject)) {
    PyErr_Format(PyExc_TypeError,
                 "demand-iter: decorate takes a callable, not \"%s\"",
                 Py_TYPE(subject)->tp_name);
    return NULL;
  }

  if (KosDemand_WrapsGenerator(subject))
    return subject == given[0] ? KosDemand_New(subject)
                               : Py_NewRef(given[0]);

  return PyObject_CallOneArg(
      (PyObject *) KOS_EVALUATED_PYTYPE(KosDemandIterCallableType), subject);
}


static KosOpResult demand_iter_install(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  PyObject *made;

  (void) ctx;
  (void) callable;
  (void) tail_call;

  made = demand_iter_make(args, nargs, kwnames);
  return made ? EVAL_RETURN(made) : EVAL_RAISE();
}


static PyObject *demand_iter_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  (void) self;

  return demand_iter_make(args, PyVectorcall_NARGS(nargsf), kwnames);
}


static const KosNativeDef demand_native_functions[] = {
  KOS_NATIVE_INSTALL("demand-call", demand_call_install, 1, 255,
                     demand_call_vectorcall,
                     "Invoke Koskari callable synchronously without"
                     " suspension"),
  KOS_NATIVE_INSTALL("demand-apply", demand_apply_install, 2, 3,
                     demand_apply_vectorcall,
                     "Invoke Koskari callable on the demand path with tuple"
                     " and optional dict args"),
  KOS_NATIVE_INSTALL("demand-iter", demand_iter_install, 1, 2,
                     demand_iter_vectorcall,
                     "demand-iter(iterable, decorate=False)\n\n"
                     "A synchronous iterator over iterable whose every"
                     " step runs on the demand path. With decorate true,"
                     " iterable is a callable instead, and the result is"
                     " a callable that runs it under demand and converts"
                     " the iterator it returns"),
  { NULL },
};


int koskari_demand_init(PyObject *mod) {

  PyObject *dict = PyModule_GetDict(mod);

  if (! dict)
    return -1;

  if (register_koskari_sync_exception(mod,
          "koskari.lib.KoskariSyncViolation",
          "KoskariSyncViolation",
          (PyObject *) PyExc_TypeError,
          &KoskariSyncViolation) < 0)
    return -1;

  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosDemandCallableType)) < 0
      || PyType_Ready(KOS_EVALUATED_PYTYPE(KosDemandIterCallableType)) < 0)
    return -1;

  if (KosNative_AddFunctions(mod, demand_native_functions) < 0)
    return -1;
  ALIAS_FN(mod, "demand_call", "demand-call");
  ALIAS_FN(mod, "demand_apply", "demand-apply");
  ALIAS_FN(mod, "demand_iter", "demand-iter");

  if (PyDict_SetItemString(dict, "demand",
                          (PyObject *) KOS_EVALUATED_PYTYPE(KosDemandCallableType)) < 0)
    return -1;

  return 0;
}


int koskari_demand_clear(PyObject *mod) {

  KoskariSyncViolation = NULL;
  (void) mod;
  return 0;
}


// The end.
