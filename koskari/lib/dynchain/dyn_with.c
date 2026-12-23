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
  Included by dynchain.c. The KOS_DYN_WITH node: the context manager
  extent for with and dyn-with, told apart by KOS_DYN_CAP_WINDS, which a
  dyn-with carries.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynWith (context manager; dyn-with carries KOS_DYN_CAP_WINDS) === */


static void kos_dynwith_free(KosDynWith *node);


/**
   Allocate a WITH node: kind KOS_DYN_WITH. winds is KOS_DYN_CAP_WINDS
   for a dyn-with, which a transfer runs, and 0 for a plain with, which
   is local to its body.
*/
static KosDynWith *kos_dyn_with_allocate(
    KosDynNode *parent,
    PyObject *mgr,
    PyObject *enter,
    PyObject *exit,
    uint8_t self_bind,
    PyObject *name,
    KosOp *resume_pc,
    uint32_t winds) {

  KosDynWith *node = (KosDynWith *) kos_dynnode_alloc(KOS_DYN_WITH);

  if (! node)
    return NULL;

  kos_dynnode_init((KosDynNode *) node, KOS_DYN_WITH, parent,
                   winds & KOS_DYN_CAP_WINDS);
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  KosDynWith_MGR(node) = mgr;
  KosDynWith_ENTER(node) = enter;
  KosDynWith_EXIT(node) = exit;
  KosDynWith_SELF_BIND(node) = self_bind;
  KosDynWith_ENTERED(node) = 0;
  KosDynWith_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynWith_NAME(node) = name;
  KosDynWith_RESUME_PC(node) = resume_pc;
  KosDynWith_OB(node)->kind = KOS_OB_NONE;
  kos_exc_slot_init(KosDynWith_EXC(node));
  return node;
}


/* Whether a WITH's __enter__ or __exit__ is in flight */
static inline int kos_dyn_with_in_flight(const KosDynWith *node) {
  return KosDynWith_ENTER_PENDING(node) || KosDynWith_EXIT_PENDING(node);
}


/**
   The copy of a live WITH that a continuation's template holds: the
   manager, its two methods, the name and the resume pc. A WITH whose
   body runs is copied idle, with nothing stored.

   One whose __enter__ or __exit__ is in flight is copied whole: its
   phase, whether it is entered, what it stored for after its leave by
   references of the copy's own, and the exception its __exit__ is
   handling, which the copy holds at rest (kos_exc_slot_capture),
   handled giving the exception and taking what the call displaced.
   The call's frame is copied above it, and returns into the copy. A
   call a transfer or a generator's winding makes, a goal waiting on
   the node (KOS_DYNF_GOAL_WAIT), returns to that goal, which is no
   part of the continuation: that copy is a dud (KOS_DYNF_DUD), and
   its enter raises. Callers: kos_dyn_capture.
*/
static KosDynWith *kos_dyn_with_capture(
    KosDynWith *src,
    KosExcState *handled) {

  KosDynWith *node = (KosDynWith *) kos_dynnode_clone_base(
      (KosDynNode *) src);
  if (! node)
    return NULL;

  KosDynWith_MGR(node) = KosDynWith_MGR(src);
  Py_XINCREF(KosDynWith_MGR(node));
  KosDynWith_ENTER(node) = KosDynWith_ENTER(src);
  Py_XINCREF(KosDynWith_ENTER(node));
  KosDynWith_EXIT(node) = KosDynWith_EXIT(src);
  Py_XINCREF(KosDynWith_EXIT(node));
  KosDynWith_SELF_BIND(node) = KosDynWith_SELF_BIND(src);
  /* A transfer enters a dyn-with's copy afresh. A plain with's copy is
     the extent its body already entered, and runs __exit__ when that
     copy exits locally. */
  KosDynWith_ENTERED(node) = KosDynNode_HAS_CAP(src, KOS_DYN_CAP_WINDS)
      ? 0 : KosDynWith_ENTERED(src);
  KosDynWith_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynWith_NAME(node) = KosDynWith_NAME(src);
  if (KosDynWith_NAME(node))
    Py_INCREF(KosDynWith_NAME(node));
  KosDynWith_RESUME_PC(node) = KosDynWith_RESUME_PC(src);
  KosDynWith_OB(node)->kind = KOS_OB_NONE;

  if (kos_dyn_with_in_flight(src)) {
    KosDynWith_ENTERED(node) = KosDynWith_ENTERED(src);
    KosDynWith_PHASE(node) = KosDynWith_PHASE(src);
    kos_dyn_ob_copy(KosDynWith_OB(node), KosDynWith_OB(src));
    kos_exc_slot_copy(KosDynWith_EXC(node), KosDynWith_EXC(src));
    kos_exc_slot_capture(KosDynWith_EXC(node), handled);
    if (KosDynNode_FLAGS(src) & KOS_DYNF_GOAL_WAIT)
      KosDynNode_FLAGS(node) |= KOS_DYNF_DUD;
  } else {
    kos_exc_slot_init(KosDynWith_EXC(node));
  }
  return node;
}


/**
   The copy of a template's WITH that an application attaches: the
   manager, its two methods, the name and the resume pc. An idle one,
   or one kept after it left, is copied idle, with nothing stored. One
   held with a call in flight is copied whole: its phase, whether it
   is entered, what it stored by references of the copy's own, and the
   exception at rest in its slot, which its enter puts back on the
   thread. A dud's flag is copied with the node's others, and its
   enter raises. Callers: kos_dyn_apply.
*/
static KosDynWith *kos_dyn_with_apply(KosDynWith *src) {

  KosDynWith *node = (KosDynWith *) kos_dynnode_clone_base(
      (KosDynNode *) src);
  if (! node)
    return NULL;

  KosDynWith_MGR(node) = KosDynWith_MGR(src);
  Py_XINCREF(KosDynWith_MGR(node));
  KosDynWith_ENTER(node) = KosDynWith_ENTER(src);
  Py_XINCREF(KosDynWith_ENTER(node));
  KosDynWith_EXIT(node) = KosDynWith_EXIT(src);
  Py_XINCREF(KosDynWith_EXIT(node));
  KosDynWith_SELF_BIND(node) = KosDynWith_SELF_BIND(src);
  /* A transfer enters a dyn-with's copy afresh. A plain with's copy is
     the extent its body already entered, and runs __exit__ when that
     copy exits locally. */
  KosDynWith_ENTERED(node) = KosDynNode_HAS_CAP(src, KOS_DYN_CAP_WINDS)
      ? 0 : KosDynWith_ENTERED(src);
  KosDynWith_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynWith_NAME(node) = KosDynWith_NAME(src);
  if (KosDynWith_NAME(node))
    Py_INCREF(KosDynWith_NAME(node));
  KosDynWith_RESUME_PC(node) = KosDynWith_RESUME_PC(src);
  KosDynWith_OB(node)->kind = KOS_OB_NONE;

  if (kos_dyn_with_in_flight(src)) {
    KosDynWith_ENTERED(node) = KosDynWith_ENTERED(src);
    KosDynWith_PHASE(node) = KosDynWith_PHASE(src);
    kos_dyn_ob_copy(KosDynWith_OB(node), KosDynWith_OB(src));
    kos_exc_slot_copy(KosDynWith_EXC(node), KosDynWith_EXC(src));
  } else {
    kos_exc_slot_init(KosDynWith_EXC(node));
  }
  return node;
}


/**
   A WITH off the chain becomes a node of a continuation's template.
   One that left holds nothing more. One whose __enter__ or __exit__
   is in flight holds its phase, what it stored and the exception its
   __exit__ is handling, at rest in its slot since its leave
   (kos_dyn_with_leave), as its capture's copy would. One a goal waits
   on is a dud: the call returns to that goal, which is no part of the
   continuation. Either way the goal's wait on the node
   (KOS_DYNF_GOAL_WAIT) is over. Callers: kos_dyn_keep_node.
*/
static void kos_dyn_with_keep(KosDynWith *node) {

  if (kos_dyn_with_in_flight(node)
      && (KosDynNode_FLAGS(node) & KOS_DYNF_GOAL_WAIT))
    KosDynNode_FLAGS(node) |= KOS_DYNF_DUD;
  KosDynNode_FLAGS(node) &= ~KOS_DYNF_GOAL_WAIT;
}


/**
   DECREF mgr/enter/exit/name and pending exc triple; return to freelist.
*/
static void kos_dynwith_free(KosDynWith *node) {
  if (! node)
    return;

  Py_XDECREF(KosDynWith_MGR(node));
  KosDynWith_MGR(node) = NULL;
  Py_XDECREF(KosDynWith_ENTER(node));
  KosDynWith_ENTER(node) = NULL;
  Py_XDECREF(KosDynWith_EXIT(node));
  KosDynWith_EXIT(node) = NULL;
  Py_XDECREF(KosDynWith_NAME(node));
  KosDynWith_NAME(node) = NULL;
  kos_dyn_ob_clear(KosDynWith_OB(node));
  KosExc_Clear(&KosDynWith_EXC(node)->saved);

  kos_dynnode_return_to_freelist((KosDynNode *) node);
}


static int dynnode_to_dict_with(KosDynNode *node, PyObject *data) {

  KosDynWith *with_node = (KosDynWith *) node;
  if (snapshot_set_obj(data, "mgr", KosDynWith_MGR(with_node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "enter", KosDynWith_ENTER(with_node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "exit", KosDynWith_EXIT(with_node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "name", KosDynWith_NAME(with_node)) < 0)
    return -1;
  if (snapshot_set_int(data, "entered", KosDynWith_ENTERED(with_node)) < 0)
    return -1;
  if (snapshot_set_int(data, "phase", (int) KosDynWith_PHASE(with_node)) < 0)
    return -1;
  if (snapshot_set_int(data, "self_bind",
      (int) KosDynWith_SELF_BIND(with_node)) < 0)
    return -1;
  if (snapshot_set_uint(data, "resume_pc",
                        kos_insn_pc(KosDynWith_RESUME_PC(with_node))) < 0)
    return -1;
  if (snapshot_set_int(data, "swallowed",
      KosDynWith_OB(with_node)->kind == KOS_OB_SWALLOWED) < 0)
    return -1;
  if (snapshot_set_int(data, "obligation",
      (int) KosDynWith_OB(with_node)->kind) < 0)
    return -1;
  return 0;
}


/**
   Push provisional node before async __enter__ completes (phase
   KOS_EXTENT_IDLE, not entered).
*/
KosDynWith *kos_dyn_push_with_provisional(
    KosContext *ctx,
    PyObject *mgr,
    PyObject *enter,
    PyObject *exit,
    uint8_t self_bind,
    PyObject *name,
    KosOp *resume_pc,
    uint32_t winds) {

  KosDynWith *node = kos_dyn_with_allocate(
      KosContext_DYN_TOP(ctx), mgr, enter, exit, self_bind, name,
      resume_pc, winds);
  if (! node)
    return NULL;

  kos_dyn_push(ctx, (KosDynNode *) node);
  return node;
}


/**
   Roll back a WITH that never entered: __enter__ raised. The node is
   dyn_top and not ENTERED, so the unlink runs no __exit__.
*/
int kos_dyn_pop_with(KosContext *ctx, KosDynWith *node) {
  if (! KosContext_DYN_TOP(ctx) || KosContext_DYN_TOP(ctx) != (KosDynNode *) node) {
    PyErr_SetString(PyExc_RuntimeError, "WITH node is not at top of chain");
    return -1;
  }
  {
    KosOpResult r = kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE);
    if (r.kind == KOS_RES_NORMAL)
      return 0;
    /* an __exit__ started here is a caller error: the node was not to
       be entered */
    Py_XDECREF(r.val);
    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_SystemError,
                      "kos_dyn_pop_with: __exit__ ran on a rollback");
    return -1;
  }
}


/**
   Complete an __enter__ whose result is staged or is TOS: take it, bind
   the with name when there is one, and mark the node entered and idle.
   The name binds
   in the node's own namespace, the one the with was pushed in: on a
   plain push that is the live namespace too, but a transfer re-enters
   the node with the attached frame above it current, and the binding
   belongs to the with's scope, not to whatever frame sits at dyn_top.
*/
static int kos_dyn_with_bind_entered(KosContext *ctx, KosDynWith *node) {
  PyObject *result = kos_dyn_take_staged_result(ctx);
  PyObject *name;

  if (! result)
    result = KosContext_StackPopRef(ctx);
  if (! result)
    return -1;

  name = KosDynWith_NAME(node);
  if (name && name != Py_None) {
    PyObject *ns = KosDynNode_NS((KosDynNode *) node);

    if (! KosNamespace_Check(ns)) {
      PyErr_Format(PyExc_TypeError,
                   "with namespace must be Namespace, got %R", ns);
      Py_DECREF(result);
      return -1;
    }
    if (KosNamespace_Store(ns, name, result) < 0) {
      Py_DECREF(result);
      return -1;
    }
  }
  Py_DECREF(result);

  KosDynWith_ENTERED(node) = 1;
  KosDynWith_PHASE(node) = KOS_EXTENT_IDLE;
  return 0;
}


/**
   Classify __exit__'s result against the triple stored on the node. A
   truthy result against an exception swallows it: the triple is
   released and the node now owes None in its place. Any other outcome
   leaves the triple where it is for the unlink to re-raise. Returns -1
   with the error set when the result's truth test raises.

   The pc is not touched here: the leave that called __exit__ says
   where the frame goes on (kos_dyn_with_call_leave,
   kos_dyn_with_finish_leave).
*/
static int kos_dyn_with_classify_exit(KosDynWith *node, PyObject *result) {

  KosObligation *ob = KosDynWith_OB(node);
  int handling = (ob->kind == KOS_OB_EXCEPTION);
  int swallow = 0;

  kos_dyn_ob_handled((KosDynNode *) node, KosDynWith_EXC(node));

  if (handling) {
    swallow = PyObject_IsTrue(result);
    if (swallow < 0) {
      /* the result's truth test raised: that exception supersedes the
         handled one, as a raising __exit__ does; the node keeps its
         pending phase and stored triple for the raise's unlink */
      Py_DECREF(result);
      return -1;
    }
  }

  if (swallow) {
    kos_dyn_ob_clear(ob);
    ob->kind = KOS_OB_SWALLOWED;
  }
  Py_DECREF(result);
  KosDynWith_PHASE(node) = KOS_EXTENT_LEFT;
  return 0;
}


/**
   The enter call: __enter__. See kos_dyn_with_enter.
*/
KosOpResult kos_dyn_with_call_enter(KosContext *ctx, KosDynWith *node) {

  PyObject *enter_fn = KosDynWith_ENTER(node);

  /* A plain function resolved on the type is called with the manager as
     its receiver; anything else was bound at resolution. */
  KosOpResult kr = (KosDynWith_SELF_BIND(node) & KOS_WITH_SELF_ENTER)
      ? KosContext_Call(
            ctx, enter_fn, &KosDynWith_MGR(node), 1, NULL, 0, NULL, NULL)
      : KosContext_Call(ctx, enter_fn, NULL, 0, NULL, 0, NULL, NULL);

  /* A value in hand is pushed on the block, or is awaited there; settled,
     the entry completes now. */
  if (kr.kind == KOS_RES_RETURN) {
    kr = KosContext_PushOrAwait(ctx, kr.val);
    if (kr.kind == KOS_RES_NORMAL)
      return kos_dyn_with_bind_entered(ctx, node) < 0
          ? EVAL_RAISE() : EVAL_NORMAL();
  }
  if (kr.kind == KOS_RES_RAISE)
    return EVAL_RAISE();

  /* An installed callee has not run, and an awaitable has not settled:
     the enter is finished when the call returns into the node. */
  KosDynWith_PHASE(node) = KOS_EXTENT_ENTERING;
  if (kr.kind == KOS_RES_RESUME)
    return KosContext_StageResume(ctx, kr.val);
  return (kr.kind == KOS_RES_NORMAL) ? EVAL_REPROLOGUE() : kr;
}


/**
   The leave call: __exit__. See kos_dyn_with_leave. The body value
   and a re-raise are not delivered here; the unlink does that after
   the node is gone.

   An __exit__ that completes here and swallows the raise it was
   handling sends the frame the with is written in on past the with's
   block: the pc stood where the raise happened. A transfer's leave
   moves no pc, as the frame it leaves is kept or freed where it
   stood.
*/
static KosOpResult kos_dyn_with_call_leave(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent ev) {


  PyObject *exit_fn = KosDynWith_EXIT(node);
  KosObligation *ob = KosDynWith_OB(node);

  /* The exception in flight is stored on the node as the obligation
     __exit__ is handling, and __exit__ runs as its handler. A normal
     exit passes None three times. */
  if (kos_dyn_ob_take_raised((KosDynNode *) node) < 0)
    return EVAL_RAISE();
  kos_dyn_ob_handle((KosDynNode *) node, ob, KosDynWith_EXC(node));

  /* The exception triple as a vector, with the manager in front when
     __exit__ is a plain function resolved on the type. */
  PyObject *argv[4];
  Py_ssize_t argc = 0;
  if (KosDynWith_SELF_BIND(node) & KOS_WITH_SELF_EXIT)
    argv[argc++] = KosDynWith_MGR(node);
  if (ob->kind == KOS_OB_EXCEPTION) {
    argv[argc++] = ob->u.exc.type ? ob->u.exc.type : Py_None;
    argv[argc++] = ob->u.exc.value ? ob->u.exc.value : Py_None;
    argv[argc++] = ob->u.exc.tb ? ob->u.exc.tb : Py_None;
  } else {
    argv[argc++] = Py_None;
    argv[argc++] = Py_None;
    argv[argc++] = Py_None;
  }

  KosDynWith_PHASE(node) = KOS_EXTENT_LEAVING;
  KosOpResult kr = KosContext_Call(
      ctx, exit_fn, argv, argc, NULL, 0, NULL, NULL);

  /* A value in hand is settled, or awaited onto the block; settled,
     the exit classifies now. */
  if (kr.kind == KOS_RES_RETURN) {
    PyObject *result;

    kr = KosContext_Settle(ctx, kr.val, &result);
    if (kr.kind == KOS_RES_NORMAL) {
      if (kos_dyn_with_classify_exit(node, result) < 0)
        return EVAL_RAISE();
      if (ob->kind == KOS_OB_SWALLOWED && ev != KOS_XFER_EVENT_TRANSFER
          && KosContext_FRAME(ctx))
        KosContext_SET_PC(ctx, KosDynWith_RESUME_PC(node));
      return EVAL_NORMAL();
    }
  }

  if (kr.kind == KOS_RES_RAISE) {
    /* __exit__ itself raised; its exception supersedes the one it was
       handling, which the unlink chains in as context. The phase
       stays pending: the raise takes the node off the chain. */
    return EVAL_RAISE();
  }

  /* __exit__ has not returned: suspended, or its frame is installed and
     current. The node keeps the triple and stays on the chain. */
  if (kr.kind == KOS_RES_RESUME)
    return KosContext_StageResume(ctx, kr.val);
  return (kr.kind == KOS_RES_NORMAL) ? EVAL_REPROLOGUE() : kr;
}


/**
   A pending with node sits above its owning frame, so that frame is
   live while the node is; without it there is no operand block to
   take a result from. Returns 0, or -1 with the error set.
*/
static int kos_dyn_with_result_frame(KosContext *ctx) {

  if (! KosContext_FRAME(ctx)) {
    PyErr_SetString(PyExc_SystemError,
                    "return into a with: pending node with no live frame");
    return -1;
  }
  return 0;
}


/**
   The __enter__ a WITH's enter started has returned, its result
   staged or the top of the live block: the result is bound and the
   WITH is entered.

   :return: 0, or -1 with the error set
*/
static int kos_dyn_with_finish_enter(KosContext *ctx, KosDynWith *node) {

  if (kos_dyn_with_result_frame(ctx) < 0)
    return -1;

  return kos_dyn_with_bind_entered(ctx, node);
}


/**
   The __exit__ a WITH's leave started has returned, its result staged
   or the top of the live block: the result is classified and the WITH
   is left. An __exit__ whose result could not be classified stays in
   flight for the raise that follows to take the node off the chain;
   one that was classified gave its handled state back then.

   The frame the with is written in then goes on past the with's
   block, unless the exception __exit__ was handling is still to be
   raised: POP_WITH left the pc on itself when __exit__ suspended, and
   a raise left it where it happened. A transfer's leave moves no pc,
   as the frame it leaves is kept or freed where it stood.

   :return: 1, or -1 with the error set
*/
static int kos_dyn_with_finish_leave(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent ev) {

  PyObject *result;

  if (kos_dyn_with_result_frame(ctx) < 0)
    return -1;

  result = kos_dyn_take_staged_result(ctx);
  if (! result)
    result = KosContext_StackPopRef(ctx);
  if (! result || kos_dyn_with_classify_exit(node, result) < 0)
    return -1;

  if (ev != KOS_XFER_EVENT_TRANSFER
      && KosDynWith_OB(node)->kind != KOS_OB_EXCEPTION)
    KosContext_SET_PC(ctx, KosDynWith_RESUME_PC(node));
  return 1;
}


/**
   Whether a live WITH is in the phase a template copy records. An
   idle copy matches the live one only while its body runs: entered,
   with no __enter__ or __exit__ in flight or awaited and nothing
   stored. A copy made with a call in flight is of one call of
   __enter__ or __exit__, and the live node may have that call or a
   later one in flight. The node records the phase and not the call,
   whose frames stand above it: in one phase the two are one call
   where the pair above them matches
   (KOS_SAME_PHASE_IF_ABOVE_MATCHES). A continuation applied from
   inside the call it was captured in then has its seam above the
   node, which is neither left nor entered. Callers:
   kos_dyn_node_same_phase.
*/
static KosSamePhase kos_dyn_with_same_phase(
    KosDynWith *live,
    KosDynWith *tmpl) {

  if (kos_dyn_with_in_flight(tmpl))
    return KosDynWith_PHASE(live) == KosDynWith_PHASE(tmpl)
        ? KOS_SAME_PHASE_IF_ABOVE_MATCHES : KOS_SAME_PHASE_NO;

  return KosDynWith_ENTERED(live)
      && KosDynWith_PHASE(live) == KOS_EXTENT_IDLE
      && KosDynWith_OB(live)->kind == KOS_OB_NONE
      ? KOS_SAME_PHASE_YES : KOS_SAME_PHASE_NO;
}


/**
   Whether a WITH's enter has anything to do: a dyn-with's calls
   __enter__ (KOS_DYN_CAP_WINDS), a copy made with a call in flight
   puts back the exception that call handles (KOS_DYN_CAP_EFFECT), and
   a dud refuses. A plain with at rest has none. Callers:
   kos_dyn_node_has_enter.
*/
static int kos_dyn_with_has_enter(KosDynWith *node) {
  return (KosDynNode_CAPS(node) & (KOS_DYN_CAP_WINDS | KOS_DYN_CAP_EFFECT))
      || (KosDynNode_FLAGS(node) & KOS_DYNF_DUD);
}


/**
   A WITH is entered: __enter__ is called, once. One already entered,
   as a plain with's copy is, or left, has nothing to run. One a goal
   waits on has its __enter__'s frame above it. A copy made with a
   call in flight calls nothing: the call's frame goes on above it and
   returns into it, and the exception an __exit__ was handling goes
   back on the thread (kos_exc_slot_in). A dud, the copy of a WITH
   whose call a transfer made, cannot go on: the continuation is
   refused here, by the call. Callers: kos_dyn_enter.
*/
static KosOpResult kos_dyn_with_enter(KosContext *ctx, KosDynWith *node) {

  /* before the entered test: a copy in flight may be entered */
  if (unlikely(KosDynNode_FLAGS(node) & KOS_DYNF_DUD)) {
    kos_raise_prompt_unreachable(
        NULL, "apply", KosDynWith_ENTER_PENDING(node) ? "enter" : "exit",
        "cannot apply a continuation captured inside a with whose %s"
        " was in flight");
    return EVAL_RAISE();
  }

  if (kos_dyn_with_in_flight(node)
      && ! (KosDynNode_FLAGS(node) & KOS_DYNF_GOAL_WAIT)) {
    kos_exc_slot_in(ctx, KosDynWith_EXC(node));
    return EVAL_NORMAL();
  }

  if (KosDynWith_PHASE(node) == KOS_EXTENT_LEFT || KosDynWith_ENTERED(node))
    return EVAL_NORMAL();
  if (KosDynWith_PHASE(node) == KOS_EXTENT_ENTERING)
    return EVAL_REPROLOGUE();

  return kos_dyn_with_call_enter(ctx, node);
}


/**
   A WITH is left, as dyn_top: __exit__ is called. One already left
   has nothing to run. A transfer does not run a local extent, a WITH
   with no KOS_DYN_CAP_WINDS: nothing more of it runs. A WITH never
   entered runs nothing.

   One with its __enter__ or __exit__ in flight calls nothing either:
   the enter or the leave that call belongs to is the call's to finish
   (kos_dyn_with_return_into). The exception an __exit__ is handling
   comes off the thread into the node's slot and the state it
   displaced goes back (kos_exc_slot_out), as a TRY's does, and the
   node keeps its phase and what it stored. The same leave serves a
   node that is then freed, the call's frame gone and what it stored
   the unlink's to chain or discard, and one that is kept with the
   call's frame kept above it, which a copy's enter puts back as it
   was (kos_dyn_with_enter). Callers: kos_dyn_leave.
*/
static KosOpResult kos_dyn_with_leave(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent ev) {

  switch (KosDynWith_PHASE(node)) {
    case KOS_EXTENT_LEFT:
      return EVAL_NORMAL();

    case KOS_EXTENT_ENTERING:
    case KOS_EXTENT_LEAVING:
      kos_exc_slot_out(ctx, KosDynWith_EXC(node));
      return EVAL_NORMAL();

    default:
      break;
  }

  if (ev == KOS_XFER_EVENT_TRANSFER
      && ! KosDynNode_HAS_CAP(node, KOS_DYN_CAP_WINDS))
    return EVAL_NORMAL();

  if (! KosDynWith_ENTERED(node)) {
    KosDynWith_PHASE(node) = KOS_EXTENT_LEFT;
    return EVAL_NORMAL();
  }

  return kos_dyn_with_call_leave(ctx, node, ev);
}


/**
   A WITH at dyn_top leaves the chain. Its leave runs first
   (kos_dyn_with_leave), and an __exit__ that leave started answers
   with the node in place: the call's return finishes the leave
   (kos_dyn_with_return_into) and the unlink is asked again.
   Otherwise the node is taken off the chain and freed, and what it
   stored goes on. An __exit__ that consumed the raise leaves None on
   the revealed block in place of the body value, whatever event
   brought the raise; anything else goes on as a WIND's does
   (kos_dyn_ob_resume). Callers: kos_dyn_unlink_top.
*/
static KosOpResult kos_dyn_with_unlink(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent ev,
    KosObligation *out_return) {

  KosObligation ob;
  KosOpResult r = kos_dyn_with_leave(ctx, node, ev);

  if (r.kind != KOS_RES_NORMAL)
    return r;

  ob = *KosDynWith_OB(node);
  KosDynWith_OB(node)->kind = KOS_OB_NONE;
  kos_dyn_free_top(ctx, (KosDynNode *) node);

  if (ob.kind == KOS_OB_SWALLOWED) {
    if (KosContext_StackPushRef(ctx, Py_None) < 0)
      return EVAL_RAISE();
    return EVAL_NORMAL();
  }
  return kos_dyn_ob_resume(ctx, &ob, ev, out_return);
}


/**
   A raise is offered to a WITH at dyn_top. One whose body was running
   takes it: the exception goes onto the node and __exit__ runs as its
   handler (kos_dyn_with_call_leave). An __exit__ still to return ends
   the walk with its call to run: its return finishes the leave, and
   the node's own unlink raises the exception again or goes on
   (kos_dyn_with_unlink). An __exit__ that returned in hand and
   consumed the raise has the WITH finish that same unlink here, and
   the walk ends with the frame going on past the with's block; a None
   that could not be pushed there is a fault, as a TRY's failed
   take-over is. Any other WITH passes, and the walk pops it: one never
   entered, one with a call already in flight, one whose __exit__
   returned in hand with the exception still to be raised, which its
   unlink then raises, and one whose __exit__ raised. Any other signal
   passes. Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dyn_with_handle(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent event,
    KosOpResult *out) {

  KosOpResult r;

  if (event != KOS_XFER_EVENT_RAISE)
    return KOS_HANDLE_PASS;

  r = kos_dyn_with_leave(ctx, node, event);
  if (r.kind == KOS_RES_RAISE)
    return KOS_HANDLE_PASS;

  if (r.kind == KOS_RES_NORMAL) {
    if (KosDynWith_OB(node)->kind != KOS_OB_SWALLOWED)
      return KOS_HANDLE_PASS;

    r = kos_dyn_with_unlink(ctx, node, event, NULL);
    *out = (r.kind == KOS_RES_NORMAL) ? EVAL_REPROLOGUE() : EVAL_FATAL();
    return KOS_HANDLE_CONSUMED;
  }

  *out = r;
  return KOS_HANDLE_CONSUMED;
}


/**
   The __enter__ or __exit__ a WITH's enter or leave started returns
   into the node: the enter or the leave it belongs to is finished.
   Callers: kos_dyn_return_into.

   :return: 1 when a leave finished, else 0; -1 with the error set
*/
static int kos_dyn_with_return_into(
    KosContext *ctx,
    KosDynWith *node,
    KosXferEvent ev) {

  switch (KosDynWith_PHASE(node)) {
    case KOS_EXTENT_ENTERING:
      return kos_dyn_with_finish_enter(ctx, node);
    case KOS_EXTENT_LEAVING:
      return kos_dyn_with_finish_leave(ctx, node, ev);
    default:
      return 0;
  }
}


/**
   A WITH a generator's step wound out stays on the span that rests:
   it stands as one never entered, so the next step's enter calls
   __enter__ and a span dropped while it rests calls nothing. A call
   in flight is dead, its frame gone with the winding that failed: the
   handler-visible state it displaced goes back, or went back already
   when the node was asked to leave, and the exception it was handling
   is the node's no longer (kos_dyn_ob_handled). What the node stored
   stays. Callers: kos_dyn_wound_out.
*/
static void kos_dyn_with_wound_out(KosDynWith *node) {

  if (kos_dyn_with_in_flight(node))
    kos_dyn_ob_handled((KosDynNode *) node, KosDynWith_EXC(node));
  KosDynWith_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynWith_ENTERED(node) = 0;
}


/* === GC traversal === */



/**
   GC traverse a KOS_DYN_WITH: visit mgr, enter, exit, and name.
*/
static int dynnode_traverse_with(KosDynNode *node, visitproc visit, void *arg) {
  KosDynWith *with_node = (KosDynWith *) node;
  int res;

  Py_VISIT(KosDynWith_MGR(with_node));
  Py_VISIT(KosDynWith_ENTER(with_node));
  Py_VISIT(KosDynWith_EXIT(with_node));
  Py_VISIT(KosDynWith_NAME(with_node));
  res = KosExc_Traverse(&KosDynWith_EXC(with_node)->saved, visit, arg);
  if (res)
    return res;
  return kos_dyn_ob_traverse(KosDynWith_OB(with_node), visit, arg);
}


// The end.
