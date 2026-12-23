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
   tests/native/test_dynchain.c

   Memory management tests for DynNode chain infrastructure.

   :author: Christopher O'Brien <obriencj@preoccupied.net>
   :license: GNU General Public License v3
*/


#include "test_harness.h"
#include "../../koskari/lib/lib.h"
#include "../../koskari/lib/xfer_goal.h"


/* Records for the jump targets a node stores: a node holds the
   pointer and never reads through it, so any addresses serve. */
static KosOp fake_ops[4];
#define FAKE_INSN(i) (&fake_ops[(i)])


/* === DynFrame tests === */


static int test_dynframe_new_free(void) {
    /* Test basic frame allocation and freeing */
    PyObject *ns = PyDict_New();
    TEST_ASSERT_NOT_NULL(ns, "create namespace dict");

    KosDynFrame *frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create frame");

    TEST_ASSERT_EQ(KosDynNode_KIND(frame), KOS_DYN_FRAME, "frame kind is FRAME");
    TEST_ASSERT_NULL(KosDynNode_PARENT(frame), "frame parent is NULL");
    TEST_ASSERT_NULL(KosDynFrame_PC(frame), "code-less frame pc is NULL");
    TEST_ASSERT_SAME(KosDynFrame_NS(frame), ns, "frame ns is set");

    kos_dynframe_free(frame);

    return 0;
}


static int test_dynframe_clone(void) {
    /* Test frame cloning with DeepCopy stack */
    PyObject *ns = PyDict_New();
    TEST_ASSERT_NOT_NULL(ns, "create namespace dict");

    KosDynFrame *frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create frame");

    KosDynFrame_PC(frame) = FAKE_INSN(2);

    KosDynFrame *clone =
        (KosDynFrame *) kos_dyn_apply((KosDynNode *) frame);
    TEST_ASSERT_NOT_NULL(clone, "clone frame");

    TEST_ASSERT_NOT_SAME(frame, clone, "clone is different object");
    TEST_ASSERT_SAME(KosDynFrame_PC(clone), FAKE_INSN(2),
                     "clone has same pc");

    kos_dynframe_free(clone);
    kos_dynframe_free(frame);

    return 0;
}


/* === DynPrompt tests === */


static int test_dynprompt_new_free(void) {
    /* Test prompt allocation and freeing */
    PyObject *tag = PyLong_FromLong(300123);
    TEST_ASSERT_NOT_NULL(tag, "create tag");

    KosDynPrompt *prompt = kos_dynprompt_new(NULL, tag);
    TEST_ASSERT_NOT_NULL(prompt, "create prompt");

    TEST_ASSERT_EQ(KosDynNode_KIND(prompt), KOS_DYN_PROMPT, "prompt kind is PROMPT");
    TEST_ASSERT_SAME(KosDynPrompt_TAG(prompt), tag, "prompt tag is set");
    TEST_ASSERT_EQ(Py_REFCNT(tag), 2, "the prompt owns a tag reference");

    kos_dynprompt_free(prompt);
    TEST_ASSERT_EQ(Py_REFCNT(tag), 1, "the free releases the tag");
    Py_DECREF(tag);

    return 0;
}


/* === DynWind tests === */


static int test_dynwind_new_free(void) {
    /* Test wind node allocation and freeing */
    KosDynWind *wind = kos_dynwind_new(NULL, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "create wind");

    TEST_ASSERT_EQ(KosDynNode_KIND(wind), KOS_DYN_WIND, "wind kind is WIND");
    TEST_ASSERT(KosDynWind_CODE(wind) == NULL, "wind code is NULL");
    TEST_ASSERT(KosDynWind_ROW(wind) == NULL, "wind row is NULL");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "wind entered is 0");

    kos_dynwind_free(wind);

    return 0;
}


static int test_dynwind_clone(void) {
    /* Test wind node cloning */
    KosDynWind *wind = kos_dynwind_new(NULL, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "create wind");

    KosDynWind_ENTERED(wind) = 1;

    KosDynWind *clone = (KosDynWind *) kos_dyn_apply((KosDynNode *) wind);
    TEST_ASSERT_NOT_NULL(clone, "clone wind");

    TEST_ASSERT_NOT_SAME(wind, clone, "clone is different object");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(clone), 0, "clone resets entered for transfer");

    kos_dynwind_free(clone);
    kos_dynwind_free(wind);

    return 0;
}


/* === DynTry / DynFinally / DynLoop / DynForeach tests === */


static int test_dyntry_new_free(void) {
    /* Test TRY node allocation and freeing */
    KosDynTry *node = kos_dyntry_new(NULL, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(node, "create TRY node");

    TEST_ASSERT_EQ(KosDynNode_KIND(node), KOS_DYN_TRY, "node kind is TRY");
    TEST_ASSERT_SAME(KosDynTry_HANDLER_PC(node), FAKE_INSN(1),
                     "handler_pc is set");
    TEST_ASSERT_EQ(KosDynTry_ENABLED(node), 1, "enabled by default");

    kos_dyntry_free(node);

    return 0;
}


static int test_dyntry_clone(void) {
    /* Test TRY node cloning */
    KosDynTry *node = kos_dyntry_new(NULL, FAKE_INSN(3));
    TEST_ASSERT_NOT_NULL(node, "create TRY node");

    KosDynTry_ENABLED(node) = 0;

    KosDynTry *clone = (KosDynTry *) kos_dyn_apply((KosDynNode *) node);
    TEST_ASSERT_NOT_NULL(clone, "clone TRY");

    TEST_ASSERT_NOT_SAME(node, clone, "clone is different object");
    TEST_ASSERT_SAME(KosDynTry_HANDLER_PC(clone), FAKE_INSN(3),
                     "clone has same handler_pc");
    TEST_ASSERT_EQ(KosDynTry_ENABLED(clone), 0, "clone has same enabled state");

    kos_dyntry_free(clone);
    kos_dyntry_free(node);

    return 0;
}


static int test_dynfinally_new_free(void) {
    /* Test FINALLY node allocation and freeing */
    KosDynFinally *node = kos_dynfinally_new(NULL, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(node, "create FINALLY node");

    TEST_ASSERT_EQ(KosDynNode_KIND(node), KOS_DYN_FINALLY, "node kind is FINALLY");
    TEST_ASSERT_SAME(KosDynFinally_HANDLER_PC(node), FAKE_INSN(1),
                     "handler_pc is set");
    TEST_ASSERT_EQ(KosDynFinally_ENABLED(node), 1, "enabled by default");
    TEST_ASSERT_EQ(KosDynFinally_HANDLING_RAISE(node), 0, "handling_raise is 0");
    TEST_ASSERT_EQ(KosDynFinally_HANDLING_CONTROL(node), 0, "handling_control is 0");

    kos_dynfinally_free(node);

    return 0;
}


static int test_dynloop_new_free(void) {
    /* Test LOOP node allocation and freeing */
    KosDynLoop *node = kos_dynloop_new(NULL, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "create LOOP node");

    TEST_ASSERT_EQ(KosDynNode_KIND(node), KOS_DYN_LOOP, "node kind is LOOP");
    TEST_ASSERT_SAME(KosDynLoop_BREAK_PC(node), FAKE_INSN(1),
                     "break_pc is set");
    TEST_ASSERT_SAME(KosDynLoop_CONTINUE_PC(node), FAKE_INSN(2),
                     "continue_pc is set");
    TEST_ASSERT_EQ(KosDynLoop_ENABLED(node), 1, "enabled by default");
    TEST_ASSERT_SAME(KosDynLoop_RESULT(node), Py_None, "result is None");

    kos_dynloop_free(node);

    return 0;
}


static int test_dynforeach_new_free(void) {
    /* Test FOREACH node allocation and freeing */
    KosDynForeach *node = kos_dynforeach_new(NULL, FAKE_INSN(1),
                                             FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "create FOREACH node");

    TEST_ASSERT_EQ(KosDynNode_KIND(node), KOS_DYN_FOREACH, "node kind is FOREACH");
    TEST_ASSERT_SAME(KosDynForeach_BREAK_PC(node), FAKE_INSN(1),
                     "break_pc is set");
    TEST_ASSERT_SAME(KosDynForeach_CONTINUE_PC(node), FAKE_INSN(2),
                     "continue_pc is set");
    TEST_ASSERT_EQ(KosDynForeach_ENABLED(node), 1, "enabled by default");
    TEST_ASSERT_NULL(KosDynForeach_RESULT(node), "result is NULL");
    TEST_ASSERT_NULL(KosDynForeach_ITER(node), "iter is NULL");

    kos_dynforeach_free(node);

    return 0;
}


/* === Chain operations tests === */


static int test_chain_free(void) {
    /* Test freeing a chain of nodes */
    KosDynPrompt *p1 = kos_dynprompt_new(NULL, NULL);
    KosDynPrompt *p2 = kos_dynprompt_new((KosDynNode *) p1, Py_True);
    KosDynPrompt *p3 = kos_dynprompt_new((KosDynNode *) p2, Py_False);

    TEST_ASSERT_NOT_NULL(p1, "create prompt 1");
    TEST_ASSERT_NOT_NULL(p2, "create prompt 2");
    TEST_ASSERT_NOT_NULL(p3, "create prompt 3");

    /* Free entire chain */
    kos_dynchain_free((KosDynNode *) p3, NULL);

    return 0;
}


static int test_chain_clone_segment(void) {
    /* Test cloning a chain segment */
    KosDynPrompt *p1 = kos_dynprompt_new(NULL, NULL);
    KosDynPrompt *p2 = kos_dynprompt_new((KosDynNode *) p1, Py_True);
    KosDynPrompt *p3 = kos_dynprompt_new((KosDynNode *) p2, Py_False);

    TEST_ASSERT_NOT_NULL(p1, "create prompt 1");
    TEST_ASSERT_NOT_NULL(p2, "create prompt 2");
    TEST_ASSERT_NOT_NULL(p3, "create prompt 3");

    /* Capture from p3 down to the root, keeping ids as a call/cc
       capture does */
    unsigned frames = 1;
    KosExcState handled;
    KosExc_Init(&handled);
    KosDynNode *cloned = kos_dyn_capture_segment(
        (KosDynNode *) p3, &handled, &frames);
    TEST_ASSERT_NOT_NULL(cloned, "clone segment");
    TEST_ASSERT_EQ(frames, 0, "three prompts hold no frame");
    TEST_ASSERT_EQ(kos_dynnode_id(cloned), kos_dynnode_id((KosDynNode *) p3),
                   "a clone that keeps ids has its source's");

    /* Verify clone structure */
    TEST_ASSERT_EQ(KosDynNode_KIND(cloned), KOS_DYN_PROMPT, "cloned top is prompt");
    TEST_ASSERT_SAME(KosDynPrompt_TAG(cloned), Py_False,
                     "cloned has p3 tag");

    KosDynNode *cloned_parent = KosDynNode_PARENT(cloned);
    TEST_ASSERT_NOT_NULL(cloned_parent, "cloned has parent");
    TEST_ASSERT_SAME(KosDynPrompt_TAG(cloned_parent), Py_True,
                     "cloned parent has p2 tag");

    /* The bottom of the clone is p1's copy, which has no parent: the
       clone owns no part of the chain it was taken from */
    KosDynNode *cloned_bottom = KosDynNode_PARENT(cloned_parent);
    TEST_ASSERT_NOT_NULL(cloned_bottom, "the clone reaches the root");
    TEST_ASSERT(cloned_bottom != (KosDynNode *) p1,
                "the bottom is a copy of p1");
    TEST_ASSERT_NULL(KosDynNode_PARENT(cloned_bottom),
                     "the bottom has no parent");

    /* Free the clone */
    kos_dynchain_free(cloned, NULL);

    /* Free original chain */
    kos_dynchain_free((KosDynNode *) p3, NULL);

    return 0;
}


static int test_chain_clone_segment_fresh_ids(void) {
    /*
      Each copy attached from a delimited continuation's template is
      applied with fresh ids: every copy is a new instance, told from
      its source and from every other copy.
    */
    KosDynPrompt *p1 = kos_dynprompt_new(NULL, NULL);
    KosDynPrompt *p2 = kos_dynprompt_new((KosDynNode *) p1, Py_True);
    KosCloneShape shape;
    KosDynNode *first;
    KosDynNode *second;
    uint32_t source;

    TEST_ASSERT_NOT_NULL(p1, "create prompt 1");
    TEST_ASSERT_NOT_NULL(p2, "create prompt 2");
    source = kos_dynnode_id((KosDynNode *) p2);

    first = kos_dyn_apply_segment(
        (KosDynNode *) p2, (KosDynNode *) p1, 1, 0, &shape);
    second = kos_dyn_apply_segment(
        (KosDynNode *) p2, (KosDynNode *) p1, 1, 0, &shape);
    TEST_ASSERT_NOT_NULL(first, "clone once");
    TEST_ASSERT_NOT_NULL(second, "clone twice");

    TEST_ASSERT(kos_dynnode_id(first) != source,
                "a fresh clone is not its source's instance");
    TEST_ASSERT(kos_dynnode_id(second) != source,
                "nor is the second");
    TEST_ASSERT(kos_dynnode_id(first) != kos_dynnode_id(second),
                "two fresh clones are two instances");

    kos_dynchain_free(first, (KosDynNode *) p1);
    kos_dynchain_free(second, (KosDynNode *) p1);
    kos_dynchain_free((KosDynNode *) p2, NULL);

    return 0;
}


/* === Continuation tests === */


static int test_continuation_free_null(void) {
    /* Test that freeing NULL continuation doesn't crash */
    kos_continuation_free(NULL);
    return 0;
}


/* === GEN node tests === */


static int test_dyngen_borrows_owner(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynGen *gen;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    kos_gen_state_init(&state, NULL);

    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    TEST_ASSERT_SAME(KosDynGen_OWNER(gen), owner, "the node names the owner");
    TEST_ASSERT_EQ(Py_REFCNT(owner), 1, "the node borrows the owner");
    TEST_ASSERT_SAME(KosDynGen_STATE(gen), &state, "the node names the state");

    kos_dyngen_rest(gen);
    TEST_ASSERT_SAME(state.node, (KosDynNode *) gen,
                     "the node rests in the state");
    TEST_ASSERT_NULL(KosDynGen_OWNER(gen), "a resting node names no owner");

    /* the state's clear takes the resting node out and frees it */
    kos_gen_state_clear(&state);
    TEST_ASSERT_NULL(state.node, "the clear leaves the state");
    TEST_ASSERT_EQ(Py_REFCNT(owner), 1, "the free touches no reference");

    Py_DECREF(owner);
    return 0;
}


/* Build the chain a consumer's step leaves: a frame under an installed
   GEN node whose state is the record at state. */
static KosContext *dyngen_installed_chain(
    PyObject *owner,
    KosGenState *state) {

    PyObject *ns = PyDict_New();
    KosDynGen *gen;
    KosDynFrame *frame;

    if (! ns)
        return NULL;

    kos_gen_state_init(state, NULL);
    state->busy = KOS_GEN_BUSY_CONSUMER;
    gen = kos_dyngen_new(owner, state);
    if (! gen) {
        Py_DECREF(ns);
        return NULL;
    }

    /* the frame takes the namespace */
    frame = kos_dynframe_new((KosDynNode *) gen, NULL, ns);
    if (! frame)
        return NULL;
    return KosContext_New(frame, kos_tls_current());
}


/* The chain outlives the generator: freeing it reads and writes
   nothing through the GEN node's owner or state. The plain build
   checks a poisoned state for any write; under ASan and Valgrind the
   freed state and owner catch any access. */
static int test_dyngen_chain_free_leaves_the_owner_alone(void) {

    unsigned char poison[sizeof(KosGenState)];
    KosGenState *state = malloc(sizeof(KosGenState));
    PyObject *owner = PyList_New(0);
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(state, "allocate the state record");
    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");

    /* a poisoned state stays as it was */
    ctx = dyngen_installed_chain(owner, state);
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    memset(state, 0xA5, sizeof(KosGenState));
    memcpy(poison, state, sizeof(KosGenState));
    Py_DECREF(ctx);
    TEST_ASSERT(memcmp(poison, state, sizeof(KosGenState)) == 0,
                "the chain free writes nothing into the state");
    TEST_ASSERT_EQ(Py_REFCNT(owner), 1, "the chain free touches no reference");

    /* a state and owner already gone are not reached */
    ctx = dyngen_installed_chain(owner, state);
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context again");
    free(state);
    Py_DECREF(owner);
    Py_DECREF(ctx);

    return 0;
}


/* === WITH / region payload tests === */


static int test_dynwith_free_exc_unconditional(void) {

    KosContext *ctx;
    PyObject *ns;
    KosDynFrame *frame;
    PyObject *mgr;
    PyObject *enter;
    PyObject *exit;
    KosDynWith *with_node;

    ns = PyDict_New();
    TEST_ASSERT_NOT_NULL(ns, "create ns");

    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create frame");

    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create context");

    KosContext_EvalEnter(ctx, NULL);

    mgr = PyLong_FromLong(200001);
    enter = PyLong_FromLong(200002);
    exit = PyLong_FromLong(200003);
    TEST_ASSERT_NOT_NULL(mgr, "mgr");
    TEST_ASSERT_NOT_NULL(enter, "enter");
    TEST_ASSERT_NOT_NULL(exit, "exit");

    with_node = kos_dyn_push_with_provisional(
        ctx, mgr, enter, exit, 0, NULL, 0, KOS_DYN_CAP_WINDS);
    TEST_ASSERT_NOT_NULL(with_node, "push WITH provisional");

    KosDynWith_PHASE(with_node) = KOS_EXTENT_IDLE;
    /* an exception stored on the node resumes propagating when the node
       is unlinked normally: the pop answers -1 with it pending, and the
       three references end up owned by the error indicator */
    TEST_ASSERT(kos_dyn_ob_store_exception(
        (KosDynNode *) with_node,
        Py_NewRef(PyExc_ValueError),
        PyUnicode_FromString("suspended"),
        NULL) == 0,
        "store exception on WITH");

    TEST_ASSERT(kos_dyn_pop_with(ctx, with_node) == -1,
        "pop WITH re-raises the stored exception");
    TEST_ASSERT(PyErr_Occurred() != NULL, "stored exception pending");
    PyErr_Clear();

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);

    return 0;
}


/* === Traverse return propagation === */

/* The object stop_visit answers on, whether it has been seen, and how
   many visits came after it */
static PyObject *stop_target = NULL;
static int stop_seen = 0;
static int stop_visits_after = 0;


#define STOP_VISIT_RESULT 7


/* A visitor that answers a positive value on stop_target, the way
   gc.get_referrers' visitor answers a match */
static int stop_visit(PyObject *obj, void *arg) {

    (void) arg;
    if (stop_seen)
        stop_visits_after++;
    if (obj == stop_target) {
        stop_seen = 1;
        return STOP_VISIT_RESULT;
    }
    return 0;
}


static void stop_visit_reset(PyObject *target) {

    stop_target = target;
    stop_seen = 0;
    stop_visits_after = 0;
}


/* A match in a WITH node's displaced exception ends the traverse with
   the visitor's value; the obligation behind it is not visited. */
static int test_traverse_with_saved_returns_visit_result(void) {

    KosContext *ctx;
    PyObject *ns;
    KosDynFrame *frame;
    PyObject *mgr;
    PyObject *enter;
    PyObject *exit;
    PyObject *target;
    KosDynWith *with_node;
    int res;

    ns = PyDict_New();
    TEST_ASSERT_NOT_NULL(ns, "create ns");

    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create frame");

    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create context");

    KosContext_EvalEnter(ctx, NULL);

    mgr = PyLong_FromLong(200011);
    enter = PyLong_FromLong(200012);
    exit = PyLong_FromLong(200013);
    target = PyList_New(0);
    TEST_ASSERT_NOT_NULL(mgr, "mgr");
    TEST_ASSERT_NOT_NULL(enter, "enter");
    TEST_ASSERT_NOT_NULL(exit, "exit");
    TEST_ASSERT_NOT_NULL(target, "target");

    with_node = kos_dyn_push_with_provisional(
        ctx, mgr, enter, exit, 0, NULL, 0, KOS_DYN_CAP_WINDS);
    TEST_ASSERT_NOT_NULL(with_node, "push WITH provisional");

    KosDynWith_PHASE(with_node) = KOS_EXTENT_IDLE;
    KosDynWith_EXC(with_node)->saved.value = Py_NewRef(target);
    TEST_ASSERT(kos_dyn_ob_store_exception(
        (KosDynNode *) with_node,
        Py_NewRef(PyExc_ValueError),
        PyUnicode_FromString("pending"),
        NULL) == 0,
        "store exception on WITH");

    stop_visit_reset(target);
    res = kos_dynnode_traverse((KosDynNode *) with_node, stop_visit, NULL);
    TEST_ASSERT_EQ(
        res, STOP_VISIT_RESULT, "traverse answers the visitor's value");
    TEST_ASSERT_EQ(stop_visits_after, 0, "no visit after the match");
    stop_visit_reset(NULL);

    /* the pop re-raises the stored exception and frees the node, which
       releases the displaced one */
    TEST_ASSERT(
        kos_dyn_pop_with(ctx, with_node) == -1,
        "pop WITH re-raises the stored exception");
    PyErr_Clear();

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    TEST_ASSERT_EQ(Py_REFCNT(target), 1, "the node released the target");
    Py_DECREF(target);

    return 0;
}


/* A match in a FINALLY node's displaced exception ends the traverse
   with the visitor's value. */
static int test_traverse_finally_saved_returns_visit_result(void) {

    KosDynFinally *node;
    PyObject *target;
    PyObject *after;
    int res;

    node = kos_dynfinally_new(NULL, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(node, "create FINALLY node");

    target = PyList_New(0);
    after = PyList_New(0);
    TEST_ASSERT_NOT_NULL(target, "target");
    TEST_ASSERT_NOT_NULL(after, "after");
    KosDynFinally_EXC(node)->saved.value = Py_NewRef(target);
    /* the handling triple is visited after the displaced one */
    KosDynFinally_HANDLING(node)->value = Py_NewRef(after);

    stop_visit_reset(target);
    res = kos_dynnode_traverse((KosDynNode *) node, stop_visit, NULL);
    TEST_ASSERT_EQ(
        res, STOP_VISIT_RESULT, "traverse answers the visitor's value");
    TEST_ASSERT_EQ(stop_visits_after, 0, "no visit after the match");
    stop_visit_reset(NULL);

    kos_dynfinally_free(node);
    TEST_ASSERT_EQ(Py_REFCNT(target), 1, "the node released the target");
    TEST_ASSERT_EQ(Py_REFCNT(after), 1, "and the handled exception");
    Py_DECREF(target);
    Py_DECREF(after);

    return 0;
}


/* A match in a context's handled exception ends the context's traverse
   with the visitor's value. */
static int test_traverse_context_exc_returns_visit_result(void) {

    KosContext *ctx;
    PyObject *ns;
    KosDynFrame *frame;
    PyObject *target;
    int res;

    ns = PyDict_New();
    TEST_ASSERT_NOT_NULL(ns, "create ns");

    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create frame");

    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create context");

    target = PyList_New(0);
    TEST_ASSERT_NOT_NULL(target, "target");
    KosContext_EXC_INFO(ctx)->value = Py_NewRef(target);

    stop_visit_reset(target);
    res = Py_TYPE(ctx)->tp_traverse((PyObject *) ctx, stop_visit, NULL);
    TEST_ASSERT_EQ(
        res, STOP_VISIT_RESULT, "traverse answers the visitor's value");
    TEST_ASSERT_EQ(stop_visits_after, 0, "no visit after the match");
    stop_visit_reset(NULL);

    Py_DECREF(ctx);
    TEST_ASSERT_EQ(Py_REFCNT(target), 1, "the context released the target");
    Py_DECREF(target);

    return 0;
}


static int test_dynforeach_free_with_iter(void) {

    KosDynForeach *node;
    PyObject *result;
    PyObject *iter;

    node = kos_dynforeach_new(NULL, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "create FOREACH");

    result = PyLong_FromLong(300001);
    iter = PyLong_FromLong(300002);
    TEST_ASSERT_NOT_NULL(result, "result");
    TEST_ASSERT_NOT_NULL(iter, "iter");

    KosDynForeach_RESULT(node) = result;
    KosDynForeach_ITER(node) = iter;

    kos_dynforeach_free(node);

    return 0;
}


/* === Capability and skip link tests === */

/* A code-less frame on parent: a node with no skip bit. */
static KosDynNode *plain_node(KosDynNode *parent) {

    PyObject *ns = PyDict_New();

    if (! ns)
        return NULL;
    return (KosDynNode *) kos_dynframe_new(parent, NULL, ns);
}


/* A TRY on parent: a node with a skip bit. */
static KosDynNode *skip_node(KosDynNode *parent) {
    return (KosDynNode *) kos_dyntry_new(parent, FAKE_INSN(1));
}


static int test_node_header_size(void) {

    TEST_ASSERT_EQ(
        offsetof(KosDynNode, u), 40, "the node header is 40 bytes");
    /* the slot's state and the bytes it lends fit the padding the
       exception triple leaves, so a payload embedding one grows by a
       word over the triple and no more */
    TEST_ASSERT_EQ(
        sizeof(KosExcSlot), sizeof(KosExcState) + sizeof(void *),
        "the exception slot is the triple and one word");
    /* an extent's phase and entered flag live in its obligation's
       lent bytes */
    TEST_ASSERT_EQ(
        sizeof(KosExtent), sizeof(KosObligation),
        "an extent is no larger than its obligation");
    /* the code, the row, the extent and the slot for the handled state
       its after segment displaces */
    TEST_ASSERT_EQ(
        sizeof(((KosDynNode *) 0)->u.wind), 10 * sizeof(void *),
        "the WIND payload is ten words");
    TEST_ASSERT_EQ(
        sizeof(((KosDynNode *) 0)->u.with), 13 * sizeof(void *),
        "the WITH payload is thirteen words");
    TEST_ASSERT_EQ(
        sizeof(((KosDynNode *) 0)->u), 13 * sizeof(void *),
        "the WITH payload is the largest");
    return 0;
}


static int test_caps_by_kind(void) {

    /* every node of a kind carries the kind's caps from its init */
    KosDynNode *frame = plain_node(NULL);
    KosDynNode *prompt = (KosDynNode *) kos_dynprompt_new(NULL, NULL);
    KosDynNode *try_ = skip_node(NULL);
    KosDynNode *wind = (KosDynNode *) kos_dynwind_new(NULL, NULL, NULL);
    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *gen;

    TEST_ASSERT_NOT_NULL(frame, "create frame");
    TEST_ASSERT_NOT_NULL(prompt, "create prompt");
    TEST_ASSERT_NOT_NULL(try_, "create try");
    TEST_ASSERT_NOT_NULL(wind, "create wind");
    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    kos_gen_state_init(&state, NULL);
    gen = (KosDynNode *) kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");

    TEST_ASSERT_EQ(
        KosDynNode_CAPS(frame), KOS_DYN_CAP_FRAME | KOS_DYN_CAP_MAJOR,
        "a code-less frame is a major frame and no more");
    TEST_ASSERT(KosDynNode_IS_FRAME(frame), "a frame is found by its cap");
    TEST_ASSERT(
        ! (KosDynNode_CAPS(frame) & KOS_DYN_CAP_SKIP),
        "a frame carries no skip bit");

    TEST_ASSERT_EQ(
        KosDynNode_CAPS(prompt), KOS_DYN_CAP_BARRIER,
        "a prompt is a barrier and no more: it is offered nothing");
    TEST_ASSERT(
        KosDynNode_CAPS(prompt) & KOS_DYN_CAP_SKIP,
        "a prompt carries a skip bit, its barrier");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(try_),
        KOS_DYN_CAP_CATCH | KOS_DYN_CAP_MAJOR,
        "a try is offered a raise, and holds no effect until it takes one");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(wind),
        KOS_DYN_CAP_LEAVES | KOS_DYN_CAP_WINDS | KOS_DYN_CAP_CATCH
        | KOS_DYN_CAP_MAJOR,
        "a wind leaves and winds, and is offered a raise");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(gen),
        KOS_DYN_CAP_CATCH | KOS_DYN_CAP_EFFECT | KOS_DYN_CAP_GEN,
        "a GEN is offered a raise, holds an effect and is minor");
    TEST_ASSERT(KosDynNode_IS_GEN(gen), "a GEN is found by its cap");
    TEST_ASSERT(! KosDynNode_IS_GEN(prompt), "a prompt is not a GEN");

    kos_dyngen_rest((KosDynGen *) gen);
    kos_gen_state_clear(&state);
    Py_DECREF(owner);
    kos_dynchain_free(wind, NULL);
    kos_dynchain_free(try_, NULL);
    kos_dynchain_free(prompt, NULL);
    kos_dynchain_free(frame, NULL);
    return 0;
}


static int test_skip_links_at_init(void) {

    /* a node's skip link is its nearest ancestor with a skip bit */
    KosDynNode *f1 = plain_node(NULL);
    KosDynNode *t1 = skip_node(f1);
    KosDynNode *f2 = plain_node(t1);
    KosDynNode *f3 = plain_node(f2);
    KosDynNode *p = (KosDynNode *) kos_dynprompt_new(f3, NULL);
    KosDynNode *f4 = plain_node(p);

    TEST_ASSERT_NOT_NULL(f4, "build the chain");
    TEST_ASSERT_NULL(KosDynNode_SKIP(f1), "the root names nothing");
    TEST_ASSERT_NULL(KosDynNode_SKIP(t1), "nothing below the try has a bit");
    TEST_ASSERT_SAME(KosDynNode_SKIP(f2), t1, "a node on the try names it");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(f3), t1,
        "a node above a plain node names what that names");
    TEST_ASSERT_SAME(KosDynNode_SKIP(p), t1, "the prompt names the try");
    TEST_ASSERT_SAME(KosDynNode_SKIP(f4), p, "a node on the prompt names it");
    TEST_ASSERT(kos_dyn_skips_hold(f4, NULL), "the chain's links hold");

    KosDynNode_SKIP(f3) = p;
    TEST_ASSERT(! kos_dyn_skips_hold(f4, NULL), "a wrong link is seen");
    kos_dyn_relink_skips(f4, NULL);
    TEST_ASSERT_SAME(KosDynNode_SKIP(f3), t1, "the relink sets it right");
    TEST_ASSERT(kos_dyn_skips_hold(f4, NULL), "the relinked chain holds");

    kos_dynchain_free(f4, NULL);
    return 0;
}


/* Clone a three-node segment resting on a prompt, with the skip-bit
   node at where (0 top, 1 middle, 2 bottom, 3 none), and attach the
   clone onto another prompt. */
static int clone_segment_skip_links(int where) {

    KosDynNode *stop = (KosDynNode *) kos_dynprompt_new(NULL, NULL);
    KosDynNode *onto = (KosDynNode *) kos_dynprompt_new(NULL, Py_True);
    KosDynNode *a = where == 2 ? skip_node(stop) : plain_node(stop);
    KosDynNode *b = where == 1 ? skip_node(a) : plain_node(a);
    KosDynNode *c = where == 0 ? skip_node(b) : plain_node(b);
    KosCloneShape shape;
    KosDynNode *top;
    KosDynNode *mid;
    KosDynNode *bottom;

    TEST_ASSERT_NOT_NULL(c, "build the segment");
    TEST_ASSERT_NOT_NULL(onto, "build the node to attach onto");

    top = kos_dyn_apply_segment(c, stop, 1, 0, &shape);
    TEST_ASSERT_NOT_NULL(top, "clone the segment");
    TEST_ASSERT_EQ(shape.piece_count, 0, "no node of it has an enter");
    mid = KosDynNode_PARENT(top);
    bottom = KosDynNode_PARENT(mid);
    TEST_ASSERT_SAME(shape.bottom, bottom, "the shape names the bottom");

    /* inside the clone the links are set; those reaching below it wait */
    switch (where) {
      case 0:
        TEST_ASSERT_SAME(shape.tail, top, "the tail is the skip-bit clone");
        TEST_ASSERT_NULL(KosDynNode_SKIP(top), "top reaches below");
        TEST_ASSERT_NULL(KosDynNode_SKIP(mid), "mid reaches below");
        break;
      case 1:
        TEST_ASSERT_SAME(shape.tail, mid, "the tail is the skip-bit clone");
        TEST_ASSERT_SAME(KosDynNode_SKIP(top), mid, "top names mid");
        TEST_ASSERT_NULL(KosDynNode_SKIP(mid), "mid reaches below");
        break;
      case 2:
        TEST_ASSERT_SAME(shape.tail, bottom, "the tail is the skip-bit clone");
        TEST_ASSERT_SAME(KosDynNode_SKIP(top), bottom, "top names bottom");
        TEST_ASSERT_SAME(KosDynNode_SKIP(mid), bottom, "mid names bottom");
        break;
      default:
        TEST_ASSERT_SAME(shape.tail, top, "with no bit the tail is the top");
        TEST_ASSERT_NULL(KosDynNode_SKIP(top), "top reaches below");
        TEST_ASSERT_NULL(KosDynNode_SKIP(mid), "mid reaches below");
        break;
    }
    TEST_ASSERT_NULL(KosDynNode_SKIP(bottom), "bottom reaches below");

    /* the attach: the bottom is linked, and the tail takes its link */
    kos_dynnode_link(bottom, onto);
    kos_dyn_repair_tail(shape.tail, bottom);
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(bottom), onto, "the bottom names the node it is on");
    TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the attached clone holds");

    kos_dynchain_free(top, NULL);
    kos_dynchain_free(c, NULL);
    return 0;
}


static int test_clone_skip_links_bit_at_top(void) {
    return clone_segment_skip_links(0);
}


static int test_clone_skip_links_bit_in_middle(void) {
    return clone_segment_skip_links(1);
}


static int test_clone_skip_links_bit_at_bottom(void) {
    return clone_segment_skip_links(2);
}


static int test_clone_skip_links_no_bit(void) {
    return clone_segment_skip_links(3);
}


/* Code for an aside the test never runs: RETURN 0 over a spec with no
   locals. Returns a new reference, or NULL. */
static PyObject *bare_aside_code(void) {

    PyObject *name = PyUnicode_FromString("aside");
    PyObject *locals = PyTuple_New(0);
    PyObject *closures = PyTuple_New(0);
    PyObject *nspec = (name && locals && closures)
        ? KosNamespaceSpec_New(name, locals, closures, NULL) : NULL;
    PyObject *ret = Py_BuildValue("(ii)", KOS_OP_RETURN, 0);
    PyObject *instr = (nspec && ret) ? PyList_New(1) : NULL;
    PyObject *code = NULL;

    if (instr) {
        PyList_SET_ITEM(instr, 0, ret);
        ret = NULL;
        code = KosCode_New(nspec, instr, NULL, NULL, 1, 1);
    }
    Py_XDECREF(name);
    Py_XDECREF(locals);
    Py_XDECREF(closures);
    Py_XDECREF(nspec);
    Py_XDECREF(ret);
    Py_XDECREF(instr);
    return code;
}


/* A shift's abort keeps the nodes above its prompt into the template.
   The kept run holds two TRYs: the inner one names the outer one, as
   it did on the chain, and the outer one and the body frame, which
   named the live prompt, name the template's copy of it. A TRY under
   the prompt stays on the chain, and the prompt still names it. */
static int test_keep_skip_links(void) {

    PyObject *ns = PyDict_New();
    PyObject *aside = bare_aside_code();
    KosDynFrame *consumer;
    KosDynNode *outside;
    KosDynNode *prompt;
    KosDynNode *body;
    KosDynNode *outer;
    KosDynNode *mid;
    KosDynNode *inner;
    KosDynNode *top;
    KosDynNode *copy;
    KosContinuation *k = NULL;
    KosDynPrompt *found = NULL;
    KosContext *ctx;
    KosOpResult r;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    TEST_ASSERT_NOT_NULL(aside, "create the aside's code");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(consumer, "create the root frame");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    outside = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(outside, "push the try under the prompt");
    prompt = (KosDynNode *) kos_dyn_push_prompt(ctx, NULL);
    TEST_ASSERT_NOT_NULL(prompt, "push the prompt");
    body = (KosDynNode *) kos_dyn_push_frame_empty(ctx);
    TEST_ASSERT_NOT_NULL(body, "push the body frame");
    outer = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(outer, "push the outer try");
    mid = (KosDynNode *) kos_dyn_push_frame_empty(ctx);
    TEST_ASSERT_NOT_NULL(mid, "push the middle frame");
    inner = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(inner, "push the inner try");
    top = (KosDynNode *) kos_dyn_push_frame_empty(ctx);
    TEST_ASSERT_NOT_NULL(top, "push the top frame");

    /* the two links the keep must re-point name the live prompt */
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(prompt), outside, "the prompt names the try under it");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(body), prompt, "the body frame names the prompt");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(outer), prompt, "and so does the outer try");

    TEST_ASSERT_EQ(
        kos_shift_capture(ctx, NULL, &k, &found), 0, "begin the capture");
    TEST_ASSERT_SAME((KosDynNode *) found, prompt, "at the prompt");
    copy = KosContinuation_CAPTURED_CHAIN(k);
    TEST_ASSERT_NOT_SAME(copy, prompt, "the template starts on a copy");
    TEST_ASSERT_EQ(
        KosDynNode_KIND(copy), KOS_DYN_PROMPT, "a copy of the prompt");

    r = kos_abort_to_prompt(
        ctx, found, (KosCode *) aside, PyDict_New(), 0, NULL, k);
    TEST_ASSERT_EQ(r.kind, KOS_RES_NORMAL, "the aside's frame is live");

    /* the chain: the aside's frame on the prompt, the rest untouched */
    TEST_ASSERT_SAME(
        KosDynNode_PARENT(KosContext_DYN_TOP(ctx)), prompt,
        "the aside stands on the prompt");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(prompt), outside,
        "the prompt still names the try under it");
    TEST_ASSERT(
        kos_dyn_skips_hold(KosContext_DYN_TOP(ctx), NULL),
        "the chain's links hold");

    /* the template: the kept run, top first, on the prompt's copy */
    TEST_ASSERT_SAME(
        KosContinuation_CAPTURED_CHAIN(k), top,
        "the top frame is the template's top");
    TEST_ASSERT_SAME(KosDynNode_PARENT(top), inner, "then the inner try");
    TEST_ASSERT_SAME(KosDynNode_PARENT(inner), mid, "the middle frame");
    TEST_ASSERT_SAME(KosDynNode_PARENT(mid), outer, "the outer try");
    TEST_ASSERT_SAME(KosDynNode_PARENT(outer), body, "the body frame");
    TEST_ASSERT_SAME(KosDynNode_PARENT(body), copy, "and the copy");
    TEST_ASSERT_NULL(KosDynNode_PARENT(copy), "which ends the template");
    TEST_ASSERT_EQ(KosContinuation_FRAMES(k), 3, "three frames are kept");

    TEST_ASSERT_SAME(
        KosDynNode_SKIP(top), inner, "the top frame names the inner try");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(inner), outer, "the inner try names the outer one");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(mid), outer, "and so does the middle frame");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(outer), copy, "the outer try names the prompt's copy");
    TEST_ASSERT_SAME(
        KosDynNode_SKIP(body), copy, "and so does the body frame");
    TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the template's links hold");

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    kos_continuation_free(k);
    Py_DECREF(aside);
    return 0;
}


static int test_node_sizes_by_kind(void) {

    /* a PROMPT, CC or GEN is a minor node; every other kind is major */
    size_t minor = offsetof(KosDynNode, u) + 2 * sizeof(void *);
    KosDynKind kind;

    for (kind = (KosDynKind) 0; kind < KOS_DYN_UNKNOWN; kind++) {
        int is_minor = kind == KOS_DYN_PROMPT || kind == KOS_DYN_CC
            || kind == KOS_DYN_GEN;

        TEST_ASSERT_EQ(
            kos_dyn_kind_size(kind), is_minor ? minor : sizeof(KosDynNode),
            "the kind's size follows its MAJOR cap");
    }
    TEST_ASSERT_EQ(minor, 56, "a minor node is 56 bytes");
    return 0;
}


/* Minor and major nodes come and go through their own freelists: a
   node of one size is never handed out as the other. With the minor
   freelist emptied first, a freed prompt is the only block on it, so
   neither major node made next may be that block and the next prompt
   must be. Each kind's constructor writes its whole payload, and a
   major one its embedded segment, so a wrong-sized block is also an
   overrun the ASan run sees. */
static int test_node_sizes_do_not_mix(void) {

#ifndef KOS_NOFREELIST
    KosDynNode *drain[DYN_MINOR_MAX_FREE];

    /* take what earlier tests left on the minor freelist, so the
       prompts freed below find room there */
    for (int i = 0; i < DYN_MINOR_MAX_FREE; i++) {
        drain[i] = (KosDynNode *) kos_dynprompt_new(NULL, NULL);
        TEST_ASSERT_NOT_NULL(drain[i], "create a draining prompt");
    }
#endif

    for (int round = 0; round < 4; round++) {
        KosDynNode *prompt = (KosDynNode *) kos_dynprompt_new(NULL, NULL);
        KosDynNode *try_;
        KosDynNode *frame;
#ifndef KOS_NOFREELIST
        KosDynNode *was = prompt;
#endif

        TEST_ASSERT_NOT_NULL(prompt, "create a prompt");
        kos_dynchain_free(prompt, NULL);

        /* the freed minor block must not serve the major nodes */
        try_ = skip_node(NULL);
        frame = plain_node(try_);
        TEST_ASSERT_NOT_NULL(frame, "create major nodes");
#ifndef KOS_NOFREELIST
        TEST_ASSERT_NOT_SAME(try_, was, "the try is not the freed prompt");
        TEST_ASSERT_NOT_SAME(frame, was, "the frame is not the freed prompt");
#endif
        TEST_ASSERT(KosDynNode_STACK(try_), "the try has its segment");
        kos_dynchain_free(frame, NULL);

        /* nor do the freed major blocks serve a minor node: the freed
           prompt's block is the one the next prompt takes */
        prompt = (KosDynNode *) kos_dynprompt_new(NULL, Py_True);
        TEST_ASSERT_NOT_NULL(prompt, "create a prompt again");
#ifndef KOS_NOFREELIST
        TEST_ASSERT_SAME(prompt, was, "the prompt takes the minor block back");
#endif
        TEST_ASSERT_NULL(KosDynNode_STACK(prompt), "a prompt owns no segment");
        kos_dynchain_free(prompt, NULL);
    }

#ifndef KOS_NOFREELIST
    for (int i = 0; i < DYN_MINOR_MAX_FREE; i++)
        kos_dynchain_free(drain[i], NULL);
#endif
    return 0;
}


static int test_frame_caps_survive_cache_reset(void) {

    /* a frame stripped for a holder's cache stays a major frame */
    KosDynFrame *frame = (KosDynFrame *) plain_node(NULL);
    KosDynFrame *cache = NULL;

    TEST_ASSERT_NOT_NULL(frame, "create frame");
    KosDynNode_CAPS(frame) |= KOS_DYN_CAP_OWNS_NS;
    TEST_ASSERT(kos_dynframe_cache_inert(frame, &cache), "the cache takes it");
    TEST_ASSERT_SAME(cache, frame, "the frame is in the cache");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(frame), KOS_DYN_CAP_FRAME | KOS_DYN_CAP_MAJOR,
        "the reset clears the scope cap and keeps the frame's");

    KosDynFrame_NS(frame) = PyDict_New();
    kos_dynframe_free(frame);
    return 0;
}


/* === Effect list tests === */

/* A consumer's context with a generator's span installed on it: a
   consumer frame, the GEN, the generator's frame, then count TRY nodes
   each handling an exception, and a frame on top where the yield
   runs. The trys are returned outermost first. */
static KosContext *span_with_effects(
    PyObject *owner,
    KosGenState *state,
    int count,
    KosDynNode **trys) {

    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosContext *ctx;

    if (! ns || ! gen_ns)
        return NULL;
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    if (! consumer || ! root)
        return NULL;
    ctx = KosContext_New(consumer, kos_tls_current());
    if (! ctx)
        return NULL;

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(state, root);
    if (kos_dyn_gen_install_bootstrap(
            ctx, owner, state, (KosDynNode *) root) < 0)
        return NULL;
    state->active = NULL;

    for (int i = 0; i < count; i++) {
        trys[i] = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
        if (! trys[i])
            return NULL;
        KosDynTry_EXC(trys[i])->state = KOS_EXC_HANDLING;
        KosDynNode_CAPS(trys[i]) |= KOS_DYN_CAP_EFFECT;
    }
    if (! kos_dyn_push_frame_empty(ctx))
        return NULL;
    return ctx;
}


static KosDynNode **effects_items(KosDynEffects *fx) {
    return fx->cap ? fx->items.heap : fx->items.pair;
}


/* Freeze and install a span holding count effects, twice over. */
static int freeze_install_effects(int count) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *trys[4] = { NULL, NULL, NULL, NULL };
    KosContext *ctx;
    KosDynNode *top;
    KosDynNode **heap = NULL;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    ctx = span_with_effects(owner, &state, count, trys);
    TEST_ASSERT_NOT_NULL(ctx, "build the installed span");
    top = KosContext_DYN_TOP(ctx);

    for (int round = 0; round < 2; round++) {
        KosDynGen *gen = kos_dyn_find_gen(ctx);

        TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");
        TEST_ASSERT_EQ(kos_dyn_gen_freeze(ctx, gen), 0, "freeze the span");
        TEST_ASSERT_SAME(state.active, top, "the span rests in the state");
        TEST_ASSERT_EQ(state.effects.count, count, "every effect is listed");
        for (int i = 0; i < count; i++) {
            TEST_ASSERT_SAME(
                effects_items(&state.effects)[i], trys[count - 1 - i],
                "the list is innermost first");
            TEST_ASSERT(
                KosDynTry_EXC(trys[i])->state == KOS_EXC_FROZEN,
                "the effect is out");
        }
        if (count > 2) {
            TEST_ASSERT_EQ(
                state.effects.cap, count, "past two the list is on the heap");
            if (round)
                TEST_ASSERT_SAME(
                    state.effects.items.heap, heap,
                    "the array is kept for the next yield");
            heap = state.effects.items.heap;
        } else {
            TEST_ASSERT_EQ(state.effects.cap, 0, "two entries stay inline");
        }

        /* the span's frames are numbered without a gap, which the
           install's count from depths relies on */
        TEST_ASSERT_EQ(
            (unsigned) KosDynFrame_DEPTH(state.frozen.frame)
                - KosDynFrame_DEPTH(state.bottom) + 1u,
            kos_dyn_frame_count(state.active, NULL),
            "the span's depths give its frame count");

        TEST_ASSERT_EQ(
            kos_dyn_gen_install(ctx, owner, &state), 0, "install the span");
        /* the first install renumbers by its count over the consumer at
           depth 1: the root frame at 2, the top frame at 3 */
        TEST_ASSERT_EQ(
            KosDynFrame_DEPTH(state.bottom), 2,
            "the install numbers the root over the consumer");
        TEST_ASSERT_EQ(
            KosDynFrame_DEPTH(top), 3, "and the top frame over the root");
        TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is back");
        TEST_ASSERT_EQ(state.effects.count, 0, "the list is used up");
        for (int i = 0; i < count; i++)
            TEST_ASSERT(
                KosDynTry_EXC(trys[i])->state == KOS_EXC_HANDLING,
                "the effect is in");
        TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the skip links hold");
    }

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze to tear down");
    kos_gen_state_clear(&state);
    TEST_ASSERT_EQ(state.effects.cap, 0, "the clear frees the array");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


static int test_freeze_install_no_effects(void) {
    return freeze_install_effects(0);
}


static int test_freeze_install_one_effect(void) {
    return freeze_install_effects(1);
}


static int test_freeze_install_two_effects(void) {
    return freeze_install_effects(2);
}


static int test_freeze_install_three_effects(void) {
    return freeze_install_effects(3);
}


/* A freeze whose list cannot be sized refuses with MemoryError and
   leaves the chain, the span and its effects as they were. */
static int test_freeze_refused_changes_nothing(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *trys[4] = { NULL, NULL, NULL, NULL };
    KosContext *ctx;
    KosDynNode *top;
    KosDynGen *gen;
    int r;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    ctx = span_with_effects(owner, &state, 3, trys);
    TEST_ASSERT_NOT_NULL(ctx, "build the installed span");
    top = KosContext_DYN_TOP(ctx);
    gen = kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");

    test_refuse_realloc_begin(0);
    r = kos_dyn_gen_freeze(ctx, gen);
    test_refuse_realloc_end();

    TEST_ASSERT_EQ(r, -2, "the freeze refuses");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_MemoryError), "with MemoryError");
    PyErr_Clear();
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the chain is whole");
    TEST_ASSERT_SAME(
        KosDynNode_PARENT(state.bottom), (KosDynNode *) gen,
        "the span is still on its GEN");
    TEST_ASSERT_NULL(state.active, "the state holds no span");
    TEST_ASSERT_EQ(state.effects.count, 0, "nothing is listed");
    for (int i = 0; i < 3; i++)
        TEST_ASSERT(
            KosDynTry_EXC(trys[i])->state == KOS_EXC_HANDLING,
            "no effect went out");

    TEST_ASSERT_EQ(kos_dyn_gen_freeze(ctx, gen), 0, "a later freeze works");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* Push count TRY nodes onto the chain's top, each handling an
   exception, and a frame on them. The trys are stored outermost
   first. Returns 0, or -1. */
static int push_trys_and_frame(KosContext *ctx, int count, KosDynNode **trys) {

    for (int i = 0; i < count; i++) {
        trys[i] = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
        TEST_ASSERT_NOT_NULL(trys[i], "push a try");
        KosDynTry_EXC(trys[i])->state = KOS_EXC_HANDLING;
        KosDynNode_CAPS(trys[i]) |= KOS_DYN_CAP_EFFECT;
    }
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_frame_empty(ctx), "push a frame on them");
    return 0;
}


/* A span frozen under three effects, then under five: the heap array
   grows to five, the list innermost first. A later freeze under one
   effect keeps the array of five where it is. */
static int test_freeze_effects_grow_between_yields(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *trys[5] = { NULL, NULL, NULL, NULL, NULL };
    KosDynNode **items;
    KosDynNode **heap;
    KosDynNode *top;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    ctx = span_with_effects(owner, &state, 3, trys);
    TEST_ASSERT_NOT_NULL(ctx, "build the installed span");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze under three");
    TEST_ASSERT_EQ(state.effects.cap, 3, "the array holds three");
    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 0, "install the span");
    TEST_ASSERT_EQ(
        push_trys_and_frame(ctx, 2, &trys[3]), 0,
        "two more effects on the span");
    top = KosContext_DYN_TOP(ctx);

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze under five");
    TEST_ASSERT_SAME(state.active, top, "the span rests in the state");
    TEST_ASSERT_EQ(state.effects.count, 5, "every effect is listed");
    TEST_ASSERT_EQ(state.effects.cap, 5, "the array grew to five");
    items = effects_items(&state.effects);
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_SAME(
            items[i], trys[4 - i], "the list is innermost first");
        TEST_ASSERT(
            KosDynTry_EXC(trys[i])->state == KOS_EXC_FROZEN,
            "the effect is out");
    }
    heap = state.effects.items.heap;

    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 0, "install the span");
    for (int i = 0; i < 5; i++)
        TEST_ASSERT(
            KosDynTry_EXC(trys[i])->state == KOS_EXC_HANDLING,
            "the effect is in");

    /* the outer four are done handling */
    for (int i = 0; i < 4; i++) {
        KosDynTry_EXC(trys[i])->state = KOS_EXC_NONE;
        KosDynNode_CAPS(trys[i]) &= ~KOS_DYN_CAP_EFFECT;
    }
    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0, "freeze under one");
    TEST_ASSERT_EQ(state.effects.count, 1, "one effect is listed");
    TEST_ASSERT_SAME(
        effects_items(&state.effects)[0], trys[4], "the innermost");
    TEST_ASSERT(
        KosDynTry_EXC(trys[4])->state == KOS_EXC_FROZEN, "its effect is out");
    TEST_ASSERT_EQ(state.effects.cap, 5, "the array of five is kept");
    TEST_ASSERT_SAME(state.effects.items.heap, heap, "where it was");

    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* A freeze whose list must grow the array it already has, refused:
   MemoryError, and the array, its size, the chain and every effect as
   they were. A later freeze grows the array. */
static int test_freeze_regrow_refused_changes_nothing(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *trys[5] = { NULL, NULL, NULL, NULL, NULL };
    KosDynNode **heap;
    KosDynNode *top;
    KosDynGen *gen;
    KosContext *ctx;
    int refused;
    int r;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    ctx = span_with_effects(owner, &state, 3, trys);
    TEST_ASSERT_NOT_NULL(ctx, "build the installed span");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze under three");
    TEST_ASSERT_EQ(state.effects.cap, 3, "the array holds three");
    heap = state.effects.items.heap;
    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 0, "install the span");
    TEST_ASSERT_EQ(
        push_trys_and_frame(ctx, 2, &trys[3]), 0,
        "two more effects on the span");
    top = KosContext_DYN_TOP(ctx);
    gen = kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");

    test_refuse_realloc_begin(0);
    r = kos_dyn_gen_freeze(ctx, gen);
    refused = test_refuse_realloc_end();

    TEST_ASSERT_EQ(r, -2, "the freeze refuses");
    TEST_ASSERT_EQ(refused, 1, "the regrow was refused");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_MemoryError), "with MemoryError");
    PyErr_Clear();
    TEST_ASSERT_SAME(state.effects.items.heap, heap, "the array stands");
    TEST_ASSERT_EQ(state.effects.cap, 3, "at three");
    TEST_ASSERT_EQ(state.effects.count, 0, "nothing is listed");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the chain is whole");
    TEST_ASSERT_SAME(
        KosDynNode_PARENT(state.bottom), (KosDynNode *) gen,
        "the span is still on its GEN");
    TEST_ASSERT_NULL(state.active, "the state holds no span");
    for (int i = 0; i < 5; i++)
        TEST_ASSERT(
            KosDynTry_EXC(trys[i])->state == KOS_EXC_HANDLING,
            "no effect went out");

    TEST_ASSERT_EQ(kos_dyn_gen_freeze(ctx, gen), 0, "a later freeze works");
    TEST_ASSERT_EQ(state.effects.count, 5, "and lists every effect");
    TEST_ASSERT_EQ(state.effects.cap, 5, "in a grown array");

    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* === Winding across a yield === */

/* a dyn-wind's row with neither segment: its enter and its leave
   complete at once */
static const KosExtra bare_wind_row;


/* Leave every winder of the span at dyn_top, as a yield does, and
   freeze it. Returns 0 on success. */
static int wind_out_and_freeze(KosContext *ctx, PyObject *val) {

    KosDynGen *gen = kos_dyn_find_gen(ctx);
    KosXferGoal *goal;
    KosOpResult r;

    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");
    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, gen), 1, "a span with winders is not frozen");
    goal = kos_dyn_gen_wind_out_begin(ctx, gen, val);
    TEST_ASSERT_NOT_NULL(goal, "record the winders");
    r = kos_xfer_goal_run_kept(ctx, goal);
    TEST_ASSERT_EQ(r.kind, KOS_RES_YIELD, "the leaves answer the yield");
    TEST_ASSERT_SAME(r.val, val, "with the value yielded");
    Py_DECREF(r.val);
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "the goal is retired");
    TEST_ASSERT_EQ(kos_dyn_gen_freeze_wound(ctx, gen), 0, "rest the span");
    return 0;
}


/* A span of a root frame, a handling TRY, a dyn-wind, a second
   handling TRY, a second dyn-wind and a frame on top. A yield leaves
   the winds innermost first with the span cut above each, and takes
   every effect out; the install puts the span back piece by piece. */
static int test_wind_out_and_in(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *trys[2];
    KosDynNode *winds[2];
    KosDynNode *top;
    KosXferPiece *pieces;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    for (int i = 0; i < 2; i++) {
        trys[i] = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
        TEST_ASSERT_NOT_NULL(trys[i], "push a try");
        KosDynTry_EXC(trys[i])->state = KOS_EXC_HANDLING;
        KosDynNode_CAPS(trys[i]) |= KOS_DYN_CAP_EFFECT;
        winds[i] = (KosDynNode *) kos_dyn_push_wind(
            ctx, NULL, &bare_wind_row);
        TEST_ASSERT_NOT_NULL(winds[i], "push a wind");
        KosDynWind_ENTERED(winds[i]) = 1;
    }
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");
    top = KosContext_DYN_TOP(ctx);

    for (int round = 0; round < 2; round++) {
        TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");

        TEST_ASSERT_SAME(state.active, top, "the span rests in the state");
        TEST_ASSERT_EQ(
            state.wound_count, 4, "the winders are listed with the effects");
        TEST_ASSERT_EQ(state.piece_count, 2, "both winders are recorded");
        if (round)
            TEST_ASSERT_SAME(
                state.pieces, pieces,
                "the records are kept for the next yield");
        pieces = state.pieces;
        TEST_ASSERT_SAME(pieces[0].regs.top, winds[0], "outermost first");
        TEST_ASSERT_SAME(
            pieces[0].rest, trys[1], "with the node resting on it");
        TEST_ASSERT_SAME(pieces[1].regs.top, winds[1], "then the inner");
        TEST_ASSERT_SAME(pieces[1].rest, top, "under the top frame");
        TEST_ASSERT_SAME(
            KosDynNode_PARENT(top), winds[1], "the span rests whole");
        TEST_ASSERT_SAME(
            KosDynNode_PARENT(trys[1]), winds[0], "at both winders");
        for (int i = 0; i < 2; i++) {
            TEST_ASSERT(
                KosDynTry_EXC(trys[i])->state == KOS_EXC_FROZEN,
                "the effect is out");
            TEST_ASSERT_EQ(
                KosDynWind_ENTERED(winds[i]), 0, "the wind is left");
            TEST_ASSERT_EQ(
                KosDynWind_PHASE(winds[i]), KOS_EXTENT_IDLE,
                "and can be entered again");
        }

        TEST_ASSERT_EQ(
            kos_dyn_gen_install(ctx, owner, &state), 1,
            "the install stops at the outermost winder");
        TEST_ASSERT_SAME(
            KosContext_DYN_TOP(ctx), winds[0], "which is the chain's top");
        TEST_ASSERT_NULL(
            KosDynNode_PARENT(trys[1]), "what rests on it is cut off");
        TEST_ASSERT_NOT_NULL(KosContext_GOAL(ctx), "and a goal is pushed");
        TEST_ASSERT(
            KosDynTry_EXC(trys[0])->state == KOS_EXC_HANDLING,
            "the effect outside it is in");
        TEST_ASSERT(
            KosDynTry_EXC(trys[1])->state == KOS_EXC_FROZEN,
            "the effect inside it is not");

        TEST_ASSERT_EQ(
            kos_xfer_goal_drive(ctx).kind, KOS_RES_NORMAL,
            "the goal enters and attaches");
        TEST_ASSERT_NULL(KosContext_GOAL(ctx), "and retires");
        TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is back");
        TEST_ASSERT_SAME(KosDynNode_PARENT(top), winds[1], "whole");
        TEST_ASSERT_SAME(
            KosDynNode_PARENT(trys[1]), winds[0], "at both winders");
        TEST_ASSERT_EQ(state.piece_count, 0, "the records are used up");
        TEST_ASSERT_EQ(state.effects.count, 0, "and the list");
        for (int i = 0; i < 2; i++) {
            TEST_ASSERT(
                KosDynTry_EXC(trys[i])->state == KOS_EXC_HANDLING,
                "the effect is in");
            TEST_ASSERT_EQ(
                KosDynWind_ENTERED(winds[i]), 1, "the wind is entered");
        }
        TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the skip links hold");
    }

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield to tear down");
    kos_gen_state_clear(&state);
    TEST_ASSERT_NULL(state.pieces, "the clear frees the records");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    return 0;
}


/* A generator's state cleared while the goal entering its winders is
   still on the consumer's context, as the collector's clear of the
   owner can come before the clear of that context: the state keeps
   the storage the goal lives in, the context's clear gives the goal up
   and lets go of the owner, and the next clear of the state frees the
   storage. */
static int test_wind_goal_outlives_the_state_clear(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *wind;
    KosXferGoal *goal;
    KosContext *ctx;
    Py_ssize_t owner_refs;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    owner_refs = Py_REFCNT(owner);

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push a wind");
    KosDynWind_ENTERED(wind) = 1;
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");
    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 1,
        "the install stops at the winder");
    goal = KosContext_GOAL(ctx);
    TEST_ASSERT_NOT_NULL(goal, "a goal is pushed");
    TEST_ASSERT_SAME(
        (KosXferPiece *) (goal + 1), state.pieces, "in the state's storage");
    TEST_ASSERT_EQ(
        Py_REFCNT(owner), owner_refs + 1, "the goal holds the owner");
    KosContext_EvalExit(ctx);

    kos_gen_state_clear(&state);
    TEST_ASSERT_SAME(
        state.pieces, (KosXferPiece *) (goal + 1),
        "the live goal keeps its storage");
    TEST_ASSERT_EQ(state.piece_count, 0, "with no records");
    TEST_ASSERT_EQ(state.wound_count, 0, "and no list");

    Py_DECREF(ctx);
    TEST_ASSERT_EQ(
        Py_REFCNT(owner), owner_refs, "the context's clear gave the goal up");

    kos_gen_state_clear(&state);
    TEST_ASSERT_NULL(state.pieces, "the next clear frees the storage");
    TEST_ASSERT_EQ(state.piece_cap, 0, "and forgets it");

    Py_DECREF(owner);
    Py_DECREF(val);
    return 0;
}


/* Push a dyn-wind, entered, and a frame on it. Returns 0, or -1. */
static int push_entered_wind(
    KosContext *ctx,
    KosDynNode **wind,
    KosDynNode **top) {

    *wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(*wind, "push a wind");
    KosDynWind_ENTERED(*wind) = 1;
    *top = (KosDynNode *) kos_dyn_push_frame_empty(ctx);
    TEST_ASSERT_NOT_NULL(*top, "push a frame on it");
    return 0;
}


/* On an installed span of a root frame, a dyn-wind and a frame: yield
   under the one winder, enter it again, then push a second dyn-wind
   and a frame on the first frame. Returns 0, or -1. */
static int grow_one_winder_span(
    KosContext *ctx,
    PyObject *owner,
    PyObject *val,
    KosGenState *state,
    KosDynNode **winds,
    KosDynNode **tops) {

    TEST_ASSERT_EQ(
        push_entered_wind(ctx, &winds[0], &tops[0]), 0, "the outer wind");
    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield under one");
    TEST_ASSERT_EQ(state->piece_count, 1, "one winder is recorded");
    TEST_ASSERT_EQ(state->piece_cap, 1, "the allocation holds one");
    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, state), 1,
        "the install stops at the winder");
    TEST_ASSERT_EQ(
        kos_xfer_goal_drive(ctx).kind, KOS_RES_NORMAL,
        "the goal enters it and attaches");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), tops[0], "the span is back");
    TEST_ASSERT_EQ(
        push_entered_wind(ctx, &winds[1], &tops[1]), 0, "the inner wind");
    return 0;
}


/* The second yield of a span has two winders, one more than the
   pieces allocation holds after the first: the allocation grows, the
   records are made in it, and the goal that enters them is at its
   head. A third yield with as many winders reallocates nothing. */
static int test_pieces_grow_between_yields(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *winds[2];
    KosDynNode *tops[2];
    KosXferPiece *pieces;
    KosXferGoal *goal;
    KosContext *ctx;
    Py_ssize_t owner_refs;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    owner_refs = Py_REFCNT(owner);

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;
    TEST_ASSERT_EQ(
        grow_one_winder_span(ctx, owner, val, &state, winds, tops), 0,
        "a second wind on a span yielded under one");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield under two");
    TEST_ASSERT_EQ(state.piece_cap, 2, "the allocation grew to two");
    TEST_ASSERT_EQ(state.piece_count, 2, "both winders are recorded");
    TEST_ASSERT_SAME(state.pieces[0].regs.top, winds[0], "outermost first");
    TEST_ASSERT_SAME(
        state.pieces[0].rest, tops[0], "with the frame resting on it");
    TEST_ASSERT_SAME(state.pieces[1].regs.top, winds[1], "then the inner");
    TEST_ASSERT_SAME(state.pieces[1].rest, tops[1], "under the top frame");
    TEST_ASSERT_EQ(Py_REFCNT(owner), owner_refs, "no goal holds the owner");

    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 1,
        "the install stops at the outermost winder");
    goal = KosContext_GOAL(ctx);
    TEST_ASSERT_NOT_NULL(goal, "a goal is pushed");
    TEST_ASSERT_SAME(
        (KosXferPiece *) (goal + 1), state.pieces,
        "at the head of the grown allocation");
    TEST_ASSERT_EQ(
        kos_xfer_goal_drive(ctx).kind, KOS_RES_NORMAL,
        "the goal enters both and attaches");
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "and retires");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), tops[1], "the span is back");
    TEST_ASSERT_SAME(KosDynNode_PARENT(tops[0]), winds[0], "whole");
    for (int i = 0; i < 2; i++)
        TEST_ASSERT_EQ(
            KosDynWind_ENTERED(winds[i]), 1, "the wind is entered");
    TEST_ASSERT(kos_dyn_skips_hold(tops[1], NULL), "the skip links hold");

    pieces = state.pieces;
    TEST_ASSERT_EQ(
        wind_out_and_freeze(ctx, val), 0, "yield under two again");
    TEST_ASSERT_SAME(state.pieces, pieces, "the grown allocation is kept");
    TEST_ASSERT_EQ(state.piece_cap, 2, "at two");

    kos_gen_state_clear(&state);
    TEST_ASSERT_NULL(state.pieces, "the clear frees the records");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    return 0;
}


/* The same second yield with the grow refused: MemoryError, the list
   emptied, and the chain, the winders and the allocation as they were.
   A later yield grows the allocation. */
static int test_pieces_grow_refused_changes_nothing(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *winds[2];
    KosDynNode *tops[2];
    KosXferPiece *pieces;
    KosXferGoal *goal;
    KosDynGen *gen;
    KosContext *ctx;
    Py_ssize_t owner_refs;
    int refused;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    owner_refs = Py_REFCNT(owner);

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;
    TEST_ASSERT_EQ(
        grow_one_winder_span(ctx, owner, val, &state, winds, tops), 0,
        "a second wind on a span yielded under one");

    gen = kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");
    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, gen), 1, "a span with winders is not frozen");
    pieces = state.pieces;

    test_refuse_realloc_begin(0);
    goal = kos_dyn_gen_wind_out_begin(ctx, gen, val);
    refused = test_refuse_realloc_end();

    TEST_ASSERT_NULL(goal, "the records cannot be made");
    TEST_ASSERT_EQ(refused, 1, "the grow was refused");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_MemoryError), "with MemoryError");
    PyErr_Clear();
    TEST_ASSERT_SAME(state.pieces, pieces, "the allocation stands");
    TEST_ASSERT_EQ(state.piece_cap, 1, "at one");
    TEST_ASSERT_EQ(state.piece_count, 0, "nothing is recorded");
    TEST_ASSERT_EQ(state.wound_count, 0, "nothing is listed");
    TEST_ASSERT_EQ(state.effects.count, 0, "the list is emptied");
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "no goal is pushed");
    TEST_ASSERT_EQ(Py_REFCNT(owner), owner_refs, "nothing holds the owner");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), tops[1], "the chain is whole");
    TEST_ASSERT_SAME(KosDynNode_PARENT(tops[0]), winds[0], "and uncut");
    for (int i = 0; i < 2; i++)
        TEST_ASSERT_EQ(KosDynWind_ENTERED(winds[i]), 1, "no wind is left");
    TEST_ASSERT(kos_dyn_skips_hold(tops[1], NULL), "the skip links hold");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "a later yield works");
    TEST_ASSERT_EQ(state.piece_cap, 2, "and grows the allocation");

    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    return 0;
}


/* === Effects refused at an install === */

/* While set, a RefusingKey's hash raises RuntimeError. A PARAM bound
   by one then refuses its wind: kos_dynparam_enter records the prior
   cell with a dict store, which hashes the key. */
static int refuse_hash = 0;


/* A TRY the refusing hash looks at when it refuses, and the state of
   its effect it saw then */
static KosDynNode *refuse_watch = NULL;
static int refuse_watch_state = -1;


static Py_hash_t refusing_key_hash(PyObject *self) {

    if (refuse_hash) {
        if (refuse_watch)
            refuse_watch_state = KosDynTry_EXC(refuse_watch)->state;
        PyErr_SetString(PyExc_RuntimeError, "refused hash");
        return -1;
    }
    return PyUnicode_Type.tp_hash(self);
}


static PyType_Slot refusing_key_slots[] = {
    {Py_tp_hash, (void *) refusing_key_hash},
    {0, NULL},
};


/* a str subclass, as a PARAM's binding names a str */
static PyType_Spec refusing_key_spec = {
    "test_dynchain.RefusingKey",
    0,
    0,
    Py_TPFLAGS_DEFAULT,
    refusing_key_slots,
};


/* Push a PARAM binding a RefusingKey of type to True. Returns the
   node, or NULL with an error set. */
static KosDynNode *push_refusing_param(KosContext *ctx, PyObject *type) {

    PyObject *key = PyObject_CallFunction(type, "s", "refusing");
    PyObject *bindings = PyDict_New();
    KosDynNode *node = NULL;

    if (key && bindings && PyDict_SetItem(bindings, key, Py_True) == 0)
        node = (KosDynNode *) kos_dyn_push_param_dict(ctx, bindings);
    Py_XDECREF(bindings);
    Py_XDECREF(key);
    return node;
}


/* A span of a root frame, a handling TRY, a PARAM bound by a
   RefusingKey and a frame on top. The freeze lists the PARAM then the
   TRY, innermost first. The plain install puts the TRY back first;
   the PARAM refuses, and the TRY goes out again. */
static int test_install_refused_takes_effects_out_again(void) {

    PyObject *owner = PyList_New(0);
    PyObject *type = PyType_FromSpecWithBases(
        &refusing_key_spec, (PyObject *) &PyUnicode_Type);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *try_;
    KosDynNode *param;
    KosDynNode *top;
    KosDynNode **items;
    KosContext *ctx;
    int r;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(type, "create the refusing key type");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");
    KosDynTry_EXC(try_)->state = KOS_EXC_HANDLING;
    KosDynNode_CAPS(try_) |= KOS_DYN_CAP_EFFECT;
    param = push_refusing_param(ctx, type);
    TEST_ASSERT_NOT_NULL(param, "push the param");
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");
    top = KosContext_DYN_TOP(ctx);

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0, "freeze the span");
    items = effects_items(&state.effects);
    TEST_ASSERT_EQ(state.effects.count, 2, "both effects are listed");
    TEST_ASSERT_SAME(items[0], param, "the param innermost");
    TEST_ASSERT_SAME(items[1], try_, "then the try");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out");

    refuse_watch = try_;
    refuse_watch_state = -1;
    refuse_hash = 1;
    r = kos_dyn_gen_install(ctx, owner, &state);
    refuse_hash = 0;
    refuse_watch = NULL;

    TEST_ASSERT_EQ(r, -1, "the install refuses");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_RuntimeError), "with the param's error");
    PyErr_Clear();
    TEST_ASSERT(
        refuse_watch_state == KOS_EXC_HANDLING,
        "the try was back in when the param refused");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out again");
    TEST_ASSERT_EQ(state.effects.count, 2, "the list stands");
    TEST_ASSERT_SAME(state.active, top, "the span rests in the state");
    TEST_ASSERT_NULL(
        KosDynNode_PARENT(state.bottom), "off any GEN");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) consumer,
        "the consumer is the chain's top");

    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 0, "a later install works");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is back");
    TEST_ASSERT_EQ(state.effects.count, 0, "the list is used up");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_HANDLING,
        "the try's effect is in");
    TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the skip links hold");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze to tear down");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(type);
    return 0;
}


/* A span of a root frame, a handling TRY, a PARAM bound by a
   RefusingKey, a dyn-wind and a frame on top. The yield lists the
   wind, the PARAM and the TRY, innermost first. The install puts back
   what is outside the wind, the TRY first; the PARAM refuses, the TRY
   goes out again, and the span rests with no goal pushed. */
static int test_winding_install_refused_takes_effects_out_again(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *type = PyType_FromSpecWithBases(
        &refusing_key_spec, (PyObject *) &PyUnicode_Type);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *try_;
    KosDynNode *param;
    KosDynNode *wind;
    KosDynNode *top;
    KosDynNode **items;
    KosContext *ctx;
    Py_ssize_t owner_refs;
    int r;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT_NOT_NULL(type, "create the refusing key type");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");
    KosDynTry_EXC(try_)->state = KOS_EXC_HANDLING;
    KosDynNode_CAPS(try_) |= KOS_DYN_CAP_EFFECT;
    param = push_refusing_param(ctx, type);
    TEST_ASSERT_NOT_NULL(param, "push the param");
    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push a wind");
    KosDynWind_ENTERED(wind) = 1;
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");
    top = KosContext_DYN_TOP(ctx);

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");
    items = effects_items(&state.effects);
    TEST_ASSERT_EQ(state.wound_count, 3, "the wind and both effects");
    TEST_ASSERT_EQ(state.piece_count, 1, "one winder is recorded");
    TEST_ASSERT_SAME(items[0], wind, "the wind innermost");
    TEST_ASSERT_SAME(items[1], param, "then the param");
    TEST_ASSERT_SAME(items[2], try_, "then the try");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out");
    owner_refs = Py_REFCNT(owner);

    refuse_watch = try_;
    refuse_watch_state = -1;
    refuse_hash = 1;
    r = kos_dyn_gen_install(ctx, owner, &state);
    refuse_hash = 0;
    refuse_watch = NULL;

    TEST_ASSERT_EQ(r, -1, "the install refuses");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_RuntimeError), "with the param's error");
    PyErr_Clear();
    TEST_ASSERT(
        refuse_watch_state == KOS_EXC_HANDLING,
        "the try was back in when the param refused");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out again");
    TEST_ASSERT_EQ(state.wound_count, 3, "the list stands");
    TEST_ASSERT_EQ(state.piece_count, 1, "and the record");
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "no goal is pushed");
    TEST_ASSERT_EQ(
        Py_REFCNT(owner), owner_refs, "the freed goal let go of the owner");
    TEST_ASSERT_SAME(state.active, top, "the span rests in the state");
    TEST_ASSERT_NULL(KosDynNode_PARENT(state.bottom), "off any GEN");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) consumer,
        "the consumer is the chain's top");

    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 1,
        "a later install stops at the winder");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), wind, "which is the top");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_HANDLING,
        "the try's effect is in");
    TEST_ASSERT_EQ(
        kos_xfer_goal_drive(ctx).kind, KOS_RES_NORMAL,
        "the goal enters and attaches");
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "and retires");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is back");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 1, "the wind is entered");
    TEST_ASSERT(kos_dyn_skips_hold(top, NULL), "the skip links hold");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield to tear down");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    Py_DECREF(type);
    return 0;
}


/* A span of a root frame, a dyn-wind, a handling TRY, a PARAM bound by
   a RefusingKey, a second dyn-wind and a frame on top. The yield lists
   the inner wind, the PARAM, the TRY and the outer wind. The install
   stops at the outer wind; once it is entered, the attach puts back
   what lies between the two winds, the TRY first. The PARAM refuses:
   the TRY goes out again and nothing is attached. The goal given up by
   the raise frees what it held. */
static int test_winding_attach_refused_takes_effects_out_again(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *type = PyType_FromSpecWithBases(
        &refusing_key_spec, (PyObject *) &PyUnicode_Type);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *winds[2];
    KosDynNode *try_;
    KosDynNode *param;
    KosDynNode **items;
    KosContext *ctx;
    KosOpResult r;
    Py_ssize_t owner_refs;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT_NOT_NULL(type, "create the refusing key type");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    winds[0] = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(winds[0], "push the outer wind");
    KosDynWind_ENTERED(winds[0]) = 1;
    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");
    KosDynTry_EXC(try_)->state = KOS_EXC_HANDLING;
    KosDynNode_CAPS(try_) |= KOS_DYN_CAP_EFFECT;
    param = push_refusing_param(ctx, type);
    TEST_ASSERT_NOT_NULL(param, "push the param");
    winds[1] = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(winds[1], "push the inner wind");
    KosDynWind_ENTERED(winds[1]) = 1;
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");
    items = effects_items(&state.effects);
    TEST_ASSERT_EQ(state.wound_count, 4, "both winds and both effects");
    TEST_ASSERT_EQ(state.piece_count, 2, "two winders are recorded");
    TEST_ASSERT_SAME(items[0], winds[1], "the inner wind innermost");
    TEST_ASSERT_SAME(items[1], param, "then the param");
    TEST_ASSERT_SAME(items[2], try_, "then the try");
    TEST_ASSERT_SAME(items[3], winds[0], "then the outer wind");
    owner_refs = Py_REFCNT(owner);

    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 1,
        "the install stops at the outer wind");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), winds[0], "which is the top");
    TEST_ASSERT_NULL(KosDynNode_PARENT(try_), "what rests on it is cut off");

    refuse_watch = try_;
    refuse_watch_state = -1;
    refuse_hash = 1;
    r = kos_xfer_goal_drive(ctx);
    refuse_hash = 0;
    refuse_watch = NULL;

    TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the attach refuses");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_RuntimeError), "with the param's error");
    TEST_ASSERT(
        refuse_watch_state == KOS_EXC_HANDLING,
        "the try was back in when the param refused");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out again");
    TEST_ASSERT_NULL(KosDynNode_PARENT(try_), "nothing is attached");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), winds[0], "the outer wind is the top");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(winds[0]), 1, "and is entered");
    TEST_ASSERT_NOT_NULL(KosContext_GOAL(ctx), "the goal is still pushed");

    /* the raise ingress gives the goal up with the error in hand */
    kos_xfer_goal_abandon_stepping(ctx, 1);
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_RuntimeError), "the error stands");
    PyErr_Clear();
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "the goal is given up");
    TEST_ASSERT_EQ(state.piece_count, 0, "with the records");
    TEST_ASSERT_EQ(state.wound_count, 0, "and the list");
    TEST_ASSERT_EQ(Py_REFCNT(owner), owner_refs, "and the owner");
    TEST_ASSERT(kos_dyn_skips_hold(winds[0], NULL), "the skip links hold");
    TEST_ASSERT_EQ(
        KosDynWind_ENTERED(winds[0]), 1,
        "the wind whose enter completed stays entered");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield to tear down");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    Py_DECREF(type);
    return 0;
}


/* a dyn-wind's row with both segments, neither of which is ever run:
   the tests that use it refuse the segment's frame first */
static KosExtra unrun_wind_row;


/* A span of a root frame, a dyn-wind with both segments and a frame on
   top, on a chain with no room for a segment's frame. The yield's
   leave of the wind fails outright, and so does the next step's enter.
   After the leave the goal that made the call tells the wind it did
   not complete (kos_dyn_wound_out); a failed enter leaves the wind as
   it was. Either way the wind has no segment in flight when the
   failure is raised and stands as one never entered. */
static int test_a_winding_tells_the_winder_whose_call_failed(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *wind;
    KosDynNode *top;
    KosDynGen *gen;
    KosXferGoal *goal;
    KosContext *ctx;
    KosOpResult r;
    unsigned depth;

    TEST_ASSERT(owner && val && ns && gen_ns, "create the objects");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    /* the segments are named and never read */
    unrun_wind_row.f[0].obj = (PyObject *) fake_ops;
    unrun_wind_row.f[1].obj = (PyObject *) fake_ops;
    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &unrun_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");
    KosDynWind_ENTERED(wind) = 1;
    top = (KosDynNode *) kos_dyn_push_frame_empty(ctx);
    TEST_ASSERT_NOT_NULL(top, "push the top frame");

    /* the yield: the leave cannot run the after segment */
    gen = kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");
    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, gen), 1, "a span with a winder is not frozen");
    goal = kos_dyn_gen_wind_out_begin(ctx, gen, val);
    TEST_ASSERT_NOT_NULL(goal, "record the winder");
    depth = KosDynFrame_DEPTH(root);
    KosDynFrame_DEPTH(root) = kos_frame_depth_limit;
    r = kos_xfer_goal_run_kept(ctx, goal);
    KosDynFrame_DEPTH(root) = depth;

    TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the leave fails outright");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), wind, "the wind is the top");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_IDLE,
        "the goal told it: no segment is in flight");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "and it is not entered");

    /* the raise ingress gives the goal up with the error in hand */
    kos_xfer_goal_abandon_stepping(ctx, 1);
    TEST_ASSERT_NOT_NULL(PyErr_Occurred(), "the failure stands");
    PyErr_Clear();
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "the goal is given up");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is whole");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_IDLE, "the wind is as it was");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "never entered");

    /* a yield that runs nothing, then the step: the enter cannot run
       the before segment */
    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");
    TEST_ASSERT_EQ(
        kos_dyn_gen_install(ctx, owner, &state), 1,
        "the install stops at the wind");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), wind, "which is the top");
    TEST_ASSERT_SAME(KosContext_FRAME(ctx), root, "on the root frame");
    depth = KosDynFrame_DEPTH(root);
    KosDynFrame_DEPTH(root) = kos_frame_depth_limit;
    r = kos_xfer_goal_drive(ctx);
    KosDynFrame_DEPTH(root) = depth;

    TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the enter fails outright");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_IDLE,
        "the wind is as it was: no segment is in flight");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "and it is not entered");

    kos_xfer_goal_abandon_stepping(ctx, 1);
    TEST_ASSERT_NOT_NULL(PyErr_Occurred(), "the failure stands");
    PyErr_Clear();
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "the goal is given up");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), top, "the span is whole");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "the wind never entered");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield to tear down");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    return 0;
}


/* === Clearing a resting span === */

/* Push a TRY handling exc, which displaced nothing: exc is the
   thread's handled exception, as the TRY's consume of a raise leaves
   it. Returns the node, or NULL. */
static KosDynNode *push_handling_try(KosContext *ctx, PyObject *exc) {

    KosDynNode *node = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));

    if (! node)
        return NULL;
    KosDynTry_EXC(node)->state = KOS_EXC_HANDLING;
    KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
    PyErr_SetExcInfo(
        Py_NewRef((PyObject *) Py_TYPE(exc)), Py_NewRef(exc), NULL);
    return node;
}


/* Push a PARAM binding name to value. Returns the node, or NULL with
   an error set. */
static KosDynNode *push_bound_param(
    KosContext *ctx,
    PyObject *name,
    PyObject *value) {

    PyObject *bindings = PyDict_New();
    KosDynNode *node = NULL;

    if (bindings && PyDict_SetItem(bindings, name, value) == 0)
        node = (KosDynNode *) kos_dyn_push_param_dict(ctx, bindings);
    Py_XDECREF(bindings);
    return node;
}


/* A span of a root frame, a TRY handling an exception, a PARAM and a
   frame on top, frozen with both effects out, then cleared from its
   state: the exception the TRY holds off the thread is released once,
   and the PARAM's cell lets go of its value. */
static int test_state_clear_releases_resting_effects(void) {

    PyObject *owner = PyList_New(0);
    PyObject *exc = PyObject_CallFunction(PyExc_ValueError, "s", "held");
    PyObject *name = PyUnicode_FromString("bound");
    PyObject *value = PyList_New(0);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *try_;
    KosContext *ctx;
    Py_ssize_t exc_refs;
    Py_ssize_t value_refs;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(exc, "create the handled exception");
    TEST_ASSERT(name && value, "create the binding");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    exc_refs = Py_REFCNT(exc);
    value_refs = Py_REFCNT(value);

    KosContext_EvalEnter(ctx, NULL);
    /* the consumer is running, as it is at a real yield: its handled
       exception is the thread's */
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    try_ = push_handling_try(ctx, exc);
    TEST_ASSERT_NOT_NULL(try_, "push a try handling the exception");
    TEST_ASSERT_NOT_NULL(
        push_bound_param(ctx, name, value), "push a param");
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0, "freeze the span");
    TEST_ASSERT_EQ(state.effects.count, 2, "both effects are listed");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out");
    TEST_ASSERT_SAME(
        KosDynTry_EXC(try_)->saved.value, exc, "holding its exception");
    TEST_ASSERT_EQ(
        Py_REFCNT(exc), exc_refs + 1, "by the reference the thread gave up");
    TEST_ASSERT_NULL(
        PyDict_GetItem(KosContext_PARAM_REFS(ctx), name),
        "the param's effect is out");
    TEST_ASSERT_EQ(
        Py_REFCNT(value), value_refs + 1, "its cell holds the value");

    kos_gen_state_clear(&state);
    TEST_ASSERT_EQ(
        Py_REFCNT(exc), exc_refs, "the clear releases the exception once");
    TEST_ASSERT_EQ(
        Py_REFCNT(value), value_refs, "and the param's value");

    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(exc);
    Py_DECREF(name);
    Py_DECREF(value);
    return 0;
}


/* A span of a root frame, a TRY handling an exception, a PARAM, a
   dyn-wind and a frame on top, rested by a yield that left the wind.
   The span rests whole, so the clear reaches the nodes under the wind
   and releases what their effects hold, and frees the list's array. */
static int test_state_clear_releases_wound_span(void) {

    PyObject *owner = PyList_New(0);
    PyObject *val = PyLong_FromLong(7);
    PyObject *exc = PyObject_CallFunction(PyExc_ValueError, "s", "held");
    PyObject *name = PyUnicode_FromString("bound");
    PyObject *value = PyList_New(0);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *try_;
    KosDynNode *wind;
    KosContext *ctx;
    Py_ssize_t exc_refs;
    Py_ssize_t value_refs;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    TEST_ASSERT_NOT_NULL(val, "create a value to yield");
    TEST_ASSERT_NOT_NULL(exc, "create the handled exception");
    TEST_ASSERT(name && value, "create the binding");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");
    exc_refs = Py_REFCNT(exc);
    value_refs = Py_REFCNT(value);

    KosContext_EvalEnter(ctx, NULL);
    /* the consumer is running, as it is at a real yield: its handled
       exception is the thread's */
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    try_ = push_handling_try(ctx, exc);
    TEST_ASSERT_NOT_NULL(try_, "push a try handling the exception");
    TEST_ASSERT_NOT_NULL(
        push_bound_param(ctx, name, value), "push a param");
    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &bare_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push a wind");
    KosDynWind_ENTERED(wind) = 1;
    TEST_ASSERT_NOT_NULL(kos_dyn_push_frame_empty(ctx), "push the top frame");

    TEST_ASSERT_EQ(wind_out_and_freeze(ctx, val), 0, "yield");
    TEST_ASSERT_EQ(state.wound_count, 3, "the wind and both effects");
    TEST_ASSERT_EQ(state.effects.cap, 3, "listed on the heap");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try's effect is out");
    TEST_ASSERT_EQ(
        Py_REFCNT(exc), exc_refs + 1, "holding its exception off the thread");
    TEST_ASSERT_NULL(
        PyDict_GetItem(KosContext_PARAM_REFS(ctx), name),
        "the param's effect is out");

    kos_gen_state_clear(&state);
    TEST_ASSERT_EQ(
        Py_REFCNT(exc), exc_refs, "the clear releases the exception once");
    TEST_ASSERT_EQ(
        Py_REFCNT(value), value_refs, "and the param's value");
    TEST_ASSERT_EQ(state.effects.cap, 0, "and frees the array");

    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(val);
    Py_DECREF(exc);
    Py_DECREF(name);
    Py_DECREF(value);
    return 0;
}


/* === Leave and enter by kind === */


/* The value the thread shows as the handled exception, borrowed. */
static PyObject *handled_value(void) {

    PyObject *typ, *val, *tb;

    PyErr_GetExcInfo(&typ, &val, &tb);
    Py_XDECREF(typ);
    Py_XDECREF(tb);
    Py_XDECREF(val);
    return val;
}


/* A TRY handling an exception leaves a chain with its own exception
   taken into itself and the one it displaced back on the thread, and
   is handling it again once it is entered. */
static int test_leave_and_enter_of_a_handling_try(void) {

    PyObject *ns = PyDict_New();
    PyObject *outer = PyObject_CallNoArgs(PyExc_KeyError);
    PyObject *own = PyObject_CallNoArgs(PyExc_ValueError);
    KosDynFrame *frame;
    KosDynNode *try_;
    KosContext *ctx;

    TEST_ASSERT(ns && outer && own, "create the namespace and exceptions");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    /* a context the evaluator runs keeps its handled exception on
       the thread */
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;

    /* a handler outside the region is running, then the region takes
       a raise of its own */
    PyErr_SetExcInfo(Py_NewRef(PyExc_KeyError), Py_NewRef(outer), NULL);
    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");
    KosExc_Fetch(&KosDynTry_EXC(try_)->saved);
    PyErr_SetExcInfo(Py_NewRef(PyExc_ValueError), Py_NewRef(own), NULL);
    KosDynTry_EXC(try_)->state = KOS_EXC_HANDLING;
    KosDynNode_CAPS(try_) |= KOS_DYN_CAP_EFFECT;

    TEST_ASSERT(
        kos_dyn_leave(ctx, try_, KOS_XFER_EVENT_TRANSFER).kind
        == KOS_RES_NORMAL,
        "the leave completes");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_FROZEN,
        "the try holds its own exception");
    TEST_ASSERT_SAME(
        KosDynTry_EXC(try_)->saved.value, own, "which is the one it took");
    TEST_ASSERT_SAME(
        handled_value(), outer, "the thread shows the displaced one");

    TEST_ASSERT(
        kos_dyn_enter(ctx, try_).kind == KOS_RES_NORMAL,
        "the enter completes");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_HANDLING,
        "the try is handling again");
    TEST_ASSERT_SAME(handled_value(), own, "the thread shows the try's own");
    TEST_ASSERT_SAME(
        KosDynTry_EXC(try_)->saved.value, outer,
        "the try holds the displaced one");

    /* a pop is a leave too */
    TEST_ASSERT_EQ(
        kos_dyn_pop_try(ctx, (KosDynTry *) try_), 0, "pop the try");
    TEST_ASSERT_SAME(
        handled_value(), outer, "the pop gives back the displaced one");

    PyErr_SetExcInfo(NULL, NULL, NULL);
    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(outer);
    Py_DECREF(own);
    return 0;
}


/* What a for-each step's provider was told */
static int step_finish_calls = 0;
static int step_finish_exhausted = -1;

static void step_finish(PyObject *self, int exhausted) {

    (void) self;
    step_finish_calls++;
    step_finish_exhausted = exhausted;
}


static KOS_PRESERVE_NONE KosOpResult step_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

    (void) ctx;
    (void) state;
    Py_XDECREF(value);
    return EVAL_NORMAL();
}


/* A step kind with no abandon, as a step instruction's is: the region
   holds the iterator. */
static KOS_RESUME_KIND_STEP(leave_step_kind, "test-for-each-step",
                            step_resume, NULL, kos_resume_clone_shared,
                            NULL, NULL);


/* A FOREACH leaving a chain with a step in flight finishes the
   request, once, and leaves the resume on the loop's frame. */
static int test_leave_of_a_foreach_ends_the_step(void) {

    PyObject *ns = PyDict_New();
    PyObject *iter = PyList_New(0);
    KosIterSlots islots;
    KosDynFrame *frame;
    KosDynNode *node;
    KosContext *ctx;

    TEST_ASSERT(ns && iter, "create the namespace and the iterator");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    node = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push a for-each");
    TEST_ASSERT_SAME(KosContext_FRAME(ctx), frame, "the frame is live");

    memset(&islots, 0, sizeof(islots));
    islots.ki_finish = step_finish;
    KosDynForeach_REQ(node)->iter = iter;
    KosDynForeach_REQ(node)->islots = &islots;
    KosDynFrame_RESUME_KIND(frame) = &leave_step_kind;
    step_finish_calls = 0;
    step_finish_exhausted = -1;

    TEST_ASSERT(
        kos_dyn_leave(ctx, node, KOS_XFER_EVENT_TRANSFER).kind
        == KOS_RES_NORMAL,
        "the leave completes");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told");
    TEST_ASSERT_EQ(step_finish_exhausted, 0, "that the step is over");
    TEST_ASSERT(
        KosDynFrame_FLAGS(frame) & KOS_FRAME_STEP_COPIED,
        "the frame has no step open");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(frame), &leave_step_kind,
        "the resume stays the frame's");

    /* a second leave, a kept copy's among them, has no step to end */
    TEST_ASSERT(
        kos_dyn_leave(ctx, node, KOS_XFER_EVENT_NONE).kind
        == KOS_RES_NORMAL,
        "a second leave completes");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told once");

    KosDynFrame_RESUME_KIND(frame) = NULL;
    KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_STEP_COPIED;
    KosDynForeach_REQ(node)->islots = NULL;
    TEST_ASSERT_EQ(
        kos_dyn_pop_foreach(ctx, (KosDynForeach *) node), 0,
        "pop the for-each");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A FOREACH with a step in flight comes off a chain by the two ways a
   walk takes a node with no skip bit: kept for a continuation by the
   keeping unlink, as every kept node is, and freed by the release,
   under the walk's event. Each ends the step, once. */
static int test_a_foreach_with_a_step_in_flight_is_kept_or_released(void) {

    PyObject *ns = PyDict_New();
    KosIterSlots islots;
    KosDynNode *kept = NULL;
    KosDynFrame *frame;
    KosDynNode *node;
    KosContext *ctx;
    KosOpResult r;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    memset(&islots, 0, sizeof(islots));
    islots.ki_finish = step_finish;

    /* kept */
    node = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push a for-each");
    TEST_ASSERT(
        ! (KosDynNode_CAPS(node) & KOS_DYN_CAP_SKIP),
        "a for-each carries no skip bit");
    KosDynForeach_REQ(node)->iter = PyList_New(0);
    TEST_ASSERT_NOT_NULL(KosDynForeach_REQ(node)->iter, "create the iterator");
    KosDynForeach_REQ(node)->islots = &islots;
    KosDynFrame_RESUME_KIND(frame) = &leave_step_kind;
    step_finish_calls = 0;
    step_finish_exhausted = -1;

    r = kos_dyn_unlink_top_keep(ctx, &kept);
    TEST_ASSERT_EQ(r.kind, KOS_RES_NORMAL, "the for-each is kept");
    TEST_ASSERT_SAME(kept, node, "the kept node is the for-each");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the frame beneath it is dyn_top");
    TEST_ASSERT_NULL(KosDynNode_PARENT(kept), "the kept node has no parent");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told");
    TEST_ASSERT_EQ(step_finish_exhausted, 0, "that the step is over");
    TEST_ASSERT(
        KosDynFrame_FLAGS(frame) & KOS_FRAME_STEP_COPIED,
        "the frame has no step open");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(frame), &leave_step_kind,
        "the resume stays the frame's");
    kos_dynnode_free(kept);

    /* released */
    KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_STEP_COPIED;
    node = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push another for-each");
    KosDynForeach_REQ(node)->iter = PyList_New(0);
    TEST_ASSERT_NOT_NULL(KosDynForeach_REQ(node)->iter, "create the iterator");
    KosDynForeach_REQ(node)->islots = &islots;
    step_finish_calls = 0;
    step_finish_exhausted = -1;

    kos_dyn_release_top(ctx, node, KOS_XFER_EVENT_RAISE);
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the released node is off the chain");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told");
    TEST_ASSERT_EQ(step_finish_exhausted, 0, "that the step is over");
    TEST_ASSERT(
        KosDynFrame_FLAGS(frame) & KOS_FRAME_STEP_COPIED,
        "the frame has no step open");

    KosDynFrame_RESUME_KIND(frame) = NULL;
    KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_STEP_COPIED;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


static int given_up_abandon_calls;

static void given_up_abandon(void *state) {
    (void) state;
    given_up_abandon_calls++;
}

/* A step kind whose frame tells its provider when it gives the step
   up, as a next's or a yield-from's does. */
static KOS_RESUME_KIND_STEP(given_up_step_kind, "test-step",
                            step_resume, NULL, kos_resume_clone_shared,
                            NULL, given_up_abandon);


/* A GEN's copy entered while a span of its generator rests: the span
   is freed for the copy, and a frame of it whose resume holds a step
   tells its provider nothing, as a copied frame tells it nothing. */
static int test_a_gen_entered_over_a_resting_span_tells_no_provider(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosExcState handled;
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynGen *gen;
    KosDynNode *tmpl;
    KosDynNode *copy;
    KosContext *ctx;
    int step_state = 0;

    TEST_ASSERT(owner && ns && gen_ns, "create the objects");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    /* the generator's frame holds a step of a provider of its own */
    KosDynFrame_RESUME_KIND(root) = &given_up_step_kind;
    KosDynFrame_RESUME_STATE(root) = &step_state;

    gen = kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(gen, "the running frame is a generator's");
    KosExc_Init(&handled);
    tmpl = kos_dyn_capture((KosDynNode *) gen, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the gen");

    TEST_ASSERT_EQ(kos_dyn_gen_freeze(ctx, gen), 0, "the span rests");
    TEST_ASSERT_SAME(state.active, root, "in the state record");

    copy = kos_dyn_apply(tmpl);
    TEST_ASSERT_NOT_NULL(copy, "apply the template's gen");
    kos_dynnode_link(copy, (KosDynNode *) consumer);
    given_up_abandon_calls = 0;
    TEST_ASSERT_EQ(
        kos_dyn_enter(ctx, copy).kind, KOS_RES_NORMAL, "enter the copy");
    TEST_ASSERT_NULL(state.active, "the resting span is freed");
    TEST_ASSERT_EQ(
        given_up_abandon_calls, 0, "and its frame told its provider nothing");

    KosDynNode_PARENT(copy) = NULL;
    kos_dynnode_free(copy);
    kos_dynnode_free(tmpl);
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* === A break or a continue at its loop === */


/* A LOOP or a FOREACH takes the break or continue found for it: a
   continue sends the frame to the continue pc with the region still
   on the chain, and a break ends the region and leaves its value on
   the frame's operands. Any other signal passes. */
static int check_handle_of_a_loop_region(int foreach) {

    PyObject *ns = PyDict_New();
    PyObject *kept = PyList_New(0);
    PyObject *broke = PyList_New(0);
    PyObject *top;
    KosDynFrame *frame;
    KosDynNode *node;
    KosContext *ctx;
    KosOpResult out = EVAL_FATAL();

    TEST_ASSERT(ns && kept && broke, "create the objects");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    KosContext_SET_PC(ctx, FAKE_INSN(0));

    node = foreach
        ? (KosDynNode *) kos_dyn_push_foreach(ctx, FAKE_INSN(3), FAKE_INSN(2))
        : (KosDynNode *) kos_dyn_push_loop(ctx, FAKE_INSN(3), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push the region");
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_True), 0, "an operand of the body");

    TEST_ASSERT_EQ(
        kos_dyn_handle(ctx, node, KOS_XFER_EVENT_RAISE, NULL,
                       KOS_PENDING_RETURN_NONE, &out),
        KOS_HANDLE_PASS, "a raise passes");
    TEST_ASSERT_SAME(KosContext_PC(ctx), FAKE_INSN(0), "and moves nothing");

    TEST_ASSERT_EQ(
        kos_dyn_handle(ctx, node, KOS_XFER_EVENT_CONTINUE, Py_NewRef(kept),
                       KOS_PENDING_RETURN_CONTINUE, &out),
        KOS_HANDLE_CONSUMED, "a continue is taken");
    TEST_ASSERT_EQ(out.kind, KOS_RES_NORMAL, "and answers normally");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), node, "the region is still dyn_top");
    TEST_ASSERT_SAME(
        KosDynRegion_RESULT(node), kept, "it keeps the continue's value");
    TEST_ASSERT_EQ(KosContext_StackLen(ctx), 0, "the operands are cleared");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(2), "the frame is at the continue pc");

    /* found from above, with a region of the body still on the chain */
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_try(ctx, FAKE_INSN(1)), "a try in the body");
    out = kos_dyn_unwind_to_loop(
        ctx, KOS_XFER_EVENT_BREAK, Py_NewRef(broke));
    TEST_ASSERT_EQ(out.kind, KOS_RES_NORMAL, "a break is taken");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the region is gone, the try with it");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(3), "the frame is at the break pc");
    TEST_ASSERT_EQ(KosContext_StackLen(ctx), 1, "one operand is left");
    top = KosContext_StackPopRef(ctx);
    TEST_ASSERT_SAME(top, broke, "the break's value");
    Py_DECREF(top);
    TEST_ASSERT_REFCNT(kept, 1, "the region gave the continue's value up");
    TEST_ASSERT_REFCNT(broke, 1, "and the break's value is the caller's");

    Py_DECREF(kept);
    Py_DECREF(broke);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


static int test_handle_of_a_loop_takes_a_break_and_a_continue(void) {

    TEST_ASSERT_EQ(check_handle_of_a_loop_region(0), 0, "a loop");
    return 0;
}


static int test_handle_of_a_foreach_takes_a_break_and_a_continue(void) {

    TEST_ASSERT_EQ(check_handle_of_a_loop_region(1), 0, "a for-each");
    return 0;
}


/* === The restore of a node that stays through an application === */


/* A FOREACH of the seam's run ends a step in flight, once, and leaves
   the resume on the loop's frame for that frame's restore. */
static int test_restore_of_a_foreach_ends_the_step(void) {

    PyObject *ns = PyDict_New();
    PyObject *iter = PyList_New(0);
    KosIterSlots islots;
    KosDynFrame *frame;
    KosDynNode *node;
    KosDynNode *copy;
    KosContext *ctx;

    TEST_ASSERT(ns && iter, "create the namespace and the iterator");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    node = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push a for-each");

    memset(&islots, 0, sizeof(islots));
    islots.ki_finish = step_finish;
    KosDynForeach_REQ(node)->iter = iter;
    KosDynForeach_REQ(node)->islots = &islots;

    copy = kos_dyn_apply(node);
    TEST_ASSERT_NOT_NULL(copy, "the template's node is applied");

    KosDynFrame_RESUME_KIND(frame) = &leave_step_kind;
    step_finish_calls = 0;
    step_finish_exhausted = -1;

    TEST_ASSERT_EQ(kos_dyn_restore(ctx, node, copy), 0, "the restore");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told");
    TEST_ASSERT_EQ(step_finish_exhausted, 0, "that the step is over");
    TEST_ASSERT(
        KosDynFrame_FLAGS(frame) & KOS_FRAME_STEP_COPIED,
        "the frame has no step open");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(frame), &leave_step_kind,
        "the resume stays the frame's");
    TEST_ASSERT_SAME(
        KosDynForeach_REQ(node)->iter, iter,
        "the iterator is the live one still");

    /* a frame waiting on nothing has no step to end */
    KosDynFrame_RESUME_KIND(frame) = NULL;
    KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_STEP_COPIED;
    TEST_ASSERT_EQ(kos_dyn_restore(ctx, node, copy), 0, "a second restore");
    TEST_ASSERT_EQ(step_finish_calls, 1, "the provider is told once");

    KosDynForeach_REQ(copy)->islots = NULL;
    kos_dynchain_free(copy, NULL);
    KosDynForeach_REQ(node)->islots = NULL;
    TEST_ASSERT_EQ(
        kos_dyn_pop_foreach(ctx, (KosDynForeach *) node), 0,
        "pop the for-each");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A frame of the seam's run gives up the resume it held and takes its
   copy's pc, acting pc, demand mark and resume, which the copy then
   no longer owns. */
static int test_restore_of_a_frame_takes_the_copys_state(void) {

    PyObject *ns = PyDict_New();
    KosDynFrame *live;
    KosDynFrame *tmpl;
    KosDynNode *copy;
    KosContext *ctx;
    int marker = 0;
    int prior = 0;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    live = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(live, "create the live frame");
    ctx = KosContext_New(live, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    Py_INCREF(ns);
    tmpl = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(tmpl, "create the template's frame");
    KosDynNode_NODE_ID(tmpl) = kos_dynnode_id((KosDynNode *) live);
    KosDynFrame_PC(tmpl) = FAKE_INSN(2);
    KosDynFrame_ACTING_PC(tmpl) = FAKE_INSN(3);
    KosDynFrame_FLAGS(tmpl) |= KOS_FRAME_DEMAND;
    KosDynFrame_RESUME_KIND(tmpl) = &leave_step_kind;
    KosDynFrame_RESUME_STATE(tmpl) = &marker;

    copy = kos_dyn_apply((KosDynNode *) tmpl);
    TEST_ASSERT_NOT_NULL(copy, "the template's frame is applied");

    KosDynFrame_RESUME_KIND(live) = &leave_step_kind;
    KosDynFrame_RESUME_STATE(live) = &prior;

    TEST_ASSERT_EQ(
        kos_dyn_restore(ctx, (KosDynNode *) live, copy), 0, "the restore");
    TEST_ASSERT_SAME(
        KosDynFrame_PC(live), FAKE_INSN(2), "the frame has the copy's pc");
    TEST_ASSERT_SAME(
        KosDynFrame_ACTING_PC(live), FAKE_INSN(3),
        "and its acting pc");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(2),
        "the live register has the pc of the context's frame");
    TEST_ASSERT(
        KosDynFrame_FLAGS(live) & KOS_FRAME_DEMAND,
        "the frame has the copy's demand mark");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(live), &leave_step_kind,
        "the frame has the copy's resume");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_STATE(live), &marker, "with the copy's state");
    TEST_ASSERT(
        KosDynFrame_FLAGS(live) & KOS_FRAME_STEP_COPIED,
        "a resume that steps is a copied one");
    TEST_ASSERT_NULL(
        KosDynFrame_RESUME_KIND(copy), "the copy holds no resume");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_STATE(tmpl), &marker,
        "the template keeps its own");

    kos_dynchain_free(copy, NULL);
    KosDynFrame_RESUME_KIND(tmpl) = NULL;
    KosDynFrame_RESUME_STATE(tmpl) = NULL;
    kos_dynframe_free(tmpl);
    KosDynFrame_RESUME_KIND(live) = NULL;
    KosDynFrame_RESUME_STATE(live) = NULL;
    KosDynFrame_FLAGS(live) &= ~(KOS_FRAME_STEP_COPIED | KOS_FRAME_DEMAND);
    KosDynFrame_PC(live) = NULL;
    KosDynFrame_ACTING_PC(live) = NULL;
    KosContext_SET_PC(ctx, NULL);
    ctx->acting_pc = NULL;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* === A frame that holds its resume as a capture === */


/* The live state a held capture is applied to */
static int held_state = 0;

static PyObject *held_capture(const KosResumeKind *kind, void *state) {

    PyObject *capture = kos_resume_dud_capture(kind, state);

    /* the capture names the kind that made it, whose apply it takes */
    if (capture)
        KosResumeCapture_KIND(capture) = kind;
    return capture;
}

static void *held_apply(KosContext *ctx, PyObject *capture) {

    (void) ctx;
    (void) capture;
    return &held_state;
}

/* A kind whose state a continuation holds as a capture */
static const KosResumeKind held_kind = {
    "test-held-resume", step_resume, NULL, NULL, NULL, 0, NULL, NULL, 0,
    held_capture, held_apply };


/* A frame says when it holds its resume as a capture
   (kos_dyn_node_has_enter), which is what makes it a split point of a
   transfer's target: its capture's copy and that copy's applied copy
   say so, and a frame whose capture was applied, by its enter or by a
   restore, no longer does. */
static int test_a_frame_says_when_it_holds_a_capture(void) {

    PyObject *ns = PyDict_New();
    KosExcState handled;
    KosDynFrame *live;
    KosDynNode *tmpl;
    KosDynNode *copy;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    live = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(live, "create the frame");
    ctx = KosContext_New(live, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    KosDynFrame_RESUME_KIND(live) = &held_kind;
    KosDynFrame_RESUME_STATE(live) = &held_state;

    KosExc_Init(&handled);
    tmpl = kos_dyn_capture((KosDynNode *) live, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the frame");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(tmpl), &kos_capture_resume_kind,
        "the capture's copy holds the resume as a capture");
    TEST_ASSERT(kos_dyn_node_has_enter(tmpl), "and says so");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter((KosDynNode *) live),
        "the live frame holds its resume live");

    copy = kos_dyn_apply(tmpl);
    TEST_ASSERT_NOT_NULL(copy, "apply the template's frame");
    TEST_ASSERT(
        kos_dyn_node_has_enter(copy),
        "the applied copy says it holds a capture");
    TEST_ASSERT_EQ(
        kos_dyn_enter(ctx, copy).kind, KOS_RES_NORMAL, "enter the copy");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(copy), &held_kind,
        "its enter applied the capture");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter(copy),
        "and it holds a capture no longer");
    TEST_ASSERT(
        kos_dyn_node_has_enter(tmpl),
        "the template's frame holds its own still");
    kos_dynchain_free(copy, NULL);

    copy = kos_dyn_apply(tmpl);
    TEST_ASSERT_NOT_NULL(copy, "apply the template's frame again");
    TEST_ASSERT_EQ(
        kos_dyn_restore(ctx, (KosDynNode *) live, copy), 0, "the restore");
    TEST_ASSERT_SAME(
        KosDynFrame_RESUME_KIND(live), &held_kind,
        "the live frame has the resume, applied");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter((KosDynNode *) live),
        "and holds no capture");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter(copy),
        "the copy gave its capture up");
    kos_dynchain_free(copy, NULL);

    kos_dynchain_free(tmpl, NULL);
    KosDynFrame_RESUME_KIND(live) = NULL;
    KosDynFrame_RESUME_STATE(live) = NULL;
    KosDynFrame_PC(live) = NULL;
    KosDynFrame_ACTING_PC(live) = NULL;
    KosContext_SET_PC(ctx, NULL);
    ctx->acting_pc = NULL;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* Each kind says whether its enter has anything to do, which is what
   makes a node a split point of a copy an invoke attaches: a PARAM, a
   WIND and a GEN always; a TRY, a FINALLY and a WITH from what they
   hold; a kind with no enter never. */
static int test_a_node_says_whether_its_enter_does_anything(void) {

    PyObject *owner = PyList_New(0);
    PyObject *name = PyUnicode_FromString("bound");
    PyObject *value = PyList_New(0);
    PyObject *ns = PyDict_New();
    PyObject *gen_ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynFrame *root;
    KosDynNode *node;
    KosContext *ctx;

    TEST_ASSERT(owner && name && value, "create the objects");
    TEST_ASSERT(ns && gen_ns, "create the namespaces");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    root = kos_dynframe_new(NULL, NULL, gen_ns);
    TEST_ASSERT(consumer && root, "create the frames");
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the consumer's context");

    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, root);
    TEST_ASSERT_EQ(
        kos_dyn_gen_install_bootstrap(ctx, owner, &state, (KosDynNode *) root),
        0, "install the generator's frame");
    state.active = NULL;

    TEST_ASSERT(
        ! kos_dyn_node_has_enter((KosDynNode *) root),
        "a frame holding its resume live has none");
    node = (KosDynNode *) kos_dyn_find_gen(ctx);
    TEST_ASSERT_NOT_NULL(node, "the running frame is a generator's");
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a gen has one");

    /* kinds with no enter */
    node = (KosDynNode *) kos_dynprompt_new(NULL, NULL);
    TEST_ASSERT_NOT_NULL(node, "create a prompt");
    TEST_ASSERT(! kos_dyn_node_has_enter(node), "a prompt has none");
    kos_dynchain_free(node, NULL);
    node = (KosDynNode *) kos_dynloop_new(NULL, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "create a loop");
    TEST_ASSERT(! kos_dyn_node_has_enter(node), "a loop has none");
    kos_dynchain_free(node, NULL);
    node = (KosDynNode *) kos_dynforeach_new(
        NULL, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "create a for-each");
    TEST_ASSERT(! kos_dyn_node_has_enter(node), "a for-each has none");
    kos_dynchain_free(node, NULL);

    /* a region has one while it holds a handled exception */
    node = (KosDynNode *) kos_dyntry_new(NULL, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(node, "create a try");
    TEST_ASSERT(! kos_dyn_node_has_enter(node), "a try at rest has none");
    KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a try handling has one");
    KosDynNode_CAPS(node) &= ~KOS_DYN_CAP_EFFECT;
    kos_dynchain_free(node, NULL);
    node = (KosDynNode *) kos_dynfinally_new(NULL, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(node, "create a finally");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter(node), "a finally at rest has none");
    KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a finally handling has one");
    KosDynNode_CAPS(node) &= ~KOS_DYN_CAP_EFFECT;
    kos_dynchain_free(node, NULL);

    node = push_bound_param(ctx, name, value);
    TEST_ASSERT_NOT_NULL(node, "push a param");
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a param has one");
    TEST_ASSERT_EQ(
        kos_dyn_pop_param(ctx, (KosDynParam *) node), 0, "pop the param");

    node = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    TEST_ASSERT_NOT_NULL(node, "push a wind");
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a wind has one");
    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "take the wind off");

    /* a plain with has none but for what it holds */
    node = (KosDynNode *) kos_dyn_push_with_provisional(
        ctx, PyLong_FromLong(200041), PyLong_FromLong(200042),
        PyLong_FromLong(200043), 0, NULL, FAKE_INSN(3), 0);
    TEST_ASSERT_NOT_NULL(node, "push a plain with");
    TEST_ASSERT(
        ! kos_dyn_node_has_enter(node), "a plain with at rest has none");
    KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
    TEST_ASSERT(
        kos_dyn_node_has_enter(node),
        "one holding a handled exception has one");
    KosDynNode_CAPS(node) &= ~KOS_DYN_CAP_EFFECT;
    KosDynNode_FLAGS(node) |= KOS_DYNF_DUD;
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a dud has one, a refusal");
    KosDynNode_FLAGS(node) &= ~KOS_DYNF_DUD;
    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "take the with off");

    node = (KosDynNode *) kos_dyn_push_with_provisional(
        ctx, PyLong_FromLong(200044), PyLong_FromLong(200045),
        PyLong_FromLong(200046), 0, NULL, FAKE_INSN(3), KOS_DYN_CAP_WINDS);
    TEST_ASSERT_NOT_NULL(node, "push a dyn-with");
    TEST_ASSERT(kos_dyn_node_has_enter(node), "a dyn-with has one");
    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "take the dyn-with off");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0, "freeze the span");
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    Py_DECREF(name);
    Py_DECREF(value);
    return 0;
}


/* A dyn-wind whose before segment's frame cannot be installed: the
   enter fails outright and the wind is as it was, not entered and
   with no segment in flight. A transfer whose target is a copy of the
   wind takes the copy off the chain again, as it does any node whose
   enter failed. */
static int test_a_wind_whose_enter_fails_is_as_it_was(void) {

    PyObject *ns = PyDict_New();
    PyObject *val = PyLong_FromLong(7);
    KosExcState handled;
    KosXferGoal goal;
    KosDynFrame *frame;
    KosDynNode *wind;
    KosDynNode *tmpl;
    KosDynNode *target;
    KosContext *ctx;
    KosOpResult r;
    unsigned depth;

    TEST_ASSERT(ns && val, "create the objects");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    /* the segments are named and never read */
    unrun_wind_row.f[0].obj = (PyObject *) fake_ops;
    unrun_wind_row.f[1].obj = (PyObject *) fake_ops;
    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &unrun_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");

    depth = KosDynFrame_DEPTH(frame);
    KosDynFrame_DEPTH(frame) = kos_frame_depth_limit;
    r = kos_dyn_enter(ctx, wind);
    KosDynFrame_DEPTH(frame) = depth;

    TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the enter fails outright");
    TEST_ASSERT_NOT_NULL(PyErr_Occurred(), "with the failure set");
    PyErr_Clear();
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), wind, "the wind is the top");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_IDLE, "no segment is in flight");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "and it is not entered");

    /* a template of the wind, and a transfer whose target is its copy */
    KosExc_Init(&handled);
    tmpl = kos_dyn_capture(wind, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the wind");
    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "take the live wind off");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame, "the frame is the top");

    target = kos_dyn_apply_segment(tmpl, NULL, 1, 0, &goal.shape);
    TEST_ASSERT_NOT_NULL(target, "apply the template");
    TEST_ASSERT_EQ(
        goal.shape.piece_count, 1, "the wind's copy is a split point");
    TEST_ASSERT_SAME(
        goal.shape.pieces[0].regs.top, target, "recorded as itself");
    kos_xfer_goal_init(
        &goal, target, KosContext_DYN_TOP(ctx), val, FAKE_INSN(0), NULL, 0);

    KosDynFrame_DEPTH(frame) = kos_frame_depth_limit;
    r = kos_xfer_goal_run(ctx, &goal);
    KosDynFrame_DEPTH(frame) = depth;

    TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the copy's enter fails outright");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the copy is off the chain");
    kos_xfer_goal_abandon_all(ctx);
    TEST_ASSERT_NOT_NULL(PyErr_Occurred(), "the failure stands");
    PyErr_Clear();
    TEST_ASSERT_NULL(KosContext_GOAL(ctx), "the goal is given up");

    kos_dynnode_free(tmpl);
    KosDynFrame_PC(frame) = NULL;
    KosDynFrame_ACTING_PC(frame) = NULL;
    KosContext_SET_PC(ctx, NULL);
    ctx->acting_pc = NULL;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(val);
    return 0;
}


/* A node of any kind takes back the operands its copy holds, few or
   many, and a kind with no restore of its own changes nothing else. */
static int test_restore_puts_back_the_operands(void) {

    PyObject *ns = PyDict_New();
    KosDynFrame *frame;
    KosDynNode *try_;
    KosDynNode *copy;
    KosContext *ctx;
    const int many = KOS_SEGMENT_INLINE_SLOTS + 3;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");

    /* few: the copy holds them in the node */
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_True), 0, "an operand");
    copy = kos_dyn_apply(try_);
    TEST_ASSERT_NOT_NULL(copy, "the template's node is applied");
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_False), 0, "one more since");
    TEST_ASSERT_EQ(kos_dyn_restore(ctx, try_, copy), 0, "the restore");
    TEST_ASSERT_NOT_NULL(KosDynNode_STACK(try_), "the try has operands");
    TEST_ASSERT_EQ(
        KosSegment_LEN(KosDynNode_STACK(try_)), 1,
        "the try holds what its copy held");
    TEST_ASSERT_SAME(
        KosDynNode_STACK(try_)->objs[0], Py_True, "the operand it had");
    TEST_ASSERT_SAME(
        KosDynTry_HANDLER_PC(try_), FAKE_INSN(1),
        "the try is otherwise as it was");
    kos_dynchain_free(copy, NULL);

    /* many: the copy holds a segment of its own, which the node takes */
    for (int i = 1; i < many; i++)
        TEST_ASSERT_EQ(
            KosContext_StackPushRef(ctx, Py_None), 0, "another operand");
    copy = kos_dyn_apply(try_);
    TEST_ASSERT_NOT_NULL(copy, "the template's node is applied again");
    TEST_ASSERT_EQ(KosContext_StackClear(ctx), 0, "the operands go");
    TEST_ASSERT_EQ(kos_dyn_restore(ctx, try_, copy), 0, "the restore");
    TEST_ASSERT_EQ(
        KosSegment_LEN(KosDynNode_STACK(try_)), (size_t) many,
        "the try holds what its copy held");
    TEST_ASSERT_SAME(
        KosDynNode_STACK(try_)->objs[0], Py_True, "the first operand");
    TEST_ASSERT_NULL(
        KosDynNode_STACK(copy), "the copy's segment went to the node");
    kos_dynchain_free(copy, NULL);

    TEST_ASSERT_EQ(KosContext_StackClear(ctx), 0, "clear the operands");
    TEST_ASSERT_EQ(
        kos_dyn_pop_try(ctx, (KosDynTry *) try_), 0, "pop the try");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* How often a with's __exit__ stand-in ran */
static int exit_calls = 0;

static PyObject *counting_exit(PyObject *self, PyObject *args) {

    (void) self;
    (void) args;
    exit_calls++;
    Py_RETURN_NONE;
}

static PyMethodDef counting_exit_def = {
    "counting_exit", counting_exit, METH_VARARGS, NULL
};


/* A transfer runs nothing of a plain with, which is local to its
   body; any other leave calls its __exit__. */
static int test_leave_of_a_plain_with_by_event(void) {

    PyObject *ns = PyDict_New();
    PyObject *mgr = PyList_New(0);
    PyObject *enter = PyLong_FromLong(200011);
    PyObject *exit = PyCFunction_New(&counting_exit_def, NULL);
    KosDynFrame *frame;
    KosDynWith *node;
    KosContext *ctx;

    TEST_ASSERT(ns && mgr && enter && exit, "create the with's parts");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    node = kos_dyn_push_with_provisional(ctx, mgr, enter, exit, 0, NULL, 0, 0);
    TEST_ASSERT_NOT_NULL(node, "push a plain with");
    KosDynWith_ENTERED(node) = 1;
    exit_calls = 0;

    TEST_ASSERT(
        kos_dyn_leave(
            ctx, (KosDynNode *) node, KOS_XFER_EVENT_TRANSFER).kind
        == KOS_RES_NORMAL,
        "the leave under a transfer completes");
    TEST_ASSERT_EQ(exit_calls, 0, "and runs nothing");
    TEST_ASSERT(
        KosDynWith_PHASE(node) == KOS_EXTENT_IDLE,
        "the with is as it was");

    TEST_ASSERT(
        kos_dyn_leave(
            ctx, (KosDynNode *) node, KOS_XFER_EVENT_NONE).kind
        == KOS_RES_NORMAL,
        "the leave of a pop completes");
    TEST_ASSERT_EQ(exit_calls, 1, "and has called __exit__");
    TEST_ASSERT(
        KosDynWith_PHASE(node) == KOS_EXTENT_LEFT, "the with is left");

    TEST_ASSERT(
        kos_dyn_leave(
            ctx, (KosDynNode *) node, KOS_XFER_EVENT_NONE).kind
        == KOS_RES_NORMAL,
        "a with already left completes");
    TEST_ASSERT_EQ(exit_calls, 1, "and runs nothing more");

    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A with's __exit__ stand-ins: one that swallows, one that raises */
static PyObject *swallowing_exit(PyObject *self, PyObject *args) {

    (void) self;
    (void) args;
    Py_RETURN_TRUE;
}

static PyMethodDef swallowing_exit_def = {
    "swallowing_exit", swallowing_exit, METH_VARARGS, NULL
};

static PyObject *raising_exit(PyObject *self, PyObject *args) {

    (void) self;
    (void) args;
    PyErr_SetString(PyExc_RuntimeError, "the exit failed");
    return NULL;
}

static PyMethodDef raising_exit_def = {
    "raising_exit", raising_exit, METH_VARARGS, NULL
};


/* A context over one frame standing at FAKE_INSN(1), with a with
   entered whose block ends at FAKE_INSN(3) */
static KosContext *context_with_a_with(
    PyMethodDef *exit_def,
    KosDynWith **out) {

    PyObject *ns = PyDict_New();
    PyObject *exit = PyCFunction_New(exit_def, NULL);
    KosDynFrame *frame;
    KosContext *ctx;

    if (! ns || ! exit)
        return NULL;
    frame = kos_dynframe_new(NULL, NULL, ns);
    if (! frame)
        return NULL;
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    if (! ctx)
        return NULL;
    KosContext_EvalEnter(ctx, NULL);
    KosContext_SET_PC(ctx, FAKE_INSN(1));

    *out = kos_dyn_push_with_provisional(
        ctx, PyLong_FromLong(200041), PyLong_FromLong(200042), exit, 0,
        NULL, FAKE_INSN(3), 0);
    if (! *out)
        return NULL;
    KosDynWith_ENTERED(*out) = 1;
    return ctx;
}


/* The call a wind's enter or leave started returns into it: the wind
   answers whether a leave finished, which is what has it unlinked. */
static int test_return_into_a_wind_answers_when_a_leave_finished(void) {

    PyObject *ns = PyDict_New();
    KosDynFrame *frame;
    KosDynNode *wind;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");

    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, wind, KOS_XFER_EVENT_NONE), 0,
        "a wind with no call in flight answers that no leave finished");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_IDLE, "and is as it was");

    KosDynWind_PHASE(wind) = KOS_EXTENT_ENTERING;
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, wind, KOS_XFER_EVENT_NONE), 0,
        "an enter that finished is no leave");
    TEST_ASSERT_EQ(KosDynWind_PHASE(wind), KOS_EXTENT_IDLE, "it is at rest");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 1, "and entered");

    KosDynWind_PHASE(wind) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, wind, KOS_XFER_EVENT_NONE), 1,
        "a leave that finished is answered");
    TEST_ASSERT_EQ(KosDynWind_PHASE(wind), KOS_EXTENT_LEFT, "it is left");

    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "unlink the wind");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* An __exit__ that returns into its with later sends the frame the
   with is written in on past the with's block, unless the exception
   it handled is still to be raised. One a transfer waited on moves no
   pc. */
static int test_return_into_a_with_says_where_its_frame_goes_on(void) {

    KosDynWith *node = NULL;
    KosContext *ctx = context_with_a_with(&counting_exit_def, &node);
    KosDynNode *with = (KosDynNode *) node;

    TEST_ASSERT_NOT_NULL(ctx, "create the context and its with");

    KosDynWith_PHASE(node) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_None), 0, "the exit's result");
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, with, KOS_XFER_EVENT_TRANSFER), 1,
        "the leave a transfer waited on finished");
    TEST_ASSERT_EQ(KosDynWith_PHASE(node), KOS_EXTENT_LEFT, "it is left");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(1), "and the frame stays where it was");

    KosDynWith_PHASE(node) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_None), 0, "the exit's result");
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, with, KOS_XFER_EVENT_NONE), 1,
        "the leave of the with's own frame finished");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(3),
        "and the frame goes on past the with's block");

    /* an exception the exit did not swallow is still to be raised */
    KosContext_SET_PC(ctx, FAKE_INSN(1));
    KosDynWith_PHASE(node) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        kos_dyn_ob_store_exception(
            with, Py_NewRef(PyExc_ValueError),
            PyUnicode_FromString("raised in the body"), NULL), 0,
        "the with holds the exception its exit handles");
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_False), 0, "the exit's result");
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, with, KOS_XFER_EVENT_NONE), 1,
        "the leave finished");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_EXCEPTION,
        "the with still holds the exception");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(1),
        "and the frame stays where the raise happened");

    /* one the exit swallowed is not */
    KosDynWith_PHASE(node) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_True), 0, "the exit's result");
    TEST_ASSERT_EQ(
        kos_dyn_return_into(ctx, with, KOS_XFER_EVENT_NONE), 1,
        "the leave finished");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_SWALLOWED,
        "the exit swallowed the exception");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(3),
        "and the frame goes on past the with's block");

    kos_dyn_ob_clear(KosDynWith_OB(node));
    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* An __exit__ that completes where the raise walk called it, and
   swallows the raise, sends the frame on past the with's block; one
   that does not leaves the frame where the raise happened. */
static int test_a_swallowed_raise_sends_the_frame_past_the_with(void) {

    KosDynWith *node = NULL;
    KosContext *ctx = context_with_a_with(&swallowing_exit_def, &node);

    TEST_ASSERT_NOT_NULL(ctx, "create the context and its with");
    PyErr_SetString(PyExc_ValueError, "raised in the body");
    TEST_ASSERT_EQ(
        kos_dyn_leave(
            ctx, (KosDynNode *) node, KOS_XFER_EVENT_RAISE).kind,
        KOS_RES_NORMAL, "the leave under a raise completes");
    TEST_ASSERT(! PyErr_Occurred(), "the raise is swallowed");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_SWALLOWED,
        "the with owes None in its place");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(3),
        "and the frame goes on past the with's block");
    kos_dyn_ob_clear(KosDynWith_OB(node));
    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);

    ctx = context_with_a_with(&counting_exit_def, &node);
    TEST_ASSERT_NOT_NULL(ctx, "create the context and its with");
    PyErr_SetString(PyExc_ValueError, "raised in the body");
    TEST_ASSERT_EQ(
        kos_dyn_leave(
            ctx, (KosDynNode *) node, KOS_XFER_EVENT_RAISE).kind,
        KOS_RES_NORMAL, "the leave under a raise completes");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_EXCEPTION,
        "the with holds the exception for the unlink to raise");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(1),
        "and the frame stays where the raise happened");
    kos_dyn_ob_clear(KosDynWith_OB(node));
    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A context with a with whose __exit__ raised while it handled an
   exception the body raised: the exit is in flight, its call dead,
   and the thread shows the body's exception as the one handled.
   Nothing is pending. The context is marked as one the evaluator
   runs, which keeps its handled exception on the thread; the caller
   takes the mark off before it exits the context. */
static KosContext *context_with_an_exit_in_flight(KosDynWith **out) {

    KosContext *ctx = context_with_a_with(&raising_exit_def, out);

    if (! ctx)
        return NULL;
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;
    PyErr_SetString(PyExc_ValueError, "raised in the body");
    if (kos_dyn_leave(
            ctx, (KosDynNode *) *out, KOS_XFER_EVENT_RAISE).kind
        != KOS_RES_RAISE)
        return NULL;
    PyErr_Clear();
    return ctx;
}


/* A with asked to leave while its __exit__ is in flight calls nothing:
   the exception the call is handling goes to rest in the node, the
   state it displaced goes back, and the node keeps its phase and what
   it stored. Its enter puts the exception back, as a copy's does. A
   winder left that way and then wound out lets the exception go. */
static int test_leave_of_a_with_mid_call_runs_nothing(void) {

    PyObject *before = handled_value();
    KosDynWith *node = NULL;
    KosContext *ctx = context_with_an_exit_in_flight(&node);
    KosDynNode *with = (KosDynNode *) node;
    PyObject *body_exc;

    TEST_ASSERT_NOT_NULL(ctx, "a with whose exit raised");
    TEST_ASSERT_EQ(
        KosDynWith_PHASE(node), KOS_EXTENT_LEAVING, "the exit is in flight");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_HANDLING,
        "and is handling the body's exception");
    body_exc = handled_value();
    TEST_ASSERT(
        body_exc && PyErr_GivenExceptionMatches(body_exc, PyExc_ValueError),
        "which the thread shows");

    TEST_ASSERT_EQ(
        kos_dyn_leave(ctx, with, KOS_XFER_EVENT_TRANSFER).kind,
        KOS_RES_NORMAL, "the leave completes");
    TEST_ASSERT_EQ(
        KosDynWith_PHASE(node), KOS_EXTENT_LEAVING, "the phase stands");
    TEST_ASSERT_EQ(KosDynWith_ENTERED(node), 1, "the with is entered still");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_EXCEPTION,
        "it keeps what it stored");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_FROZEN,
        "the exception is at rest in the node");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(with, KOS_DYN_CAP_EFFECT),
        "which says it has one to put back");
    TEST_ASSERT_SAME(
        handled_value(), before, "the thread shows what was displaced");

    TEST_ASSERT_EQ(
        kos_dyn_leave(ctx, with, KOS_XFER_EVENT_TRANSFER).kind,
        KOS_RES_NORMAL, "asking again is legal");
    TEST_ASSERT_SAME(handled_value(), before, "and changes nothing");

    TEST_ASSERT_EQ(
        kos_dyn_enter(ctx, with).kind, KOS_RES_NORMAL, "the enter completes");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_HANDLING,
        "the exit is handling again");
    TEST_ASSERT_SAME(
        handled_value(), body_exc, "the thread shows the body's exception");

    TEST_ASSERT_EQ(
        kos_dyn_leave(ctx, with, KOS_XFER_EVENT_TRANSFER).kind,
        KOS_RES_NORMAL, "leave once more");
    kos_dyn_wound_out(with);
    TEST_ASSERT_EQ(KosDynWith_PHASE(node), KOS_EXTENT_IDLE, "wound out");
    TEST_ASSERT_EQ(KosDynWith_ENTERED(node), 0, "it is not entered");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_NONE, "its slot is empty");
    TEST_ASSERT(
        ! KosDynNode_HAS_CAP(with, KOS_DYN_CAP_EFFECT),
        "it has nothing to put back");
    TEST_ASSERT_SAME(
        handled_value(), before,
        "the exception at rest was let go, not shown");

    kos_dyn_ob_clear(KosDynWith_OB(node));
    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");
    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* The same leave, whatever follows. Freed by the raise that crossed
   the call: the unlink chains what the node stored under the raise.
   Kept for a continuation with the call's frame: the node is the
   template's as it stands, the exception at rest in it. */
static int test_a_with_left_mid_call_is_freed_or_kept(void) {

    PyObject *before = handled_value();
    KosDynWith *node = NULL;
    KosContext *ctx = context_with_an_exit_in_flight(&node);
    KosDynNode *frame;
    KosDynNode *kept = NULL;
    PyObject *raised;
    PyObject *context;

    TEST_ASSERT_NOT_NULL(ctx, "a with whose exit raised");
    frame = (KosDynNode *) KosContext_FRAME(ctx);

    PyErr_SetString(PyExc_RuntimeError, "the exit failed");
    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_RAISE).kind,
        KOS_RES_RAISE, "the raise goes on");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), frame, "the with is gone");
    TEST_ASSERT_SAME(
        handled_value(), before, "the thread shows what was displaced");
    raised = PyErr_GetRaisedException();
    TEST_ASSERT(
        raised && PyErr_GivenExceptionMatches(raised, PyExc_RuntimeError),
        "the exit's exception is raised");
    context = PyException_GetContext(raised);
    TEST_ASSERT(
        context && PyErr_GivenExceptionMatches(context, PyExc_ValueError),
        "with the body's as its context");
    Py_DECREF(context);
    Py_DECREF(raised);
    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);

    node = NULL;
    ctx = context_with_an_exit_in_flight(&node);
    TEST_ASSERT_NOT_NULL(ctx, "a second with whose exit raised");
    frame = (KosDynNode *) KosContext_FRAME(ctx);

    TEST_ASSERT_EQ(
        kos_dyn_unlink_top_keep(ctx, &kept).kind, KOS_RES_NORMAL,
        "the with is kept");
    TEST_ASSERT_SAME(kept, (KosDynNode *) node, "the kept node is the with");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), frame, "off the chain");
    TEST_ASSERT_EQ(
        KosDynWith_PHASE(node), KOS_EXTENT_LEAVING, "in its phase");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_EXCEPTION, "with what it stored");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_FROZEN,
        "and the exception its exit handles at rest in it");
    TEST_ASSERT(
        ! (KosDynNode_FLAGS(kept) & KOS_DYNF_DUD),
        "no goal waited on it: it is no dud");
    TEST_ASSERT_SAME(
        handled_value(), before, "the thread shows what was displaced");

    kos_dynnode_free(kept);
    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A wind asked to leave while a segment is in flight runs nothing and
   keeps its phase, and is then freed like any node that left. */
static int test_leave_of_a_wind_mid_call_runs_nothing(void) {

    PyObject *ns = PyDict_New();
    KosDynFrame *frame;
    KosDynNode *wind;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, &unrun_wind_row);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");
    KosDynWind_PHASE(wind) = KOS_EXTENT_ENTERING;

    TEST_ASSERT_EQ(
        kos_dyn_leave(ctx, wind, KOS_XFER_EVENT_TRANSFER).kind,
        KOS_RES_NORMAL, "the leave completes");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(wind), KOS_EXTENT_ENTERING, "the phase stands");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "it is not entered");
    TEST_ASSERT_SAME(KosContext_DYN_TOP(ctx), wind, "and is dyn_top still");

    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_TRANSFER).kind,
        KOS_RES_NORMAL, "the unlink frees it, and runs nothing");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame, "the wind is gone");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A winder wound out of a generator's step stands as one never
   entered. One whose call died gives back the handled state the call
   displaced, and keeps what it stored. */
static int test_a_winder_wound_out_stands_as_never_entered(void) {

    KosDynWith *node = NULL;
    KosContext *ctx = context_with_a_with(&raising_exit_def, &node);
    KosDynNode *with = (KosDynNode *) node;
    KosDynNode *wind;

    TEST_ASSERT_NOT_NULL(ctx, "create the context and its with");

    /* an __exit__ that raises leaves its with in flight, handling the
       exception the body raised */
    PyErr_SetString(PyExc_ValueError, "raised in the body");
    TEST_ASSERT_EQ(
        kos_dyn_leave(ctx, with, KOS_XFER_EVENT_RAISE).kind,
        KOS_RES_RAISE, "the exit raises");
    PyErr_Clear();
    TEST_ASSERT_EQ(
        KosDynWith_PHASE(node), KOS_EXTENT_LEAVING,
        "the with's exit is in flight");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(with, KOS_DYN_CAP_EFFECT),
        "it holds the handled state its exit displaced");

    kos_dyn_wound_out(with);
    TEST_ASSERT_EQ(KosDynWith_PHASE(node), KOS_EXTENT_IDLE, "it is at rest");
    TEST_ASSERT_EQ(KosDynWith_ENTERED(node), 0, "and not entered");
    TEST_ASSERT(
        ! KosDynNode_HAS_CAP(with, KOS_DYN_CAP_EFFECT),
        "the handled state went back");
    TEST_ASSERT_EQ(
        KosDynWith_EXC(node)->state, KOS_EXC_NONE, "its slot is empty");
    TEST_ASSERT_EQ(
        KosDynWith_OB(node)->kind, KOS_OB_EXCEPTION,
        "it keeps what it stored");

    kos_dyn_ob_clear(KosDynWith_OB(node));
    TEST_ASSERT_EQ(kos_dyn_pop_with(ctx, node), 0, "pop the with");

    /* a wind a yield left */
    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");
    KosDynWind_ENTERED(wind) = 1;
    KosDynWind_PHASE(wind) = KOS_EXTENT_LEFT;
    kos_dyn_wound_out(wind);
    TEST_ASSERT_EQ(KosDynWind_PHASE(wind), KOS_EXTENT_IDLE, "it is at rest");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(wind), 0, "and not entered");

    TEST_ASSERT_EQ(
        kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE).kind,
        KOS_RES_NORMAL, "unlink the wind");
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A flattened GEN asked to leave does nothing while it is on the
   chain; its unlink frees it and finishes its generator, holding the
   owner across both and no longer. The root of a generator's own
   context refuses to be left. */
static int test_leave_of_a_gen(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynGen *gen;
    KosContext *ctx;
    KosOpResult r;

    TEST_ASSERT(owner && ns, "create the owner and the namespace");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(consumer, "create the consumer's frame");
    KosDynFrame_PC(consumer) = FAKE_INSN(1);
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    kos_gen_state_init(&state, NULL);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");

    /* a root: no parent */
    r = kos_dyn_leave(NULL, (KosDynNode *) gen, KOS_XFER_EVENT_TRANSFER);
    TEST_ASSERT(r.kind == KOS_RES_RAISE, "a root GEN refuses the leave");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_SystemError), "with a SystemError");
    PyErr_Clear();

    /* flattened: the consumer beneath it */
    kos_dynnode_link((KosDynNode *) gen, KosContext_DYN_TOP(ctx));
    KosContext_DYN_TOP(ctx) = (KosDynNode *) gen;
    r = kos_dyn_leave(ctx, (KosDynNode *) gen, KOS_XFER_EVENT_TRANSFER);
    TEST_ASSERT(r.kind == KOS_RES_NORMAL, "a flattened GEN leaves");
    TEST_ASSERT_REFCNT(owner, 1, "and takes nothing of its owner");

    /* the owner is no provider: the finish tells nothing */
    r = kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_TRANSFER);
    TEST_ASSERT_EQ(r.kind, KOS_RES_NORMAL, "the GEN is unlinked");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) consumer,
        "the consumer's frame is dyn_top");
    TEST_ASSERT_REFCNT(owner, 1, "the unlink held the owner no longer");

    kos_gen_state_clear(&state);
    Py_DECREF(owner);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* === Capture and apply by kind === */


/* Whether copy carries the payload of src, the node it was made from,
   by kind. */
static int copy_carries_payload(KosDynNode *src, KosDynNode *copy) {

    switch (KosDynNode_KIND(src)) {
    case KOS_DYN_FRAME:
        return KosDynFrame_PC(copy) == KosDynFrame_PC(src)
            && KosDynFrame_CODE(copy) == KosDynFrame_CODE(src)
            && KosDynNode_NS(copy) == KosDynNode_NS(src);
    case KOS_DYN_PROMPT:
        return KosDynPrompt_TAG(copy) == KosDynPrompt_TAG(src);
    case KOS_DYN_CC:
        return KosDynCC_RESUME_PC(copy) == KosDynCC_RESUME_PC(src);
    case KOS_DYN_WIND:
        return KosDynWind_CODE(copy) == KosDynWind_CODE(src)
            && KosDynWind_ROW(copy) == KosDynWind_ROW(src);
    case KOS_DYN_TRY:
        return KosDynTry_HANDLER_PC(copy) == KosDynTry_HANDLER_PC(src)
            && KosDynTry_ENABLED(copy) == KosDynTry_ENABLED(src);
    case KOS_DYN_FINALLY:
        return KosDynFinally_HANDLER_PC(copy) == KosDynFinally_HANDLER_PC(src)
            && KosDynFinally_ENABLED(copy) == KosDynFinally_ENABLED(src);
    case KOS_DYN_LOOP:
        return KosDynLoop_BREAK_PC(copy) == KosDynLoop_BREAK_PC(src)
            && KosDynLoop_CONTINUE_PC(copy) == KosDynLoop_CONTINUE_PC(src);
    case KOS_DYN_FOREACH:
        return KosDynForeach_BREAK_PC(copy) == KosDynForeach_BREAK_PC(src)
            && KosDynForeach_CONTINUE_PC(copy)
               == KosDynForeach_CONTINUE_PC(src)
            && KosDynForeach_REQ(copy)->iter == KosDynForeach_REQ(src)->iter;
    case KOS_DYN_NS:
    case KOS_DYN_COLLECT:
        return KosDynNode_NS(copy) == KosDynNode_NS(src);
    case KOS_DYN_PARAM:
        /* the bindings are a dict of the copy's own over the same cells */
        return KosDynParam_BINDINGS(copy) != KosDynParam_BINDINGS(src)
            && PyObject_RichCompareBool(
                KosDynParam_BINDINGS(copy), KosDynParam_BINDINGS(src),
                Py_EQ) == 1;
    case KOS_DYN_WITH:
        return KosDynWith_MGR(copy) == KosDynWith_MGR(src)
            && KosDynWith_ENTER(copy) == KosDynWith_ENTER(src)
            && KosDynWith_EXIT(copy) == KosDynWith_EXIT(src);
    case KOS_DYN_GEN:
        return KosDynGen_OWNER(copy) == KosDynGen_OWNER(src)
            && KosDynGen_STATE(copy) == KosDynGen_STATE(src);
    default:
        return 0;
    }
}


/* The capture of a live node, and the apply of that capture, each
   carry the node's kind, id, caps and payload. */
static int check_capture_then_apply(KosDynNode *node) {

    KosExcState handled;
    KosDynNode *tmpl;
    KosDynNode *applied;

    KosExc_Init(&handled);
    tmpl = kos_dyn_capture(node, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the node");
    TEST_ASSERT_NOT_SAME(tmpl, node, "the capture is a copy");
    TEST_ASSERT_EQ(
        KosDynNode_KIND(tmpl), KosDynNode_KIND(node),
        "the capture has the node's kind");
    TEST_ASSERT_EQ(
        kos_dynnode_id(tmpl), kos_dynnode_id(node),
        "the capture is under the node's id");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(tmpl), KosDynNode_CAPS(node),
        "the capture has the node's caps");
    TEST_ASSERT(
        copy_carries_payload(node, tmpl), "the capture has the payload");

    applied = kos_dyn_apply(tmpl);
    TEST_ASSERT_NOT_NULL(applied, "apply the capture");
    TEST_ASSERT_NOT_SAME(applied, tmpl, "the apply is a copy");
    TEST_ASSERT_EQ(
        KosDynNode_KIND(applied), KosDynNode_KIND(node),
        "the applied copy has the node's kind");
    TEST_ASSERT_EQ(
        kos_dynnode_id(applied), kos_dynnode_id(node),
        "the applied copy is under the node's id");
    TEST_ASSERT_EQ(
        KosDynNode_CAPS(applied), KosDynNode_CAPS(node),
        "the applied copy has the node's caps");
    TEST_ASSERT(
        copy_carries_payload(tmpl, applied),
        "the applied copy has the payload");

    kos_dynnode_free(applied);
    kos_dynnode_free(tmpl);
    return 0;
}


/* One live node of each kind, on one chain but for the GEN: the
   capture of each and the apply of that capture. */
static int test_capture_and_apply_by_kind(void) {

    PyObject *ns = PyDict_New();
    PyObject *owner = PyList_New(0);
    PyObject *bindings = PyDict_New();
    KosGenState state;
    KosDynFrame *frame;
    KosDynNode *nodes[12];
    KosDynGen *gen;
    KosContext *ctx;
    size_t count = 0;

    TEST_ASSERT(ns && owner && bindings, "create the objects");
    TEST_ASSERT_EQ(
        PyDict_SetItemString(bindings, "level", Py_True), 0,
        "fill the bindings");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    nodes[count++] = (KosDynNode *) frame;
    nodes[count++] = (KosDynNode *) kos_dyn_push_prompt(ctx, Py_True);
    nodes[count++] = (KosDynNode *) kos_dyn_push_cc(ctx, FAKE_INSN(2));
    nodes[count++] = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    nodes[count++] = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(3));
    nodes[count++] = (KosDynNode *) kos_dyn_push_finally(ctx, FAKE_INSN(1));
    nodes[count++] = (KosDynNode *) kos_dyn_push_loop(
        ctx, FAKE_INSN(2), FAKE_INSN(3));
    nodes[count++] = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    if (nodes[count - 1])
        KosDynForeach_REQ(nodes[count - 1])->iter = PyList_New(0);
    nodes[count++] = (KosDynNode *) kos_dyn_push_ns(ctx, PyDict_New());
    nodes[count++] = (KosDynNode *) kos_dyn_push_collect(ctx, PyDict_New());
    nodes[count++] = (KosDynNode *) kos_dyn_push_param_dict(ctx, bindings);
    nodes[count++] = (KosDynNode *) kos_dyn_push_with_provisional(
        ctx, PyLong_FromLong(200021), PyLong_FromLong(200022),
        PyLong_FromLong(200023), 0, NULL, FAKE_INSN(3), 0);
    Py_DECREF(bindings);

    for (size_t i = 0; i < count; i++) {
        TEST_ASSERT_NOT_NULL(nodes[i], "push each node");
        if (check_capture_then_apply(nodes[i]) < 0) {
            printf("        for kind %s\n",
                   kos_dynnode_kind_name(KosDynNode_KIND(nodes[i])));
            return -1;
        }
    }

    kos_gen_state_init(&state, NULL);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    TEST_ASSERT_EQ(
        check_capture_then_apply((KosDynNode *) gen), 0,
        "the GEN's capture and its apply");
    TEST_ASSERT_EQ(Py_REFCNT(owner), 1, "the freed copies gave the owner up");
    kos_dyngen_rest(gen);
    kos_gen_state_clear(&state);

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* A tail call drops the nodes above its frame that say they may be
   dropped (KOS_DYN_CAP_DISCARDABLE), an NS, a LOOP and a FOREACH,
   and is refused by the first node that does not, which stays. */
static int test_a_tail_call_drops_the_nodes_that_say_so(void) {

    PyObject *ns = PyDict_New();
    KosDynFrame *frame;
    KosDynNode *node;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    TEST_ASSERT(
        ! KosDynNode_HAS_CAP(frame, KOS_DYN_CAP_DISCARDABLE),
        "a frame is not dropped");

    node = (KosDynNode *) kos_dyn_push_ns(ctx, PyDict_New());
    TEST_ASSERT_NOT_NULL(node, "push an NS");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(node, KOS_DYN_CAP_DISCARDABLE),
        "an NS may be dropped");
    node = (KosDynNode *) kos_dyn_push_loop(ctx, FAKE_INSN(2), FAKE_INSN(3));
    TEST_ASSERT_NOT_NULL(node, "push a LOOP");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(node, KOS_DYN_CAP_DISCARDABLE),
        "a LOOP may be dropped");
    node = (KosDynNode *) kos_dyn_push_foreach(
        ctx, FAKE_INSN(1), FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(node, "push a FOREACH");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(node, KOS_DYN_CAP_DISCARDABLE),
        "a FOREACH may be dropped");

    TEST_ASSERT_EQ(
        kos_dyn_teardown_extents_to_frame(ctx, frame), 0,
        "the three are dropped");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the frame is dyn_top");

    /* a COLLECT carries no skip bit either, and is not dropped */
    node = (KosDynNode *) kos_dyn_push_ns(ctx, PyDict_New());
    TEST_ASSERT_NOT_NULL(node, "push an NS again");
    node = (KosDynNode *) kos_dyn_push_collect(ctx, PyDict_New());
    TEST_ASSERT_NOT_NULL(node, "push a COLLECT");
    TEST_ASSERT(
        ! (KosDynNode_CAPS(node) & KOS_DYN_CAP_SKIP),
        "a COLLECT carries no skip bit");
    TEST_ASSERT(
        ! KosDynNode_HAS_CAP(node, KOS_DYN_CAP_DISCARDABLE),
        "a COLLECT is not dropped");
    TEST_ASSERT_EQ(
        kos_dyn_teardown_extents_to_frame(ctx, frame), -1,
        "the teardown is refused");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_RuntimeError),
        "with a RuntimeError");
    PyErr_Clear();
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), node, "the COLLECT stays as dyn_top");

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A node caught with its thunk in flight is copied whole: its phase,
   whether it is entered, and what it stored, by references of the
   copy's own. The copy matches the live node while that phase lasts.
   The applied copy holds the same, and its enter answers NORMAL. With
   a goal waiting on the live node the two copies are duds, and the
   enter raises. */
static int check_in_flight_copy(
    KosContext *ctx,
    KosDynNode *node,
    KosExtent *ext,
    uint8_t phase,
    int waited) {

    PyObject *stored = NULL;
    KosExcState handled;
    KosDynNode *tmpl;
    KosDynNode *applied;
    KosExtent *copied;
    KosOpResult r;

    /* entered, with a body value stored, as a node whose leave runs is */
    KosExtent_ENTERED(ext) = (phase == KOS_EXTENT_LEAVING);
    KosExtent_PHASE(ext) = phase;
    if (phase == KOS_EXTENT_LEAVING) {
        stored = PyList_New(0);
        TEST_ASSERT_NOT_NULL(stored, "create the body value");
        TEST_ASSERT_EQ(
            kos_dyn_ob_store_value(node, Py_NewRef(stored)), 0,
            "store the body value");
    }
    if (waited)
        KosDynNode_FLAGS(node) |= KOS_DYNF_GOAL_WAIT;

    KosExc_Init(&handled);
    tmpl = kos_dyn_capture(node, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "a node in flight is captured");
    copied = KosDynNode_KIND(tmpl) == KOS_DYN_WIND
        ? KosDynWind_EXTENT(tmpl) : KosDynWith_EXTENT(tmpl);
    TEST_ASSERT_EQ(
        (KosDynNode_FLAGS(tmpl) & KOS_DYNF_DUD) != 0, waited,
        "its capture is a dud only with a goal waiting");
    TEST_ASSERT(
        ! (KosDynNode_FLAGS(tmpl) & KOS_DYNF_GOAL_WAIT),
        "the capture carries no wait");
    TEST_ASSERT_EQ(
        KosExtent_PHASE(copied), phase, "the capture holds the phase");
    TEST_ASSERT_EQ(
        KosExtent_ENTERED(copied), KosExtent_ENTERED(ext),
        "the capture is entered as the node is");
    if (stored) {
        TEST_ASSERT_EQ(
            copied->ob.kind, KOS_OB_VALUE, "the capture holds a value");
        TEST_ASSERT_SAME(
            copied->ob.u.value, stored, "the capture holds the body value");
        TEST_ASSERT_REFCNT(stored, 3, "by a reference of its own");
    } else {
        TEST_ASSERT_EQ(
            copied->ob.kind, KOS_OB_NONE, "the capture holds nothing");
    }
    TEST_ASSERT_EQ(
        kos_dyn_node_same_phase(node, tmpl),
        KOS_SAME_PHASE_IF_ABOVE_MATCHES,
        "the live node in that phase matches the capture where the"
        " pair above them does");

    KosExtent_PHASE(ext) = KOS_EXTENT_IDLE;
    TEST_ASSERT_EQ(
        kos_dyn_node_same_phase(node, tmpl), KOS_SAME_PHASE_NO,
        "the live node at rest does not match the capture");
    KosExtent_PHASE(ext) = phase;

    applied = kos_dyn_apply(tmpl);
    TEST_ASSERT_NOT_NULL(applied, "the capture is applied");
    copied = KosDynNode_KIND(applied) == KOS_DYN_WIND
        ? KosDynWind_EXTENT(applied) : KosDynWith_EXTENT(applied);
    TEST_ASSERT_EQ(
        (KosDynNode_FLAGS(applied) & KOS_DYNF_DUD) != 0, waited,
        "the applied copy is a dud as the capture is");
    TEST_ASSERT_EQ(
        KosExtent_PHASE(copied), phase, "the applied copy holds the phase");
    TEST_ASSERT_EQ(
        KosExtent_ENTERED(copied), KosExtent_ENTERED(ext),
        "the applied copy is entered as the node is");
    if (stored) {
        TEST_ASSERT_SAME(
            copied->ob.u.value, stored,
            "the applied copy holds the body value");
        TEST_ASSERT_REFCNT(stored, 4, "by a reference of its own");
    }

    r = kos_dyn_enter(ctx, applied);
    if (waited) {
        TEST_ASSERT_EQ(r.kind, KOS_RES_RAISE, "the dud's enter raises");
        TEST_ASSERT(PyErr_Occurred(), "with an error set");
        PyErr_Clear();
    } else {
        TEST_ASSERT_EQ(
            r.kind, KOS_RES_NORMAL, "the whole copy's enter runs nothing");
        TEST_ASSERT(! PyErr_Occurred(), "with no error set");
        TEST_ASSERT_EQ(
            KosExtent_PHASE(copied), phase, "and it stays in flight");
    }

    kos_dynnode_free(applied);
    kos_dynnode_free(tmpl);
    if (stored) {
        TEST_ASSERT_REFCNT(stored, 2, "the freed copies gave the value up");
        kos_dyn_ob_clear(&ext->ob);
        Py_DECREF(stored);
    }
    KosDynNode_FLAGS(node) &= ~KOS_DYNF_GOAL_WAIT;
    KosExtent_PHASE(ext) = KOS_EXTENT_IDLE;
    KosExtent_ENTERED(ext) = 0;
    return 0;
}


static int test_a_node_in_flight_is_captured_whole_or_as_a_dud(void) {

    PyObject *ns = PyDict_New();
    KosExcState handled;
    KosDynFrame *frame;
    KosDynNode *wind;
    KosDynNode *with;
    KosDynNode *tmpl;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");
    with = (KosDynNode *) kos_dyn_push_with_provisional(
        ctx, PyLong_FromLong(200031), PyLong_FromLong(200032),
        PyLong_FromLong(200033), 0, NULL, FAKE_INSN(3), 0);
    TEST_ASSERT_NOT_NULL(with, "push the with");

    /* a node at rest is no dud */
    KosExc_Init(&handled);
    tmpl = kos_dyn_capture(wind, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the wind at rest");
    TEST_ASSERT(
        ! (KosDynNode_FLAGS(tmpl) & KOS_DYNF_DUD),
        "a wind at rest is no dud");
    kos_dynnode_free(tmpl);

    for (int waited = 0; waited < 2; waited++) {
        TEST_ASSERT_EQ(
            check_in_flight_copy(
                ctx, wind, KosDynWind_EXTENT(wind), KOS_EXTENT_ENTERING,
                waited), 0,
            "a wind whose before segment is in flight");
        TEST_ASSERT_EQ(
            check_in_flight_copy(
                ctx, wind, KosDynWind_EXTENT(wind), KOS_EXTENT_LEAVING,
                waited), 0,
            "a wind whose after segment is in flight");
        TEST_ASSERT_EQ(
            check_in_flight_copy(
                ctx, with, KosDynWith_EXTENT(with), KOS_EXTENT_ENTERING,
                waited), 0,
            "a with whose enter is in flight");
        TEST_ASSERT_EQ(
            check_in_flight_copy(
                ctx, with, KosDynWith_EXTENT(with), KOS_EXTENT_LEAVING,
                waited), 0,
            "a with whose exit is in flight");
    }

    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A wind at dyn_top with its after segment in flight is kept for a
   continuation as it stands: off the chain, in its phase, with what it
   stored. With a goal waiting on it, it is kept as a dud. */
static int check_keep_of_a_wind_in_flight(int waited) {

    PyObject *ns = PyDict_New();
    PyObject *stored = PyList_New(0);
    KosDynNode *kept = NULL;
    KosDynFrame *frame;
    KosDynNode *wind;
    KosContext *ctx;
    KosOpResult r;

    TEST_ASSERT(ns && stored, "create the objects");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    wind = (KosDynNode *) kos_dyn_push_wind(ctx, NULL, NULL);
    TEST_ASSERT_NOT_NULL(wind, "push the wind");
    KosDynWind_ENTERED(wind) = 1;
    KosDynWind_PHASE(wind) = KOS_EXTENT_LEAVING;
    TEST_ASSERT_EQ(
        kos_dyn_ob_store_value(wind, Py_NewRef(stored)), 0,
        "store the body value");
    if (waited)
        KosDynNode_FLAGS(wind) |= KOS_DYNF_GOAL_WAIT;

    r = kos_dyn_unlink_top_keep(ctx, &kept);
    TEST_ASSERT_EQ(r.kind, KOS_RES_NORMAL, "the wind is kept");
    TEST_ASSERT_SAME(kept, wind, "the kept node is the wind");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) frame,
        "the frame beneath it is dyn_top");
    TEST_ASSERT_NULL(KosDynNode_PARENT(kept), "the kept node has no parent");
    TEST_ASSERT_EQ(
        KosDynWind_PHASE(kept), KOS_EXTENT_LEAVING,
        "the kept wind holds its phase");
    TEST_ASSERT_EQ(KosDynWind_ENTERED(kept), 1, "and is entered");
    TEST_ASSERT_EQ(
        KosDynWind_OB(kept)->kind, KOS_OB_VALUE, "it holds what it stored");
    TEST_ASSERT_SAME(
        KosDynWind_OB(kept)->u.value, stored, "the body value itself");
    TEST_ASSERT_REFCNT(stored, 2, "by the reference it had");
    TEST_ASSERT_EQ(
        (KosDynNode_FLAGS(kept) & KOS_DYNF_DUD) != 0, waited,
        "it is a dud only with a goal waiting");
    TEST_ASSERT(
        ! (KosDynNode_FLAGS(kept) & KOS_DYNF_GOAL_WAIT),
        "the kept node carries no wait");

    kos_dynnode_free(kept);
    TEST_ASSERT_REFCNT(stored, 1, "the freed node gave the value up");
    Py_DECREF(stored);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


static int test_the_keep_of_a_wind_in_flight_holds_what_it_stored(void) {

    TEST_ASSERT_EQ(
        check_keep_of_a_wind_in_flight(0), 0,
        "a wind whose own instruction ran the segment");
    TEST_ASSERT_EQ(
        check_keep_of_a_wind_in_flight(1), 0,
        "a wind a goal waits on");
    return 0;
}


/* A flattened GEN kept for a continuation is the template's node as it
   stands, with its owner and its state record, and holds the owner it
   borrowed on the chain until its free. */
static int test_the_keep_of_a_gen_holds_its_owner(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    KosDynNode *kept = NULL;
    KosGenState state;
    KosDynFrame *consumer;
    KosDynGen *gen;
    KosContext *ctx;
    KosOpResult r;

    TEST_ASSERT(owner && ns, "create the owner and the namespace");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(consumer, "create the consumer's frame");
    KosDynFrame_PC(consumer) = FAKE_INSN(1);
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);

    kos_gen_state_init(&state, NULL);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    kos_dynnode_link((KosDynNode *) gen, KosContext_DYN_TOP(ctx));
    KosContext_DYN_TOP(ctx) = (KosDynNode *) gen;
    TEST_ASSERT_REFCNT(owner, 1, "on the chain the GEN borrows its owner");

    r = kos_dyn_unlink_top_keep(ctx, &kept);
    TEST_ASSERT_EQ(r.kind, KOS_RES_NORMAL, "the GEN is kept");
    TEST_ASSERT_SAME(kept, (KosDynNode *) gen, "the kept node is the GEN");
    TEST_ASSERT_SAME(
        KosContext_DYN_TOP(ctx), (KosDynNode *) consumer,
        "the consumer's frame is dyn_top");
    TEST_ASSERT_NULL(KosDynNode_PARENT(kept), "the kept node has no parent");
    TEST_ASSERT_SAME(KosDynGen_OWNER(kept), owner, "it names its owner");
    TEST_ASSERT(KosDynGen_STATE(kept) == &state, "and the state record");
    TEST_ASSERT(
        KosDynNode_FLAGS(kept) & KOS_DYNF_OWNER_HELD,
        "it is marked as holding the owner");
    TEST_ASSERT_REFCNT(owner, 2, "with a reference of its own");

    kos_dynnode_free(kept);
    TEST_ASSERT_REFCNT(owner, 1, "the freed node gave the owner up");
    kos_gen_state_clear(&state);
    Py_DECREF(owner);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* === The seam search across a generator's steps === */


/* A GEN rests with no id: at its next install it is another extent. */
static int test_a_gen_has_a_new_id_after_it_rests(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynGen *gen;
    KosDynGen *again;
    uint32_t first;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    kos_gen_state_init(&state, NULL);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    first = kos_dynnode_id((KosDynNode *) gen);

    kos_dyngen_rest(gen);
    TEST_ASSERT_EQ(
        KosDynNode_NODE_ID(gen), 0u, "the resting node has no id");

    again = kos_dyngen_new(owner, &state);
    TEST_ASSERT_SAME(again, gen, "the next install takes the same node");
    TEST_ASSERT(
        kos_dynnode_id((KosDynNode *) again) != first,
        "under an id of its own");

    kos_dyngen_rest(again);
    kos_gen_state_clear(&state);
    Py_DECREF(owner);
    return 0;
}


/* The seam of a continuation captured inside a generator's span, the
   chain a consumer's frame, a region of it, the GEN and the span's
   root frame. Applied in the step it was captured in, the seam is the
   span's frame. In a later step the GEN is another extent, and the
   seam is the consumer's region beneath it. */
static int test_the_seam_across_a_generators_steps(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    KosDynNode *seam = NULL;
    KosDynNode *stop = NULL;
    KosDynNode *tmpl[4];
    KosDynNode *live[4];
    KosDynNode *below = NULL;
    KosExcState handled;
    KosGenState state;
    KosDynFrame *consumer;
    KosDynGen *gen;
    KosContext *ctx;
    unsigned frames = 0;

    TEST_ASSERT(owner && ns, "create the owner and the namespace");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(consumer, "create the consumer's frame");
    KosDynFrame_PC(consumer) = FAKE_INSN(1);
    ctx = KosContext_New(consumer, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");

    live[0] = (KosDynNode *) consumer;
    live[1] = skip_node(live[0]);
    TEST_ASSERT_NOT_NULL(live[1], "create the consumer's region");
    kos_gen_state_init(&state, NULL);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    kos_dynnode_link((KosDynNode *) gen, live[1]);
    live[2] = (KosDynNode *) gen;
    live[3] = plain_node(live[2]);
    TEST_ASSERT_NOT_NULL(live[3], "create the span's root frame");
    KosDynFrame_PC(live[3]) = FAKE_INSN(2);
    KosDynFrame_DEPTH(live[3]) = 2;
    KosContext_DYN_TOP(ctx) = live[3];

    /* the template: the capture of each node, linked as they stand */
    KosExc_Init(&handled);
    for (size_t i = 0; i < 4; i++) {
        tmpl[i] = kos_dyn_capture(live[i], &handled);
        TEST_ASSERT_NOT_NULL(tmpl[i], "capture each node");
        kos_dynnode_link(tmpl[i], below);
        below = tmpl[i];
    }
    KosExc_Clear(&handled);

    kos_chain_common_ancestor(ctx, tmpl[3], &seam, &stop, &frames);
    TEST_ASSERT_SAME(seam, live[3], "in the same step: the span's frame");
    TEST_ASSERT_SAME(stop, tmpl[3], "and its copy");
    TEST_ASSERT_EQ(frames, 0u, "with no frame to attach");

    /* a later step: the GEN rests and is installed again */
    KosDynNode_PARENT(live[3]) = NULL;
    kos_dyngen_rest(gen);
    gen = kos_dyngen_new(owner, &state);
    TEST_ASSERT_SAME((KosDynNode *) gen, live[2], "the same node");
    kos_dynnode_link((KosDynNode *) gen, live[1]);
    kos_dynnode_link(live[3], (KosDynNode *) gen);

    kos_chain_common_ancestor(ctx, tmpl[3], &seam, &stop, &frames);
    TEST_ASSERT_SAME(
        seam, live[1], "in a later step: the consumer's region");
    TEST_ASSERT_SAME(stop, tmpl[1], "and its copy");
    TEST_ASSERT_EQ(frames, 1u, "with the template's span frame to attach");

    /* the same again once the live GEN has an id */
    (void) kos_dynnode_id((KosDynNode *) gen);
    kos_chain_common_ancestor(ctx, tmpl[3], &seam, &stop, &frames);
    TEST_ASSERT_SAME(seam, live[1], "whether or not the GEN has an id");

    kos_dynchain_free(tmpl[3], NULL);
    KosContext_DYN_TOP(ctx) = live[1];
    kos_dynchain_free(live[3], live[1]);
    kos_gen_state_clear(&state);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* The seam of a continuation captured inside a wind's before segment,
   the chain a frame, the wind and the segment's frame. Applied inside
   that call, the seam is the segment's frame and the wind beneath it
   matches. With a later call of the segment in flight the wind is in
   the copy's phase and the pair above the two does not match: the
   wind does not match either, and the seam is the frame beneath it. */
static int test_the_seam_at_a_wind_with_a_segment_in_flight(void) {

    PyObject *ns = PyDict_New();
    KosDynNode *seam = NULL;
    KosDynNode *stop = NULL;
    KosDynNode *tmpl[3];
    KosDynNode *live[3];
    KosDynNode *below = NULL;
    KosDynNode *later;
    KosExcState handled;
    KosDynFrame *frame;
    KosContext *ctx;
    unsigned frames = 0;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    frame = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(frame, "create the frame");
    KosDynFrame_PC(frame) = FAKE_INSN(1);
    ctx = KosContext_New(frame, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");

    live[0] = (KosDynNode *) frame;
    live[1] = (KosDynNode *) kos_dynwind_new(live[0], NULL, NULL);
    TEST_ASSERT_NOT_NULL(live[1], "create the wind");
    KosDynWind_PHASE(live[1]) = KOS_EXTENT_ENTERING;
    live[2] = plain_node(live[1]);
    TEST_ASSERT_NOT_NULL(live[2], "create the segment's frame");
    KosDynFrame_PC(live[2]) = FAKE_INSN(2);
    KosDynFrame_DEPTH(live[2]) = 2;
    KosContext_DYN_TOP(ctx) = live[2];

    /* the template: the capture of each node, linked as they stand */
    KosExc_Init(&handled);
    for (size_t i = 0; i < 3; i++) {
        tmpl[i] = kos_dyn_capture(live[i], &handled);
        TEST_ASSERT_NOT_NULL(tmpl[i], "capture each node");
        kos_dynnode_link(tmpl[i], below);
        below = tmpl[i];
    }
    KosExc_Clear(&handled);
    TEST_ASSERT_EQ(
        kos_dyn_node_same_phase(live[1], tmpl[1]),
        KOS_SAME_PHASE_IF_ABOVE_MATCHES,
        "the wind matches its copy where the pair above them does");

    kos_chain_common_ancestor(ctx, tmpl[2], &seam, &stop, &frames);
    TEST_ASSERT_SAME(seam, live[2], "in the same call: the segment's frame");
    TEST_ASSERT_SAME(stop, tmpl[2], "and its copy");
    TEST_ASSERT_EQ(frames, 0u, "with no frame to attach");

    /* a later call of the segment: another frame on the wind */
    later = plain_node(live[1]);
    TEST_ASSERT_NOT_NULL(later, "create the later call's frame");
    KosDynFrame_PC(later) = FAKE_INSN(2);
    KosDynFrame_DEPTH(later) = 2;
    KosContext_DYN_TOP(ctx) = later;

    kos_chain_common_ancestor(ctx, tmpl[2], &seam, &stop, &frames);
    TEST_ASSERT_SAME(
        seam, live[0], "in a later call: the frame beneath the wind");
    TEST_ASSERT_SAME(stop, tmpl[0], "and its copy");
    TEST_ASSERT_EQ(
        frames, 1u, "with the template's segment frame to attach");

    kos_dynchain_free(tmpl[2], NULL);
    KosContext_DYN_TOP(ctx) = live[1];
    kos_dynchain_free(later, live[1]);
    kos_dynchain_free(live[2], live[1]);
    Py_DECREF(ctx);
    return 0;
}


/* === Handle by kind === */


/* Whether the pending exception is a RuntimeError raised from one of
   cause_type. Clears it. */
static int pending_is_runtime_error_from(PyObject *cause_type) {

    PyObject *typ = NULL, *val = NULL, *tb = NULL;
    PyObject *cause;
    int ok;

    if (! PyErr_ExceptionMatches(PyExc_RuntimeError)) {
        PyErr_Clear();
        return 0;
    }
    PyErr_Fetch(&typ, &val, &tb);
    PyErr_NormalizeException(&typ, &val, &tb);
    cause = PyException_GetCause(val);
    ok = cause && PyObject_IsInstance(cause, cause_type) == 1;
    Py_XDECREF(cause);
    Py_XDECREF(typ);
    Py_XDECREF(val);
    Py_XDECREF(tb);
    return ok;
}


/* A flattened GEN passes a raise offered to it, with an escaping stop
   converted for the consumer; any other exception, and any other
   signal, passes as it is. */
static int test_handle_of_a_flattened_gen_passes_a_raise(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    KosOpResult out = EVAL_NORMAL();
    KosGenState state;
    KosDynFrame *consumer;
    KosDynNode *gen;

    TEST_ASSERT(owner && ns, "create the owner and the namespace");
    consumer = kos_dynframe_new(NULL, NULL, ns);
    TEST_ASSERT_NOT_NULL(consumer, "create the consumer's frame");
    kos_gen_state_init(&state, NULL);
    gen = (KosDynNode *) kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");
    KosDynNode_PARENT(gen) = (KosDynNode *) consumer;

    PyErr_SetNone(PyExc_StopIteration);
    TEST_ASSERT(
        kos_dyn_handle(NULL, gen, KOS_XFER_EVENT_RAISE, NULL,
                       KOS_PENDING_RETURN_NONE, &out) == KOS_HANDLE_PASS,
        "a flattened GEN passes a raise");
    TEST_ASSERT(
        pending_is_runtime_error_from(PyExc_StopIteration),
        "with an escaping StopIteration converted");

    PyErr_SetNone(PyExc_KeyError);
    TEST_ASSERT(
        kos_dyn_handle(NULL, gen, KOS_XFER_EVENT_RAISE, NULL,
                       KOS_PENDING_RETURN_NONE, &out) == KOS_HANDLE_PASS,
        "it passes any other raise");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_KeyError), "as the exception it was");
    PyErr_Clear();

    PyErr_SetNone(PyExc_StopIteration);
    TEST_ASSERT(
        kos_dyn_handle(NULL, gen, KOS_XFER_EVENT_BREAK, NULL,
                       KOS_PENDING_RETURN_NONE, &out) == KOS_HANDLE_PASS,
        "it passes a signal that is no raise");
    TEST_ASSERT(
        PyErr_ExceptionMatches(PyExc_StopIteration),
        "and converts nothing for it");
    PyErr_Clear();

    KosDynNode_PARENT(gen) = NULL;
    kos_dyngen_rest((KosDynGen *) gen);
    kos_gen_state_clear(&state);
    kos_dynnode_free((KosDynNode *) consumer);
    Py_DECREF(owner);
    return 0;
}


/* The root of a generator's own context takes a raise offered to it:
   an escaping stop is converted, and the raise leaves the context. */
static int test_handle_of_a_root_gen_takes_a_raise(void) {

    PyObject *owner = PyList_New(0);
    PyObject *ns = PyDict_New();
    KosOpResult out = EVAL_NORMAL();
    KosGenState state;
    KosDynNode *gen;
    KosContext *ctx;

    TEST_ASSERT(owner && ns, "create the owner and the namespace");
    ctx = KosContext_New(NULL, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_frame(ctx, NULL, ns), "push a codeless frame");
    kos_gen_state_init(&state, NULL);
    gen = (KosDynNode *) kos_dyngen_new(owner, &state);
    TEST_ASSERT_NOT_NULL(gen, "create the GEN node");

    PyErr_SetNone(PyExc_StopAsyncIteration);
    TEST_ASSERT(
        kos_dyn_handle(ctx, gen, KOS_XFER_EVENT_RAISE, NULL,
                       KOS_PENDING_RETURN_NONE, &out)
        == KOS_HANDLE_CONSUMED,
        "a root GEN takes a raise");
    TEST_ASSERT(out.kind == KOS_RES_RAISE, "which leaves the context");
    TEST_ASSERT(
        KosContext_FLAGS(ctx) & KOS_CTX_DEAD, "the context is finished");
    TEST_ASSERT(
        pending_is_runtime_error_from(PyExc_StopAsyncIteration),
        "with an escaping StopAsyncIteration converted");

    kos_dyngen_rest((KosDynGen *) gen);
    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* An enabled FINALLY takes a return offered to it: the value is on
   the stack for its body, in place of the operands that were there,
   the pc is at its handler, and it holds what POP_FINALLY re-issues.
   Disabled, it passes and the value stays the caller's. */
static int test_handle_of_a_finally_takes_a_return(void) {

    PyObject *ns = PyDict_New();
    PyObject *val = PyList_New(0);
    KosOpResult out = EVAL_NORMAL();
    KosDynFinally *fin;
    KosContext *ctx;
    PyObject *top;

    TEST_ASSERT(ns && val, "create the namespace and the value");
    ctx = KosContext_New(NULL, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_frame(ctx, NULL, ns), "push a codeless frame");
    fin = kos_dyn_push_finally(ctx, FAKE_INSN(2));
    TEST_ASSERT_NOT_NULL(fin, "push a finally");
    TEST_ASSERT_EQ(
        KosContext_StackPushRef(ctx, Py_None), 0, "an operand of the body");

    TEST_ASSERT(
        kos_dyn_handle(ctx, (KosDynNode *) fin, KOS_XFER_EVENT_RETURN,
                       Py_NewRef(val), KOS_PENDING_RETURN_FRAME, &out)
        == KOS_HANDLE_CONSUMED,
        "an enabled finally takes a return");
    TEST_ASSERT(out.kind == KOS_RES_REPROLOGUE, "and its body runs next");
    TEST_ASSERT_SAME(
        KosContext_PC(ctx), FAKE_INSN(2), "the pc is at the handler");
    TEST_ASSERT_EQ(
        KosContext_StackLen(ctx), 1, "the body's operands are gone");
    top = KosContext_StackPopRef(ctx);
    TEST_ASSERT_SAME(top, val, "the value is on the stack");
    Py_XDECREF(top);
    TEST_ASSERT_EQ(Py_REFCNT(val), 1, "which held the offered reference");
    TEST_ASSERT(! KosDynFinally_ENABLED(fin), "the finally is disabled");
    TEST_ASSERT_EQ(
        KosDynFinally_HANDLING_CONTROL(fin), KOS_PENDING_RETURN_FRAME,
        "and holds the return to re-issue");

    TEST_ASSERT(
        kos_dyn_handle(ctx, (KosDynNode *) fin, KOS_XFER_EVENT_RETURN,
                       val, KOS_PENDING_RETURN_FRAME, &out)
        == KOS_HANDLE_PASS,
        "a disabled finally passes a return");
    TEST_ASSERT_EQ(Py_REFCNT(val), 1, "and leaves the value the caller's");
    TEST_ASSERT_EQ(KosContext_StackLen(ctx), 0, "and the stack as it was");

    kos_dyn_pop_finally(ctx, fin);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(val);
    return 0;
}


/* === The effect cap of a TRY === */


/* A TRY holds no effect when pushed. It takes the cap where it takes
   a raise, and its capture carries it. */
static int test_a_try_takes_the_effect_cap_with_a_raise(void) {

    PyObject *ns = PyDict_New();
    KosOpResult out = EVAL_NORMAL();
    KosExcState handled;
    KosDynNode *try_;
    KosDynNode *tmpl;
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(ns, "create the namespace");
    ctx = KosContext_New(NULL, kos_tls_current());
    TEST_ASSERT_NOT_NULL(ctx, "create the context");
    KosContext_EvalEnter(ctx, NULL);
    /* a context the evaluator runs keeps its handled exception on
       the thread */
    KosContext_FLAGS(ctx) |= KOS_CTX_RUNNING;
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_frame(ctx, NULL, ns), "push a codeless frame");
    try_ = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
    TEST_ASSERT_NOT_NULL(try_, "push a try");
    TEST_ASSERT(
        ! KosDynNode_HAS_CAP(try_, KOS_DYN_CAP_EFFECT),
        "a pushed try holds no effect");

    PyErr_SetNone(PyExc_ValueError);
    TEST_ASSERT(
        kos_dyn_handle(ctx, try_, KOS_XFER_EVENT_RAISE, NULL,
                       KOS_PENDING_RETURN_NONE, &out)
        == KOS_HANDLE_CONSUMED,
        "the try takes a raise");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(try_, KOS_DYN_CAP_EFFECT),
        "and holds an effect from there");
    TEST_ASSERT(
        KosDynTry_EXC(try_)->state == KOS_EXC_HANDLING,
        "its handled exception on the thread");

    KosExc_Init(&handled);
    tmpl = kos_dyn_capture(try_, &handled);
    KosExc_Clear(&handled);
    TEST_ASSERT_NOT_NULL(tmpl, "capture the try");
    TEST_ASSERT(
        KosDynNode_HAS_CAP(tmpl, KOS_DYN_CAP_EFFECT),
        "the capture holds the effect");
    TEST_ASSERT(
        KosDynTry_EXC(tmpl)->state == KOS_EXC_FROZEN,
        "at rest in the copy");
    kos_dynnode_free(tmpl);

    TEST_ASSERT_EQ(
        kos_dyn_pop_try(ctx, (KosDynTry *) try_), 0, "pop the try");
    PyErr_SetExcInfo(NULL, NULL, NULL);
    KosContext_FLAGS(ctx) &= ~KOS_CTX_RUNNING;
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    return 0;
}


/* A span whose TRYs handle nothing rests with no effect listed. */
static int test_freeze_lists_no_try_that_handles_nothing(void) {

    PyObject *owner = PyList_New(0);
    KosGenState state;
    KosDynNode *trys[2] = { NULL, NULL };
    KosContext *ctx;

    TEST_ASSERT_NOT_NULL(owner, "create a stand-in owner");
    ctx = span_with_effects(owner, &state, 0, trys);
    TEST_ASSERT_NOT_NULL(ctx, "build the installed span");
    for (int i = 0; i < 2; i++) {
        trys[i] = (KosDynNode *) kos_dyn_push_try(ctx, FAKE_INSN(1));
        TEST_ASSERT_NOT_NULL(trys[i], "push a try that handles nothing");
    }
    TEST_ASSERT_NOT_NULL(
        kos_dyn_push_frame_empty(ctx), "push the frame that yields");

    TEST_ASSERT_EQ(
        kos_dyn_gen_freeze(ctx, kos_dyn_find_gen(ctx)), 0,
        "freeze the span");
    TEST_ASSERT_EQ(state.effects.count, 0, "no effect is listed");
    for (int i = 0; i < 2; i++)
        TEST_ASSERT(
            KosDynTry_EXC(trys[i])->state == KOS_EXC_NONE,
            "and the try is as it was");

    kos_gen_state_clear(&state);
    KosContext_EvalExit(ctx);
    Py_DECREF(ctx);
    Py_DECREF(owner);
    return 0;
}


/* === Test runner === */


int run_dynchain_tests(void) {
    BEGIN_TEST_SUITE("DynChain Memory Tests");

    /* Frame tests */
    RUN_TEST(test_dynframe_new_free);
    RUN_TEST(test_dynframe_clone);

    /* Prompt tests */
    RUN_TEST(test_dynprompt_new_free);

    /* Wind tests */
    RUN_TEST(test_dynwind_new_free);
    RUN_TEST(test_dynwind_clone);

    /* TRY / FINALLY / LOOP / FOREACH tests */
    RUN_TEST(test_dyntry_new_free);
    RUN_TEST(test_dyntry_clone);
    RUN_TEST(test_dynfinally_new_free);
    RUN_TEST(test_dynloop_new_free);
    RUN_TEST(test_dynforeach_new_free);

    /* Chain operation tests */
    RUN_TEST(test_chain_free);
    RUN_TEST(test_chain_clone_segment);
    RUN_TEST(test_chain_clone_segment_fresh_ids);

    /* Continuation tests */
    RUN_TEST(test_continuation_free_null);

    /* GEN and payload cleanup tests */
    RUN_TEST(test_dyngen_borrows_owner);
    RUN_TEST(test_dyngen_chain_free_leaves_the_owner_alone);
    RUN_TEST(test_dynwith_free_exc_unconditional);
    RUN_TEST(test_dynforeach_free_with_iter);

    /* Traverse return propagation */
    RUN_TEST(test_traverse_with_saved_returns_visit_result);
    RUN_TEST(test_traverse_finally_saved_returns_visit_result);
    RUN_TEST(test_traverse_context_exc_returns_visit_result);

    /* Capability and skip link tests */
    RUN_TEST(test_node_header_size);
    RUN_TEST(test_caps_by_kind);
    RUN_TEST(test_skip_links_at_init);
    RUN_TEST(test_clone_skip_links_bit_at_top);
    RUN_TEST(test_clone_skip_links_bit_in_middle);
    RUN_TEST(test_clone_skip_links_bit_at_bottom);
    RUN_TEST(test_clone_skip_links_no_bit);
    RUN_TEST(test_keep_skip_links);
    RUN_TEST(test_node_sizes_by_kind);
    RUN_TEST(test_node_sizes_do_not_mix);
    RUN_TEST(test_frame_caps_survive_cache_reset);

    /* Effect list tests */
    RUN_TEST(test_freeze_install_no_effects);
    RUN_TEST(test_freeze_install_one_effect);
    RUN_TEST(test_freeze_install_two_effects);
    RUN_TEST(test_freeze_install_three_effects);
    RUN_TEST(test_freeze_refused_changes_nothing);
    RUN_TEST(test_freeze_effects_grow_between_yields);
    RUN_TEST(test_freeze_regrow_refused_changes_nothing);

    /* Winding across a yield */
    RUN_TEST(test_wind_out_and_in);
    RUN_TEST(test_wind_goal_outlives_the_state_clear);
    RUN_TEST(test_pieces_grow_between_yields);
    RUN_TEST(test_pieces_grow_refused_changes_nothing);

    /* Effects refused at an install */
    RUN_TEST(test_install_refused_takes_effects_out_again);
    RUN_TEST(test_winding_install_refused_takes_effects_out_again);
    RUN_TEST(test_winding_attach_refused_takes_effects_out_again);
    RUN_TEST(test_a_winding_tells_the_winder_whose_call_failed);

    /* Clearing a resting span */
    RUN_TEST(test_state_clear_releases_resting_effects);
    RUN_TEST(test_state_clear_releases_wound_span);

    /* Leave and enter by kind */
    RUN_TEST(test_leave_and_enter_of_a_handling_try);
    RUN_TEST(test_leave_of_a_foreach_ends_the_step);
    RUN_TEST(test_a_foreach_with_a_step_in_flight_is_kept_or_released);
    RUN_TEST(test_a_gen_entered_over_a_resting_span_tells_no_provider);
    RUN_TEST(test_handle_of_a_loop_takes_a_break_and_a_continue);
    RUN_TEST(test_handle_of_a_foreach_takes_a_break_and_a_continue);
    RUN_TEST(test_restore_of_a_foreach_ends_the_step);
    RUN_TEST(test_restore_of_a_frame_takes_the_copys_state);
    RUN_TEST(test_a_frame_says_when_it_holds_a_capture);
    RUN_TEST(test_a_node_says_whether_its_enter_does_anything);
    RUN_TEST(test_a_wind_whose_enter_fails_is_as_it_was);
    RUN_TEST(test_restore_puts_back_the_operands);
    RUN_TEST(test_leave_of_a_plain_with_by_event);
    RUN_TEST(test_return_into_a_wind_answers_when_a_leave_finished);
    RUN_TEST(test_return_into_a_with_says_where_its_frame_goes_on);
    RUN_TEST(test_a_swallowed_raise_sends_the_frame_past_the_with);
    RUN_TEST(test_leave_of_a_with_mid_call_runs_nothing);
    RUN_TEST(test_a_with_left_mid_call_is_freed_or_kept);
    RUN_TEST(test_leave_of_a_wind_mid_call_runs_nothing);
    RUN_TEST(test_a_winder_wound_out_stands_as_never_entered);
    RUN_TEST(test_leave_of_a_gen);

    /* Capture and apply by kind */
    RUN_TEST(test_capture_and_apply_by_kind);
    RUN_TEST(test_a_tail_call_drops_the_nodes_that_say_so);
    RUN_TEST(test_a_node_in_flight_is_captured_whole_or_as_a_dud);
    RUN_TEST(test_the_keep_of_a_wind_in_flight_holds_what_it_stored);
    RUN_TEST(test_the_keep_of_a_gen_holds_its_owner);
    RUN_TEST(test_a_gen_has_a_new_id_after_it_rests);
    RUN_TEST(test_the_seam_across_a_generators_steps);
    RUN_TEST(test_the_seam_at_a_wind_with_a_segment_in_flight);

    /* Handle by kind */
    RUN_TEST(test_handle_of_a_flattened_gen_passes_a_raise);
    RUN_TEST(test_handle_of_a_root_gen_takes_a_raise);
    RUN_TEST(test_handle_of_a_finally_takes_a_return);

    /* The effect cap of a TRY */
    RUN_TEST(test_a_try_takes_the_effect_cap_with_a_raise);
    RUN_TEST(test_freeze_lists_no_try_that_handles_nothing);

    return 0;
}


// The end.
