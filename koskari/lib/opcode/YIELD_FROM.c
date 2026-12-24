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
   YIELD_FROM: delegation as a resume. The delegating frame's resume
   is the delegation: its state is the delegate itself (owned), and
   its kind is the phase the delegation is in. What the delegate is
   -- a provider, a python sync or async iterator, a class whose
   methods are Koskari callables -- is the request layer's to tell
   (kos_iter_request_set_next), and every step, throw and close of
   one is a request made on the delegating frame, so a delegate's
   Koskari method runs in the running evaluator.

   A drive kind waits on the consumer: a next arrives as NULL, a send
   as the value, and the kind steps the delegate once; a throw arrives
   at the throw kind with the exception as its value. The site's
   cache slot elects the drive: a python generator, or a sync iterator
   whose type has a send slot, is stepped in hand through that slot;
   a plain python sync iterator in hand through its next slot; a
   provider through its suite (kos_iter_step_provider), whose answer
   is in hand or reaches the provider element kind through installed
   frames; every other delegate through the request
   (KosContext_SendResumeRequest), whose answer reaches the element
   kind in hand, through installed frames or at the revive of an
   awaited step. Every element is
   re-yielded as the delegating generator's own with the drive kind
   set for the send that answers it; the end releases the delegate,
   pushes its return value as the value of the yield-from, and threads
   to the next instruction. A GeneratorExit thrown at a
   waiting drive closes the delegate (KosContext_CloseResumeRequest),
   with the close awaited where it awaits, and is then raised at the
   delegating frame, the object thrown and no other. That is every
   close of the delegating generator:
   an explicit one, and one with no caller, whose chain cannot
   suspend. The kind's abandon closes the delegate when the frame is
   freed with no delivery coming, which is a chain freed at a
   boundary, with no evaluator to do the close as its own work.
   Every kind clones, the copy sharing the delegate: a continuation
   captured inside a delegate holds the delegating frame in the phase
   it was in, and a copy that is freed closes nothing.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


#define yield_from_check_coro(obj) \
  (KosCoroutine_Check(obj) || PyCoro_CheckExact(obj) || KosDefer_Check(obj))


/* === the delegate as the resume's state === */


/**
   Close a delegate the delegation is leaving while it may still be
   active, where no evaluator runs to make a request: a frame freed
   with no delivery coming, a chain freed at a boundary. A provider
   closes through its suite and a sync iterator through its close
   method. An async iterator is only released: aclose would make a
   coroutine nothing awaits, and the delegate finalizes itself (a
   python async generator's finalizer hook runs aclose on the event
   loop).

   A close of the delegating generator does not come here, with a
   caller or without one: the throw kind closes the delegate through
   a request. Nor does a failing dyn-wind or dyn-with action at the
   generator's yield, which the throw kind takes too, nor a
   GeneratorExit the delegate's own step raised, which propagates
   with the delegate left open (yf_release_failed).
*/
static void yield_from_close_delegate(PyObject *delegate) {

  KosIterRequest req;

  kos_iter_request_set_next(&req, delegate);
  switch (req.kind) {
    case KOS_IREQ_KIND_PROVIDER:
      req.islots->ki_close(delegate);
      return;
    case KOS_IREQ_KIND_PY_ASYNC:
    case KOS_IREQ_KIND_INSTANCE_ASYNC:
      return;
    default:
      kos_iter_close(delegate);
      return;
  }
}


/* The kinds' abandon: a teardown with no delivery coming (the frame
   freed, cached or reused with the delegation in flight) closes the
   delegate. A raise walk does not come here: it offers the failure to
   the frame's resume, which takes the delegate with the delivery. Nor
   does a continuation's copy of the frame, or a frame of a span a
   continuation's attach frees: the delegation is not theirs to give
   up (KOS_FRAME_STEP_COPIED). The pending exception, when the
   teardown runs under one, is kept across the close. */
static void yield_from_state_abandon(void *state) {

  PyObject *delegate = (PyObject *) state;
  PyObject *typ, *val, *tb;

  if (! delegate)
    return;
  PyErr_Fetch(&typ, &val, &tb);
  yield_from_close_delegate(delegate);
  PyErr_Restore(typ, val, tb);
}


/* The kinds' clear: the state is one owned object, the delegate or
   the closing kinds' pair, and is released. */
static void yield_from_state_clear(void *state) {
  Py_XDECREF((PyObject *) state);
}


/* The kind's traverse: the delegate is the state's one owned object.
   The closing kinds' pair is one object too, and traverses its own. */
static int yield_from_state_traverse(void *state, visitproc visit, void *arg) {
  Py_VISIT((PyObject *) state);
  return 0;
}


/* The closing kinds' abandon. Their state is a pair (owned): the
   delegate, and the GeneratorExit thrown at the delegating generator,
   kept to be raised when the close is done. A teardown with the close
   in flight closes the delegate as yield_from_state_abandon does. */
static void yield_from_closing_abandon(void *state) {

  PyObject *pair = (PyObject *) state;

  if (pair)
    yield_from_state_abandon(PyTuple_GET_ITEM(pair, 0));
}


/* Every yield-from kind owns its delegate the same way, and its clone
   is a new reference to it: a capture inside a delegate copies the
   delegating frame with the delegation in the phase it was in. The
   kinds of a delegation in flight are step kinds: the frame takes the
   outcome of a delegate's step, or holds the delegate between two,
   and gives the delegation up through abandon. A copy is owed the
   outcome and has no step of the delegate open until a delivery or
   an attach makes it the frame's own. The kinds take their delivery
   as it is: an element is data, never awaited. */
#define YF_KIND(ident, fnp)                                             \
  static KOS_RESUME_KIND_STEP(ident, "yield-from", fnp,                 \
                              yield_from_state_clear,                   \
                              kos_resume_clone_object,                  \
                              yield_from_state_traverse,                \
                              yield_from_state_abandon)

#define YF_KIND_CLOSING(ident, fnp)                                     \
  static KOS_RESUME_KIND_STEP(ident, "yield-from", fnp,                 \
                              yield_from_state_clear,                   \
                              kos_resume_clone_object,                  \
                              yield_from_state_traverse,                \
                              yield_from_closing_abandon)

#define YF_KIND_THROWABLE(ident, fnp, throwp)                           \
  static KOS_RESUME_KIND_STEP_THROWABLE(ident, "yield-from", fnp,       \
                                        yield_from_state_clear,         \
                                        kos_resume_clone_object,        \
                                        yield_from_state_traverse,      \
                                        yield_from_state_abandon,       \
                                        throwp)


static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_acquired(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_send(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_next(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_provider(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_throw(
    KosContext *ctx, void *state, PyObject *exc);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_async(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_provider(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_thrown(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_thrown_async(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_closing(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_closed(
    KosContext *ctx, void *state, PyObject *value);

/* The wait on the operand's iterator: a callable's result, or what
   __iter__ or __aiter__ returned. The state is empty until then, and
   no step of a delegate is open, so this is no step kind. */
KOS_RESUME_KIND_AS_IS_OWNING(yf_acquired_kind, "yield-from", yf_acquired,
                             yield_from_state_clear,
                             kos_resume_clone_object,
                             yield_from_state_traverse);

/* The waits on a delegate's close, begun by a GeneratorExit thrown at
   a waiting drive: closing reads an element as a close the delegate
   refused, closed reads any value as the close done and any failure
   as the close's own. Their state is the delegate paired with the
   GeneratorExit thrown. */
YF_KIND_CLOSING(yf_closing_kind, yf_closing);
YF_KIND_CLOSING(yf_closed_kind, yf_closed);

/* The throw kind: a throw into a waiting drive, the exception object
   as the value. */
YF_KIND(yf_throw_kind, yf_throw);

/* The drive kinds: a next or a send from the consumer, each naming
   the throw kind that takes a throw instead. */
YF_KIND_THROWABLE(yf_drive_kind, yf_drive, &yf_throw_kind);
YF_KIND_THROWABLE(yf_drive_send_kind, yf_drive_send, &yf_throw_kind);
YF_KIND_THROWABLE(yf_drive_next_kind, yf_drive_next, &yf_throw_kind);
YF_KIND_THROWABLE(yf_drive_provider_kind, yf_drive_provider,
                  &yf_throw_kind);

/* The waits on the delegate's answer to a request: its element or its
   end. After a throw, a failure the delegate raises comes back as the
   throw's own outcome, raised again at the delegating generator's
   yield (yf_thrown_back). Each has an async twin that the request
   sets when its step took the async protocol, so the kind records
   which end is the delegate's: StopIteration for a sync step,
   StopAsyncIteration for an async one. A provider's step that
   installed frames is answered at the provider element kind, which
   sets the provider drive again. */
YF_KIND(yf_element_kind, yf_element);
YF_KIND(yf_element_async_kind, yf_element_async);
YF_KIND(yf_element_provider_kind, yf_element_provider);
YF_KIND(yf_element_thrown_kind, yf_element_thrown);
YF_KIND(yf_element_thrown_async_kind, yf_element_thrown_async);


/**
   The drive kind a delegate elects, by its type. A python generator,
   or a sync iterator whose type has a send slot, answers a next and a
   send in hand through that slot; a plain python sync iterator
   answers a next in hand through its next slot; a provider is
   stepped through its suite. Every other delegate takes the request:
   an async iterator, a class whose methods are Koskari callables,
   and an object the request refuses as no iterator, a coroutine
   among them.
*/
static const KosResumeKind *yf_drive_of(PyObject *delegate) {

  PyTypeObject *tp = Py_TYPE(delegate);

  if (tp == &PyGen_Type)
    return &yf_drive_send_kind;
  if (yield_from_check_coro(delegate))
    return &yf_drive_kind;
  if (KosIter_Check(delegate))
    return &yf_drive_provider_kind;
  if (tp->tp_as_async && tp->tp_as_async->am_anext)
    return &yf_drive_kind;
  if (! PyIter_Check(delegate)
      || kos_instance_iter_is_koskari(delegate, KOS_INSTANCE_NEXT))
    return &yf_drive_kind;
  if (kos_type_has_am_send(tp))
    return &yf_drive_send_kind;
  return &yf_drive_next_kind;
}


/* === the phases' shared tails === */


/* Set the delegation's next phase on the delegating frame: kind, with
   the delegate as its state. Every kind reads that frame once at
   entry and writes its phases there, never through KosContext_FRAME,
   which a step that installs the delegate's frames has moved. */
static inline void yf_set_phase(
    KosDynFrame *frame,
    const KosResumeKind *kind,
    PyObject *delegate) {

  KosDynFrame_RESUME_KIND(frame) = kind;
  KosDynFrame_RESUME_STATE(frame) = (void *) delegate;
}


/* An element the delegate produced (owned): yield it as the delegating
   generator's own, with the drive kind set for the send that answers
   it. A thread function's tail: the yield event takes it from here,
   never a raw result up the chain. */
#define YF_EMIT(ctx, frame, drive, delegate, element)                   \
  do {                                                                  \
    yf_set_phase((frame), (drive), (delegate));                         \
    TAILCALL(kos_yield_deliver, (ctx), NULL, (element));                \
  } while (0)


/* The delegation is over: release the delegate, push result (owned),
   the delegate's return value, as the value of the yield-from, and
   thread on to the instruction after the YIELD_FROM, where the frame's
   pc already is. The delegating frame is the current one at every
   end. A thread function's tail. */
#define YF_FINISH(ctx, delegate, result)                                \
  do {                                                                  \
    Py_DECREF(delegate);                                                \
    if (unlikely(KosContext_StackPUSH((ctx), (result)) < 0))            \
      RESULT_RAISE();                                                   \
    KOS_THREAD_NEXT(ctx);                                               \
  } while (0)


/* Whether the pending exception is a delegate's end: end, the end of
   the protocol the step took as the answering kind records it. NULL
   where no step answers, so nothing is the end. */
static inline int yf_is_end(PyObject *end) {
  return end && PyErr_ExceptionMatches(end);
}


/**
   The delegate's end is pending (yf_is_end): take it, and return the
   delegate's return value (new reference), as Python's yield from
   evaluates to it. A sync end's value is the StopIteration's; an async
   delegate has no return value, and its end gives None. NULL with an
   exception set when the value could not be read.
*/
static PyObject *yf_end_value(PyObject *end) {

  PyObject *result = NULL;

  if (end == PyExc_StopIteration) {
    if (PyGen_FetchStopIterationValue(&result) < 0)
      return NULL;
    return result;
  }
  PyErr_Clear();
  return Py_NewRef(Py_None);
}


/**
   A delivery of NULL with an exception pending that is not the
   delegate's end, at any phase: a failure delivered to the delegating
   frame while it waited, or the failure of a step, the other
   protocol's end and a GeneratorExit among it. It propagates with the
   delegate released and not closed, as Python's yield from leaves a
   delegate whose own step raised. A GeneratorExit thrown at the
   delegating generator is no failure: the throw kind closes the
   delegate through a request.
*/
static inline void yf_release_failed(PyObject *delegate) {
  Py_DECREF(delegate);
}


/**
   A throw into the delegate failed, with the delegate's exception
   pending: CPython's yield from resumes the delegating generator with
   it as a throw of its own, so it is raised again at the delegating
   generator's yield (KosContext_RaiseThrownAtYield), chained to that
   generator's own handled exception when it has one. The end of the
   delegate, end pending (yf_is_end), ends the delegation, is no
   failure and stays as it is. A send that fails is not passed here:
   its exception propagates as it was raised.
*/
static KOS_NOINLINE void yf_thrown_back(KosContext *ctx, PyObject *end) {

  if (! yf_is_end(end))
    KosContext_RaiseThrownAtYield(ctx, PyErr_GetRaisedException());
}


/* The drive kinds' common entry: a NULL delivery with an error
   pending is a failure delivered to the waiting frame, no step's
   answer, so no exception is the delegate's end. Relays it; falls
   through on a delivery to step on. */
#define YF_DRIVE_ENTRY(ctx, delegate, value)                            \
  do {                                                                  \
    if (! (value) && PyErr_Occurred()) {                                \
      yf_release_failed(delegate);                                      \
      RESULT_RAISE();                                                   \
    }                                                                   \
  } while (0)


/* === the close of a delegate at a waiting drive === */


/* Whether exc, the delivery of the throw kind, closes the delegation. */
static inline int yf_closes(PyObject *exc) {
  return PyErr_GivenExceptionMatches(exc, PyExc_GeneratorExit);
}


/**
   The delegate is closed: the GeneratorExit thrown at the delegating
   generator, the second of pair, is raised at its yield-from point,
   the object thrown and no other, as CPython's yield from raises it.
*/
static void yf_raise_closed(KosContext *ctx, PyObject *pair) {
  KosContext_RaiseThrownAtYield(ctx, Py_NewRef(PyTuple_GET_ITEM(pair, 1)));
}


/**
   The closing kind's resume: a provider's close, the GeneratorExit
   thrown into it, has delivered. A close that finished
   (kos_iter_close_outcome) raises the GeneratorExit thrown at the
   delegating generator's yield-from point; what the cleanup raised,
   an element yielded under the close among it, is raised there in its
   place. The pair is released either way.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_closing(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *pair = (PyObject *) state;
  KosIterRequest req;

  /* the close is delivered: a copy's frame is its own again */
  (void) kos_dynframe_take_step(KosContext_FRAME(ctx));

  if (! value && ! PyErr_Occurred()) {
    Py_DECREF(pair);
    PyErr_SetString(PyExc_SystemError, "yield-from close with no delivery");
    RESULT_RAISE();
  }

  kos_iter_request_set_next(&req, PyTuple_GET_ITEM(pair, 0));
  if (kos_iter_close_outcome(&req, value) < 0)
    KosContext_RaiseThrownAtYield(ctx, PyErr_GetRaisedException());
  else
    yf_raise_closed(ctx, pair);

  Py_DECREF(pair);
  RESULT_RAISE();
}


/**
   The closed kind's resume: a delegate's close or aclose method has
   answered, or a provider had nothing left to close. Any value is the
   close done. Whatever the method raised, StopIteration and
   StopAsyncIteration among it, is raised at the delegating
   generator's yield-from point in place of the GeneratorExit, as
   CPython's close raises a delegate's failing close. The pair is
   released either way.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_closed(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *pair = (PyObject *) state;

  /* the close is delivered: a copy's frame is its own again */
  (void) kos_dynframe_take_step(KosContext_FRAME(ctx));

  if (value) {
    Py_DECREF(value);
    yf_raise_closed(ctx, pair);
  } else if (! PyErr_Occurred()) {
    PyErr_SetString(PyExc_SystemError, "yield-from close with no delivery");
  } else {
    KosContext_RaiseThrownAtYield(ctx, PyErr_GetRaisedException());
  }

  Py_DECREF(pair);
  RESULT_RAISE();
}


/* === the drives === */


/**
   The drive of a python generator, or of a sync iterator whose type
   has a send slot: a next and a send both answered in hand through
   the slot, with no request.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_send(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *delegate = (PyObject *) state;
  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *res = NULL;
  PySendResult sr;

  YF_DRIVE_ENTRY(ctx, delegate, value);

  /* a class given a Koskari __next__ since this drive was elected */
  if (unlikely(kos_instance_iter_is_koskari(delegate, KOS_INSTANCE_NEXT)))
    TAILCALL(yf_drive, ctx, state, value);

  sr = kos_iter_send(delegate, value ? value : Py_None, &res);
  Py_XDECREF(value);

  if (likely(sr == PYGEN_NEXT))
    YF_EMIT(ctx, frame, &yf_drive_send_kind, delegate, res);
  if (sr == PYGEN_RETURN)
    YF_FINISH(ctx, delegate, res);
  Py_DECREF(delegate);
  RESULT_RAISE();
}


/**
   The drive of a plain python sync iterator: a next answered in hand
   through the type's next slot. A value sent takes the request, which
   finds the iterator's send method or refuses the value.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_next(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *delegate = (PyObject *) state;
  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *out = NULL;

  YF_DRIVE_ENTRY(ctx, delegate, value);

  /* a value sent, or a class given a Koskari __next__ since this
     drive was elected */
  if (unlikely((value && value != Py_None)
               || kos_instance_iter_is_koskari(delegate,
                                               KOS_INSTANCE_NEXT)))
    TAILCALL(yf_drive, ctx, state, value);
  Py_XDECREF(value);

  switch (iter_next_sync(delegate, 1, &out)) {
    case KOS_IREQ_DELIVERED:
      YF_EMIT(ctx, frame, &yf_drive_next_kind, delegate, out);
    case KOS_IREQ_EXHAUSTED:
      YF_FINISH(ctx, delegate, out ? out : Py_NewRef(Py_None));
    default:
      Py_DECREF(delegate);
      RESULT_RAISE();
  }
}


/**
   The drive of a provider: one step through its suite, the value sent
   with it, with no request. An element in hand is re-yielded and the
   end finishes the delegation with its payload, the provider's return
   value, or None where it has none. A step that
   installed frames is answered at the provider element kind, and the
   frame it left current is threaded into.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive_provider(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *delegate = (PyObject *) state;
  KosDynFrame *frame = KosContext_FRAME(ctx);
  KosIterSlots *islots =
      &KosEvaluated_Resolve(Py_TYPE(delegate))->kos_iter;
  PyObject *out = NULL;
  KosIterStepResult sr;

  YF_DRIVE_ENTRY(ctx, delegate, value);

  sr = kos_iter_step_provider(ctx, delegate, islots, value, &out);
  Py_XDECREF(value);

  switch (sr) {
    case KOS_ITER_VALUE:
      kos_iter_finish(delegate, islots, 0);
      YF_EMIT(ctx, frame, &yf_drive_provider_kind, delegate, out);
    case KOS_ITER_EXHAUSTED:
      kos_iter_finish(delegate, islots, 1);
      YF_FINISH(ctx, delegate, out ? out : Py_NewRef(Py_None));
    case KOS_ITER_INSTALLED:
    case KOS_ITER_INSTALLED_VALUE:
      yf_set_phase(frame, &yf_element_provider_kind, delegate);
      KOS_ITER_INSTALLED_THREAD(ctx);
    case KOS_ITER_ERROR:
    default:
      Py_DECREF(delegate);
      RESULT_RAISE();
  }
}


/**
   The drive of every other delegate: one request for the next
   element, the value sent with it, with the element kind as the
   resume. A failure before the request deferred propagates as it was
   raised, the delegate released.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_drive(
    KosContext *ctx, void *state, PyObject *value) {

  PyObject *delegate = (PyObject *) state;
  KosIterRequest req;
  KosOpResult r;

  YF_DRIVE_ENTRY(ctx, delegate, value);

  kos_iter_request_set_next(&req, delegate);
  req.send = value;
  r = KosContext_SendResumeRequest(ctx, &req, NULL, &yf_element_kind,
                                   &yf_element_async_kind, delegate);
  Py_XDECREF(value);

  if (r.kind == KOS_RES_RAISE)
    Py_DECREF(delegate);
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &yf_element_kind, delegate);
}


/**
   A throw into a waiting drive, the exception as the delivery. A
   GeneratorExit closes the delegate through a request, the answer
   reaching the closing or the closed kind with the exception kept
   beside the delegate. Anything else, a StopIteration and a
   StopAsyncIteration among it, is thrown into the delegate through a
   request, the answer reaching the thrown element kind; a delegate
   with no method to take it has it raised at the yield-from point.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_throw(
    KosContext *ctx, void *state, PyObject *exc) {

  PyObject *delegate = (PyObject *) state;
  KosIterRequest req;
  KosOpResult r;

  if (! exc) {
    if (! PyErr_Occurred()) {
      Py_DECREF(delegate);
      PyErr_SetString(PyExc_SystemError,
                      "yield-from throw with no exception");
      RESULT_RAISE();
    }
    yf_release_failed(delegate);
    RESULT_RAISE();
  }

  kos_iter_request_set_next(&req, delegate);

  if (yf_closes(exc)) {
    const KosResumeKind *used = &yf_closed_kind;
    PyObject *pair = PyTuple_Pack(2, delegate, exc);

    /* the pair owns both from here */
    Py_DECREF(exc);
    Py_DECREF(delegate);
    if (! pair)
      RESULT_RAISE();

    r = KosContext_CloseResumeRequest(ctx, &req, NULL, &yf_closing_kind,
                                      &yf_closed_kind, pair, &used);
    if (r.kind == KOS_RES_RAISE) {
      /* the close answered in hand with a failure, the close's own.
         Per PEP 380 a failed lookup of the close method is raised
         here too, where CPython reports it as unraisable */
      KosContext_RaiseThrownAtYield(ctx, PyErr_GetRaisedException());
      Py_DECREF(pair);
      RESULT_RAISE();
    }
    if (r.kind == KOS_RES_REPROLOGUE)
      RESULT_REPROLOGUE(ctx);
    RESULT_ENTRY(ctx, r, used, pair);
  }

  r = KosContext_ThrowResumeRequest(ctx, &req, (PyObject *) Py_TYPE(exc),
                                    exc, &yf_element_thrown_kind,
                                    &yf_element_thrown_async_kind, delegate);
  Py_DECREF(exc);

  /* a throw refused before it deferred is no step: nothing is its end.
     Per PEP 380 a failed lookup of the throw method is raised in the
     delegating generator, where CPython raises it only at the caller */
  if (r.kind == KOS_RES_RAISE) {
    yf_thrown_back(ctx, NULL);
    Py_DECREF(delegate);
  }
  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &yf_element_thrown_kind, delegate);
}


/* The delegate's answer to a request, delivered to the delegating
   frame: the step is over, so a provider is finished, unless the
   frame is a continuation's copy that had no step of it open
   (kos_frame_step_over). An element is
   re-yielded with drive set; the end, end pending, ends the
   delegation with its value (yf_end_value); any other failure, the
   other protocol's end among it, propagates (yf_release_failed). A
   thread function's tail. */
#define YF_ELEMENT(ctx, state, value, drive, end)                       \
  do {                                                                  \
    PyObject *kos_ye_delegate_ = (PyObject *) (state);                  \
    KosDynFrame *kos_ye_frame_ = KosContext_FRAME(ctx);                 \
                                                                        \
    if (! (value) && ! PyErr_Occurred()) {                              \
      (void) kos_dynframe_take_step(kos_ye_frame_);                     \
      Py_DECREF(kos_ye_delegate_);                                      \
      PyErr_SetString(PyExc_SystemError,                                \
                      "yield-from element with no delivery");           \
      RESULT_RAISE();                                                   \
    }                                                                   \
    kos_frame_step_over((ctx), kos_ye_delegate_,                        \
                        ! (value) && yf_is_end(end));                   \
    if (value)                                                          \
      YF_EMIT((ctx), kos_ye_frame_, (drive), kos_ye_delegate_,          \
              (value));                                                 \
    if (yf_is_end(end)) {                                               \
      PyObject *kos_ye_result_ = yf_end_value(end);                     \
                                                                        \
      if (likely(kos_ye_result_))                                       \
        YF_FINISH((ctx), kos_ye_delegate_, kos_ye_result_);             \
    }                                                                   \
    yf_release_failed(kos_ye_delegate_);                                \
    RESULT_RAISE();                                                     \
  } while (0)


/* The answer to a step: the generic drive is the one that asked, and
   takes the send that answers the element. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element(
    KosContext *ctx, void *state, PyObject *value) {

  YF_ELEMENT(ctx, state, value, &yf_drive_kind, PyExc_StopIteration);
}


/* The answer to a provider's step that installed frames: the
   provider drive takes the send that answers the element. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_provider(
    KosContext *ctx, void *state, PyObject *value) {

  YF_ELEMENT(ctx, state, value, &yf_drive_provider_kind,
             PyExc_StopIteration);
}


/* The answer to an async step. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_async(
    KosContext *ctx, void *state, PyObject *value) {

  YF_ELEMENT(ctx, state, value, &yf_drive_kind, PyExc_StopAsyncIteration);
}


/* The answer to a throw: a failure is the throw's own
   (yf_thrown_back), and an element goes back to the drive the
   delegate elects, since any drive's throw comes here. The drive is
   elected for an element only: a type lookup can clear the exception
   a failure has pending. */
#define YF_ELEMENT_THROWN(ctx, state, value, end)                       \
  do {                                                                  \
    const KosResumeKind *kos_yt_drive_ =                                \
        (value) ? yf_drive_of((PyObject *) (state)) : NULL;             \
                                                                        \
    if (! (value) && PyErr_Occurred())                                  \
      yf_thrown_back((ctx), (end));                                     \
    YF_ELEMENT((ctx), (state), (value), kos_yt_drive_, (end));          \
  } while (0)


static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_thrown(
    KosContext *ctx, void *state, PyObject *value) {

  YF_ELEMENT_THROWN(ctx, state, value, PyExc_StopIteration);
}


/* The answer to an athrow. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_element_thrown_async(
    KosContext *ctx, void *state, PyObject *value) {

  YF_ELEMENT_THROWN(ctx, state, value, PyExc_StopAsyncIteration);
}


/* === the acquire === */


/**
   The operand's iterator, delivered: what a callable returned, or
   what __iter__ or __aiter__ did. It has to be an iterator, and a
   coroutine is none. The delegation begins with a plain next.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult yf_acquired(
    KosContext *ctx, void *state, PyObject *value) {

  KosIterRequest req;

  (void) state;

  if (! value)
    RESULT_RAISE();

  if (yield_from_check_coro(value)) {
    Py_DECREF(value);
    PyErr_SetString(PyExc_TypeError,
                    "coroutine object is not async iterable");
    RESULT_RAISE();
  }

  kos_iter_request_set_next(&req, value);
  if (req.kind == KOS_IREQ_KIND_NONE) {
    PyErr_Format(PyExc_TypeError,
                 "yield-from requires an iterator; got '%.50s' object",
                 Py_TYPE(value)->tp_name);
    Py_DECREF(value);
    RESULT_RAISE();
  }
  RESUME_HOP(yf_drive_of(value), ctx, value, NULL);
}


/* === the instruction's bodies === */


/**
   YIELD_FROM without an election, for any operand. An iterator is
   the delegate as it is. A callable (a generator function) is called
   in the running evaluator for its iterator; anything else is asked
   for one as iter asks (KosContext_IterResume), an async iterable
   through __aiter__ and a sync one through __iter__, a method that is
   a Koskari callable called in the running evaluator. A coroutine is
   awaitable, not iterable, and is refused.
*/
KOS_ELECTOR(yield_from_generic) {
  KOS_SYNC_PC(ctx, insn);
  PyObject *subexpr;
  PyTypeObject *tp;
  KosIterRequest req;
  KosOpResult r;

  (void) value;
  kos_elector_generic_tick(KosOp_SLOT(insn));

  subexpr = KosContext_StackPopRef(ctx);
  if (unlikely(! subexpr))
    RESULT_RAISE();

  if (yield_from_check_coro(subexpr)) {
    Py_DECREF(subexpr);
    PyErr_SetString(PyExc_TypeError,
                    "coroutine object is not async iterable");
    RESULT_RAISE();
  }

  kos_iter_request_set_next(&req, subexpr);
  if (req.kind != KOS_IREQ_KIND_NONE)
    RESUME_HOP(yf_drive_of(subexpr), ctx, subexpr, NULL);

  if (PyCallable_Check(subexpr)) {
    r = KosContext_Call(ctx, subexpr, NULL, 0, NULL, 0, &yf_acquired_kind,
                        NULL);
    Py_DECREF(subexpr);
    RESULT_ENTRY(ctx, r, &yf_acquired_kind, NULL);
  }

  tp = Py_TYPE(subexpr);
  if (! tp->tp_iter && ! PySequence_Check(subexpr)
      && ! (tp->tp_as_async && tp->tp_as_async->am_aiter)) {
    PyErr_Format(PyExc_TypeError,
                 "yield from requires an iterable or async iterable; "
                 "got '%.50s' object",
                 tp->tp_name);
    Py_DECREF(subexpr);
    RESULT_RAISE();
  }

  r = KosContext_IterResume(ctx, subexpr, &yf_acquired_kind, NULL);
  Py_DECREF(subexpr);
  RESULT_ENTRY(ctx, r, &yf_acquired_kind, NULL);
}


/* YIELD_FROM over a python generator, elected: the operand is the
   delegate and its drive the send slot's. */
KOS_ELECTOR(yield_from_gen) {
  KosSegment **bl = KosContext_BLOCK(ctx);
  PyObject *const *top = kos_stack_tail_ptr_fast(*bl, 1);
  PyObject *delegate;

  if (unlikely(! top))
    RESULT_RAISE_AT(ctx, insn);
  if (unlikely(Py_TYPE(top[0]) != &PyGen_Type))
    TAILCALL(el_miss, ctx, insn, value);

  KOS_SYNC_PC(ctx, insn);
  delegate = KosContext_StackPopRef(ctx);
  if (unlikely(! delegate))
    RESULT_RAISE();
  RESUME_HOP(&yf_drive_send_kind, ctx, delegate, NULL);
}


/* YIELD_FROM over an iterator stepped with no request, elected: the
   operand is the delegate and its drive the one its type elects. */
KOS_ELECTOR(yield_from_in_hand) {
  KosSegment **bl = KosContext_BLOCK(ctx);
  PyObject *const *top = kos_stack_tail_ptr_fast(*bl, 1);
  const KosResumeKind *drive;
  PyObject *delegate;

  if (unlikely(! top))
    RESULT_RAISE_AT(ctx, insn);
  drive = yf_drive_of(top[0]);
  if (unlikely(drive == &yf_drive_kind))
    TAILCALL(el_miss, ctx, insn, value);

  KOS_SYNC_PC(ctx, insn);
  delegate = KosContext_StackPopRef(ctx);
  if (unlikely(! delegate))
    RESULT_RAISE();
  RESUME_HOP(drive, ctx, delegate, NULL);
}


/**
   Elect a YIELD_FROM site on its operand, then run the elected body
   for this execution.
*/
KOS_ELECTOR(yield_from_elect) {
  KosSegment **bl = KosContext_BLOCK(ctx);
  PyObject *const *top = kos_stack_tail_ptr_fast(*bl, 1);
  KosThreadFn fn = el_yield_from_generic;

  if (unlikely(! top))
    RESULT_RAISE_AT(ctx, insn);

  if (Py_TYPE(top[0]) == &PyGen_Type)
    fn = el_yield_from_gen;
  else if (yf_drive_of(top[0]) != &yf_drive_kind)
    fn = el_yield_from_in_hand;

  kos_elector_elect(KosOp_SLOT(insn), fn);
  TAILCALL(fn, ctx, insn, value);
}


/**
  YIELD_FROM: delegate to a sub-iterator or sub-generator. Runs once
  per delegation: TOS is the yield-from expression. Prologue only:
  tail-call the body the site's elector slot elected; an empty slot or
  an ungated site takes the electing function. The body takes the
  operand's iterator as the delegate and hops into its drive with
  NULL, a plain next, as the first step. Every later delivery to this
  frame while the delegation is in flight runs the phase the
  suspension set, never this handler: the pc stays past the
  instruction, and the end of the delegation threads on from there.
  One cache slot: KOS_CACHE_ELECTOR.
*/
KOS_OP_HANDLER(YIELD_FROM) {
  KosCacheSlot *slot = KosOp_SLOT(insn);

  if (likely(slot && slot->kind == KOS_CACHE_ELECTOR))
    TAILCALL(slot->u.elector.fn, ctx, insn, NULL);
  TAILCALL(el_yield_from_elect, ctx, insn, NULL);
}


// The end.
