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
   koskari/lib/eval.c

   Evaluator core implementation: delimited multi-shot continuations,
   dynamic wind/unwind, and flattened async execution.

   This version uses the DynNode chain infrastructure from dynchain.h
   for unified dynamic extent tracking.

   Invariants:

   1. Context ownership: A KosContext is a Python object held by
      reference; every holder (coroutine, async generator, transform,
      iteration adapter) keeps its own reference and the last one to
      let go deallocates it. See the ownership notes in eval.h.

   2. Chain ownership: The dynamic chain is owned by the context.
      On continuation capture, chains are cloned for multi-shot semantics.

   3. Suspension: When the VM suspends (AWAIT), the context's py_await_iter
      holds the iterator. Resumption injects the result onto the stack.

   4. Multi-shot: Continuations clone all state on invocation, allowing
      multiple independent resumptions.

   5. In-loop flattening: Koskari-to-Koskari CALL and async gen stepping
      run in the same koskari_eval loop. When the current frame has a
      parent, YIELD and RETURN detach and push value onto the parent
      (no boundary event); only the top-level frame produces KOS_RES_*
      on yield/return/raise/await.

   6. Cross-context continuation invocation (segmented transfer): when a
      KoskariContinuationApply exception targets a different eval context
      (foreign token), process_raise intercepts it via
      handle_continuation_apply.  The exception is cleared and a
      cc-unwind goal is pushed: it leaves every extent in the current
      context down to its root (running their exits with no active
      exception) and then delivers the exception as a boundary raise.
      The eval loop exits with KOS_RES_RAISE, propagating the exception
      upward through the Python async call chain to the owning eval
      context.

   :author: Christopher O'Brien <obriencj@preoccupied.net>
   :license: GNU General Public License v3
*/


#include "lib.h"
#include "xfer_goal.h"
#include "hints.h"
#include "debug.h"
#include "operator.h"
#include "tracing.h"
#include "matcher.h"

#include <stdint.h>
#include <frameobject.h>
#include <time.h>


/* Module-level string constants for await/send/throw/close.  Initialized
   in koskari_eval_init, cleared in koskari_eval_clear. */
static PyObject *str_aclose = NULL;
static PyObject *str_asend = NULL;
static PyObject *str_athrow = NULL;
static PyObject *str_close = NULL;
static PyObject *str_send = NULL;
static PyObject *str_throw = NULL;
static PyObject *str_enter = NULL;
static PyObject *str_exit = NULL;
static PyObject *str_aenter = NULL;
static PyObject *str_aexit = NULL;
static PyObject *str_name = NULL;
static PyObject *str_package = NULL;
static PyObject *str_spec = NULL;
static PyObject *str_path = NULL;
static PyObject *str_empty = NULL;   /* "" : the name of a dots-only import */
static PyObject *str_asyncio_future_blocking = NULL;

/* KoskariContinuationApply payload attributes (see cont.c raise sites) */
static PyObject *str_args = NULL;
static PyObject *str_continuation = NULL;
static PyObject *str_target = NULL;

/* The keys of a frame's trace data (see frame_trace_entry) */
static PyObject *str_rec_name = NULL;
static PyObject *str_rec_filename = NULL;
static PyObject *str_rec_line = NULL;
static PyObject *str_rec_col = NULL;
static PyObject *str_rec_pc = NULL;
static PyObject *str_rec_crossed = NULL;
static PyObject *str_rec_frame = NULL;

/* A synthesized Python frame object's globals (see
   trace_frame_take) */
static PyObject *str_koskari_trace = NULL;
static PyObject *str_koskari_native = NULL;

/* The key a code object's extras holds its traceback code object
   under (see trace_code) */
static PyObject *str_trace_code = NULL;

/* The key a code object's extras holds its pooled frame objects
   under (see trace_frame_take) */
static PyObject *str_trace_frames = NULL;

/* The most frame objects one code object keeps for its traceback
   entries */
#define KOS_TRACE_FRAME_POOL 64


/*
  Sentinel fromlist for the import opcodes (see kos_import_module).
  Passing ("*",) as fromlist to PyImport_ImportModuleLevelObject causes it
  to return the deepest (leaf) submodule rather than the topmost package,
  matching importlib.import_module semantics.  Initialized in
  koskari_eval_init.
*/
static PyObject *_import_fromlist = NULL;


/* === Static forward declarations === */

static void inject_eval_frame_traceback(
    KosContext *ctx,
    PyObject **exc_type,
    PyObject **exc_val,
    PyObject **exc_tb);

static void kos_eval_mark_context_dead(KosContext *ctx);

static KosOpResult process_raise(KosContext *ctx);

static KosOpResult eval_event_raise(KosContext *ctx);

static KosOpResult apply_kos_op_result(KosContext *ctx, KosOpResult res);

static KosOpResult kos_eval_walk_outcome(KosContext *ctx, KosOpResult r);

static KosOpResult eval_parent_return_deliver(KosContext *ctx, PyObject *val);

static inline int kos_return_parent_is_plain(KosDynNode *parent);

static KosOpResult eval_event_yield(
    KosContext *ctx,
    KosDynGen *gen,
    PyObject *val);

static KosOpResult eval_goal_yielded(KosContext *ctx, PyObject *val);

static KosOpResult eval_event_await(KosContext *ctx, PyObject *val);

static KosOpResult eval_event_return_unwind(KosContext *ctx, PyObject *val);

static KosOpResult eval_event_return_at_frame(KosContext *ctx, PyObject *val);

static KosOpResult eval_event_return(KosContext *ctx, PyObject *val);

static KosOpResult kos_eval_post_opcode_control_returned_after_hook(
        KosContext *ctx);



#include "eval/eval_chain.c"
#include "eval/eval_drive.c"
#include "eval/eval_await.c"
#include "eval/eval_call.c"
#include "eval/eval_iter.c"
#include "eval/eval_obj.c"


int KosEval_IsFuture(PyObject *val) {
  return kos_isfuture(val);
}
#include "eval/eval_cache.c"
#include "eval/eval_match.c"


/* === KosIter provider step drive === */


/**
   One step of a provider through its suite, for every site that
   steps one in the evaluator: the next request, the for-each step,
   the native frame's request and yield-from. A StopIteration ending
   the step is the provider's exhaustion, reported as such with its
   payload; the provider is not finished here. The consumer that takes
   the end owns the finish, the same owner that finishes a step whose
   end arrived through the chain. send_val is borrowed (protocol
   send); *out receives a new reference on VALUE/EXHAUSTED.
*/
KosIterStepResult kos_iter_step_provider(
    KosContext *ctx,
    PyObject *iter,
    KosIterSlots *islots,
    PyObject *send_val,
    PyObject **out) {

  KosIterStepResult r = islots->ki_step(ctx, iter, send_val, out);

  if (r != KOS_ITER_ERROR)
    return r;

  /* A StopIteration ending a provider step is that provider's
     exhaustion -- builtins.map truncation parity for a mapped
     function's StopIteration included -- and its value is the end's
     payload. */
  if (PyErr_ExceptionMatches(PyExc_StopIteration)) {
    PyObject *payload = NULL;

    if (PyGen_FetchStopIterationValue(&payload) < 0)
      return KOS_ITER_ERROR;
    *out = payload;
    return KOS_ITER_EXHAUSTED;
  }
  return KOS_ITER_ERROR;
}


KosIterStepResult kos_iter_throw_provider(
    KosContext *ctx,
    PyObject *iter,
    KosIterSlots *islots,
    PyObject *throw_typ,
    PyObject *throw_exc,
    PyObject **out) {

  KosIterStepResult r = islots->ki_throw(ctx, iter, throw_typ, throw_exc,
                                         out);

  if (r != KOS_ITER_ERROR)
    return r;

  /* as for a step: a StopIteration ending the throw is the provider's
     exhaustion, its value the end's payload */
  if (PyErr_ExceptionMatches(PyExc_StopIteration)) {
    PyObject *payload = NULL;

    if (PyGen_FetchStopIterationValue(&payload) < 0)
      return KOS_ITER_ERROR;
    *out = payload;
    return KOS_ITER_EXHAUSTED;
  }
  return KOS_ITER_ERROR;
}


/* Whether the live frame carries a resume: the receiver of a
   producer's element or end. */
static inline int iter_frame_has_resume(KosContext *ctx) {
  KosDynFrame *frame = KosContext_FRAME(ctx);

  return frame && KosDynFrame_RESUME_KIND(frame) != NULL;
}


/**
   Hand an element, or the end of the iteration, to the resume the
   live frame carries. The resume's own record of what it stepped is
   the resume's to finish. An end arrives as the protocol states it,
   NULL with StopIteration carrying the producer's return value. The
   answer is RESUME with the kind left on the frame: the event's
   thread function tails into kos_eval_resume_live, which clears the
   resume and enters it by tail call, staging first for a kind that
   settles its delivery. Never a call into the resume from here: a
   resume threads the consumer on and does not return while the loop
   runs, so a call would nest a C frame per element. value is
   consumed.
*/
static KosOpResult iter_deliver_to_resume(
    KosContext *ctx,
    PyObject *value,
    int exhausted) {

  if (exhausted) {
    kos_raise_stop_iteration(value);
    value = NULL;
  }
  return EVAL_RESUME(value);
}


/**
   Revive from AWAIT: push the await result, or deliver a throw. The
   result is PY_RESUME_INJECT when a driver stored one (coroutine_throw_pair
   after its throw into the awaitable returned), else send_val. Completes a
   pending WITH exit when applicable.

   A throw with py_await_iter set comes from a stepper's throw into a
   mid-work await (stepper_drive); the coroutine wrapper forwards its own
   throws before entering the eval. The throw is forwarded to the stored
   iterator, held across the call, under the drive's active context. A
   return completes the await like a normal resume; a yield re-suspends
   with EVAL_AWAIT; a failure clears the iterator and raises at the await.
   With no iterator stored, the throw raises at the await.

   :return: EVAL_NORMAL, EVAL_AWAIT (with re-suspend value), or EVAL_RAISE
*/
static KosOpResult revive_await(
        KosContext *ctx,
        PyObject *send_val,
        PyObject *throw_typ,
        PyObject *throw_exc,
        KosObligation *out_return) {

  if (throw_exc != NULL) {
    PyObject *typ_eff = throw_typ ? throw_typ
        : (PyObject *) Py_TYPE(throw_exc);

    SAYF("[await] revive_await throw typ=%p exc=%p\n",
         (void *) throw_typ, (void *) throw_exc);

    if (! KosContext_PythonAwaitIter(ctx)) {
      PyErr_SetObject(typ_eff, throw_exc);
      return EVAL_RAISE();
    }
    {
      PyObject *typ = typ_eff;
      PyObject *val = throw_exc;
      PyObject *tb = Py_None;
      PyObject *res = NULL;
      PyObject *await_iter = KosContext_PythonAwaitIter(ctx);
      PySendResult step;
      Py_INCREF(typ);
      Py_INCREF(val);
      Py_INCREF(tb);
      PyErr_NormalizeException(&typ, &val, &tb);
      /* the iterator is held across the throw, which can run user code */
      Py_INCREF(await_iter);
      step = kos_iter_throw(await_iter, val, &res);
      Py_DECREF(await_iter);
      Py_DECREF(typ);
      Py_DECREF(val);
      Py_XDECREF(tb);
      if (step == PYGEN_NEXT)
        return EVAL_AWAIT(res);
      if (step == PYGEN_RETURN) {
        PyObject *await_result = res;
        KosContext_PythonAwaitClearIter(ctx);
        KosContext_PythonResumeSet(ctx, await_result);
        PyErr_Clear();
        /* Fall through: push inject like a normal successful resume */
      }
      else {
        KosContext_PythonAwaitClearIter(ctx);
        return EVAL_RAISE();
      }
    }
  }
  PyObject *to_push = NULL;
  /* Take transfers the stored inject's reference to us (owned == 1);
     the send_val fallback is borrowed from the caller. */
  int owned = KosContext_PythonResumeTake(ctx, &to_push);
  if (to_push == NULL && send_val != NULL) {
    to_push = send_val;
  }
  if (to_push != NULL && KosContext_FRAME(ctx)) {
    if (KosDynFrame_RESUME_KIND(KosContext_FRAME(ctx))) {
      /* the frame is waiting on a resume: the awaited value is its
         delivery, staged for the entry's delivery step. A for-each
         step's awaited element arrives this way, and the step resume
         finishes the region's request. A revive runs ahead of the
         trampoline, so the resume cannot run from here. */
      if (! owned)
        Py_INCREF(to_push);
      KosContext_StageDelivery(ctx, to_push);
      owned = 0;
    } else if (KosContext_StackPushRef(ctx, to_push) < 0) {
      if (owned)
        Py_DECREF(to_push);
      return EVAL_RAISE();
    }
  }
  if (owned)
    Py_DECREF(to_push);
  {
    /* the awaited value may complete a node's pending leave; a return
       stored on that node is handed back for the entry phase to resume */
    KosOpResult sr = kos_dyn_return_into_top(ctx, out_return);
    if (sr.kind != KOS_RES_NORMAL)
      return sr;
  }
  return EVAL_NORMAL();
}


/**
   Revive from YIELD: pop install placeholder (Py_None from kos_dyn_gen_install),
   then push send_val or set throw_exc. When send_val is NULL (e.g. __anext__),
   push Py_None per async gen protocol. Caller must have called
   kos_dyn_gen_install before koskari_eval (e.g. KosPyAsyncGen drivers, tests).
*/
static KosEvalMode revive_yield(
    KosContext *ctx,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc) {

  PyObject *to_push;

  SAYF("[gen] revive_yield ENTER suspend=%d send_val=%p "
       "throw_typ=%p throw_exc=%p dyn_top=%p frame_top=%p\n",
       KosContext_SuspensionEvent(ctx),
       (void *) send_val, (void *) throw_typ, (void *) throw_exc,
       (void *) KosContext_DYN_TOP(ctx),
       (void *) KosContext_FRAME(ctx));

  /* A frame waiting on a resume (a yield-from delegation in flight)
     took no placeholder at install and takes its delivery through the
     pending slot. A throw, an instance from every entry, goes to the
     resume the same way when its kind takes one: the throw kind
     throws it into the delegate, and closes the delegate with a
     GeneratorExit, from a close with a caller and from one with none
     alike. Any other frame gets it raised at the yield
     (KosContext_ThrowAtYield). */
  if (KosContext_FRAME(ctx)
      && KosDynFrame_RESUME_KIND(KosContext_FRAME(ctx))) {
    if (throw_exc != NULL) {
      return KosContext_ThrowAtYield(ctx, Py_NewRef(throw_exc))
          ? KOS_MODE_NORMAL : KOS_MODE_EXCEPTION;
    }
    to_push = (send_val != NULL) ? send_val : Py_None;
    Py_INCREF(to_push);
    KosContext_StageDelivery(ctx, to_push);
    return KOS_MODE_NORMAL;
  }
  if (throw_exc != NULL) {
    if (KosContext_FRAME(ctx))
      Py_XDECREF(KosContext_StackPopRef(ctx));
    (void) KosContext_ThrowAtYield(ctx, Py_NewRef(throw_exc));
    return KOS_MODE_EXCEPTION;
  }
  if (KosContext_FRAME(ctx)) {
    /* pop_ref hands back an owned reference: releasing it here is
       what pays off the placeholder push -- a drive that staged the
       sent value ahead of us leaves that value on top, and dropping
       the reference silently leaked one per send. */
    Py_XDECREF(KosContext_StackPopRef(ctx));
    to_push = (send_val != NULL) ? send_val : Py_None;
    if (KosContext_StackPushRef(ctx, to_push) < 0)
      return KOS_MODE_EXCEPTION;
  }
  SAYF("[gen] revive_yield DONE frame_top=%p dyn_top=%p\n",
       (void *) KosContext_FRAME(ctx),
       (void *) KosContext_DYN_TOP(ctx));
  return KOS_MODE_NORMAL;
}


/**
   Store the values of a frame's trace data that differ from one
   traceback entry to the next: line, col, pc, crossed and frame (the
   node id). name and filename belong to the code object and are
   stored once (frame_trace_entry).

   A pooled frame object's trace data is rewritten for every entry it
   serves, and a function is mostly crossed at the same few call
   sites, so the pc is often the one already stored. The line and col
   follow from the pc within one code object, which a pool never
   leaves, so an equal pc skips all three stores and their ints. The
   pc is stored after the line and col, so a stored pc vouches for
   both.

   0, or -1 with an error set.
*/
static int frame_trace_entry_store(
    PyObject *entry,
    KosDynFrame *frame,
    uint16_t line,
    uint16_t col,
    uint32_t pc,
    int crossed) {

  PyObject *had = PyDict_GetItemWithError(entry, str_rec_pc);
  PyObject *line_o = NULL, *col_o = NULL, *pc_o = NULL;
  PyObject *id_o;
  int res = -1;

  if (! had && PyErr_Occurred())
    return -1;

  if (! had || ! PyLong_CheckExact(had)
      || PyLong_AsUnsignedLong(had) != (unsigned long) pc) {

    /* a value that is no unsigned long compares unequal */
    if (PyErr_Occurred())
      PyErr_Clear();

    line_o = PyLong_FromUnsignedLong((unsigned long) line);
    col_o = PyLong_FromUnsignedLong((unsigned long) col);
    pc_o = PyLong_FromUnsignedLong((unsigned long) pc);
    if (! line_o || ! col_o || ! pc_o
        || PyDict_SetItem(entry, str_rec_line, line_o) < 0
        || PyDict_SetItem(entry, str_rec_col, col_o) < 0
        || PyDict_SetItem(entry, str_rec_pc, pc_o) < 0)
      goto done;
  }

  id_o = PyLong_FromUnsignedLong(
      (unsigned long) kos_dynnode_id((KosDynNode *) frame));
  if (id_o
      && PyDict_SetItem(entry, str_rec_crossed,
                        crossed ? Py_True : Py_False) == 0
      && PyDict_SetItem(entry, str_rec_frame, id_o) == 0)
    res = 0;
  Py_XDECREF(id_o);

 done:
  Py_XDECREF(line_o);
  Py_XDECREF(col_o);
  Py_XDECREF(pc_o);
  return res;
}


/**
   The trace data for one frame, carried by its synthesized Python
   frame object as __koskari_trace__: name, filename, line, col, pc,
   crossed and frame (the node id). crossed marks a frame the raise
   walk crossed (and popped), as opposed to one still live when the
   exception left the context.
*/
static PyObject *frame_trace_entry(
    KosDynFrame *frame,
    PyObject *name,
    PyObject *filename,
    uint16_t line,
    uint16_t col,
    uint32_t pc,
    int crossed) {

  PyObject *entry = PyDict_NewPresized(7);

  if (! entry)
    return NULL;

  if (PyDict_SetItem(entry, str_rec_name, name) < 0
      || PyDict_SetItem(entry, str_rec_filename, filename) < 0
      || frame_trace_entry_store(entry, frame, line, col, pc,
                                 crossed) < 0)
    Py_CLEAR(entry);

  return entry;
}


/**
   1 when the traceback's most recent entry is frame's: a synthesized
   Python frame object whose __koskari_trace__ carries frame's id. A
   handler in a frame adds that frame when it catches the exception,
   and a re-raise out of the handler with nothing added in between
   crosses the same frame again; the crossing then adds nothing. A
   frame crossed again after other entries were added, Koskari or
   Python, is a second crossing, which CPython lists too, so only the
   most recent entry is compared. Node ids are fresh per reuse, so a
   stale entry cannot match.
*/
static int traceback_ends_with_frame(PyObject *tb, KosDynFrame *frame) {

  PyFrameObject *pyframe;
  PyObject *globals;
  PyObject *entry = NULL;
  PyObject *id_o = NULL;
  int found = 0;

  if (! tb || ! PyTraceBack_Check(tb))
    return 0;
  pyframe = ((PyTracebackObject *) tb)->tb_frame;
  if (! pyframe)
    return 0;

  globals = PyFrame_GetGlobals(pyframe);
  if (globals && PyDict_Check(globals))
    entry = PyDict_GetItemWithError(globals, str_koskari_trace);
  if (entry && PyDict_Check(entry))
    id_o = PyDict_GetItemWithError(entry, str_rec_frame);
  if (id_o && PyLong_CheckExact(id_o)) {
    unsigned long id = PyLong_AsUnsignedLong(id_o);

    found = id == (unsigned long) kos_dynnode_id((KosDynNode *) frame);
  }
  Py_XDECREF(globals);
  if (PyErr_Occurred())
    PyErr_Clear();
  return found;
}


/**
   The Python code object that code's traceback entries share: an
   empty one naming the file and the function, built on the first
   entry and kept in code's extras. Building one costs more than the
   rest of an entry together, and a raise adds an entry for every
   frame it crosses. The code object names no line of its own; each
   entry carries its line (see trace_frame). Borrowed, or NULL with no
   error set.
*/
static PyCodeObject *trace_code(KosCode *code, PyObject *filename) {

  PyObject *extras = KosCode_EXTRAS(code);
  PyObject *name = KosCode_NAME(code);
  PyObject *found;
  PyCodeObject *made;
  const char *filename_s, *name_s;
  uint16_t line = 0, col = 0;

  if (! extras || ! PyDict_Check(extras))
    return NULL;

  found = PyDict_GetItemWithError(extras, str_trace_code);
  if (found && PyCode_Check(found))
    return (PyCodeObject *) found;

  filename_s = PyUnicode_AsUTF8(filename);
  name_s = (name && PyUnicode_Check(name))
      ? PyUnicode_AsUTF8(name) : "<module>";
  kos_loc_lookup((PyObject *) code, 0, &line, &col);

  made = (filename_s && name_s)
      ? kos_trace_code_new(filename_s, name_s, (int) line) : NULL;
  if (! made
      || PyDict_SetItem(extras, str_trace_code, (PyObject *) made) < 0) {
    PyErr_Clear();
    Py_XDECREF(made);
    return NULL;
  }

  /* extras holds it */
  Py_DECREF(made);
  return made;
}


/**
   The trace data of a pooled frame object that nothing else holds,
   or NULL when the frame object is held or is not as the pool made
   it. The pool's reference is then the only one to the frame object;
   the frame object's own two are the only ones to its globals, which
   serve as its locals; and the globals hold the trace data alone
   beside __name__. A traceback, a handler's variable, a debugger or
   an assignment into the frame object's namespace each break one of
   these. Borrowed, with no error set.
*/
static PyObject *pooled_frame_entry(PyObject *item) {

  PyObject *globals;
  PyObject *entry = NULL;

  if (! PyFrame_Check(item) || Py_REFCNT(item) != 1)
    return NULL;

  /* the frame object's two references and this one */
  globals = PyFrame_GetGlobals((PyFrameObject *) item);
  if (globals && PyDict_CheckExact(globals) && Py_REFCNT(globals) == 3
      && PyDict_GET_SIZE(globals) == 2)
    entry = PyDict_GetItemWithError(globals, str_koskari_trace);
  Py_XDECREF(globals);

  if (entry && PyDict_CheckExact(entry) && Py_REFCNT(entry) == 1
      && PyDict_GET_SIZE(entry) == 7)
    return entry;

  if (PyErr_Occurred())
    PyErr_Clear();
  return NULL;
}


/**
   Move the pool's front frame object to its back. The front is the
   least recently issued, so a frame object issued or found held goes
   behind every other.
*/
static void trace_pool_rotate(PyObject *pool) {

  PyObject **items = ((PyListObject *) pool)->ob_item;
  Py_ssize_t count = PyList_GET_SIZE(pool);
  PyObject *front = items[0];

  memmove(items, items + 1, (size_t) (count - 1) * sizeof(PyObject *));
  items[count - 1] = front;
}


/**
   Keep a newly built frame object in code's pool, whose front, if
   any, was found held. Below the cap the held front moves to the back
   and the new frame object follows it; at the cap the held front
   leaves the pool, to live and die with its holder. A failure leaves
   the frame object unpooled and no error set.
*/
static void trace_pool_keep(
    PyObject *extras,
    PyObject *pool,
    PyFrameObject *pyframe) {

  if (! pool) {
    pool = PyList_New(0);
    if (! pool || PyDict_SetItem(extras, str_trace_frames, pool) < 0) {
      PyErr_Clear();
      Py_XDECREF(pool);
      return;
    }

    /* extras holds it */
    Py_DECREF(pool);
  }

  if (PyList_GET_SIZE(pool) >= KOS_TRACE_FRAME_POOL) {
    Py_ssize_t last = PyList_GET_SIZE(pool) - 1;
    PyObject *held;

    /* the list is complete before the held frame object is released,
       which may run a finalizer */
    trace_pool_rotate(pool);
    held = PyList_GET_ITEM(pool, last);
    PyList_SET_ITEM(pool, last, Py_NewRef((PyObject *) pyframe));
    Py_DECREF(held);
    return;
  }

  if (PyList_GET_SIZE(pool))
    trace_pool_rotate(pool);
  if (PyList_Append(pool, (PyObject *) pyframe) < 0)
    PyErr_Clear();
}


/**
   The Python frame object for a traceback entry of frame, its
   globals carrying the frame's trace data as __koskari_trace__.
   Building one, with its globals and trace data, is most of an
   entry's cost, and a raise adds an entry for every frame it
   crosses, so code keeps the ones it has built in its extras, in the
   order issued. The least recently issued is taken again when
   nothing else holds it (pooled_frame_entry), with the trace data
   rewritten in place; otherwise a new one is built and joins the
   pool. A frame object whose traceback died is back to the pool's
   one reference, so a release is never reported to the pool. New
   reference, or NULL with no error set.
*/
static PyFrameObject *trace_frame_take(
    KosDynFrame *frame,
    KosCode *code,
    PyObject *filename,
    uint16_t line,
    uint16_t col,
    uint32_t pc,
    int crossed) {

  PyObject *extras = KosCode_EXTRAS(code);
  PyObject *pool;
  PyObject *name, *entry, *globals;
  PyCodeObject *pycode;
  PyFrameObject *pyframe;

  if (! extras || ! PyDict_Check(extras))
    return NULL;

  pool = PyDict_GetItemWithError(extras, str_trace_frames);
  if (pool && ! PyList_CheckExact(pool))
    pool = NULL;

  if (pool && PyList_GET_SIZE(pool)) {
    PyObject *front = PyList_GET_ITEM(pool, 0);

    entry = pooled_frame_entry(front);
    if (entry) {
      /* held from here on, so a raise from a finalizer that an
         allocation below runs finds it taken */
      Py_INCREF(front);
      trace_pool_rotate(pool);
      if (frame_trace_entry_store(entry, frame, line, col, pc,
                                  crossed) < 0) {
        PyErr_Clear();
        Py_DECREF(front);
        return NULL;
      }
      return (PyFrameObject *) front;
    }
  }
  if (PyErr_Occurred())
    PyErr_Clear();

  pycode = trace_code(code, filename);
  if (! pycode)
    return NULL;

  name = KosCode_NAME(code);
  if (! name || ! PyUnicode_Check(name))
    name = Py_None;
  entry = frame_trace_entry(frame, name, filename, line, col, pc,
                            crossed);
  globals = entry ? PyDict_New() : NULL;
  if (! globals
      || PyDict_SetItem(globals, str_name, str_koskari_native) < 0
      || PyDict_SetItem(globals, str_koskari_trace, entry) < 0) {
    Py_XDECREF(globals);
    Py_XDECREF(entry);
    PyErr_Clear();
    return NULL;
  }
  Py_DECREF(entry);

  pyframe = kos_trace_frame_new(PyThreadState_Get(), pycode, globals);
  Py_DECREF(globals);
  if (! pyframe) {
    PyErr_Clear();
    return NULL;
  }

  trace_pool_keep(extras, pool, pyframe);
  return pyframe;
}


/**
   Add a traceback entry for frame to the exception in hand, as
   CPython adds one for each Python frame a raise leaves: a Python
   frame object over the code object's shared Python code object,
   whose globals carry the frame's trace data as __koskari_trace__
   (trace_frame_take), and a traceback object for it at the line the
   frame was executing. The traceback object is built here, as
   PyTraceBack_Here builds one, because that function reads the line
   from the code object's location table on every entry, and the
   shared code object's table names none. Each entry goes in ahead of
   the ones before, so with frames added innermost first the printed
   order is the outermost frame first. A frame with no file (the
   code-less root of a demand drive) adds nothing, nor does the frame
   the most recent entry already shows (traceback_ends_with_frame).
   The value's __traceback__ is kept equal to the extended traceback.

   Called with the exception in hand (kos_raised_take) and no error
   set; a failure to build the entry leaves the exception as it was.

   The technique is the one Cython's __Pyx_AddTraceback uses for its
   own frames; the code is Koskari's.
*/
static void trace_frame(
    KosDynFrame *frame,
    int crossed,
    PyObject **exc_val,
    PyObject **exc_tb) {

  KosCode *code = KosDynFrame_CODE(frame);
  PyObject *filename;
  uint16_t line = 0, col = 0;
  uint32_t pc;
  PyFrameObject *pyframe;
  PyTracebackObject *made;
  PyObject *tb;

  if (! code)
    return;
  filename = KosCode_FILENAME(code);
  if (! filename || ! PyUnicode_Check(filename))
    return;

  /* not held past these two tests: the entry is built next, which
     can run a finalizer, and kos_raised_extend reads it again */
  tb = kos_raised_traceback(*exc_val, *exc_tb);
  if (tb && ! PyTraceBack_Check(tb))
    return;
  if (traceback_ends_with_frame(tb, frame))
    return;

  pc = kos_insn_pc(KosDynFrame_ACTING_PC(frame));
  kos_loc_lookup((PyObject *) code, pc, &line, &col);

  pyframe = trace_frame_take(frame, code, filename, line, col, pc,
                             crossed);
  if (! pyframe)
    return;

  made = PyObject_GC_New(PyTracebackObject, &PyTraceBack_Type);
  if (! made) {
    PyErr_Clear();
    Py_DECREF(pyframe);
    return;
  }

  /* The frame object's reference moves into the entry, and so does
     the one to the traceback so far (kos_raised_extend), which also
     makes the entry the value's __traceback__. Instruction 0 has no
     location in the shared code object's table, which is what sends
     the traceback tooling to tb_lineno. */
  made->tb_frame = pyframe;
  made->tb_lasti = 0;
  made->tb_lineno = (int) line;
  kos_raised_extend(*exc_val, exc_tb, made);
  PyObject_GC_Track(made);
}


/**
   Add the frame the raise walk is crossing to the in-flight
   exception's traceback before the walk pops it. PyErr is preserved
   across the call; failures are swallowed (trace decoration is
   best-effort). See eval.h.
*/
void kos_eval_note_crossed_frame(KosContext *ctx) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;

  if (! ctx || ! KosContext_FRAME(ctx) || ! PyErr_Occurred())
    return;

  KosContext_FlushLiveRegsToFrame(ctx);

  /* An entry is built with no error set: its lookups and allocations
     report through the error indicator and clear what they find
     there. So the exception is taken out and put back, which on 3.12
     and later is one exchange each way: the thread state holds the
     instance alone, normalized, and the entry goes onto it in place,
     with no triple to fetch, normalize and restore around it. */
  kos_raised_take(&typ, &val, &tb);
  kos_raised_normalize(&typ, &val, &tb);

  if (val && PyExceptionInstance_Check(val))
    trace_frame(KosContext_FRAME(ctx), 1, &val, &tb);

  kos_raised_put(typ, val, tb);
}


/**
   The exception is leaving the context: add a traceback entry for
   every frame still live on its chain, innermost first, after the
   entries the raise walk added as it crossed frames.
*/
static void inject_eval_frame_traceback(
    KosContext *ctx,
    PyObject **exc_type,
    PyObject **exc_val,
    PyObject **exc_tb) {

  if (! ctx || ! exc_type || ! exc_val || ! *exc_val) {
    return;
  }

  if (KoskariContinuationApply && *exc_type
      && PyObject_IsSubclass(*exc_type, KoskariContinuationApply)) {
    return;
  }

  // I cannot tell you how long this took to debug...
  kos_raised_normalize(exc_type, exc_val, exc_tb);

  if (! PyExceptionInstance_Check(*exc_val))
    return;

  for (KosDynNode *node = KosContext_DYN_TOP(ctx); node;
       node = KosDynNode_PARENT(node)) {
    if (KosDynNode_IS_FRAME(node))
      trace_frame((KosDynFrame *) node, 0, exc_val, exc_tb);
  }
}


static void kos_eval_mark_context_dead(KosContext *ctx) {

  KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
  KosContext_FLAGS(ctx) |= KOS_CTX_DEAD;
}


/**
   Inject traceback into the current PyErr in-place, leave PyErr set, and
   mark the context dead.  Call only when PyErr is set.  Flushes live
   pc/acting_pc onto the top frame first so traceback sees the current
   instruction.

   An exact GeneratorExit is not decorated. It is the close protocol's
   signal: every close drive throws one in and clears whatever comes
   back, so the synthesized Python frame object and its traceback entry
   would be built for an exception discarded on the next line, once per
   abandoned generator. A subclass, or any exception a finally raises in
   its place, is a different type and is decorated as usual.
*/
void kos_eval_prepare_boundary_raise(KosContext *ctx) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;

  KosContext_FlushLiveRegsToFrame(ctx);
  kos_raised_take(&typ, &val, &tb);
  if (typ != PyExc_GeneratorExit)
    inject_eval_frame_traceback(ctx, &typ, &val, &tb);
  kos_raised_put(typ, val, tb);
  kos_eval_mark_context_dead(ctx);
  ctx->terminal = 1;
}


/**
   Intercept a KoskariContinuationApply exception and push the matching
   transfer goal.  PyErr must be set to KoskariContinuationApply on entry.

   Own-token path: the continuation targets this eval context.  Extract the
   continuation and resume value, clear PyErr, and call
   kos_invoke_continuation to push a transfer goal.

   Foreign-token path: the continuation targets a different eval context.
   Fetch and clear PyErr and push a cc-unwind goal that leaves every local
   extent down to the context's root and then delivers the exception as
   a boundary raise, so the eval loop exits with KOS_RES_RAISE and the
   exception propagates upward to the owning context.

   :return: EVAL_REPROLOGUE on success, EVAL_RAISE on error
*/
static KosOpResult handle_continuation_apply(KosContext *ctx) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;
  PyErr_Fetch(&typ, &val, &tb);
  Py_XDECREF(tb);

  if (! val) {
    Py_XDECREF(typ);
    PyErr_SetString(PyExc_RuntimeError,
                    "KoskariContinuationApply: missing exception value");
    return EVAL_RAISE();
  }

  PyObject *exc_target = PyObject_GetAttr(val, str_target);
  if (! exc_target) {
    Py_DECREF(typ);
    Py_DECREF(val);
    return EVAL_RAISE();
  }

  int is_own = (exc_target == (PyObject *) KosContext_TOKEN(ctx));
  Py_DECREF(exc_target);

  if (is_own) {
    PyObject *cont_obj = PyObject_GetAttr(val, str_continuation);
    PyObject *args_obj = NULL;
    KosContinuation *k = NULL;
    PyObject *resume_val = NULL;

    if (! cont_obj)
      goto own_fail;

    args_obj = PyObject_GetAttr(val, str_args);
    if (! args_obj)
      goto own_fail;

    if (KosPyDelimitedContinuation_Check(cont_obj))
      k = KosPyDelimitedContinuation_CAPTURED((KosPyDelimitedContinuation *) cont_obj);
    else if (KosPyContinuation_Check(cont_obj))
      k = KosPyContinuation_CAPTURED((KosPyContinuation *) cont_obj);
    else {
      PyErr_Format(PyExc_TypeError,
                   "KoskariContinuationApply.continuation must be Continuation"
                   " or DelimitedContinuation, got %R", cont_obj);
      goto own_fail;
    }

    if (! PyTuple_Check(args_obj)) {
      PyErr_Format(PyExc_TypeError,
                   "KoskariContinuationApply.args must be tuple, got %R",
                   args_obj);
      goto own_fail;
    }

    if (PyTuple_GET_SIZE(args_obj) > 0) {
      resume_val = PyTuple_GET_ITEM(args_obj, 0);
      Py_INCREF(resume_val);
    } else {
      resume_val = Py_None;
      Py_INCREF(resume_val);
    }

    if (kos_invoke_continuation(ctx, k, resume_val, cont_obj) == 0) {
      Py_DECREF(resume_val);
      Py_DECREF(args_obj);
      Py_DECREF(typ);
      Py_DECREF(val);
      Py_DECREF(cont_obj);
      return EVAL_REPROLOGUE();
    }
    kos_xfer_goal_abandon_all(ctx);
    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_RuntimeError,
                      "KoskariContinuationApply: invoke failed without PyErr");
    Py_DECREF(resume_val);

own_fail:
    Py_XDECREF(args_obj);

    Py_DECREF(typ);
    Py_DECREF(val);
    Py_XDECREF(cont_obj);

    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_RuntimeError,
                      "KoskariContinuationApply: invalid continuation");
    return EVAL_RAISE();
  }

  /* Foreign-token path: leave this context down to its root, then
     deliver the signal as a boundary raise. A generator context's root
     is its GEN, which is the driver boundary; anywhere else the root is
     the empty chain. */
  {
    KosDynNode *seam = KosContext_DYN_TOP(ctx);
    KosXferGoal *goal;

    while (seam && KosDynNode_PARENT(seam))
      seam = KosDynNode_PARENT(seam);
    if (seam && ! KosDynNode_IS_GEN(seam))
      seam = NULL;

    goal = kos_xfer_goal_new(NULL, seam, val, NULL, NULL, 1);
    Py_DECREF(typ);
    Py_DECREF(val);
    if (! goal)
      return EVAL_RAISE();
    kos_xfer_goal_push(ctx, goal);
  }
  return EVAL_REPROLOGUE();
}


/**
   The raise step (the RAISE hub): one unwind of the exception in
   flight. It has two callers. eval_event_raise is the ingress every
   PyErr / KOS_RES_RAISE converges on: post-opcode results
   (apply_kos_op_result), the prologue's pending PyErr
   (kos_eval_prologue), revive-throw (eval_phase_entry
   KOS_MODE_EXCEPTION), a return into a WIND or WITH, and transfer goal
   step
   failures (kos_eval_drain_goal, kos_eval_goal_thread).
   eval_event_await raises its refusal under demand through here. An
   AWAIT answered here is raw, and those two apply it; nothing else
   calls this.  One deliberate non-ingress carve-out lives in
   kos_eval_drain_goal and kos_eval_goal_thread: a foreign cc-unwind's
   boundary raise, a RAISE with ctx->terminal set (signal delivery, not
   a failed transfer; it is already through its event and must not come
   here).

   Ordering contract:
     1. guard        - no PyErr: SystemError + prepare_boundary_raise,
                       EVAL_RAISE
     2. cc test      - PyErr_ExceptionMatches(KoskariContinuationApply),
                       exactly once
     3. nest abandon - kos_xfer_goal_abandon_stepping when a goal is
                       active, for an error and a continuation signal
                       alike: the goals not waiting on a thunk go; a
                       waiting one goes when the walk reaches its node.
                       Only an error is told to a generator's winding
     4. cc dispatch  - continuation signal: handle_continuation_apply
                       (own token: invoke; foreign: cc-unwind goal);
                       REPROLOGUE re-enters the loop with a goal active
     5. try_local    - kos_dyn_unwind_raise walks TRY / FINALLY /
                       WITH / unwind extents; the live frame's resume
                       is first at every level
     6. outcome map  - REPROLOGUE: handler applied, restart prologue.
                       RESUME: the live frame, or one a frame pop
                       revealed, has a resume; the failure goes to it
                       as a NULL delivery.
                       AWAIT: a leave the unwind ran suspended; the
                       awaitable goes back raw for the await event
                       (caller owns tl.val).
                       RAISE: propagate; kos_eval_prepare_boundary_raise
                       already ran inside try_local - never call it again
                       (archive boundary-control-reemit.md invariant 7.4).
                       FATAL: mark context dead, EVAL_FATAL.

   :return: EVAL_REPROLOGUE to continue, EVAL_RESUME(NULL) when the
            live frame's resume takes the failure, EVAL_AWAIT on async
            unwind, EVAL_RAISE to propagate (PyErr set), EVAL_FATAL on
            internal fault, or the applied return's own result
            (EVAL_RETURN at the drive root)
*/
static KosOpResult process_raise(KosContext *ctx) {

  if (! PyErr_Occurred()) {
    PyErr_SetString(PyExc_SystemError,
                    "process_raise: no exception set");
    kos_eval_prepare_boundary_raise(ctx);
    return EVAL_RAISE();
  }

  /* The raise supersedes any staged delivery: the frame it was staged
     for may be popped or replaced by a transfer. Every ingress into
     the raise machinery passes here, so this is the one place the slot
     drops. */
  Py_CLEAR(KosContext_PENDING_VALUE(ctx));

  int is_cc_apply = (KoskariContinuationApply
                     && PyErr_ExceptionMatches(KoskariContinuationApply));

  /* A goal waiting on a thunk lives as long as the thunk: a raise the
     thunk catches leaves it waiting, and the walk below retires it if it
     reaches the node the goal waits on. The goals above the waiters
     were stepping when the raise came, and it ends them, a continuation
     signal included: the transfer it starts voids a waiter whose node
     it unlinks, and would leave a stepping goal linked over nodes it
     freed. An error, not a signal, that ends a generator's winding in
     is raised from the exception its step threw. */
  if (KosContext_GOAL(ctx)) {
    kos_xfer_goal_abandon_stepping(ctx, ! is_cc_apply);

    /* a generator's winding that failed with its frame resting in a
       delegation staged the error as that frame's delivery: there is
       nothing left to unwind */
    if (! PyErr_Occurred())
      return EVAL_REPROLOGUE();
  }

  if (is_cc_apply)
    return handle_continuation_apply(ctx);

  {
    KosOpResult tl = kos_dyn_unwind_raise(ctx);
    switch (tl.kind) {
    case KOS_RES_REPROLOGUE:
      return EVAL_REPROLOGUE();
    case KOS_RES_RESUME:
    case KOS_RES_AWAIT:
      return tl;
    case KOS_RES_FATAL:
      kos_eval_mark_context_dead(ctx);
      return EVAL_FATAL();
    default:
      /* RAISE: PyErr set by kos_eval_prepare_boundary_raise in try_local */
      return EVAL_RAISE();
    }
  }
}


/**
   The prompt tag a RESET, ABORT or SHIFT names by its count: 0
   for the default tag, or 1 for a tag the instruction pops from block;
   Code construction refuses any other count. The default tag is NULL,
   and a popped None names it too. Returns -1 with an exception set, or
   0 with *out_tag a new reference or NULL.
*/
static int pop_prompt_tag(
    KosSegment **block,
    unsigned count,
    PyObject **out_tag) {

  PyObject *tag = NULL;

  if (count) {
    tag = block ? KosStack_PopRef(block) : NULL;
    if (! tag) {
      if (! PyErr_Occurred())
        PyErr_SetString(PyExc_RuntimeError, "prompt tag pop underrun");
      return -1;
    }
    if (tag == Py_None)
      Py_CLEAR(tag);
  }

  *out_tag = tag;
  return 0;
}


/**
   The capture a SHIFT begins, from the running frame down to the
   prompt its tag count names. The tag comes off the stack first, so
   that it is no part of the continuation. Returns the continuation
   object, a new reference, whose template the abort to *out_prompt
   fills, with *out_prompt the prompt it stops at, borrowed; or NULL
   with an exception set.
*/
static PyObject *shift_capture(
    KosContext *ctx,
    unsigned count,
    KosDynPrompt **out_prompt) {

  PyObject *tag;
  PyObject *wrapper;
  KosContinuation *k = NULL;
  int failed;

  if (pop_prompt_tag(KosContext_BLOCK(ctx), count, &tag) < 0)
    return NULL;

  failed = kos_shift_capture(ctx, tag, &k, out_prompt);
  Py_XDECREF(tag);
  if (failed < 0)
    return NULL;

  wrapper = KosPyDelimitedContinuation_New(k);
  if (! wrapper)
    kos_continuation_free(k);
  return wrapper;
}


/**
   Build a function from fspec over parent_ns, for BUILD_FUNCTION.
   defaults and annotations are dicts or NULL, borrowed.

   __module__ is the name of the module the function is built in,
   recorded here as CPython records a function's globals' __name__: the
   root of the namespace chain, when it is a module's namespace, whose
   name is what the module answers as __name__. A function built over a
   bare namespace has none.

   :return: the function, a new reference, or NULL with PyErr set
*/
KOS_OP_INLINE PyObject *kos_eval_build_function(
    PyObject *fspec,
    PyObject *defaults,
    PyObject *annotations,
    PyObject *parent_ns) {

  PyObject *fn;
  PyObject *root = parent_ns;

  if (annotations)
    fn = KosFunction_NewWithAnnotations(fspec, defaults, parent_ns,
                                        annotations);
  else
    fn = KosFunction_New(fspec, defaults, parent_ns);
  if (unlikely(! fn))
    return NULL;

  while (! KosModuleNamespace_CheckExact(root) && KosNamespace_PARENT(root))
    root = KosNamespace_PARENT(root);
  if (KosModuleNamespace_CheckExact(root))
    ((KosFunction *) fn)->module_override = Py_NewRef(KosNamespace_NAME(root));
  return fn;
}


#if KOS_STACK_TRACE
/**
   Print current segment address/id and length when KOS_ENABLE_DEBUG;
   also print top two slot values as integers when PyLong.
*/
static void trace_stack(const char *prefix, KosSegment *stack) {
  SAYF("[eval] %s stack=%p", prefix, (void *) stack);
  if (stack) {
    size_t n = KosSegment_LEN(stack);
    SAYF(" len=%zu", n);
    for (size_t i = (n >= 2 ? n - 2 : 0); i < n; i++) {
      PyObject *o = stack->objs[i];
      if (PyLong_Check(o))
        SAYF(" [%zu]=%ld", i, PyLong_AsLong(o));
    }
  }
  SAY("\n");
}
#endif


/**
   Resolve one protocol method of mgr the way Python resolves a special
   method: on the type, never on the instance, and bound to mgr by
   bind_special_method. *self_bind is set when the caller passes mgr as
   the first argument.

   :return: 1 found (*out is a new ref), 0 absent with no error set,
     -1 on error
*/
static int resolve_special_method(
    PyObject *mgr,
    PyObject *name,
    PyObject **out,
    int *self_bind) {

  PyObject *descr = PyType_Lookup(Py_TYPE(mgr), name);   /* borrowed */
  int bound;

  *self_bind = 0;
  if (! descr)
    return 0;

  bound = bind_special_method(mgr, descr, out);
  if (bound < 0)
    return -1;

  *self_bind = bound;
  return 1;
}


/**
   Resolve enter/exit on mgr. Prefer __aenter__/__aexit__ if present (async
   protocol), else __enter__/__exit__ (sync). Returns new refs in *out_enter
   and *out_exit, and the KOS_WITH_SELF_* word for the pair in *out_self.

   :return: 0 on success, -1 on error (TypeError when mgr supports
     neither protocol)
*/
static int resolve_context_enter_exit(
    PyObject *mgr,
    PyObject **out_enter,
    PyObject **out_exit,
    uint8_t *out_self) {

  PyObject *enter = NULL;
  PyObject *exit = NULL;
  int enter_self = 0;
  int exit_self = 0;
  int r;

  r = resolve_special_method(mgr, str_aenter, &enter, &enter_self);
  if (r < 0)
    return -1;
  if (r > 0) {
    r = resolve_special_method(mgr, str_aexit, &exit, &exit_self);
    if (r < 0) {
      Py_DECREF(enter);
      return -1;
    }
    if (r == 0)
      Py_CLEAR(enter);
  }

  if (! enter) {
    r = resolve_special_method(mgr, str_enter, &enter, &enter_self);
    if (r < 0)
      return -1;
    if (r == 0) {
      PyErr_Format(PyExc_TypeError,
                   "'%.200s' object does not support the context manager"
                   " protocol", Py_TYPE(mgr)->tp_name);
      return -1;
    }
    r = resolve_special_method(mgr, str_exit, &exit, &exit_self);
    if (r < 0) {
      Py_DECREF(enter);
      return -1;
    }
    if (r == 0) {
      Py_DECREF(enter);
      PyErr_Format(PyExc_TypeError,
                   "'%.200s' object does not support the context manager"
                   " protocol (missed __exit__ method)",
                   Py_TYPE(mgr)->tp_name);
      return -1;
    }
  }

  *out_enter = enter;
  *out_exit = exit;
  *out_self = (uint8_t) ((enter_self ? KOS_WITH_SELF_ENTER : 0)
                         | (exit_self ? KOS_WITH_SELF_EXIT : 0));
  return 0;
}


/**
   Whether the exception being handled matches match, the operand
   EXCEPTION_MATCH and CHECK_EXCEPTION pop: the tuple BUILD_ARGS made
   of an except clause's type expressions, or one such value. Each
   value follows Python's rule for except: a class deriving from
   BaseException, or a tuple of such classes, one level deep. The rule
   is applied before the match, and only while an exception is being
   handled. Consumes match.

   :return: 1 on a match, 0 on none or with no exception being handled,
     -1 with TypeError set when a value breaks the rule
*/
static int kos_handled_exception_matches(PyObject *match) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;
  int packed = PyTuple_Check(match);
  Py_ssize_t count = packed ? PyTuple_GET_SIZE(match) : 1;
  int valid = 1;
  int ret = 0;

  PyErr_GetExcInfo(&typ, &val, &tb);

  /* 3.11 and later answer None for the type when nothing is handled */
  if (typ && typ != Py_None) {
    for (Py_ssize_t i = 0; valid && i < count; i++) {
      PyObject *operand = packed ? PyTuple_GET_ITEM(match, i) : match;

      if (! PyTuple_Check(operand)) {
        valid = PyExceptionClass_Check(operand);
        continue;
      }

      for (Py_ssize_t j = 0; valid && j < PyTuple_GET_SIZE(operand); j++)
        valid = PyExceptionClass_Check(PyTuple_GET_ITEM(operand, j));
    }

    if (valid)
      ret = PyErr_GivenExceptionMatches(typ, match);
  }

  Py_XDECREF(typ);
  Py_XDECREF(val);
  Py_XDECREF(tb);
  Py_DECREF(match);

  if (! valid) {
    PyErr_SetString(PyExc_TypeError,
                    "catching classes that do not inherit from"
                    " BaseException is not allowed");
    return -1;
  }

  return ret;
}


/* === Exception types === */

PyObject *KoskariContinuationDead = NULL;
PyObject *KoskariContinuationApply = NULL;
PyObject *KoskariContinuationError = NULL;


#include "eval/eval_context.c"


/* === Frame namespace helpers (for VAR_* opcodes) === */


/**
   Deref name in the current frame namespace. New reference or NULL.
*/
static PyObject *frame_ns_deref(KosContext *ctx, PyObject *name) {
  PyObject *ns = KosContext_NAMESPACE(ctx);

  if (KosNamespace_Check(ns))
    return KosNamespace_Resolve(ns, name);

  PyErr_Format(PyExc_TypeError, "frame namespace must be Namespace,"
               " got %R", ns);
  return NULL;
}


/**
   Store value into name in the current frame namespace. Caller retains
   ownership of val.
*/
static int frame_ns_store(KosContext *ctx, PyObject *name, PyObject *val) {
  PyObject *ns = KosContext_NAMESPACE(ctx);

  if (KosNamespace_Check(ns))
    return KosNamespace_Store(ns, name, val);

  PyErr_Format(PyExc_TypeError,
               "frame namespace must be Namespace, got %R", ns);
  return -1;
}


/**
   Bind name to reference in the current frame namespace.
*/
static int frame_ns_bind(KosContext *ctx, PyObject *name, PyObject *ref) {
  PyObject *ns = KosContext_NAMESPACE(ctx);

  if (KosNamespace_Check(ns))
    return KosNamespace_Bind(ns, name, ref);

  PyErr_Format(PyExc_TypeError,
               "frame namespace must be Namespace, got %R", ns);
  return -1;
}


/**
   Clear name from the current frame namespace.
*/
static int frame_ns_clear(KosContext *ctx, PyObject *name) {
  PyObject *ns = KosContext_NAMESPACE(ctx);
  if (KosNamespace_Check(ns))
    return KosNamespace_Clear(ns, name);
  PyErr_Format(PyExc_TypeError,
               "frame namespace must be Namespace, got %R", ns);
  return -1;
}


/**
   Deref name in the current frame namespace, clear the binding, and
   return the value. New reference or NULL.
*/
static PyObject *frame_ns_take(KosContext *ctx, PyObject *name) {
  PyObject *ns = KosContext_NAMESPACE(ctx);
  if (! KosNamespace_Check(ns)) {
    PyErr_Format(PyExc_TypeError,
                "frame namespace must be Namespace, got %R", ns);
    return NULL;
  }

  PyObject *val = KosNamespace_Deref(ns, name);
  if (! val)
    return NULL;

  if (KosNamespace_Clear(ns, name) < 0) {
    Py_DECREF(val);
    return NULL;
  }
  return val;
}


/**
   Get reference for name in the current frame namespace. Namespace only.
   Borrowed reference; caller must INCREF if keeping.
*/
static PyObject *frame_ns_ref(KosContext *ctx, PyObject *name) {
  PyObject *ns = KosContext_NAMESPACE(ctx);

  if (! KosNamespace_Check(ns)) {
    PyErr_Format(PyExc_TypeError,
                 "frame namespace must be Namespace for VAR_REF, got %R", ns);
    return NULL;
  }

  return KosNamespace_ClaimRef(ns, name);
}


/**
   Resolve a module for the IMPORT / IMPORT_FROM / IMPORT_STAR opcodes.

   For a relative import (level > 0) the frame's globals namespace
   supplies the names Python resolves the anchor package from: __name__,
   __package__, __spec__ and __path__. A temporary dict holding those of
   them that have a value is passed to PyImport_ImportModuleLevelObject
   (which requires dict or NULL, not KosNamespace). A name with no value
   is left out, as it is absent from a Python module's globals, and the
   import machinery raises what it raises there.

   The leaf flag selects the fromlist: the ("*",) sentinel returns the
   deepest (leaf) submodule, matching importlib.import_module; a NULL
   fromlist returns the root package while still importing the full
   dotted chain, matching a plain Python "import foo.bar".

   A bare relative import (dots alone) names the enclosing package at
   that level: the compiler emits None for it, and the import machinery
   takes the empty string, as Python's own "from .. import x" passes.

   :param ctx: context (supplies frame globals for relative anchors)
   :param name: module name str, or Py_None for a bare relative import
   :param level: number of leading dots; 0 = absolute
   :param leaf: non-zero to return the leaf module; zero for the root
   :return: new module reference, or NULL with error set
*/
static PyObject *kos_import_module(
    KosContext *ctx,
    PyObject *name,
    long level,
    int leaf) {

  PyObject *fromlist = leaf ? _import_fromlist : NULL;
  PyObject *globals_dict = NULL;

  if (name == Py_None)
    name = level > 0 ? str_empty : NULL;

  if (level > 0) {
    PyObject *const keys[] = { str_name, str_package, str_spec, str_path };
    PyObject *globals_ns = KosContext_GlobalsNamespace(ctx);

    if (! globals_ns)
      return NULL;

    globals_dict = PyDict_New();
    if (! globals_dict)
      return NULL;

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
      int held = KosNamespace_HasValue(globals_ns, keys[i]);
      PyObject *val = NULL;

      if (held > 0)
        val = KosNamespace_Deref(globals_ns, keys[i]);

      if (held < 0 || (held && ! val)
          || (val && PyDict_SetItem(globals_dict, keys[i], val) < 0)) {
        Py_XDECREF(val);
        Py_DECREF(globals_dict);
        return NULL;
      }
      Py_XDECREF(val);
    }
  }

  PyObject *mod = PyImport_ImportModuleLevelObject(
    name, globals_dict, NULL, fromlist, (int) level);
  Py_XDECREF(globals_dict);
  return mod;
}


/* === Opcode handlers (always inlined; return KosOpResult via EVAL_* macros) === */


/*
   Opcode families (for quick navigation):
   NOOP, LABEL, POSITION - no-op / debug
   CONST, DUP, POP - stack
   RETURN, AWAIT - control
   CALL, CALL_*, TAIL_* - calls
   GLOBALS, LOCALS - namespaces
   VAR_*, FAST_* - variable access
   EXCEPTION_* - exceptions
   CHECK_* - comparison / jump
   OBJECT_* - object protocol
   PUSH_*, POP_* - blocks, regions, NS
   RESET, ABORT, SHIFT, CALL on
   DelimitedContinuation - continuations
 */


static KosOpResult kos_await_dispatch(KosContext *ctx, PyObject *value) {
  return push_or_await(ctx, value, 1, 0);
}


/* === NEXT, ITER_NEXT === */


/**
   Route a walk's answer into the evaluator: a RAISE enters the raise
   ingress so a local handler can take it, an AWAIT is tagged for the
   driver, and everything else passes. Applied once, at the site that
   consumes a walk's raw result; a result that has already been through
   here must not come back.
*/
static KosOpResult kos_eval_walk_outcome(KosContext *ctx, KosOpResult r) {
  if (r.kind == KOS_RES_RAISE)
    return eval_event_raise(ctx);
  if (r.kind == KOS_RES_AWAIT)
    return eval_event_await(ctx, r.val);
  return r;
}


/*
  Includes the implementation of all opcodes from the opcode/ directory.
*/
/* The THEEND barrier handler reports the same fault as an off-the-end fetch;
   the reporter is defined below (with the dispatch loop). */
static void kos_eval_report_pc_bounds_error(KosContext *ctx);
/* Every handler has the KosThreadFn prototype: insn is the handler's
   own KosOp (read through KosOp_ARG, KosOp_OBJ, KosOp_ROW, KosOp_SLOT),
   and the delivery
   argument is unused by an opcode.  The one shape lets an instruction's
   fn pointer reach any handler, and lets a handler be a musttail
   target.  Each handler is its own function, reached only through the
   instructions that name it. */
#define KOS_OP_HANDLER(name)                                            \
  static KOS_PRESERVE_NONE KosOpResult op_##name(                       \
      KosContext *ctx, void *insn, PyObject *kos_op_delivery_)

#define CURRENT_NS() KosContext_NAMESPACE(ctx)

/* Namespace-presence guard for opcode handlers.  ctx->namespace is a live
   register, always set during valid execution, so this catches only an
   internal state-machine bug — compiled out unless KOS_EVAL_SAFETYNET.
   Keeping it a macro keeps the 35+ (and growing) ns-touching handlers slim
   in the single inlined dispatch function. */
#if KOS_EVAL_SAFETYNET
#define KOS_OP_REQUIRE_NS(ns)                                           \
  do {                                                                  \
    if (unlikely(! (ns))) {                                             \
      PyErr_SetString(PyExc_RuntimeError, "opcode on NULL namespace");  \
      return EVAL_RAISE();                                              \
    }                                                                   \
  } while (0)
#else
#define KOS_OP_REQUIRE_NS(ns)  ((void) 0)
#endif

/**
   The signal that ends an in-eval delivery (a control-returned hook, a
   plain return reaching its caller). The delivery
   left a plain bytecode frame current with nothing staged, no error,
   and no goal active: DISPATCH, so the trampoline threads from ctx->pc
   without a prologue pass, and a handler that ran the delivery itself
   threads on directly. Anything else (a value staged for a resume, a
   codeless frame, a goal) is the prologue's to deliver.
*/
static inline KosOpResult kos_eval_delivery_done(KosContext *ctx) {
  KosDynFrame *frame = KosContext_FRAME(ctx);

  if (likely(frame
             && KosDynFrame_CODE(frame)
             && ! KosDynFrame_RESUME_KIND(frame)
             && ! KosContext_PENDING_VALUE(ctx)
             && ! KosContext_GOAL(ctx)
             && ! PyErr_Occurred()))
    return EVAL_DISPATCH();
  return EVAL_REPROLOGUE();
}


#include "eval/eval_electors.c"
#include "eval/eval_item.c"

/* The return arms op_RETURN threads through directly (defined with the
   return machinery below; the trampoline's own fast arm uses the same
   functions for every other producer of a RETURN signal). */
KOS_OP_INLINE int kos_return_is_region(
    KosContext *ctx,
    KosDynNode **out_child,
    KosDynNode **out_parent,
    KosDynFrame **out_ft);
KOS_OP_INLINE void eval_frame_return_retarget(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent);
KOS_OP_INLINE KosOpResult eval_plain_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    PyObject *val);
KOS_OP_INLINE KosOpResult eval_region_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    KosDynFrame *ft,
    PyObject *val);
KOS_OP_INLINE int kos_return_is_region_resume(
    KosContext *ctx,
    KosDynNode **out_child,
    KosDynNode **out_parent,
    KosDynFrame **out_ft);
KOS_OP_INLINE int eval_region_resume_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    KosDynFrame *ft,
    PyObject *val,
    const KosResumeKind **out_resume,
    void **out_state);
KOS_OP_INLINE KosOpResult eval_prompt_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    PyObject *val);
static KOS_PRESERVE_NONE KosOpResult kos_return_deliver_prompt(
    KosContext *ctx,
    void *insn,
    PyObject *val);


/**
   Finish a star-shaped call for the CALL_*STAR and TAIL_CALL_*STAR
   handlers. Pops kwd (opa & 2) and pos (opa & 1) from the stack, then
   the subject too when subject is NULL; otherwise subject is an owned
   reference the handler sourced itself. Steals subject either way.

   With attr_name NULL the subject is the callable. Otherwise the subject
   is the receiver: attr_name is resolved on it through cache and the
   receiver is prepended to the positional tuple when the resolution asks
   for it. pos is coerced to a tuple and kwd to a dict; a non-iterable
   or non-mapping operand raises TypeError naming its type. Returns the
   call result for RESULT_RELAY, or a raise.
*/
static KosOpResult kos_op_call_star(
    KosContext *ctx,
    PyObject *subject,
    PyObject *attr_name,
    KosCacheSlot *cache,
    unsigned opa,
    int tail) {

  PyObject *kwd = NULL;
  PyObject *pos = NULL;
  PyObject *callable = NULL;
  PyObject *args = NULL;
  KosOpResult res = EVAL_RAISE();

  if (opa & 2) {
    kwd = KosContext_StackPopRef(ctx);
    if (! kwd)
      goto done;
  }

  if (opa & 1) {
    pos = KosContext_StackPopRef(ctx);
    if (! pos)
      goto done;
  }

  if (! subject) {
    subject = KosContext_StackPopRef(ctx);
    if (! subject)
      goto done;
  }

  if (! pos) {
    pos = PyTuple_New(0);
    if (! pos)
      goto done;

  } else if (! PyTuple_CheckExact(pos)) {
    PyObject *fixed;

    /* refused here by its type, so that an error raised while
       iterating reaches the caller as itself */
    if (! Py_TYPE(pos)->tp_iter && ! PySequence_Check(pos)) {
      PyErr_Format(PyExc_TypeError,
                   "argument after *: must be an iterable, not %.100s",
                   Py_TYPE(pos)->tp_name);
      goto done;
    }
    fixed = PySequence_Tuple(pos);
    if (! fixed)
      goto done;
    Py_SETREF(pos, fixed);
  }

  /* The keywords are copied into a fresh plain dict, as Python's
     f(**d) does: the callee reads it raw, and the copy holds the keys
     and values for the call whatever the caller's mapping does
     meanwhile -- binding a keyword by name compares the keys, and a
     key's __eq__ may mutate the mapping it came from. Keys of any
     type pass, as the dict literal's splat is this call. */
  if (kwd) {
    PyObject *fixed = PyDict_New();
    if (! fixed)
      goto done;
    if (KosKeywords_Merge(fixed, kwd) < 0) {
      Py_DECREF(fixed);
      goto done;
    }
    Py_SETREF(kwd, fixed);
  }

  if (! attr_name) {
    callable = subject;
    subject = NULL;
    args = pos;
    pos = NULL;

  } else {
    int send_self = kos_resolve_named_attr(subject, attr_name, cache,
                                           &callable);
    if (send_self < 0)
      goto done;

    if (send_self) {
      args = pos;
      pos = NULL;

    } else {
      Py_ssize_t n = PyTuple_GET_SIZE(pos);
      args = PyTuple_New(n + 1);
      if (! args)
        goto done;

      Py_INCREF(subject);
      PyTuple_SET_ITEM(args, 0, subject);
      for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *item = PyTuple_GET_ITEM(pos, i);
        Py_INCREF(item);
        PyTuple_SET_ITEM(args, i + 1, item);
      }
    }
  }

  res = kos_call_push_args(ctx, callable, args, kwd, tail);

 done:
  Py_XDECREF(kwd);
  Py_XDECREF(pos);
  Py_XDECREF(subject);
  Py_XDECREF(callable);
  Py_XDECREF(args);
  return res;
}


/* The stack slot, counted from the top, of a star call's positional
   operand when it is one the collector takes; 0 when there is none or
   kos_op_call_star takes it as it is. opa is the call's bitflags. */
static inline Py_ssize_t kos_star_collects(KosContext *ctx, unsigned opa) {

  Py_ssize_t depth = (opa & 2) ? 2 : 1;
  PyObject *const *slot;

  if (! (opa & 1))
    return 0;
  slot = KosContext_StackTailPtr(ctx, (size_t) depth);
  if (! slot || PyTuple_CheckExact(*slot) || PyList_CheckExact(*slot)
      || ! kos_collect_wanted(*slot))
    return 0;
  return depth;
}


/* A star call's head, after its KOS_SYNC_PC and once any subject it
   sources itself is read: when the positional operand is one the
   collector takes, collect it and end the handler. finish and held
   are KOS_COLLECT_OPERAND's: NULL for a call whose subject is on the
   stack, which runs again over the tuple. */
#define KOS_STAR_COLLECT(ctx, insn, opa, finish, held)                  \
  do {                                                                  \
    Py_ssize_t kos_sc_depth_ = kos_star_collects((ctx), (opa));         \
                                                                        \
    if (unlikely(kos_sc_depth_))                                        \
      KOS_COLLECT_OPERAND((ctx), (insn), kos_sc_depth_, -1, (finish),   \
                          (held));                                      \
  } while (0)


/* The collected tuple of a star call whose subject came from a
   variable: the tuple takes the operand's slot and the call is made
   with the subject read before the collection, held by the record.
   attr and flags are the row fields of the attribute name, or -1 for a
   plain call, and of the bitflags. A finish's tail. */
#define KOS_STAR_COLLECTED(ctx, state, seq, attr, flags)                \
  do {                                                                  \
    KosCollect *kos_sd_rec_ = (KosCollect *) (state);                   \
    KosOp *kos_sd_insn_ = KosCollect_Insn(kos_sd_rec_);                 \
    const KosExtra *kos_sd_row_ = KosOp_ROW(kos_sd_insn_);              \
    PyObject *kos_sd_subject_ = KosCollect_TakeHeld(kos_sd_rec_);       \
    int kos_sd_rc_ = KosCollect_Store((ctx), kos_sd_rec_, (seq));       \
    KosOpResult kos_sd_res_;                                            \
                                                                        \
    KosCollect_Free(kos_sd_rec_);                                       \
    if (unlikely(kos_sd_rc_ < 0)) {                                     \
      Py_DECREF(kos_sd_subject_);                                       \
      RESULT_RAISE();                                                   \
    }                                                                   \
    kos_sd_res_ = kos_op_call_star(                                     \
        (ctx), kos_sd_subject_,                                         \
        (attr) < 0 ? NULL : KosExtra_OBJ(kos_sd_row_, (attr)),          \
        (attr) < 0 ? NULL : KosOp_SLOT(kos_sd_insn_),                   \
        KosExtra_IMM(kos_sd_row_, (flags)),                             \
        KOS_OP_IS_TAIL_CALL(KosOp_OP(kos_sd_insn_)));                   \
    RESULT_RELAY((ctx), kos_sd_res_);                                   \
  } while (0)


/* The finish of a star call of a variable: CALL_FAST_STAR and
   CALL_VAR_STAR, whose bitflags are row field 1. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult kos_star_collected(
    KosContext *ctx,
    void *state,
    PyObject *seq) {

  KOS_STAR_COLLECTED(ctx, state, seq, -1, 1);
}


/* The finish of a star call of a variable's attribute:
   CALL_FAST_ATTR_STAR and CALL_VAR_ATTR_STAR, whose attribute name is
   row field 1 and bitflags row field 2. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult kos_star_attr_collected(
    KosContext *ctx,
    void *state,
    PyObject *seq) {

  KOS_STAR_COLLECTED(ctx, state, seq, 1, 2);
}


/**
   Run the active goal, which will drive, and thread on its answer:
   what the prologue's drain does (kos_eval_drain_goal), without the
   pass. A generator's yield whose last winder is left rests the span
   and presents the value (eval_goal_yielded), and its answer, through
   the ingress, threads into a resume or the prologue or goes back to
   the trampoline as it stands; a foreign cc-unwind's boundary raise, a
   RAISE with ctx->terminal set, goes back to the trampoline as it
   stands; any other answer is relayed as an instruction's is. insn
   and val are unused.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult kos_eval_goal_thread(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosOpResult r = kos_xfer_goal_run_pushed(ctx);

  (void) insn;
  (void) val;

  if (r.kind == KOS_RES_YIELD) {
    r = kos_eval_walk_outcome(ctx, eval_goal_yielded(ctx, r.val));
    if (likely(r.kind == KOS_RES_RESUME))
      TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
    if (r.kind == KOS_RES_REPROLOGUE)
      TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
    return r;
  }
  /* a foreign cc-unwind's boundary raise, through its event already */
  if (unlikely(r.kind == KOS_RES_RAISE && ctx->terminal))
    return r;
  RESULT_RELAY(ctx, r);
}


/**
   The delivery of RETURN: val is the owned return value.  The four
   shapes that need no walk thread straight on: a plain bytecode parent
   takes the value on its stack and continues at its saved pc (the
   bytecode frame's own resume); a region over such a parent takes the
   value on its segment and reacts through its control-returned hook
   if it has one; a region with no such hook over a frame waiting on a
   resume hands the value to that resume by a tail call; a parent
   waiting on a resume takes the value by a tail call into that
   resume.  Anything else -- an extent above the returning frame, a
   generator parent, a missing retarget
   cache, an unsettled value -- signals RETURN and the trampoline's
   return machinery walks it.  Reached by tail call from every RETURN
   row and from a resume completing its code-less frame
   (RESULT_FRAME_RETURN), so it carries the KosThreadFn prototype;
   insn is unused.
*/
KOS_PRESERVE_NONE KosOpResult kos_return_deliver(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosDynNode *child, *parent;
  KosDynFrame *ft;
  KosOpResult r;

  (void) insn;

  /* The frame-parent arms: the returning frame is dyn_top and its
     parent is a frame, the fact recorded when the frame was linked
     (KOS_FRAME_PARENT_IS_FRAME). A parent waiting on a resume takes a
     settled value by tail call, the retarget done inline; a code frame
     with no resume takes the value on its stack and threads on. A
     code-less parent with no resume, and a value still to settle, are
     the general path's. */
  child = (KosDynNode *) KosContext_FRAME(ctx);
  if (likely(child && KosContext_DYN_TOP(ctx) == child
             && (KosDynFrame_FLAGS(child) & KOS_FRAME_PARENT_IS_FRAME))) {
    const KosResumeKind *resume;

    parent = KosDynNode_PARENT(child);
#if KOS_EVAL_SAFETYNET
    if (! parent || ! KosDynNode_IS_FRAME(parent)) {
      Py_DECREF(val);
      PyErr_SetString(PyExc_SystemError,
                      "frame records a frame parent it does not have");
      RESULT_RAISE();
    }
#endif
    resume = KosDynFrame_RESUME_KIND((KosDynFrame *) parent);
    if (likely(! resume)) {
      if (likely(KosDynFrame_CODE((KosDynFrame *) parent))) {
        KOS_TRACE_POST_OP_WRAP(plain_return,
            r = eval_plain_return(ctx, child, parent, val));
        if (likely(r.kind == KOS_RES_DISPATCH))
          RESULT_CONTINUE(ctx);
        if (r.kind == KOS_RES_REPROLOGUE)
          TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
        return r;
      }
    } else {
      switch (KosEval_ResultIsValue(val)) {
        case 1: {
          /* the resume pair comes off the parent cleared, as the
             delivery step clears it, and the hop is what that step
             would have done after a stage and a bounce */
          void *state = KosDynFrame_RESUME_STATE((KosDynFrame *) parent);

          KosDynFrame_RESUME_KIND((KosDynFrame *) parent) = NULL;
          KosDynFrame_RESUME_STATE((KosDynFrame *) parent) = NULL;
          KOS_TRACE_POST_OP_WRAP(plain_return,
              eval_frame_return_retarget(ctx, child, parent));
          RESUME_HOP(resume, ctx, state, val);
        }
        case 0:
          break;  /* needs settling: the delivery step owns that */
        default:
          Py_DECREF(val);
          RESULT_RAISE();
      }
    }
  }

  /* The prompt arm: the returning frame is dyn_top and sits on a
     prompt, a reset's body or a handler returning. Tested ahead of the
     region arms, whose predicates rely on it having been; the work is
     out of line by tail call, so this function stays small. */
  if (child && KosContext_DYN_TOP(ctx) == child) {
    parent = KosDynNode_PARENT(child);
    if (parent && KosDynNode_IS_PROMPT(parent))
      TAILCALL(kos_return_deliver_prompt, ctx, NULL, val);
  }

  if (kos_return_is_region(ctx, &child, &parent, &ft)) {
    KOS_TRACE_POST_OP_WRAP(plain_return,
        r = eval_region_return(ctx, child, parent, ft, val));
    if (likely(r.kind == KOS_RES_DISPATCH))
      RESULT_CONTINUE(ctx);
    if (r.kind == KOS_RES_REPROLOGUE) {
      /* the frame a transfer's step ran, a dyn-wind's segment or an
         __enter__ or __exit__, returned onto the node its goal waits
         on: the goal goes on from here */
      if (KosContext_GOAL(ctx) && kos_xfer_goal_will_drive(ctx)
          && ! PyErr_Occurred())
        TAILCALL(kos_eval_goal_thread, ctx, NULL, NULL);
      TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
    }
    return r;
  }

  /* A frame completing under a region whose frame waits on a resume:
     a provider's code-less step frame, or its in-hand call of a
     Koskari function, under a for-each region. The step resume is
     entered with the region at dyn_top, which kos_iter_step_finish
     relies on. An unsettled value falls through to the general path. */
  if (kos_return_is_region_resume(ctx, &child, &parent, &ft)) {
    const KosResumeKind *resume;
    void *state;
    int took;

    KOS_TRACE_POST_OP_WRAP(plain_return,
        took = eval_region_resume_return(
            ctx, child, parent, ft, val, &resume, &state));
    if (likely(took > 0))
      RESUME_HOP(resume, ctx, state, val);
    if (unlikely(took < 0))
      RESULT_RAISE();
  }

  /* The general path: the walk over the extents above the frame, the
     generator parents, the root. Its own plain and prompt cases are
     the transitions above. The arms above
     are the RETURN row's own work; from here on is the signal's. */
  KOS_TRACE_TRAMPOLINE_STEP();
  KOS_TRACE_POST_OP_WRAP(return_event, r = eval_event_return(ctx, val));
  if (likely(r.kind == KOS_RES_DISPATCH))
    RESULT_CONTINUE(ctx);
  if (r.kind == KOS_RES_RESUME)
    TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  return r;
}


/**
   The delivery of YIELD: val is the owned yielded value.  A flattened
   generator delivers to its consumer here and threads into it.  A
   generator an adapter runs surfaces the value as the terminal YIELD,
   which the trampoline returns from koskari_eval.  Reached by tail
   call from every YIELD row and from kos_eval_relay; insn is unused.
*/
KOS_PRESERVE_NONE KosOpResult kos_yield_deliver(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosDynGen *gen = kos_dyn_yield_gen(ctx);
  KosOpResult r;
  int flattened;

  (void) insn;

  if (unlikely(! gen)) {
    /* a yield with no generator around its frame to suspend: an
       ordinary error at the yield, already set */
    Py_DECREF(val);
    RESULT_RAISE();
  }

  /* The freeze, then the delivery to a flattened consumer, or the
     terminal YIELD for a generator an adapter runs. The flattened
     delivery is the YIELD row's own work; the terminal yield is the
     signal's. Read before the freeze, which detaches the GEN from its
     consumer. */
  flattened = KosDynGen_IS_FLATTENED(gen);
  if (! flattened)
    KOS_TRACE_TRAMPOLINE_STEP();
  KOS_TRACE_POST_OP_WRAP(event_yield, r = eval_event_yield(ctx, gen, val));
  if (likely(r.kind == KOS_RES_RESUME))
    TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  /* a winder's leave installed a frame that can be threaded into */
  if (r.kind == KOS_RES_NORMAL)
    KOS_THREAD_NEXT(ctx);
  return r;
}


/* The poll itself: what Python's own loop does at a cooperation point.
   Another thread waiting on the GIL has already outlasted the
   interpreter's switch interval, so yield it now; then take any
   pending signal and pending call. Py_MakePendingCalls is the public entry that runs the interpreter's
   own signal handling, which is what clears the breaker's signal
   input: PyErr_CheckSignals alone would leave it up and every later
   cooperation point polling. A signal it raises is left set for the
   prologue's pending-exception step, which drops any staged delivery
   before the raise walk.

   The cyclic collector differs by version. Through 3.11 the allocator
   runs a scheduled collection itself. From 3.12 the interpreter only
   schedules it, on the breaker, and runs it from its own loop or from
   PyErr_CheckSignals, whose first act is to run a scheduled collection
   on this thread (and, on 3.12, to recompute the aggregate word, which
   otherwise stays up and keeps every cooperation point polling). The
   signals were taken just above, so that call finds none; it is
   skipped when a handler already raised, so nothing runs on top of
   the pending exception.

   Last, as in Python's loop, an exception another thread set on this
   one with PyThreadState_SetAsyncExc is taken and raised, unless a
   step above already raised; it then stays pending for the next
   poll. The raise reaches the prologue as a signal's does, so a
   Koskari try catches it. */
static void kos_eval_poll_now(void) {
  if (koskari_gil_drop_requested()) {
    Py_BEGIN_ALLOW_THREADS
    Py_END_ALLOW_THREADS
  }
  Py_MakePendingCalls();

#if PY_MINOR_VERSION >= 12
  if (! PyErr_Occurred())
    PyErr_CheckSignals();
#endif

  if (! PyErr_Occurred()) {
    PyObject *exc = koskari_async_exc_take(PyThreadState_Get());
    if (exc) {
      PyErr_SetNone(exc);
      Py_DECREF(exc);
    }
  }
}


KOS_PRESERVE_NONE KosOpResult kos_eval_poll(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  (void) insn;
  (void) val;

  KOS_TRACE_TRAMPOLINE_STEP();
  kos_eval_poll_now();
  if (unlikely(PyErr_Occurred()))
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  KOS_THREAD_NEXT(ctx);
}


KOS_PRESERVE_NONE KosOpResult kos_eval_raise(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosOpResult r;

  (void) insn;
  (void) val;

  KOS_TRACE_TRAMPOLINE_STEP();
  r = eval_event_raise(ctx);
  if (r.kind == KOS_RES_RESUME)
    TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  return r;
}


KOS_PRESERVE_NONE KosOpResult kos_eval_await(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosOpResult r;

  (void) insn;

  KOS_TRACE_TRAMPOLINE_STEP();
  KOS_TRACE_POST_OP_WRAP(event_await, r = eval_event_await(ctx, val));
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  return r;
}


KOS_PRESERVE_NONE KosOpResult kos_eval_control_returned(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosOpResult r;

  (void) insn;
  (void) val;

  KOS_TRACE_TRAMPOLINE_STEP();
  r = kos_eval_post_opcode_control_returned_after_hook(ctx);
  if (likely(r.kind == KOS_RES_DISPATCH))
    RESULT_CONTINUE(ctx);
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  return r;
}


KOS_PRESERVE_NONE KosOpResult kos_eval_resume_live(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  const KosResumeKind *resume = frame ? KosDynFrame_RESUME_KIND(frame) : NULL;
  void *state;

  (void) insn;

  if (unlikely(! resume)) {
    Py_XDECREF(val);
    PyErr_SetString(PyExc_SystemError,
                    "RESUME with no resume on the live frame");
    return EVAL_FATAL();
  }
  /* A failed delivery supersedes any staged one, in the slot or on a
     code-less frame's stack, as the prologue's delivery step drops
     it; otherwise a staged delivery is the value. */
  if (! val && PyErr_Occurred()) {
    Py_CLEAR(KosContext_PENDING_VALUE(ctx));
    if (! KosDynFrame_CODE(frame) && KosContext_StackLen(ctx) > 0)
      Py_XDECREF(KosContext_StackPopRef(ctx));
  } else if (! val && KosContext_PENDING_VALUE(ctx)) {
    val = KosContext_PENDING_VALUE(ctx);
    KosContext_PENDING_VALUE(ctx) = NULL;
  }
  /* A settling kind takes a value as it is: a type with no am_await
     is one by the classifier's first test, so it hops now. An
     awaitable, or a Defer or future the classifier's later tests
     admit, is staged for the prologue's pass, which settles it. */
  if (resume->settle && val
      && Py_TYPE(val)->tp_as_async && Py_TYPE(val)->tp_as_async->am_await) {
    KosContext_PENDING_VALUE(ctx) = val;
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  }
  state = KosDynFrame_RESUME_STATE(frame);
  KosDynFrame_RESUME_KIND(frame) = NULL;
  KosDynFrame_RESUME_STATE(frame) = NULL;
  RESUME_HOP(resume, ctx, state, val);
}


KOS_PRESERVE_NONE KosOpResult kos_eval_relay(
    KosContext *ctx,
    void *kind,
    PyObject *val) {

  switch ((KosOpResultKind) (uintptr_t) kind) {
  case KOS_RES_POLL:
    TAILCALL(kos_eval_poll, ctx, NULL, NULL);
  case KOS_RES_RAISE:
    TAILCALL(kos_eval_raise, ctx, NULL, NULL);
  case KOS_RES_AWAIT:
    TAILCALL(kos_eval_await, ctx, NULL, val);
  case KOS_RES_RETURN:
    TAILCALL(kos_return_deliver, ctx, NULL, val);
  case KOS_RES_YIELD:
    TAILCALL(kos_yield_deliver, ctx, NULL, val);
  case KOS_RES_CONTROL_RETURNED:
    TAILCALL(kos_eval_control_returned, ctx, NULL, NULL);
  case KOS_RES_RESUME:
    TAILCALL(kos_eval_resume_live, ctx, NULL, val);
  case KOS_RES_DISPATCH:
  case KOS_RES_NORMAL:
    KOS_THREAD_NEXT(ctx);
  case KOS_RES_REPROLOGUE:
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  case KOS_RES_FATAL:
  default:
    return EVAL_FATAL();
  }
}


#include "handlers.incl"
#undef CURRENT_NS
#undef KOS_OP_REQUIRE_NS
#undef KOS_OP_HANDLER
#undef KOS_ELECTOR


/* The handler table finalize resolves each KosOp's fn from.  Position
   is opcodes.incl order, which is also the KOS_OP_* enum order, so no
   designated initializers are needed.  Taking a hot handler's address
   gives it an out-of-line copy beside its inlined uses in the dispatch
   loop; the loop keeps calling the inlined form. */
#define OP(name, ...) op_##name,
const KosThreadFn kos_op_handlers[] = {
  #include "opcodes.incl"
};
#undef OP


/**
   Set the live code-less frame to be stored into cache, a caller-owned
   one-frame slot, when the path that pops it frees it
   (KOS_FRAME_RETURN_TO_CACHE; the cache slot rides on the frame). A
   NULL cache clears the slot and the frame frees as usual. Used by the
   completion and by a resume declining a failure alike: the raise walk
   frees the popped frame through the same release, so a wrapper keeps
   its root frame across a raising call.
*/
void KosNativeFrame_CacheOnFree(KosContext *ctx, KosDynFrame **cache) {

  KosDynFrame *frame = KosContext_FRAME(ctx);

  if (cache) {
    KosDynFrame_CACHE_SLOT(frame) = (void *) cache;
    KosDynFrame_FLAGS(frame) |= KOS_FRAME_RETURN_TO_CACHE;
  } else {
    KosDynFrame_CACHE_SLOT(frame) = NULL;
  }
}


/**
   Complete a native frame by handing value to the eval loop's return
   machinery, which owns every delivery terminus (parent frame,
   step resume, drive root), with the frame set to be cached in cache
   when that path frees it (KosNativeFrame_CacheOnFree). The caller
   returns this result from its handler. value is consumed.
*/
KosOpResult KosNativeFrame_ReturnToCache(
    KosContext *ctx,
    PyObject *value,
    KosDynFrame **cache) {

  KosNativeFrame_CacheOnFree(ctx, cache);
  return EVAL_RETURN(value);
}


/**
   Push a code-less frame, reusing the cached frame when one
   is available. Either way the frame gets an owned fill of the live
   namespace (kos_dyn_push_frame_native's contract): the cached frame
   was stripped of its fill when cached, so the reinstall attaches a fresh
   one before the push publishes the frame's namespace to the live
   register. KosResumeFrame_Install sets the resume kind on it.
*/
static KosDynFrame *kos_push_or_reuse_codeless_frame(
    KosContext *ctx,
    KosDynFrame **cache) {

  if (cache && *cache) {
    PyObject *empty = KosNamespace_Empty();
    KosDynFrame *frame = *cache;

    if (! empty)
      return NULL;
    if (kos_eval_check_frame_room(ctx, KosContext_FRAME(ctx), 1) < 0)
      return NULL;
    *cache = NULL;
    Py_INCREF(empty);
    KosDynFrame_NS(frame) = empty;
    kos_dyn_push_ready_frame(ctx, frame);
    return frame;
  }

  return kos_dyn_push_frame_native(ctx);
}


KosDynFrame *KosResumeFrame_Install(
    KosContext *ctx,
    const KosResumeKind *kind,
    void *state,
    KosDynFrame **cache) {

  KosDynFrame *frame = kos_push_or_reuse_codeless_frame(ctx, cache);
  if (! frame)
    return NULL;

  KosDynFrame_RESUME_KIND(frame) = kind;
  KosDynFrame_RESUME_STATE(frame) = state;
  return frame;
}


/* iter classified into a request record on the caller's stack, for a
   next request without a record of its own. */
KosIterRequestStatus KosNativeFrame_RequestNext(
    KosContext *ctx,
    PyObject *iter,
    PyObject **out) {

  KosIterRequest req;

  kos_iter_request_set_next(&req, iter);
  return kos_iter_fetch(ctx, &req, 0, out);
}


KosOpResult KosContext_NextResume(
    KosContext *ctx,
    PyObject *iter,
    const KosResumeKind *resume,
    void *state) {

  KosIterRequest req;

  kos_iter_request_set_next(&req, iter);
  return KosContext_NextResumeRequest(ctx, &req, resume, NULL, state);
}


/**
   Route one fetch's answer to resume, the shared tail of the next and
   throw entries: see KosContext_NextResumeRequest for what each status
   reports. out is the fetch's element or awaitable when the status
   carries one. stepped_async says the step that did not deliver took
   the async protocol: the resume set is async_resume when there is
   one, the twin of resume that reads StopAsyncIteration as the end,
   and exhaustion raises StopAsyncIteration; otherwise exhaustion
   raises StopIteration carrying out, the end's payload.
*/
static KosOpResult kos_iter_route_status(
    KosContext *ctx,
    KosDynFrame *frame,
    KosIterRequestStatus status,
    PyObject *out,
    int stepped_async,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  if (stepped_async && async_resume)
    resume = async_resume;

  switch (status) {
    case KOS_IREQ_DELIVERED:
      /* an element is data to a kind that takes its delivery as it
         is; a kind that takes a call's result settles it */
      if (! resume->settle)
        return EVAL_RETURN(out);
      return kos_entry_value(ctx, frame, out, resume, state);

    case KOS_IREQ_CONTINUES:
      /* The resume is set on the calling frame for the delivery; a
         frame the install left current is threaded into only when it
         can be: one suspended inside a yield-from carries that phase's
         resume, and the prologue has to run it before anything else. */
      KosDynFrame_RESUME_KIND(frame) = resume;
      KosDynFrame_RESUME_STATE(frame) = state;
      return kos_iter_installed(ctx);

    case KOS_IREQ_EXIT:
      KosDynFrame_RESUME_KIND(frame) = resume;
      KosDynFrame_RESUME_STATE(frame) = state;
      return EVAL_AWAIT(out);

    case KOS_IREQ_EXHAUSTED:
      /* Exhaustion reaches the resume the way any failed delivery
         does: set on the frame with the protocol's end pending,
         answered as RESUME with NULL, which the caller's RESULT_ENTRY
         relays to the resume by tail call. out is the end's payload
         when the step kept one, a python generator's return value,
         and is carried by the StopIteration; an async step's end
         carries none. */
      if (! stepped_async) {
        (void) kos_raise_stop_iteration(out);
      } else {
        Py_XDECREF(out);
        PyErr_SetNone(PyExc_StopAsyncIteration);
      }
      KosDynFrame_RESUME_KIND(frame) = resume;
      KosDynFrame_RESUME_STATE(frame) = state;
      return EVAL_RESUME(NULL);

    case KOS_IREQ_ERROR:
    default:
      /* A request that failed before it deferred raises at the caller
         with no resume set: nothing is in flight for the resume to
         finish, and a provider refused as busy belongs to the step
         that holds it. */
      return EVAL_RAISE();
  }
}


/* === A source acquired by its first request ===

   A held record set with an iterable whose iterator a Koskari method
   hands out (kos_iter_request_set_source) is acquired when its first
   element is asked for, through KosContext_IterResume, so the method
   runs in the evaluator the request is made in. The request waits in
   a record as the frame's resume while the method runs; with the
   iterator in the record's place it is made as it was asked. */


/* The request waiting on its source's iterator. */
typedef struct KosIterPending {
  /* the held record, its holder's own, which state keeps alive */
  KosIterRequest *req;
  const KosResumeKind *resume;
  const KosResumeKind *async_resume;
  void *state;
} KosIterPending;


/* The iterator a source's method returned takes the iterable's place
   in req, classified. value is consumed. Returns 0, or -1 with the
   error set for what is no iterator. */
static int iter_pending_set(KosIterRequest *req, PyObject *value) {

  PyObject *held = req->iter;

  if (unlikely(iter_acquired_check(value) < 0)) {
    Py_DECREF(value);
    return -1;
  }
  kos_iter_request_set_next(req, value);
  Py_XDECREF(held);
  return 0;
}


/* The source's iterator, delivered: the request is made as it was
   asked. A failure is the waiting request's failed delivery. */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult iter_pending_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  KosIterPending *rec = (KosIterPending *) state;
  KosIterPending pending;
  KosOpResult r;

  if (unlikely(! rec)) {
    Py_XDECREF(value);
    if (! PyErr_Occurred())
      PyErr_NoMemory();
    return EVAL_RAISE();
  }
  pending = *rec;
  PyMem_Free(rec);

  if (unlikely(! value && ! PyErr_Occurred()))
    PyErr_SetString(PyExc_SystemError, "source acquire with no delivery");
  if (! value || iter_pending_set(pending.req, value) < 0)
    RESUME_HOP(pending.resume, ctx, pending.state, NULL);

  r = KosContext_NextResumeRequest(ctx, pending.req, pending.resume,
                                   pending.async_resume, pending.state);
  RESULT_ENTRY(ctx, r, pending.resume, pending.state);
}


/* The kind's clear: the waiting request is torn down with it, through
   its own kind. */
static void iter_pending_clear(void *state) {

  KosIterPending *rec = (KosIterPending *) state;

  if (! rec)
    return;
  if (rec->resume->clear)
    rec->resume->clear(rec->state);
  PyMem_Free(rec);
}


static int iter_pending_traverse(void *state, visitproc visit, void *arg) {

  KosIterPending *rec = (KosIterPending *) state;

  if (! rec)
    return 0;
  return kos_resume_traverse(rec->resume, rec->state, visit, arg);
}


/* What a continuation holds of a request waiting on its source's
   iterator: the record's request and async kind, and the capture the
   waiting request's kind made of its state, whose header names that
   kind. */
typedef struct KosIterPendingCapture {
  KosResumeCapture head;  /* iter_pending_kind, which made it */
  /* the held record, its holder's own, which capture keeps alive */
  KosIterRequest *req;
  const KosResumeKind *async_resume;
  PyObject *capture;
} KosIterPendingCapture;


static int iter_pending_capture_traverse(
    PyObject *self,
    visitproc visit,
    void *arg) {

  Py_VISIT(((KosIterPendingCapture *) self)->capture);
  return 0;
}


static int iter_pending_capture_clear(PyObject *self) {

  Py_CLEAR(((KosIterPendingCapture *) self)->capture);
  return 0;
}


static void iter_pending_capture_dealloc(PyObject *self) {

  PyObject_GC_UnTrack(self);
  (void) iter_pending_capture_clear(self);
  Py_TYPE(self)->tp_free(self);
}


/* Readied in koskari_eval_init and bound to no name: a continuation's
   template is the one holder of an instance. */
static PyTypeObject KosIterPendingCaptureType = {
  PyVarObject_HEAD_INIT(NULL, 0)

  .tp_name = "koskari.lib.IterPendingCapture",
  .tp_basicsize = sizeof(KosIterPendingCapture),
  .tp_itemsize = 0,
  .tp_dealloc = iter_pending_capture_dealloc,
  .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
  .tp_doc = "what a continuation holds of a request waiting on its"
            " source's iterator",
  .tp_traverse = iter_pending_capture_traverse,
  .tp_clear = iter_pending_capture_clear,
};


/* The kind's capture: the waiting request's state is captured through
   its own kind. A waiting kind with no capture answers a dud standing
   for it, whose apply refuses by its name. */
static PyObject *iter_pending_capture(
    const KosResumeKind *kind,
    void *state) {

  KosIterPending *rec = (KosIterPending *) state;
  KosIterPendingCapture *c;
  PyObject *capture;

  if (unlikely(! rec->resume->capture))
    return kos_resume_dud_capture(rec->resume, rec->state);

  capture = rec->resume->capture(rec->resume, rec->state);
  if (! capture)
    return NULL;

  c = PyObject_GC_New(KosIterPendingCapture, &KosIterPendingCaptureType);
  if (! c) {
    Py_DECREF(capture);
    return NULL;
  }

  c->head.kind = kind;
  c->req = rec->req;
  c->async_resume = rec->async_resume;
  c->capture = capture;
  PyObject_GC_Track((PyObject *) c);
  return (PyObject *) c;
}


/* The kind's apply: the waiting request's capture is applied through
   its own kind, which opens its step, and the request waits in a
   record again. */
static void *iter_pending_apply(KosContext *ctx, PyObject *capture) {

  KosIterPendingCapture *c = (KosIterPendingCapture *) capture;
  const KosResumeKind *resume = KosResumeCapture_KIND(c->capture);
  KosIterPending *rec = PyMem_Malloc(sizeof(KosIterPending));
  void *state;

  if (! rec) {
    PyErr_NoMemory();
    return NULL;
  }

  state = resume->apply(ctx, c->capture);
  if (! state) {
    PyMem_Free(rec);
    return NULL;
  }

  rec->req = c->req;
  rec->resume = resume;
  rec->async_resume = c->async_resume;
  rec->state = state;
  return rec;
}


/* No clone: the record is the one request's. A continuation holds it
   through capture and apply, as it holds the waiting request's. */
static const KosResumeKind iter_pending_kind = {
  "iter", iter_pending_resume, iter_pending_clear, NULL, NULL, 0,
  iter_pending_traverse, NULL, 0, iter_pending_capture,
  iter_pending_apply };


/* KosContext_NextResumeRequest for a source not yet acquired: out of
   line, the one request of a record's life that takes it. */
static KOS_NOINLINE KosOpResult iter_next_acquiring(
    KosContext *ctx,
    KosIterRequest *req,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  KosIterPending *rec = PyMem_Malloc(sizeof(KosIterPending));
  KosOpResult r;

  if (! rec) {
    PyErr_NoMemory();
    return EVAL_RAISE();
  }
  rec->req = req;
  rec->resume = resume;
  rec->async_resume = async_resume;
  rec->state = state;

  r = KosContext_IterResume(ctx, req->iter, &iter_pending_kind, rec);
  if (r.kind == KOS_RES_RETURN) {
    /* in hand: the class lost the method since the source was set */
    PyMem_Free(rec);
    if (iter_pending_set(req, r.val) < 0)
      return EVAL_RAISE();
    return KosContext_NextResumeRequest(ctx, req, resume, async_resume,
                                        state);
  }
  /* a call that failed before it deferred set no resume */
  if (r.kind == KOS_RES_RAISE)
    PyMem_Free(rec);
  return r;
}


KosOpResult KosContext_NextResumeRequest(
    KosContext *ctx,
    const KosIterRequest *req,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *out;
  KosIterRequestStatus status;

  /* a record of this kind is its holder's own, never a caller's
     temporary, so it is written through */
  if (unlikely(req->kind == KOS_IREQ_KIND_UNACQUIRED))
    return iter_next_acquiring(ctx, (KosIterRequest *) req, resume,
                               async_resume, state);

  status = kos_iter_fetch(ctx, req, 1, &out);

  return kos_iter_route_status(
      ctx, frame, status, out,
      iter_request_stepped_async(ctx, frame, req, status),
      resume, async_resume, state);
}


int KosContext_NextSiteElect(
    KosCacheSlot *slot,
    PyObject *iter,
    unsigned kind) {

  PyTypeObject *tp = Py_TYPE(iter);
  int heap = (tp->tp_flags & Py_TPFLAGS_HEAPTYPE) != 0;
  uint64_t ver = kos_type_version_assign(tp);
  PyObject *meth = NULL;

  switch (kind) {
    case KOS_IREQ_KIND_PROVIDER:
      /* the suite is read off the type itself, so the type is ours */
      if (heap)
        return 0;
      break;

    case KOS_IREQ_KIND_PY_SYNC:
      /* a python function is called as it is, past the slot function
         that would look it up again */
      if (heap) {
        meth = kos_instance_iter_lookup(tp, KOS_INSTANCE_NEXT);
        if (meth && ! PyFunction_Check(meth))
          meth = NULL;
      }
      break;

    case KOS_IREQ_KIND_PY_ASYNC:
      break;

    case KOS_IREQ_KIND_INSTANCE_SYNC:
      meth = kos_instance_iter_target(iter, KOS_INSTANCE_NEXT);
      if (! meth)
        return 0;
      break;

    case KOS_IREQ_KIND_INSTANCE_ASYNC:
      meth = kos_instance_iter_target(iter, KOS_INSTANCE_ANEXT);
      if (! meth)
        return 0;
      break;

    default:
      return 0;
  }

  return iter_site_keep(slot, tp, ver, meth);
}


KosOpResult KosContext_NextResumeSite(
    KosContext *ctx,
    PyObject *iter,
    KosCacheSlot *slot,
    unsigned kind,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *meth = slot->u.method.resolved;
  KosIterRequest req;
  KosIterRequestStatus status;
  PyObject *out = NULL;

  req.iter = iter;
  req.send = NULL;
  req.islots = NULL;
  req.kind = (uint8_t) kind;

  if (req.kind == KOS_IREQ_KIND_PROVIDER) {
    req.islots = &((KosEvaluatedTypeObject *) Py_TYPE(iter))->kos_iter;
    status = kos_iter_fetch(ctx, &req, 1, &out);
  } else if (req.kind == KOS_IREQ_KIND_PY_SYNC && meth) {
    status = iter_python_sync_result(PyObject_CallOneArg(meth, iter), &out);
  } else {
    status = kos_iter_fetch_at(ctx, &req, slot, NULL, 1, &out);
  }

  return kos_iter_route_status(
      ctx, frame, status, out,
      iter_request_stepped_async(ctx, frame, &req, status),
      resume, async_resume, state);
}


KosOpResult KosContext_NextResumeSyncEnded(
    KosContext *ctx,
    const KosResumeKind *resume,
    void *state) {

  PyObject *out = NULL;
  KosIterRequestStatus status = iter_next_sync_ended_kept(1, &out);

  return kos_iter_route_status(ctx, KosContext_FRAME(ctx), status, out, 0,
                               resume, NULL, state);
}


KosOpResult KosContext_ThrowResumeRequest(
    KosContext *ctx,
    const KosIterRequest *req,
    PyObject *throw_typ,
    PyObject *throw_exc,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  return KosContext_ThrowResumeCached(ctx, req, NULL, throw_typ, throw_exc,
                                      resume, async_resume, state);
}


KosOpResult KosContext_ThrowResumeCached(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    PyObject *throw_typ,
    PyObject *throw_exc,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *out = NULL;
  KosIterRequestStatus status;

  if (req->kind != KOS_IREQ_KIND_PROVIDER) {
    int stepped_async;

    status = iter_throw_python(ctx, req, slot, throw_exc, &out,
                               &stepped_async);
    return kos_iter_route_status(ctx, frame, status, out, stepped_async,
                                 resume, async_resume, state);
  }

  switch (kos_iter_throw_provider(ctx, req->iter, req->islots, throw_typ,
                                  throw_exc, &out)) {
    case KOS_ITER_VALUE:
      status = KOS_IREQ_DELIVERED;
      break;
    case KOS_ITER_EXHAUSTED:
      Py_CLEAR(out);
      status = KOS_IREQ_EXHAUSTED;
      break;
    case KOS_ITER_INSTALLED:
    case KOS_ITER_INSTALLED_VALUE:
      /* A throw the ingress left raised for the installed frame is
         processed by the prologue, never threaded past: the resume is
         set and the prologue's raise phase delivers the exception
         inside the frame. */
      if (PyErr_Occurred()) {
        KosDynFrame_RESUME_KIND(frame) = resume;
        KosDynFrame_RESUME_STATE(frame) = state;
        return EVAL_REPROLOGUE();
      }
      status = KOS_IREQ_CONTINUES;
      break;
    case KOS_ITER_ERROR:
    default:
      status = KOS_IREQ_ERROR;
      break;
  }
  /* a provider steps the sync protocol */
  return kos_iter_route_status(ctx, frame, status, out, 0, resume,
                               async_resume, state);
}


KosOpResult KosContext_SendResumeRequest(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    const KosResumeKind *resume,
    const KosResumeKind *async_resume,
    void *state) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *out;
  KosIterRequestStatus status;
  int stepped_async;

  /* a provider's suite takes the value itself, and a send of nothing
     is a next for any iterator */
  if (KOS_IREQ_KIND_HAS_METHODS(req->kind)
      && req->send && req->send != Py_None) {
    status = iter_send_python(ctx, req, slot, &out, &stepped_async);
  } else {
    status = kos_iter_fetch(ctx, req, 1, &out);
    stepped_async = iter_request_stepped_async(ctx, frame, req, status);
  }

  return kos_iter_route_status(ctx, frame, status, out, stepped_async,
                               resume, async_resume, state);
}


KosOpResult KosContext_CloseResumeRequest(
    KosContext *ctx,
    const KosIterRequest *req,
    KosCacheSlot *slot,
    const KosResumeKind *closing,
    const KosResumeKind *closed,
    void *state,
    const KosResumeKind **used) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *out;
  KosIterRequestStatus status;

  if (req->kind == KOS_IREQ_KIND_PROVIDER) {
    PyObject *exc = PyObject_CallNoArgs(PyExc_GeneratorExit);
    KosOpResult r;

    if (! exc)
      return EVAL_RAISE();

    *used = closing;
    r = KosContext_ThrowResumeRequest(ctx, req, PyExc_GeneratorExit, exc,
                                      closing, NULL, state);
    Py_DECREF(exc);

    /* refused before it deferred with the GeneratorExit thrown: the
       provider has nothing left to close */
    if (r.kind == KOS_RES_RAISE
        && PyErr_ExceptionMatches(PyExc_GeneratorExit)) {
      PyErr_Clear();
      *used = closed;
      return EVAL_RETURN(Py_NewRef(Py_None));
    }
    return r;
  }

  /* a close method's answer is no step: it never ends in exhaustion */
  *used = closed;
  status = iter_close_python(ctx, req, slot, &out);
  return kos_iter_route_status(ctx, frame, status, out, 0, closed, NULL,
                               state);
}


/* What slot, a type's tp_iter or am_aiter, gives for iterable, held
   to the one rule every acquire has (iter_acquired_check): an
   iterator of either protocol, whichever method was asked. So an
   __aiter__ may give a sync iterator and an __iter__ an async one,
   and a result that is neither is refused here. */
static inline PyObject *iter_acquire_slot(
    unaryfunc slot,
    PyObject *iterable) {

  PyObject *res = slot(iterable);

  if (likely(res) && unlikely(iter_acquired_check(res) < 0))
    Py_CLEAR(res);
  return res;
}


/* iter_acquire_now for a class instance, or under demand: out of
   line, off the path of every other acquire. A class is asked for
   the method of the protocol the acquire takes, sync first under
   demand when it has both. */
static KOS_NOINLINE PyObject *iter_acquire_now_cold(
    PyObject *iterable,
    int in_demand,
    PyObject **meth) {

  PyTypeObject *tp = Py_TYPE(iterable);
  unaryfunc aiter = tp->tp_as_async ? tp->tp_as_async->am_aiter : NULL;
  int sync = tp->tp_iter && (! aiter || in_demand);

  if ((tp->tp_flags & Py_TPFLAGS_HEAPTYPE) && (sync || aiter)) {
    *meth = kos_instance_iter_target(
        iterable, sync ? KOS_INSTANCE_ITER : KOS_INSTANCE_AITER);
    if (*meth)
      return NULL;
  }
  if (aiter && ! sync)
    return iter_acquire_slot(aiter, iterable);
  if (tp->tp_iter)
    return iter_acquire_slot(tp->tp_iter, iterable);
  return PyObject_GetIter(iterable);
}


/**
   The iterator of iterable, when getting it runs no Koskari code: a
   provider is its own, then the async protocol, then the sync one,
   each type slot's result checked (iter_acquire_slot), and last the
   sequence fallback (PyObject_GetIter). The one
   statement of that order, for every acquire: the iter instructions,
   iter, for-each and the collector through KosContext_IterResume,
   and a held record's source through kos_iter_request_set_source. A
   class whose __iter__ or __aiter__ is a Koskari callable is not
   asked here: *meth is that method, borrowed, as
   kos_instance_iter_target finds it, for the caller to bind and call
   in an evaluator. ctx is the running evaluator's, whose demand state
   picks the sync protocol for an iterable with both, or NULL for a
   caller with none, which takes the async protocol.

   :return: a new reference; or NULL with *meth set; or NULL with
     *meth NULL and the error set
*/
static inline PyObject *iter_acquire_now(
    KosContext *ctx,
    PyObject *iterable,
    PyObject **meth) {

  PyTypeObject *tp = Py_TYPE(iterable);
  unaryfunc aiter;
  int in_demand;

  *meth = NULL;
  if (KosIter_Check(iterable))
    return Py_NewRef(iterable);

  aiter = tp->tp_as_async ? tp->tp_as_async->am_aiter : NULL;
  in_demand = aiter && ctx && kos_eval_in_demand(ctx);
  if (unlikely((tp->tp_flags & Py_TPFLAGS_HEAPTYPE) || in_demand))
    return iter_acquire_now_cold(iterable, in_demand, meth);

  if (aiter)
    return iter_acquire_slot(aiter, iterable);
  if (likely(tp->tp_iter))
    return iter_acquire_slot(tp->tp_iter, iterable);
  return PyObject_GetIter(iterable);
}


/* The acquire that binds meth, a class's Koskari method, to iterable
   (bind_special_method) and calls it in the running evaluator, its
   answer routed to resume. An answer in hand is held to the rule the
   resume holds a delivered one to (iter_acquired_check). */
static KOS_NOINLINE KosOpResult iter_acquire_call(
    KosContext *ctx,
    PyObject *iterable,
    PyObject *meth,
    const KosResumeKind *resume,
    void *state) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  PyObject *bound;
  PyObject *out;
  KosIterRequestStatus status;
  int binds = bind_special_method(iterable, meth, &bound);

  if (binds < 0)
    return EVAL_RAISE();
  status = iter_method_call_owned(
      ctx, bound, binds, iterable, NULL, NULL, &out);

  if (status == KOS_IREQ_DELIVERED
      && unlikely(iter_acquired_check(out) < 0)) {
    Py_DECREF(out);
    return EVAL_RAISE();
  }
  return kos_iter_route_status(ctx, frame, status, out, 0, resume, NULL,
                               state);
}


KosOpResult KosContext_IterResume(
    KosContext *ctx,
    PyObject *iterable,
    const KosResumeKind *resume,
    void *state) {

  PyObject *meth;
  PyObject *res = iter_acquire_now(ctx, iterable, &meth);

  if (likely(res))
    return EVAL_RETURN(res);
  if (meth)
    return iter_acquire_call(ctx, iterable, meth, resume, state);
  return EVAL_RAISE();
}


int kos_iter_request_set_source(KosIterRequest *req, PyObject *iterable) {

  PyObject *meth;
  PyObject *source = iter_acquire_now(NULL, iterable, &meth);

  if (source) {
    kos_iter_request_set_next(req, source);
    return 0;
  }
  if (! meth)
    return -1;

  /* asking calls a Koskari method, which the first request makes in
     its evaluator (iter_next_acquiring) */
  req->iter = Py_NewRef(iterable);
  req->islots = NULL;
  req->send = NULL;
  req->kind = KOS_IREQ_KIND_UNACQUIRED;
  return 0;
}


/**
   Run revive_await and normalize its outcome for eval_phase_entry: on
   KOS_RES_AWAIT tag the suspension and return the terminal result;
   otherwise set *mode (EXCEPTION on RAISE, NORMAL otherwise) and return
   EVAL_NORMAL.
*/
static KosOpResult entry_revive_await(
    KosContext *ctx,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc,
    KosEvalMode *mode,
    KosObligation *out_return) {

  KosOpResult ra = revive_await(ctx, send_val, throw_typ, throw_exc,
                                out_return);

  if (ra.kind == KOS_RES_AWAIT) {
    KosContext_SetSuspensionEvent(ctx, KOS_SUSP_AWAIT);
    KosContext_MarkSuspendedNotRunning(ctx);
    return ra;
  }
  *mode = (ra.kind == KOS_RES_RAISE) ? KOS_MODE_EXCEPTION : KOS_MODE_NORMAL;
  return EVAL_NORMAL();
}


/**
   Phase 0: the entry call a Python-boundary entry recorded on a fresh
   context. Takes it off the context and installs it on this context.
   A call of a non-yielding exact KosFunction installs the callee as
   the root frame, carrying frame_flags, and its return ends the
   drive; the install binds any argument shape, keywords included. Any
   other call (another callable, a generator) is made through
   KosContext_CallInto from a code-less root frame carrying resume and
   frame_flags, taken from frame_cache when the slot holds one; the
   slot is also the resume's state, so the resume returns the frame to
   it. A value back in hand is staged for the resume, which the entry
   phase delivers. An outcome other than an install is applied as the
   trampoline would apply it. Out of line so koskari_eval's own frame
   carries none of it.

   :return: EVAL_NORMAL when eval should proceed to the entry phase;
            terminal KosOpResult when eval should stop.
*/
static KOS_NOINLINE KosOpResult eval_phase_entry_call(KosContext *ctx) {

  const KosEntryCall *call = KosContext_ENTRY_CALL(ctx);
  PyObject *callable = call->callable;
  KosOpResult r;

  KosContext_ENTRY_CALL(ctx) = NULL;

  /* a non-generator function of any formals: the install binds any
     shape, so the arity is not compared, only the code's yield flag */
  if (Py_TYPE(callable) == KOS_EVALUATED_PYTYPE(KosFunctionType)
      && ! KosCode_YIELDS((KosCode *) KosFunction_CODE(callable))) {

    /* The chain is empty, so the install inherits no demand bit; the
       recorded flags go onto the root frame it pushed. */
    r = KosFunction_Install(ctx, callable, call->args, call->nargs,
                            call->kwnames, 0);
    if (r.kind == KOS_RES_NORMAL || r.kind == KOS_RES_POLL) {
      KOS_TRACE_EVENTS_INC(KOS_TE_ENTRY_ROOT_INSTALL);
      KosDynFrame_FLAGS(KosContext_FRAME(ctx)) |= call->frame_flags;
      return EVAL_NORMAL();
    }

  } else {
    int cached = call->frame_cache && *call->frame_cache;

    /* The root frame comes from the wrapper's slot when it holds one;
       the slot is the resume's state, so the resume returns the frame
       to it. */
    r = KosContext_CallInto(ctx, callable, call->args, call->nargs,
                            call->kwnames, call->resume, call->frame_cache,
                            call->frame_flags, call->frame_cache, 0);

    /* The chain was empty, so a live frame now means the root frame
       was installed; neither a failed call nor a value in hand takes
       it down. */
    if (cached && KosContext_FRAME(ctx))
      KOS_TRACE_EVENTS_INC(KOS_TE_ENTRY_ROOT_CACHED);
    if (r.kind == KOS_RES_NORMAL || r.kind == KOS_RES_REPROLOGUE)
      return EVAL_NORMAL();
  }

  r = apply_kos_op_result(ctx, r);
  if (r.kind == KOS_RES_DISPATCH || r.kind == KOS_RES_REPROLOGUE)
    return EVAL_NORMAL();
  return r;
}


/**
   Phase 1: entry and revive normalization.

   Determines the initial KosEvalMode by dispatching through the current
   suspension state and send_val/throw_exc arguments.  Handles the EXCEPTION
   outcome in-place via eval_event_raise (the raise ingress).  Clears
   suspension event after mode selection.

   :param mode_out: Receives the resolved KosEvalMode on EVAL_NORMAL return.
   :return: EVAL_NORMAL when the dispatch loop should proceed;
            terminal KosOpResult when eval should stop.
*/
static KosOpResult eval_phase_entry(
    KosContext *ctx,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc,
    KosEvalMode *mode_out) {

  KosEvalMode mode = KOS_MODE_NORMAL;
  KosObligation resume_return;

  resume_return.kind = KOS_OB_NONE;
  if (send_val == NULL && throw_typ == NULL && throw_exc == NULL) {
    SAYF("[eval] phase_entry branch: send/throw all NULL, suspend=%d\n",
         KosContext_SuspensionEvent(ctx));
    switch (KosContext_SuspensionEvent(ctx)) {
      case KOS_SUSP_NONE:
        mode = KOS_MODE_NORMAL;
        break;
      case KOS_SUSP_AWAIT:
        if (KosContext_PythonAwaitIter(ctx)) {
          mode = KOS_MODE_NORMAL;
        } else {
          KosOpResult _ra = entry_revive_await(ctx, Py_None, NULL, NULL,
                                               &mode, &resume_return);
          if (_ra.kind == KOS_RES_AWAIT)
            return _ra;
        }
        break;
      case KOS_SUSP_YIELD:
        /* anext() passes NULL for send; treat as Py_None per async gen protocol */
        SAY("[eval] phase_entry -> revive_yield(Py_None)");
        mode = revive_yield(ctx, Py_None, throw_typ, throw_exc);
        break;
      default:
        mode = KOS_MODE_NORMAL;
        break;
    }

  } else {
    SAYF("[eval] phase_entry branch: send_val=%p throw_typ=%p throw_exc=%p "
         "suspend=%d\n",
         (void *) send_val, (void *) throw_typ, (void *) throw_exc,
         KosContext_SuspensionEvent(ctx));
    switch (KosContext_SuspensionEvent(ctx)) {
      case KOS_SUSP_YIELD:
        SAY("[eval] phase_entry -> revive_yield(send_val)");
        mode = revive_yield(ctx, send_val, throw_typ, throw_exc);
        break;
      case KOS_SUSP_WIND:
        /* no yield to revive yet: the goal that enters the generator's
           winders delivers what this entry sends after the last enter */
        kos_xfer_goal_take_entry(ctx, send_val, throw_exc);
        break;
      case KOS_SUSP_AWAIT:
      default: {
        KosOpResult _ra = entry_revive_await(ctx, send_val, throw_typ,
                                             throw_exc, &mode,
                                             &resume_return);
        if (_ra.kind == KOS_RES_AWAIT)
          return _ra;
        break;
      }
    }
  }
  KosContext_ClearSuspensionEvent(ctx);

  if (mode == KOS_MODE_EXCEPTION) {
    KosOpResult pr = eval_event_raise(ctx);
    SAYF("[eval] phase_entry eval_event_raise kind=%d\n", (int) pr.kind);

    /* A RESUME answer leaves the failure pending for the prologue's
       error offer, which delivers it to the live frame's resume. */
    if (pr.kind == KOS_RES_REPROLOGUE || pr.kind == KOS_RES_RESUME) {
      *mode_out = KOS_MODE_NORMAL;
      return EVAL_NORMAL();
    }
    /* AWAIT (through the await event) / RAISE / FATAL are terminal */
    return pr;
  }

  /* The revive completed a node whose leave had a return, break, or
     continue stored on it (a wind whose after thunk tail-called the
     awaitable has no frame to return through). With that node gone,
     the transfer continues instead of the frame's bytecode. The answer
     has been through its event: a RAISE is terminal, as is an AWAIT,
     which the await event has recorded or, under demand, refused;
     anything else goes on to dispatch. */
  if (mode == KOS_MODE_NORMAL && resume_return.kind == KOS_OB_RETURN) {
    KosOpResult rr = KosEval_ResumeReturn(ctx, &resume_return);
    switch (rr.kind) {
    case KOS_RES_RESUME:
      /* staged for the prologue's delivery step, as the trampoline
         applies a RESUME answer; a NULL leaves a failure pending */
      if (rr.val)
        KosContext_StageDelivery(ctx, rr.val);
      *mode_out = KOS_MODE_NORMAL;
      return EVAL_NORMAL();
    case KOS_RES_NORMAL:
    case KOS_RES_REPROLOGUE:
    case KOS_RES_DISPATCH:
    case KOS_RES_POLL:
      *mode_out = KOS_MODE_NORMAL;
      return EVAL_NORMAL();
    default:
      return rr;
    }
  }

  /* A revive that found the top frame waiting on a resume staged the
     sent value in the pending slot; the trampoline's first prologue
     pass delivers it. */
  *mode_out = mode;
  return EVAL_NORMAL();
}


/**
   Phase 2: transfer goal drive.

   Drives the active transfer goal as far as the chain allows.  When no
   frame and no hook remain after draining, emits a terminal RETURN(None)
   and marks the context dead.  Abandonment outcomes from the raise
   ingress (AWAIT / RAISE / FATAL) are terminal here, an AWAIT having
   been through the await event.

   :return: EVAL_NORMAL when the dispatch loop should start;
            terminal KosOpResult when eval should stop.
*/
static KosOpResult eval_phase_transfer(KosContext *ctx) {

  KosOpResult xfer = kos_eval_drain_goal(ctx);

  if (xfer.kind == KOS_RES_REPROLOGUE)
    return EVAL_NORMAL();
  if (xfer.kind == KOS_RES_RESUME) {
    /* staged for the prologue's delivery step, as the trampoline
       applies a RESUME answer; a NULL leaves a failure pending */
    if (xfer.val)
      KosContext_StageDelivery(ctx, xfer.val);
    return EVAL_NORMAL();
  }
  if (xfer.kind != KOS_RES_NORMAL)
    return xfer;  /* AWAIT / RAISE / FATAL */

  if (! KosContext_FRAME(ctx)) {
    kos_eval_mark_context_dead(ctx);
    Py_INCREF(Py_None);
    ctx->terminal = 1;
    return EVAL_RETURN(Py_None);
  }

  return EVAL_NORMAL();
}


/**
   Present a yielded value once its generator's span rests: the
   consumer is the live frame, and its resume takes the element (a
   for-each step, a next request, a yield-from over a provider), else
   nobody, and the yield leaves the evaluator. Never a search outward:
   a frame waiting on its own step sits between the producer and any
   enclosing region. flattened is whether the generator ran on a
   consumer's chain, read from its GEN before the freeze took the GEN
   off that chain: such a generator's yield never leaves the evaluator,
   and one that finds no resume answers a raw RAISE with a SystemError
   set. val is consumed.
*/
KOS_OP_INLINE KosOpResult eval_yield_present(
    KosContext *ctx,
    PyObject *val,
    const int flattened) {

  if (iter_frame_has_resume(ctx))
    return iter_deliver_to_resume(ctx, val, 0);

  if (unlikely(flattened)) {
    /* The freeze found no consumer for a generator that had one:
       never leave the evaluator with a terminal YIELD for it. */
    Py_DECREF(val);
    PyErr_SetString(PyExc_SystemError,
                    "flattened generator yield found no consumer");
    return EVAL_RAISE();
  }

  /* Only a yield that stops the evaluator leaves the context not
     running; a delivered yield keeps threading, and the context stays
     RUNNING so the context's GC traverse keeps visiting the live state. */
  KosContext_MarkSuspendedNotRunning(ctx);
  KosContext_SetSuspensionEvent(ctx, KOS_SUSP_YIELD);
  ctx->terminal = 1;
  return EVAL_YIELD(val);
}


/**
   The rest of a yield whose span held winders, each now left: rest the
   span, which lists and takes out nothing more, and present the value.
   Reached from the yield itself when no leave ran a frame, and through
   eval_goal_yielded when the goal's last leave is done. Answers
   RESUME, the terminal YIELD, FATAL when the span could not rest, or
   a raw RAISE when a flattened generator's yield found no consumer;
   never AWAIT or REPROLOGUE. val is consumed.
*/
static KOS_NOINLINE KosOpResult eval_yield_wound(
    KosContext *ctx,
    KosDynGen *gen,
    PyObject *val) {

  const int flattened = KosDynGen_IS_FLATTENED(gen);

  if (kos_dyn_gen_freeze_wound(ctx, gen) < 0) {
    Py_DECREF(val);
    return EVAL_FATAL();
  }
  return eval_yield_present(ctx, val, flattened);
}


/**
   A winding goal's YIELD answer, from the run that left the span's
   last winder after the yield's own pass (kos_eval_drain_goal,
   kos_eval_goal_thread): the running frame's GEN rests the span and
   the value is presented (eval_yield_wound). With no GEN the answer is
   a raw RAISE with the lookup's error set, and so is a flattened
   generator's yield that found no consumer; the caller routes either
   as it routes its other raises. val is consumed.
*/
static KosOpResult eval_goal_yielded(KosContext *ctx, PyObject *val) {

  KosDynGen *gen = kos_dyn_yield_gen(ctx);

  if (! gen) {
    Py_DECREF(val);
    return EVAL_RAISE();
  }
  return eval_yield_wound(ctx, gen, val);
}


/**
   The freeze did not rest the span: frozen is its answer, and val is
   consumed. A span that holds a dyn-wind or a dyn-with has each left
   before the value is presented, innermost first, through a goal run
   from here. A leave that runs a frame or awaits ends the pass with
   that answer, already through the ingress, and the goal's last step
   answers the yield through eval_goal_yielded. An effect list or a
   goal that could not be sized raises at the yield, through the
   ingress too. The answer is the yield's own, whatever it is: this
   never goes back into eval_event_yield, which folds into the YIELD
   row.
*/
static KOS_NOINLINE KosOpResult eval_yield_unfrozen(
    KosContext *ctx,
    PyObject *val,
    int frozen) {

  if (frozen == 1) {
    KosDynGen *gen = kos_dyn_find_gen(ctx);
    KosXferGoal *goal = kos_dyn_gen_wind_out_begin(ctx, gen, val);
    KosOpResult r;

    Py_DECREF(val);
    if (! goal)
      return kos_eval_walk_outcome(ctx, EVAL_RAISE());

    r = kos_xfer_goal_run_kept(ctx, goal);
    if (r.kind == KOS_RES_YIELD)
      r = eval_yield_wound(ctx, gen, r.val);
    return kos_eval_walk_outcome(ctx, r);
  }

  Py_DECREF(val);
  /* -2: the freeze's effect list could not be sized, and nothing
     has changed, so the yield raises where it stands */
  if (frozen == -2)
    return kos_eval_walk_outcome(ctx, EVAL_RAISE());
  return EVAL_FATAL();
}


/**
   Centralized YIELD handler.  Freezes gen (the running frame's GEN,
   from kos_dyn_yield_gen), delivers to the live frame's resume when
   there is one, and otherwise marks the generator dead-after-yield and
   tags the suspension event.  val is a new reference; ownership
   transfers to the caller or consumer.

   A yield delivered to a flattened consumer answers RESUME: the
   consumer frame's resume takes the element through the relay, by
   tail call from the YIELD row's thread function. A yield with no
   consumer on the chain is the terminal EVAL_YIELD the adapters run.
*/
static KosOpResult eval_event_yield(
    KosContext *ctx,
    KosDynGen *gen,
    PyObject *val) {

  /* No flush here: the freeze's retarget flushes the outgoing frame's
     pcs when it switches to the consumer's. */
  SAYF("[eval] post_opcode KOS_RES_YIELD -> freeze gen=%p dyn_top=%p\n",
       (void *) gen, (void *) KosContext_DYN_TOP(ctx));
  {
    /* read before the freeze, which takes the GEN off its consumer */
    const int flattened = KosDynGen_IS_FLATTENED(gen);
    int frozen = kos_dyn_gen_freeze(ctx, gen);
    KosOpResult r;

    if (unlikely(frozen != 0))
      return eval_yield_unfrozen(ctx, val, frozen);

    /* a flattened yield that found no consumer raises at the frame
       the freeze surfaced, through the ingress as every answer from
       here is */
    r = eval_yield_present(ctx, val, flattened);
    if (unlikely(r.kind == KOS_RES_RAISE))
      return kos_eval_walk_outcome(ctx, r);
    return r;
  }
}


/**
   Refuse, under demand, the suspension of the Python awaitable whose
   await iterator the eager step stored on ctx (kos_demand_refuse_await).
   A value it answers completes the await where it stood
   and evaluation goes on: *recovered is set and the answer is
   REPROLOGUE, or what resuming a return stored on a finished leave
   answered, which has been through its event. An error it raises, the
   violation left uncaught included, is set for the raise ingress. Out
   of line: a refusal is never on a hot path.
*/
static KOS_NOINLINE KosOpResult await_refuse_thrown(
    KosContext *ctx,
    int *recovered) {

  /* held across the throws, which can run user code */
  PyObject *await_iter = Py_NewRef(KosContext_PY_AWAIT_ITER(ctx));
  PyObject *answer = kos_demand_refuse_await(await_iter);
  KosObligation stored;
  KosOpResult ra;

  *recovered = 0;
  stored.kind = KOS_OB_NONE;

  Py_DECREF(await_iter);
  KosContext_PythonAwaitClearIter(ctx);
  if (! answer)
    return EVAL_RAISE();

  KosContext_PythonResumeSet(ctx, answer);
  ra = revive_await(ctx, NULL, NULL, NULL, &stored);
  if (ra.kind != KOS_RES_NORMAL)
    return EVAL_RAISE();

  *recovered = 1;
  if (stored.kind == KOS_OB_RETURN) {
    KosOpResult rr = KosEval_ResumeReturn(ctx, &stored);

    switch (rr.kind) {
    case KOS_RES_RESUME:
      if (rr.val)
        KosContext_StageDelivery(ctx, rr.val);
      return EVAL_REPROLOGUE();
    case KOS_RES_NORMAL:
    case KOS_RES_REPROLOGUE:
    case KOS_RES_DISPATCH:
    case KOS_RES_POLL:
      return EVAL_REPROLOGUE();
    default:
      return rr;
    }
  }
  return EVAL_REPROLOGUE();
}


/**
   Centralized AWAIT handler.  Demand-checks, marks suspended, and tags the
   suspension event.  val ownership transfers on success, or is released on
   demand denial.  A denial throws the violation into a Python awaitable
   in flight, which may answer with a value (await_refuse_thrown); with
   none in flight, or with no such answer, it raises through the unwind.
   A leave the unwind runs may suspend in turn: that await is denied the
   same way, until the unwind answers something other than an await.
*/
static KosOpResult eval_event_await(KosContext *ctx, PyObject *val) {
  while (kos_eval_in_demand(ctx)) {
    Py_DECREF(val);
    KosContext_FLAGS(ctx) &= ~KOS_CTX_DEAD;
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;

    if (KosContext_PY_AWAIT_ITER(ctx)) {
      int recovered;
      KosOpResult rt = await_refuse_thrown(ctx, &recovered);

      if (recovered)
        return rt;
    } else {
      kos_demand_set_sync_violation(
          "async suspension is not allowed in demand");
    }
    KosOpResult rs;
    KOS_TRACE_POST_OP_WRAP(event_raise, rs = process_raise(ctx));
    if (rs.kind != KOS_RES_AWAIT)
      return rs;

    /* a leave the unwind ran suspended: refused in its turn */
    val = rs.val;
  }

  KosContext_MarkSuspendedNotRunning(ctx);
  KOS_TRACE_POST_OP_WRAP(event_await,
      KosContext_SetSuspensionEvent(ctx, KOS_SUSP_AWAIT));
  ctx->terminal = 1;
  return EVAL_AWAIT(val);
}


/**
   Unwind handler.  Called from eval_event_return when try/with/wind nodes
   sit above the frame (DYN_TOP != FRAME).  Runs the transition walk to clear
   them, then delegates to eval_event_return_at_frame.  val consumed.
*/
static inline KosOpResult eval_event_return_unwind(
    KosContext *ctx,
    PyObject *val) {

  KosOpResult unw = kos_dyn_unwind_return(ctx, KosContext_FRAME(ctx), val,
                                          KOS_PENDING_RETURN_FRAME);

  /* a FINALLY took the return, a leave is in flight with val stored, or
     a leave raised; the walk consumed val on each */
  if (unw.kind != KOS_RES_NORMAL)
    return kos_eval_walk_outcome(ctx, unw);

  return eval_event_return_at_frame(ctx, val);
}


/**
   Case-1 return predicate: parent is a plain Koskari frame, so the return
   is a straight frame-to-frame pop with no node deliveries.  Assumes
   DYN_TOP == FRAME is already established.  The single definition, shared
   by eval_event_return_at_frame; kos_return_deliver tests the recorded
   KOS_FRAME_PARENT_IS_FRAME and the parent's code and resume itself.

   eval_plain_return loads the live registers from the parent, pushes
   the value and returns EVAL_DISPATCH(), bypassing the prologue entirely. Both
   conjuncts below guard that, for separate reasons: without code there
   is nothing to dispatch, and with a resume pending the prologue is
   what would have delivered the value to it. A bytecode frame can
   carry a resume (the for-each store resume sits on one), so neither
   check implies the other.
*/
static inline int kos_return_parent_is_plain(KosDynNode *parent) {
  return parent
      && KosDynNode_IS_FRAME(parent)
      && KosDynFrame_CODE((KosDynFrame *) parent)
      && ! KosDynFrame_RESUME_KIND((KosDynFrame *) parent);
}


/**
   kos_dynframe_free with the frame-cache offer inline: the returning
   frame's fn tag is taken here and the frame offered to its function's
   cache without leaving the unit. A refused offer, a frame flagged for
   a native holder's cache, or an untagged frame falls to
   kos_dynframe_free, which skips the offer since the tag is gone.
*/
KOS_OP_INLINE void kos_dynframe_free_fast(KosDynFrame *frame) {

  /* a plain frame-to-frame return carries no resume; the clear stays
     out of line for the frames that do */
  if (unlikely(KosDynFrame_RESUME_KIND(frame)))
    kos_dynframe_clear_resume(frame);

  {
    PyObject *fn = KosDynFrame_FN(frame);
    if (likely(fn)
        && ! (KosDynFrame_FLAGS(frame) & KOS_FRAME_RETURN_TO_CACHE)) {
      int cached;

      KosDynFrame_FN(frame) = NULL;
      cached = KosFunction_CacheFrame(fn, frame);
      Py_DECREF(fn);
      if (likely(cached))
        return;
    }
  }
  kos_dynframe_free(frame);
}


/**
   NG fast path: plain Koskari frame-to-frame return.

   Inline retarget from child (being freed) to parent.  Skips the chain
   walk and the flush (frame is freed).  val consumed.
*/
/**
   The frame-to-frame return's retarget: the parent, a known FRAME
   node, becomes dyn_top and every live register is read straight from
   it, no chain walk and no flush (child is freed), then child goes,
   offered to its function's cache.
*/
KOS_OP_INLINE void eval_frame_return_retarget(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent) {

  KosContext_DYN_TOP(ctx) = parent;
  KosContext_LoadFrame(ctx, (KosDynFrame *) parent, &KosDynNode_STACK(parent),
                       KosDynNode_NS(parent));
  kos_dynframe_free_fast((KosDynFrame *) child);
}


KOS_OP_INLINE KosOpResult eval_plain_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    PyObject *val) {

  eval_frame_return_retarget(ctx, child, parent);

  if (KosContext_StackPUSH(ctx, val) < 0)
    return EVAL_FATAL();

  /* No control-returned hook: parent (now dyn_top) is a frame, and a
     WITH beneath it is parent's own extent, pending or not, whose hook
     runs when parent itself returns. No PyErr is set, no goal is active,
     and parent has no resume (the case-1 guard), so the trampoline can
     thread directly -- no prologue re-entry. */
  return EVAL_DISPATCH();
}


/**
   Region-parent return predicate: the frame returns into a chain node
   that passes a callee's value through to the frame beneath it -- any
   node that is not itself a frame or a generator, beneath a frame
   with no resume waiting (a stepping loop's frame takes the value as
   its step's element instead). Every retarget fact is cache-available:
   the back frame recorded at install, the freed segment's displaced
   owning slot, and the node's namespace fill. A node that reacts to
   control returning into it says so with KOS_DYN_CAP_LEAVES and
   the transition runs its hook; the rest take the value and nothing
   more. Any missing fact falls through to the general path, mirroring
   the cache-or-walk split in kos_dyn_resync_after_pop.
*/
KOS_OP_INLINE int kos_return_is_region(
    KosContext *ctx,
    KosDynNode **out_child,
    KosDynNode **out_parent,
    KosDynFrame **out_ft) {

  KosDynNode *child = (KosDynNode *) KosContext_FRAME(ctx);
  KosDynNode *parent;
  KosDynFrame *ft;

  if (! child || KosContext_DYN_TOP(ctx) != child)
    return 0;

  /* a prompt parent never arrives: kos_return_deliver takes it first */
  parent = KosDynNode_PARENT(child);
  if (! parent
      || KosDynNode_IS_FRAME(parent)
      || KosDynNode_IS_GEN(parent))
    return 0;

  /* Same two conjuncts as kos_return_parent_is_plain, for the frame
     eval_region_return will dispatch on. */
  ft = (KosDynFrame *) KosDynFrame_BACK_FRAME(child);
  if (! ft
      || ! KosDynNode_IS_FRAME((KosDynNode *) ft)
      || ! KosDynFrame_CODE(ft)
      || KosDynFrame_RESUME_KIND(ft))
    return 0;

  if (! KosDynNode_STACK(child)
      || ! KosSegment_BACK(KosDynNode_STACK(child))
      || ! KosDynNode_NS(parent))
    return 0;

  *out_child = child;
  *out_parent = parent;
  *out_ft = ft;
  return 1;
}


/**
   Region-parent return transition, once kos_return_is_region holds:
   retarget straight from the cached facts, free the callee, push the
   value on the region's segment, then let a node that hooks control
   returns react (the hook ends in kos_eval_delivery_done); a node
   without the hook dispatches directly. val consumed.
*/
KOS_OP_INLINE KosOpResult eval_region_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    KosDynFrame *ft,
    PyObject *val) {

  KosContext_DYN_TOP(ctx) = parent;
  KosContext_LoadFrame(ctx, ft, KosSegment_BACK(KosDynNode_STACK(child)),
                       KosDynNode_NS(parent));
  kos_dynframe_free((KosDynFrame *) child);

  if (KosContext_StackPUSH(ctx, val) < 0)
    return EVAL_FATAL();

  if (KosDynNode_HAS_CAP(parent, KOS_DYN_CAP_LEAVES))
    return kos_eval_post_opcode_control_returned_after_hook(ctx);
  return kos_eval_delivery_done(ctx);
}


/**
   Region-resume return predicate: the frame returns into a chain node
   that is not a frame or a generator and hooks no control return,
   beneath a frame waiting on a resume. The shape is a frame installed
   under a region whose frame waits on a resume, as a provider's
   code-less step frame or its in-hand call of a Koskari function under
   a for-each region with the loop frame's step resume already set.
   The retarget facts are the cached ones kos_return_is_region needs.
   A hooked node (WITH, WIND) or any missing fact falls through to the
   general path.
*/
KOS_OP_INLINE int kos_return_is_region_resume(
    KosContext *ctx,
    KosDynNode **out_child,
    KosDynNode **out_parent,
    KosDynFrame **out_ft) {

  KosDynNode *child = (KosDynNode *) KosContext_FRAME(ctx);
  KosDynNode *parent;
  KosDynFrame *ft;

  if (! child || KosContext_DYN_TOP(ctx) != child)
    return 0;

  parent = KosDynNode_PARENT(child);
  if (! parent
      || KosDynNode_IS_FRAME(parent)
      || KosDynNode_IS_GEN(parent)
      || KosDynNode_HAS_CAP(parent, KOS_DYN_CAP_LEAVES))
    return 0;

  ft = (KosDynFrame *) KosDynFrame_BACK_FRAME(child);
  if (! ft
      || ! KosDynNode_IS_FRAME((KosDynNode *) ft)
      || ! KosDynFrame_CODE(ft)
      || ! KosDynFrame_RESUME_KIND(ft))
    return 0;

  if (! KosDynNode_STACK(child)
      || ! KosSegment_BACK(KosDynNode_STACK(child))
      || ! KosDynNode_NS(parent))
    return 0;

  *out_child = child;
  *out_parent = parent;
  *out_ft = ft;
  return 1;
}


/**
   Region-resume return transition, once kos_return_is_region_resume
   holds: with val already settled, retarget straight from the cached
   facts as eval_region_return does, free the callee, then take the
   resume pair off ft (cleared, as the delivery step clears it) and
   return 1: the caller tail-calls the resume with val. The resume is
   entered with the region at dyn_top, which kos_iter_step_finish
   relies on. val is pushed on no stack. Returns 0 when val still
   needs settling and nothing was touched, so the general return path
   applies; returns -1 with PyErr set and val released when the
   classification fails.
*/
KOS_OP_INLINE int eval_region_resume_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    KosDynFrame *ft,
    PyObject *val,
    const KosResumeKind **out_resume,
    void **out_state) {

  switch (KosEval_ResultIsValue(val)) {
    case 1:
      break;
    case 0:
      return 0;  /* needs settling: the delivery step owns that */
    default:
      Py_DECREF(val);
      return -1;
  }

  KosContext_DYN_TOP(ctx) = parent;
  KosContext_LoadFrame(ctx, ft, KosSegment_BACK(KosDynNode_STACK(child)),
                       KosDynNode_NS(parent));
  kos_dynframe_free((KosDynFrame *) child);

  *out_resume = KosDynFrame_RESUME_KIND(ft);
  *out_state = KosDynFrame_RESUME_STATE(ft);
  KosDynFrame_RESUME_KIND(ft) = NULL;
  KosDynFrame_RESUME_STATE(ft) = NULL;
  return 1;
}


/**
   Prompt-parent return: child, the frame at dyn_top, sits on the
   prompt parent -- a reset's body, or a shift's handler called above
   the reset's prompt, returned. The frame on a prompt ends the prompt:
   both go, and the value is the reset's, delivered to whatever is
   below as any callee's return is. A prompt at the root of a context
   ends the context, as a root generator does. val consumed.
*/
KOS_OP_INLINE KosOpResult eval_prompt_return(
    KosContext *ctx,
    KosDynNode *child,
    KosDynNode *parent,
    PyObject *val) {

  KosDynNode *below = KosDynNode_PARENT(parent);
  KosDynFrame *ft = (KosDynFrame *) KosDynFrame_BACK_FRAME(child);

  /* Frame and prompt go in one step when every retarget fact is
     recorded: the frame live when the returning one was installed,
     the slot its segment displaced (a prompt owns no segment, so
     that is the slot live under the prompt), and the namespace the
     node under the prompt carries. A missing fact takes the two
     general pops below. */
  if (likely(below
             && ft
             && KosDynNode_STACK(child)
             && KosSegment_BACK(KosDynNode_STACK(child))
             && KosDynNode_NS(below))) {
    KosContext_DYN_TOP(ctx) = below;
    KosContext_LoadFrame(ctx, ft, KosSegment_BACK(KosDynNode_STACK(child)),
                         KosDynNode_NS(below));
    kos_dynframe_free_fast((KosDynFrame *) child);
    kos_dynprompt_free((KosDynPrompt *) parent);

    /* a bytecode frame with no resume takes the value on its stack,
       and a node that hooks no control return has nothing to run */
    if (likely(KosDynFrame_CODE(ft)
               && ! KosDynFrame_RESUME_KIND(ft)
               && ! KosDynNode_HAS_CAP(below, KOS_DYN_CAP_LEAVES))) {
      if (KosContext_StackPUSH(ctx, val) < 0)
        return EVAL_FATAL();
      return kos_eval_delivery_done(ctx);
    }
    return eval_parent_return_deliver(ctx, val);
  }

  if (unlikely(kos_dyn_pop_frame(ctx) < 0
               || kos_dyn_pop_prompt(ctx, (KosDynPrompt *) parent) < 0)) {
    Py_DECREF(val);
    return EVAL_FATAL();
  }
  if (! KosContext_DYN_TOP(ctx)) {
    KosContext_MarkDeadAfterReturn(ctx);
    ctx->terminal = 1;
    return EVAL_RETURN(val);
  }
  return eval_parent_return_deliver(ctx, val);
}


/**
   The delivery of a RETURN from the frame at dyn_top onto the prompt
   it sits on, which kos_return_deliver established before its tail
   call here. val is the owned return value; insn is unused.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult kos_return_deliver_prompt(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  KosDynNode *child = (KosDynNode *) KosContext_FRAME(ctx);
  KosOpResult r;

  (void) insn;

  KOS_TRACE_TRAMPOLINE_STEP();
  KOS_TRACE_POST_OP_WRAP(return_event,
      r = eval_prompt_return(ctx, child, KosDynNode_PARENT(child), val));
  if (likely(r.kind == KOS_RES_DISPATCH))
    RESULT_CONTINUE(ctx);
  if (r.kind == KOS_RES_RESUME)
    TAILCALL(kos_eval_resume_live, ctx, NULL, r.val);
  if (r.kind == KOS_RES_REPROLOGUE)
    TAILCALL(kos_eval_prologue, ctx, NULL, NULL);
  return r;
}


/**
   Unified RETURN dispatch.  Called when DYN_TOP == FRAME — no try/with/wind
   nodes above it (either naturally, or after the unwind walk completes).

   Reads PARENT(FRAME) and dispatches to the correct terminus.  GEN is
   transparent: kos_dyn_teardown_gen_exhausted pops the frame and GEN together,
   then the consumer node above the GEN is the real terminus.  val consumed.
*/
static KosOpResult eval_event_return_at_frame(
    KosContext *ctx,
    PyObject *val) {

  KosDynNode *child = (KosDynNode *) KosContext_FRAME(ctx);
  KosDynNode *parent = KosDynNode_PARENT(child);

  /* Case 1: plain frame-to-frame — the dominant hot path.  Normally taken
     by the dispatch-loop fast arm before reaching here; this remains the
     terminus for producers that arrive by other routes (the unwind walk,
     the python adapters). */
  if (likely(kos_return_parent_is_plain(parent))) {
    KosOpResult r;
    KOS_TRACE_POST_OP_WRAP(parent_return,
        r = eval_plain_return(ctx, child, parent, val));
    return r;
  }

  /* Case 2: gen parent -- the flattened generator returned. The GEN
     sits on whatever the consumer frame had at dyn_top (the frame
     itself, a for-each region, an extent such as a try), and the
     frame's resume takes the end once the generator's frame and GEN
     are gone. */
  if (parent && KosDynNode_IS_GEN(parent)) {
    if (! KosDynNode_PARENT(parent)) {
      KosContext_MarkDeadAfterReturn(ctx);
      ctx->terminal = 1;
      return EVAL_RETURN(val);
    }

    if (kos_dyn_teardown_gen_exhausted(ctx) < 0) {
      Py_DECREF(val);
      return EVAL_FATAL();
    }
    if (iter_frame_has_resume(ctx))
      return iter_deliver_to_resume(ctx, val, 1);
    PyErr_SetString(PyExc_RuntimeError,
                    "generator returned into a frame with no resume"
                    " awaiting it");
    Py_DECREF(val);
    return EVAL_FATAL();
  }

  /* Case 2b: prompt parent. Normally taken by kos_return_deliver's own
     arm; this is the terminus for the other routes, as case 1 is. */
  if (parent && KosDynNode_IS_PROMPT(parent))
    return eval_prompt_return(ctx, child, parent, val);

  /* Case 3: any other non-NULL, non-GEN parent (WIND, TRY, WITH, a
     for-each region, native frame, etc.) -- pop the callee frame and
     let eval_parent_return_deliver handle the context transition and
     any control-return hooks. A provider's grafted invoke returning
     under a stepping region arrives here: the loop frame's step resume
     takes the value as the element. */
  if (parent) {
    if (unlikely(kos_dyn_pop_frame(ctx) < 0)) {
      Py_DECREF(val);
      return EVAL_FATAL();
    }
    return eval_parent_return_deliver(ctx, val);
  }

  /* Case 4: no parent — root frame, eval done. */
  KosContext_MarkDeadAfterReturn(ctx);
  ctx->terminal = 1;
  return EVAL_RETURN(val);
}


/**
   The RETURN handler.  Guards on DYN_TOP == FRAME (no try/with/wind
   unwind needed), then dispatches via eval_event_return_at_frame.  When
   the guard fails, the unwind walk in eval_event_return_unwind handles
   it and converges on the same dispatch on completion.  val consumed.
*/
static inline KosOpResult eval_event_return(
    KosContext *ctx,
    PyObject *val) {

  if (unlikely(KosContext_DYN_TOP(ctx)
               != (KosDynNode *) KosContext_FRAME(ctx)))
    return eval_event_return_unwind(ctx, val);

  return eval_event_return_at_frame(ctx, val);
}


/**
   Resume a return that was stored on a node whose leave went
   asynchronous, now that the node is gone. See eval.h.
*/
KosOpResult KosEval_ResumeReturn(KosContext *ctx, KosObligation *ob) {

  PyObject *val = ob->u.ret.value;
  KosPendingReturnKind kind = (KosPendingReturnKind) ob->u.ret.path;

  ob->kind = KOS_OB_NONE;
  ob->u.ret.value = NULL;

  /* The node is gone, so the walk from the returning frame continues
     past it: further nodes may suspend again and store the value once
     more, or the walk reaches the frame and delivers. */
  switch (kind) {
  case KOS_PENDING_RETURN_FRAME:
    return eval_event_return(ctx, val);

  case KOS_PENDING_RETURN_BREAK:
  case KOS_PENDING_RETURN_CONTINUE: {
    /* The loop walk finishes in the loop's own frame with the pc set,
       so its NORMAL is a re-entry of that frame, not a boundary. */
    KosOpResult lr = kos_eval_walk_outcome(
        ctx, kos_dyn_unwind_to_loop(
            ctx,
            (kind == KOS_PENDING_RETURN_BREAK)
                ? KOS_XFER_EVENT_BREAK : KOS_XFER_EVENT_CONTINUE,
            val));
    if (lr.kind == KOS_RES_NORMAL)
      return EVAL_REPROLOGUE();
    return lr;
  }

  default:
    Py_DECREF(val);
    PyErr_SetString(PyExc_SystemError, "pending return with no return path");
    return kos_eval_walk_outcome(ctx, EVAL_RAISE());
  }
}


/**
   Return into the WIND or WITH at dyn_top after a CONTROL_RETURNED
   delivery.

   Inline early exit: a frame-topped chain has no hook work. The hook
   belongs to the WITH or WIND node that is current once its installed
   callee (an __enter__, an __exit__, a thunk) has popped; a frame whose
   parent is a pending WITH is that callee itself, and a return into it
   from its own callees must leave the pending phase alone.
*/
static KosOpResult kos_eval_post_opcode_control_returned_after_hook(
    KosContext *ctx) {

  KosDynNode *node = KosContext_DYN_TOP(ctx);
  if (likely(! node || KosDynNode_IS_FRAME(node)))
    return kos_eval_delivery_done(ctx);

  KosOpResult r;
  KosObligation resume_return;

  resume_return.kind = KOS_OB_NONE;
  KOS_TRACE_POST_OP_WRAP(control_returned,
      r = kos_dyn_return_into_top(ctx, &resume_return));
  if (r.kind == KOS_RES_RAISE)
    return eval_event_raise(ctx);

  /* The unlink handed back a return that was stored on the node whose
     leave finished: the node is gone, so the return continues from
     there. */
  if (resume_return.kind == KOS_OB_RETURN)
    return KosEval_ResumeReturn(ctx, &resume_return);

  return kos_eval_delivery_done(ctx);
}


/**
   After RETURN opcode pop: a parent waiting on a resume takes the
   value as a RESUME answer when it is at dyn_top, which the return's
   thread function hands to kos_eval_resume_live, or through the
   pending slot when a WIND or WITH node above it has hook work, which
   the next prologue pass delivers; a bytecode parent takes it on its
   stack. Then kos_dyn_return_into_top (WIND/WITH). val is a new ref;
   ownership is consumed by this function.
*/
static inline KosOpResult eval_parent_return_deliver_impl(
    KosContext *ctx, PyObject *val) {

  KosDynFrame *parent = KosContext_FRAME(ctx);

  /* Destination by one field: a parent waiting on a resume takes the
     value, at once when nothing sits above it, through the pending
     slot otherwise; a bytecode parent takes it on its stack, where its
     next instruction finds it. */
  if (parent && KosDynFrame_RESUME_KIND(parent)) {
    if (likely(KosContext_DYN_TOP(ctx) == (KosDynNode *) parent))
      return EVAL_RESUME(val);
    KosContext_StageDelivery(ctx, val);
  } else if (KosContext_StackPUSH(ctx, val) < 0) {
    return EVAL_FATAL();
  }

  return kos_eval_post_opcode_control_returned_after_hook(ctx);
}


static KosOpResult eval_parent_return_deliver(KosContext *ctx, PyObject *val) {
  KosOpResult ret;
  KOS_TRACE_POST_OP_WRAP(parent_return,
      ret = eval_parent_return_deliver_impl(ctx, val));
  return ret;
}


/**
   The prologue's delivery step, first half: take the delivery staged
   for the live frame's resume and clear the resume. Caller must only
   invoke when the live frame has a resume kind set. The pending slot
   is the live transit; a code-less step frame's own stack carries a
   delivery only as storage (a drive's exit moved the slot there, or a
   delivery site that still pushes). An empty slot and stack is a cold
   start: a consumer set the resume directly to defer its first step
   to this trampoline, and the resume is entered with NULL and no
   exception set. A failed delivery arrives the same way, NULL with
   PyErr set, routed here by the prologue's resume offer; the resume
   handles it or returns EVAL_RAISE to decline, which re-raises with
   the resume already cleared. The failure supersedes any delivery
   staged for the frame, in the slot or on a code-less frame's stack:
   it is dropped here, as process_raise drops the slot, so a signal
   taken by the prologue's poll after a hop staged its element never
   hands that element to the resume as a success.

   This is also where the ambient await interposes. A kind that
   settles its delivery never sees an unsettled value: the resume is
   set again and the value goes through KosContext_SettleStage, which
   either settles it eagerly (the prologue re-enters here) or suspends
   (the revive re-enters here with the settled value). A kind that
   takes its delivery as it is (a yield-from phase, the for-each store)
   gets it unsettled: that value is data, never awaited here.

   The second half is the prologue's tail call into the resume
   (KOS_PROLOGUE_DELIVER): a resume threads the consumer on and does
   not return while the loop runs, so it is never called from a plain
   function.

   :return: 1 when the resume is to be entered now, with the kind,
     its state and the value in the out parameters; 0 when the pass
     has a result of its own in out_res (a settle step, a failure)
*/
static int eval_step_resume_take(
    KosContext *ctx,
    const KosResumeKind **out_resume,
    void **out_state,
    PyObject **out_val,
    KosOpResult *out_res) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  const KosResumeKind *resume = KosDynFrame_RESUME_KIND(frame);
  void *state = KosDynFrame_RESUME_STATE(frame);
  PyObject *val;

  KosDynFrame_RESUME_KIND(frame) = NULL;
  KosDynFrame_RESUME_STATE(frame) = NULL;

  if (unlikely(PyErr_Occurred())) {
    Py_CLEAR(KosContext_PENDING_VALUE(ctx));
    if (! KosDynFrame_CODE(frame) && KosContext_StackLen(ctx) > 0)
      Py_XDECREF(KosContext_StackPopRef(ctx));
    *out_resume = resume;
    *out_state = state;
    *out_val = NULL;
    return 1;
  }

  val = KosContext_PENDING_VALUE(ctx);
  KosContext_PENDING_VALUE(ctx) = NULL;

  /* Only a code-less step frame keeps its delivery on its stack; a
     bytecode frame's stack holds its operands, and its delivery is
     always the slot. */
  if (! val && ! KosDynFrame_CODE(frame) && KosContext_StackLen(ctx) > 0) {
    val = KosContext_StackPopRef(ctx);
    if (! val) {
      *out_res = EVAL_RAISE();
      return 0;
    }
  }

  if (val && resume->settle) {
    switch (KosEval_ResultIsValue(val)) {
      case 1:
        break;  /* settled: deliver it below */

      case 0:
        /* Not settled yet. Put the resume back and settle one step;
           the staged outcome is delivered on a later pass. */
        KosDynFrame_RESUME_KIND(frame) = resume;
        KosDynFrame_RESUME_STATE(frame) = state;
        *out_res = KosContext_SettleStage(ctx, val);
        return 0;

      default:
        Py_DECREF(val);
        *out_res = EVAL_RAISE();
        return 0;
    }
  }

  *out_resume = resume;
  *out_state = state;
  *out_val = val;
  return 1;
}


/* A RESUME answer applied rather than relayed: the delivery is staged
   for the prologue's delivery step, which enters the live frame's
   resume. Any other answer passes through. */
static inline KosOpResult apply_resume_result(KosContext *ctx, KosOpResult r) {
  if (r.kind != KOS_RES_RESUME)
    return r;
  if (r.val)
    KosContext_StageDelivery(ctx, r.val);
  return EVAL_REPROLOGUE();
}


/**
   Centralized RAISE handler, the one raise ingress: process_raise
   unwinds the exception in flight, and an AWAIT it answers, a leave in
   the unwind having suspended, goes through eval_event_await, which
   records the suspension or refuses it under demand and unwinds on.
   Every site that has a raise to route calls this, so none sees a raw
   AWAIT from an unwind. An AWAIT answered here is marked terminal, and
   the trampoline leaves with it: the answer is never applied again.
*/
static KosOpResult eval_event_raise(KosContext *ctx) {

  KosOpResult r;

  KOS_TRACE_POST_OP_WRAP(event_raise, r = process_raise(ctx));
  if (r.kind == KOS_RES_AWAIT)
    KOS_TRACE_POST_OP_WRAP(event_await, r = eval_event_await(ctx, r.val));
  return r;
}


/**
   Route a non-NORMAL opcode result through the appropriate event handler.
   NORMAL and REPROLOGUE both map to EVAL_REPROLOGUE (re-enter through the prologue).
   A RAISE enters through eval_event_raise. A RESUME answer from any event
   is applied by apply_resume_result. No YIELD comes here: a yield is
   delivered by kos_yield_deliver or a winding goal's answer, and one
   that leaves the evaluator is terminal.
*/
static KosOpResult apply_kos_op_result(KosContext *ctx, KosOpResult res) {
  switch (res.kind) {
  case KOS_RES_NORMAL:
  case KOS_RES_REPROLOGUE:
  case KOS_RES_POLL:
    return EVAL_REPROLOGUE();

  case KOS_RES_RAISE:
    return apply_resume_result(ctx, eval_event_raise(ctx));

  case KOS_RES_AWAIT: {
    KosOpResult r;
    KOS_TRACE_POST_OP_WRAP(event_await, r = eval_event_await(ctx, res.val));
    return apply_resume_result(ctx, r);
  }

  case KOS_RES_RETURN: {
    KosOpResult r;
    KOS_TRACE_POST_OP_WRAP(return_event, r = eval_event_return(ctx, res.val));
    return apply_resume_result(ctx, r);
  }

  case KOS_RES_CONTROL_RETURNED:
    return apply_resume_result(
        ctx, kos_eval_post_opcode_control_returned_after_hook(ctx));

  case KOS_RES_RESUME:
    return apply_resume_result(ctx, res);

  case KOS_RES_FATAL:
  default:
    SAY("[eval] FATAL: apply_kos_op_result: unknown or fatal KosOpResultKind\n");
    return EVAL_FATAL();
  }
}


static void kos_eval_report_pc_bounds_error(KosContext *ctx) {

  KosDynFrame *rep_pf = KosContext_FRAME(ctx);

  if (! rep_pf) {
    PyErr_SetString(PyExc_SystemError,
                    "koskari eval: no interpreter frame during "
                    "instruction fetch");
    return;
  }

  KosCode *rep_code = KosDynFrame_CODE(rep_pf);

  if (! rep_code) {
    PyErr_SetString(PyExc_SystemError,
                    "koskari eval: frame has no bytecode");
    return;
  }
  if (! KosContext_PC(ctx)) {
    PyErr_SetString(PyExc_SystemError,
                    "koskari eval: frame has no next instruction");
    return;
  }

  uint32_t rep_len = KosCode_CODE_LEN(rep_code);
  uint32_t rep_pc = (uint32_t) (KosContext_PC(ctx) - KosCode_CODE(rep_code));

  if (rep_pc >= rep_len) {
    PyErr_Format(PyExc_SystemError,
                  "koskari eval: program counter out of bounds "
                  "(pc=%u, len=%u)",
                  (unsigned) rep_pc,
                  (unsigned) rep_len);
    return;
  }

  PyErr_SetString(PyExc_SystemError,
                  "koskari eval: instruction fetch failed");
}


/* Internal-invariant safety net. See KOS_EVAL_SAFETYNET in hints.h.
   Build with -DKOS_EVAL_SAFETYNET=1 to turn a would-be segfault from such an
   internal misfire into a clean diagnostic while tracking down the cause. */
#if KOS_EVAL_SAFETYNET
/* ctx->pc can be transiently NULL only through an internal bug (e.g. a
   tail reset that failed to retarget it); guard the fetch against
   dereferencing it. */
# define KOS_EVAL_SAFETYNET_NULLCODE(insn, on_bad)                         \
    do { if (unlikely(! (insn))) goto on_bad; } while (0)
#else
# define KOS_EVAL_SAFETYNET_NULLCODE(code, on_bad)  ((void) 0)
#endif

/* No per-opcode PC bounds check: every code object ends in a THEEND barrier
   (appended in KosCode_New), and jump targets are validated in-bounds, so
   straight-line dispatch always hits a terminal RETURN or THEEND before pc
   could step off the end -- the record at ctx->pc is provably valid.
   THEEND faults exactly as an off-the-end fetch would. The ctx->pc null
   check is an internal-invariant guard, gated behind KOS_EVAL_SAFETYNET
   (off by default). */
#define KOS_EVAL_PREPARE_NEXT_INSN(ctx, insn_lvalue, on_bad)               \
  do {                                                                     \
    KosOp *_kos_insn = KosContext_PC(ctx);                                 \
    KOS_EVAL_SAFETYNET_NULLCODE(_kos_insn, on_bad);                        \
    SAYF("[eval] pc=%u op=%s arg=%u\n",                                    \
         (unsigned) _kos_insn->pc, kos_opcode_name(_kos_insn->op),         \
         (unsigned) _kos_insn->arg);                                       \
    (ctx)->acting_pc = _kos_insn;                                          \
    (ctx)->pc = _kos_insn + 1;                                             \
    (insn_lvalue) = _kos_insn;                                             \
  } while (0)


/* A re-entry step that asks for another pass of the loop below. A
   pass is a cooperation point: a resume hop that found the breaker up
   staged its delivery and answered REPROLOGUE expecting a poll, and a
   loop that simply went round again would deliver, hop, and stage
   forever with the word still up. So a pass polls first when the
   breaker is up. Not a do-while: the continue must reach the
   enclosing for. */
#define KOS_REENTER_AGAIN(ctx)                                          \
  {                                                                     \
    if (KOS_EVAL_BREAKER_UP(ctx))                                       \
      kos_eval_poll_now();                                              \
    continue;                                                           \
  }

/* The prologue's delivery step: take the delivery and enter the
   resume by tail call. The resume threads the consumer on; a result
   that comes back is the chain's own and reaches the trampoline,
   which applies it. A pass result instead (a settle step, a failure)
   re-enters or returns as any other phase's does. Not a do-while: the
   re-entry must reach the enclosing for. */
#define KOS_PROLOGUE_DELIVER(ctx)                                       \
  {                                                                     \
    const KosResumeKind *kos_pd_resume_;                                \
    void *kos_pd_state_;                                                \
    PyObject *kos_pd_val_;                                              \
    KosOpResult kos_pd_res_;                                            \
                                                                        \
    if (eval_step_resume_take((ctx), &kos_pd_resume_, &kos_pd_state_,   \
                              &kos_pd_val_, &kos_pd_res_)) {            \
      KOS_TRACE_RESUME_STEP();                                          \
      TAILCALL(kos_pd_resume_->fn, (ctx), kos_pd_state_, kos_pd_val_);  \
    }                                                                   \
    if (kos_pd_res_.kind == KOS_RES_REPROLOGUE)                         \
      KOS_REENTER_AGAIN(ctx);                                           \
    return kos_pd_res_;                                                 \
  }


KOS_PRESERVE_NONE KosOpResult kos_eval_prologue(
    KosContext *ctx,
    void *insn,
    PyObject *val) {

  (void) insn;
  (void) val;

  /* A re-entry is a cooperation point: a raise walk, a transfer,
     a continuation replay, or a staged delivery arrives here, and the
     poll runs before the pass delivers, so a pending signal is seen
     ahead of a staged delivery. */
  if (KOS_EVAL_BREAKER_UP(ctx))
    kos_eval_poll_now();

  /* the live registers are retargeted by kos_dyn_* after chain
     surgery; chain errors propagate without rebuild. */
  for (;;) {

    #if KOS_STACK_TRACE
    {
      KosSegment **_kos_tr = KosContext_BLOCK(ctx);
      trace_stack("  after ",
                  (_kos_tr && *_kos_tr) ? *_kos_tr : NULL);
    }
    #endif

    /* The pass reads the pending exception and the goal's intent once:
       nothing below changes either without leaving the pass, since a
       pending exception takes the raise phase, which returns or
       restarts the loop. A pass with no goal skips the probe. */
    PyObject *const err = PyErr_Occurred();
    const int will_drive =
        KosContext_GOAL(ctx) && kos_xfer_goal_will_drive(ctx);

    /* Slim bounce: a staged delivery with no pending exception and no
       goal about to drive goes straight to its resume. The two checks
       below exist for chain surgery, which a staged handoff performs
       none of. A goal waiting on a running thunk is dormant: the thunk's
       own deliveries go through here like anyone else's. */
    if (KosContext_PENDING_VALUE(ctx) && ! will_drive && ! err) {
      KOS_PROLOGUE_DELIVER(ctx);
    }

    /* A failed delivery reaches its consumer the way a successful one
       does. A frame with a resume set, bytecode or code-less, takes
       the pending exception as a NULL delivery, on a settled chain,
       where threading on is legal; every resume tells a NULL with an
       error pending from its own meaning of a bare NULL. Declining
       re-raises with the resume already cleared by the delivery, so
       the walk below unwinds as it always did, and this cannot loop.

       A goal in play is routed past this offer and through the phase
       below, whose raise retires every goal not waiting on a
       thunk still above its node and then answers RESUME -- so a
       transfer the raise ends is retired first, and the resume still
       takes the failure. A goal left waiting is dormant below the
       resume, whose frame belongs to the thunk it waits for. */
    if (err
        && ! KosContext_GOAL(ctx)
        && KosContext_FRAME(ctx)
        && KosDynFrame_RESUME_KIND(KosContext_FRAME(ctx))) {
      KOS_PROLOGUE_DELIVER(ctx);
    }

    /* Pending PyErr from a suspended transfer thunk (e.g. RAISE in a
       wind before-thunk) must go through the raise ingress before
       the goal's drain below; otherwise the goal could step on while
       PyErr is still set. */
    if (err) {
      KosOpResult pend = eval_event_raise(ctx);
      if (pend.kind == KOS_RES_RESUME)
        TAILCALL(kos_eval_resume_live, ctx, NULL, pend.val);
      if (pend.kind != KOS_RES_NORMAL) {
        if (pend.kind == KOS_RES_REPROLOGUE)
        KOS_REENTER_AGAIN(ctx);
        return pend;
      }
    }

    /* The goal's drain, for a goal that will act: one waiting on a
       running thunk has nothing to do in this pass.

       A transfer replaces the control path a staged delivery was
       waiting on: the frame it was staged for may be gone once the
       goal attaches its target, and the goal's own delivery is the one that
       frame expects. Drop the stale slot ahead of a drive so it can
       neither shadow that delivery nor reach a resume it was never
       meant for. Only ahead of a drive: while the goal waits on a
       running thunk the slot belongs to the thunk's code. A goal whose
       thunk has just returned may find the thunk's result there, staged
       because the frame under its node carries a resume: the return
       into the node takes it, and the drive drops whatever that
       leaves. */
    if (will_drive) {
      KosOpResult xfer;

      if (! KosContext_GOAL(ctx)->frontier)
        Py_CLEAR(KosContext_PENDING_VALUE(ctx));

      xfer = kos_eval_drain_goal(ctx);
      if (xfer.kind != KOS_RES_NORMAL) {
        if (xfer.kind == KOS_RES_REPROLOGUE)
        KOS_REENTER_AGAIN(ctx);
        return xfer;
      }
    }

    if (KosContext_FRAME(ctx)
        && KosDynFrame_RESUME_KIND(KosContext_FRAME(ctx)) != NULL) {
      KOS_PROLOGUE_DELIVER(ctx);
    }

    #if KOS_STACK_TRACE
    {
      KosSegment **_kos_tr = KosContext_BLOCK(ctx);
      trace_stack("  before",
                  (_kos_tr && *_kos_tr) ? *_kos_tr : NULL);
    }
    #endif

    {
      KosOp *next;

      KOS_EVAL_PREPARE_NEXT_INSN(ctx, next, kos_eval_prologue_bad_code);
      KOS_TRACE_THREAD_STEP(next->op);
      TAILCALL(next->fn, ctx, next, NULL);
    }
  }

#if KOS_EVAL_SAFETYNET
kos_eval_prologue_bad_code:
  kos_eval_report_pc_bounds_error(ctx);
  return EVAL_FATAL();
#endif
}


/**
   The evaluator entry: entry and revive normalization, transfer goal
   synchronization, then the trampoline that threaded dispatch returns
   to.  Threading enters from ctx->pc; a chain then runs handler to
   handler by tail calls and comes back here only with a signal.
   NORMAL means the chain stopped with the next instruction at ctx->pc
   -- a cooperation point that found the eval breaker up, or a step
   with no way to continue -- so poll if the breaker is up and thread
   again.  Everything else is applied through apply_kos_op_result, and
   whatever that yields either threads (DISPATCH), re-enters through
   the prologue (REPROLOGUE), or leaves through the cleanup below.
   Handlers and helpers take ctx itself. s is the calling thread's
   record when the caller resolved it for its own use, else NULL and
   resolved here.
*/
KosOpResult koskari_eval(
    KosContext *ctx,
    KosTlsState *s,
    PyObject *send_val,
    PyObject *throw_typ,
    PyObject *throw_exc) {

  KosOpResult eval_ret = EVAL_RAISE();
  KosExcState host_exc;
  PyThreadState *tstate;
  int host_held;
  KosOpResult r;

  if (! ctx) {
    PyErr_SetString(PyExc_RuntimeError, "NULL context for koskari_eval");
    return EVAL_RAISE();
  }

  /* A context with the running flag set is held by an eval on a C
     stack, this thread's or another's; every suspension and the
     cleanup below clear the flag before that eval returns, so a second
     entry can only be a caller without a busy check of its own. Refused
     here, before anything below is set up, so the return has nothing to
     unwind; nothing between this read and the set below releases the
     GIL, so another thread cannot pass the check in the meantime. A
     context the collector cleared, or is clearing, is refused by the
     same test: what it held is gone. */
  if (unlikely(KosContext_FLAGS(ctx) & (KOS_CTX_RUNNING | KOS_CTX_CLEARED))) {
    PyErr_SetString(PyExc_RuntimeError,
                    (KosContext_FLAGS(ctx) & KOS_CTX_CLEARED)
                    ? "eval entered on a cleared context"
                    : "eval entered on a context already being evaluated");
    return EVAL_RAISE();
  }

  /* FAST-slot code needs a namespace with fast slots. Checked here,
     before anything below is set up, so a refusal returns with nothing
     to unwind: the cleanup label pops the thread-local context entry
     that only the push below creates, and reaching it from an earlier
     point would pop an enclosing eval's entry instead. A resume was
     checked on its first entry, and a native frame carries no code. */
  {
    KosDynFrame *top = KosContext_FRAME(ctx);
    KosCode *code = top ? KosDynFrame_CODE(top) : NULL;
    if (code && KosCode_USES_FAST(code)) {
      PyObject *ns = KosContext_NAMESPACE(ctx);
      if (! ns)
        ns = KosDynFrame_NS(top);
      if (! KosNamespace_SupportsFast(ns)) {
        PyErr_Format(PyExc_RuntimeError,
                     "code uses fast slots but namespace does not support"
                     " them: %R", ns ? ns : Py_None);
        return EVAL_RAISE();
      }
    }
  }

  /* the calling thread's record, resolved after the refusals above so
     a refused entry does not pay for it; tstate is kept for the
     cleanup, which runs after kos_tls_leave_drive has released s. */
  if (! s)
    s = kos_tls_current();
  tstate = kos_tls_thread_state(s);

  if (unlikely(kos_eval_check_nesting(s)))
    return EVAL_RAISE();

  if (kos_recursion_enter(tstate, " in koskari_eval"))
    return EVAL_RAISE();

  /* the context runs this eval under the domain current on the thread:
     the active context's, else the innermost `with Domain():`, else
     the thread default. Nothing is carried between evals: the exit
     clears it, and a context resumed elsewhere takes that stack's.
     Taken after the last refusal above, so a refused entry leaves no
     domain on the context. */
  {
    PyObject *domain = kos_tls_domain(s);
    if (unlikely(! domain)) {
      kos_recursion_leave(tstate);
      return EVAL_RAISE();
    }
    Py_INCREF(domain);
    Py_XSETREF(KosContext_DOMAIN(ctx), domain);
  }

  /* Swap in this context's handler-visible exception state (sys.exc_info),
     saving the host's. Contexts interleaved on one thread must not see
     each other's handled exception; the reverse swap runs at cleanup.
     The swap moves the thread state's top handled-exception item only,
     the one KosExc_Install writes: it is peeked first and fetched only
     when it holds one. A deeper item (a caller's handler, seen from
     inside a Python generator) is left where it is. */
  host_held = kos_tstate_exc_held(tstate);
  KosExc_Init(&host_exc);
  if (host_held) {
    KosExc_FetchFrom(tstate, &host_exc);
    KOS_TRACE_EVENTS_INC(KOS_TE_EXC_FETCH);
  }
  if (host_held || KosExc_Held(KosContext_EXC_INFO(ctx)))
    KosExc_Install(KosContext_EXC_INFO(ctx));

  /* The drive holds the context: a holder that drops its reference
     while bytecode runs (a coroutine collected from inside its own
     body, a provider cleared under its stepper) leaves the context
     alive until the drive's cleanup below. */
  Py_INCREF(ctx);

  kos_tls_enter_drive(s, ctx);
  KosContext_EvalEnter(ctx, tstate);

  /* A chain of one frame node that the registers already name needs
     no resync: the walk's result is that node's frame, stack slot and
     namespace, and every writer of the registers, the context's
     construction included, set all three from it. A root frame is
     never fully stamped, so the restamp has nothing to do either. */
  {
    KosDynNode *top = KosContext_DYN_TOP(ctx);
    if (top
        && (top != (KosDynNode *) KosContext_FRAME(ctx)
            || KosDynNode_PARENT(top)))
      kos_dyn_resync_chain(ctx);
  }

  KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;
  KOS_TRACE_EVAL_PUSH();
  KOS_TRACE_TRAMPOLINE_STEP();

  /* Phase 0: a boundary entry's call, recorded on the context */
  if (unlikely(KosContext_ENTRY_CALL(ctx))) {
    r = eval_phase_entry_call(ctx);
    if (r.kind != KOS_RES_NORMAL) {
      eval_ret = r;
      goto koskari_eval_cleanup;
    }
  }

  /* Phase 1: entry/revive normalization */
  {
    KosEvalMode mode = KOS_MODE_NORMAL;
    KosOpResult pe = eval_phase_entry(ctx, send_val, throw_typ, throw_exc,
                                      &mode);
    if (pe.kind != KOS_RES_NORMAL && pe.kind != KOS_RES_REPROLOGUE) {
      eval_ret = pe;
      goto koskari_eval_cleanup;
    }

    /* Phase 2: transfer goal drive (only when mode warrants it) */
    if (mode == KOS_MODE_NORMAL) {
      if (unlikely(KosContext_GOAL(ctx))) {
        KosOpResult pt = eval_phase_transfer(ctx);
        if (pt.kind != KOS_RES_NORMAL && pt.kind != KOS_RES_REPROLOGUE) {
          eval_ret = pt;
          goto koskari_eval_cleanup;
        }
      }
    }
  }

  /* The Python resume slot is set by a driver before an await revive
     and taken by the revive; an entry that skipped the revive (an await
     iterator still pending) clears it here, so the trampoline and the
     chain never touch it. */
  KosContext_PythonResumeSet(ctx, NULL);

  /* === the trampoline === */

  /* One call into the prologue, which threads into the instruction
     stream; a chain comes back only with a boundary result, marked as
     such on the context by the event that made it one. A result
     that reached here unmarked came from a producer that returned it
     raw instead of tailing into its event, and is applied here as the
     loop-bodied evaluator did. */
  for (;;) {
    r = kos_eval_prologue(ctx, NULL, NULL);
    if (ctx->terminal || r.kind == KOS_RES_FATAL) {
      eval_ret = r;
      break;
    }
    if (r.kind == KOS_RES_REPROLOGUE)
      continue;

    KOS_TRACE_TRAMPOLINE_STEP();
    r = apply_kos_op_result(ctx, r);
    if (r.kind == KOS_RES_DISPATCH || r.kind == KOS_RES_REPROLOGUE)
      continue;
    eval_ret = r;
    break;
  }

koskari_eval_cleanup:
  KOS_TRACE_OP_EXIT();
  KOS_TRACE_EVAL_POP();
  KosContext_EvalExit(ctx);
  KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
  kos_tls_leave_drive(s, ctx);
  Py_CLEAR(KosContext_DOMAIN(ctx));

  /* Save this context's handler-visible exception state and restore the
     host's (the reverse of the entry swap). By what the thread's top
     handled-exception item holds now and what it held at entry:

     - thread holds one, host held one: the context takes the thread's,
       the host's is installed again.
     - thread holds one, host held none: the context takes the thread's,
       the thread's is cleared.
     - thread holds none, host held one: the context's is cleared, the
       host's is installed again.
     - neither: nothing moves; the context keeps what it held.

     Only the first two fetch. */
  if (kos_tstate_exc_held(tstate)) {
    KosExcState current;

    KosExc_Init(&current);
    KosExc_FetchFrom(tstate, &current);
    KOS_TRACE_EVENTS_INC(KOS_TE_EXC_FETCH);
    KosExc_Clear(KosContext_EXC_INFO(ctx));
    KosExc_Move(KosContext_EXC_INFO(ctx), &current);
    KosExc_Install(&host_exc);
  } else if (KosExc_Held(&host_exc)) {
    KosExc_Clear(KosContext_EXC_INFO(ctx));
    KosExc_Install(&host_exc);
  }

  /* the drive's hold on the context, taken at entry; a holder that let
     go during the drive deallocates it here */
  kos_recursion_leave(tstate);
  Py_DECREF(ctx);
  return eval_ret;
}


#undef KOS_EVAL_PREPARE_NEXT_INSN
#undef KOS_PROLOGUE_DELIVER
#undef KOS_REENTER_AGAIN


/* === Unit lifecycle === */


int koskari_eval_init(PyObject *mod) {

  /* Initialize the import fromlist sentinel used by kos_import_module. */
  if (! _import_fromlist) {
    PyObject *star = PyUnicode_FromString("*");
    if (! star)
      return -1;
    _import_fromlist = PyTuple_Pack(1, star);
    Py_DECREF(star);
    if (! _import_fromlist)
      return -1;
  }

  /* Initialize string constants (cleared in koskari_eval_clear). */
  STR_CONST(str_aclose, "aclose");
  STR_CONST(str_aenter, "__aenter__");
  STR_CONST(str_aexit, "__aexit__");
  STR_CONST(str_args, "args");
  STR_CONST(str_asend, "asend");
  STR_CONST(str_asyncio_future_blocking, "_asyncio_future_blocking");
  STR_CONST(str_athrow, "athrow");
  STR_CONST(str_close, "close");
  STR_CONST(str_send, "send");
  STR_CONST(str_throw, "throw");
  STR_CONST(str_continuation, "continuation");
  STR_CONST(str_enter, "__enter__");
  STR_CONST(str_exit, "__exit__");
  STR_CONST(str_name, "__name__");
  STR_CONST(str_package, "__package__");
  STR_CONST(str_spec, "__spec__");
  STR_CONST(str_path, "__path__");
  STR_CONST(str_empty, "");
  STR_CONST(str_target, "target");
  STR_CONST(str_rec_name, "name");
  STR_CONST(str_rec_filename, "filename");
  STR_CONST(str_rec_line, "line");
  STR_CONST(str_rec_col, "col");
  STR_CONST(str_rec_pc, "pc");
  STR_CONST(str_rec_crossed, "crossed");
  STR_CONST(str_rec_frame, "frame");
  STR_CONST(str_koskari_trace, "__koskari_trace__");
  STR_CONST(str_koskari_native, "koskari.native");
  STR_CONST(str_trace_code, "trace_code");
  STR_CONST(str_trace_frames, "trace_frames");

  if (PyType_Ready(&KosIterPendingCaptureType) < 0)
    return -1;

  if (PyType_Ready(&KosContextType) < 0)
    return -1;
  Py_INCREF(&KosContextType);
  if (PyModule_AddObject(mod, "Context", (PyObject *) &KosContextType) < 0) {
    Py_DECREF(&KosContextType);
    return -1;
  }

  /* Initialize KosEvaluatorToken type */
  if (PyType_Ready(&KosEvaluatorTokenType) < 0)
    return -1;
  Py_INCREF(&KosEvaluatorTokenType);
  if (PyModule_AddObject(mod, "EvaluatorToken",
                         (PyObject *) &KosEvaluatorTokenType) < 0) {
    Py_DECREF(&KosEvaluatorTokenType);
    return -1;
  }

  /* Initialize exception types */
  if (KosExc_Register(
          mod,
          "koskari.lib.KoskariContinuationDead",
          "KoskariContinuationDead",
          (PyObject *) PyExc_RuntimeError,
          &KoskariContinuationDead) < 0)
    return -1;
  if (KosExc_Register(
          mod,
          "koskari.lib.KoskariContinuationApply",
          "KoskariContinuationApply",
          (PyObject *) PyExc_BaseException,
          &KoskariContinuationApply) < 0)
    return -1;
  if (KosExc_Register(
          mod,
          "koskari.lib.KoskariContinuationError",
          "KoskariContinuationError",
          (PyObject *) PyExc_BaseException,
          &KoskariContinuationError) < 0)
    return -1;

  /* Initialize dynchain module */
  if (koskari_dynchain_init(mod))
    return -1;

  return 0;
}


int koskari_eval_clear(PyObject *mod) {

  /* Clear import sentinel and string constants initialized in koskari_eval_init. */
  Py_CLEAR(_import_fromlist);

  Py_CLEAR(str_aclose);
  Py_CLEAR(str_aenter);
  Py_CLEAR(str_aexit);
  Py_CLEAR(str_args);
  Py_CLEAR(str_asend);
  Py_CLEAR(str_asyncio_future_blocking);
  Py_CLEAR(str_athrow);
  Py_CLEAR(str_close);
  Py_CLEAR(str_send);
  Py_CLEAR(str_throw);
  Py_CLEAR(str_continuation);
  Py_CLEAR(str_enter);
  Py_CLEAR(str_exit);
  Py_CLEAR(str_name);
  Py_CLEAR(str_package);
  Py_CLEAR(str_spec);
  Py_CLEAR(str_path);
  Py_CLEAR(str_empty);
  Py_CLEAR(str_target);
  Py_CLEAR(str_rec_name);
  Py_CLEAR(str_rec_filename);
  Py_CLEAR(str_rec_line);
  Py_CLEAR(str_rec_col);
  Py_CLEAR(str_rec_pc);
  Py_CLEAR(str_rec_crossed);
  Py_CLEAR(str_rec_frame);
  Py_CLEAR(str_koskari_trace);
  Py_CLEAR(str_koskari_native);
  Py_CLEAR(str_trace_code);
  Py_CLEAR(str_trace_frames);

  /* Release the exception classes: each static owns its reference */
  Py_CLEAR(KoskariContinuationDead);
  Py_CLEAR(KoskariContinuationApply);
  Py_CLEAR(KoskariContinuationError);

  context_freelist_drain();
  koskari_dynchain_clear(mod);

  return 0;
}


// The end.
