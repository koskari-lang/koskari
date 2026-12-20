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
   koskari/lib/dynchain.c

   Implements the unified dynamic chain: a single parent-linked stack of
   KosDynNode values (frames, prompts, regions, winds, continuations, etc.)
   replacing separate frame and handler chains. Transfer goals (see
   xfer_goal.h) move control for delimited and undelimited continuation
   invoke. Types and macros live in dynchain.h.

   :author: Christopher O'Brien <obriencj@preoccupied.net>
   :license: GNU General Public License v3
*/


#include "lib.h"
#include "xfer_goal.h"
#include "debug.h"
#include "tracing.h"
#include "hints.h"

#include <stdint.h>


/* === Forward declarations === */


/**
   What an unlink runs once the node is freed: fn(arg), with arg owned
   and released after. A node's uninstall fills it when its kind has
   work that must wait for the node to be gone; fn NULL is nothing.
*/
typedef struct KosAfterFree {
  void (*fn)(PyObject *arg);
  PyObject *arg;
} KosAfterFree;


static KosOpResult kos_dyn_uninstall_handler(
    KosContext *ctx,
    KosDynNode *node,
    KosAfterFree *after);
static KosOpResult kos_dyn_unlink_top_take(
    KosContext *ctx,
    KosXferEvent ev,
    int allow_barrier,
    KosObligation *out_return);
int kos_dyn_push(KosContext *ctx, KosDynNode *node);
void kos_dyn_commit_dyn_top(KosContext *ctx, KosDynNode *new_top);
static void kos_dyn_restamp_spliced_prefix(KosContext *ctx);
static void kos_dyn_stamp_span(
    KosDynNode **span,
    size_t len,
    KosDynFrame *rft,
    KosSegment **rbl,
    PyObject *rns);
static void kos_dyn_resync_apply(
    KosContext *ctx,
    KosDynFrame *ft,
    KosSegment **bl,
    PyObject *ns,
    int flush);
static void kos_dyn_resync_from(
    KosDynNode *start,
    KosDynFrame **ft_out,
    KosSegment ***bl_out,
    PyObject **ns_out);
static void kos_dyn_resync_after_push(
    KosContext *ctx,
    KosDynNode *new_node);
static void kos_dyn_resync_after_pop(
    KosContext *ctx,
    KosDynNode *removed,
    KosDynNode *new_top);


/* === Debug helper functions === */


static const char *kos_dynnode_kind_names[] = {
  "FRAME",
  "PROMPT",
  "WIND",
  "TRY",
  "FINALLY",
  "LOOP",
  "FOREACH",
  "NS",
  "COLLECT",
  "CC",
  "PARAM",
  "WITH",
  "GEN",
  "UNKNOWN",
};


/**
   String name for a KosDynKind (tracing, diagnostics). Unknown kinds map to
   UNKNOWN. Callers: debug output, SAYF traces.
*/
const char *kos_dynnode_kind_name(KosDynKind kind) {
  if (kind < 0 || kind >= KOS_DYN_UNKNOWN) {
    return "UNKNOWN";
  }
  return kos_dynnode_kind_names[kind];
}


/* === DynNode base operations === */


/* The caps every node of a kind carries for its whole life. A
   constructor passes only what varies within its kind. */
static const uint16_t kos_dyn_kind_caps[KOS_DYN_UNKNOWN] = {
  [KOS_DYN_FRAME] = KOS_DYN_CAP_FRAME | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_PROMPT] = KOS_DYN_CAP_INTERCEPT | KOS_DYN_CAP_BARRIER,
  [KOS_DYN_WIND] =
      KOS_DYN_CAP_LEAVES | KOS_DYN_CAP_WINDS | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_TRY] =
      KOS_DYN_CAP_INTERCEPT | KOS_DYN_CAP_EFFECT | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_FINALLY] =
      KOS_DYN_CAP_INTERCEPT | KOS_DYN_CAP_EFFECT | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_LOOP] = KOS_DYN_CAP_MAJOR,
  [KOS_DYN_FOREACH] = KOS_DYN_CAP_MAJOR,
  [KOS_DYN_NS] = KOS_DYN_CAP_OWNS_NS | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_COLLECT] = KOS_DYN_CAP_OWNS_NS | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_CC] = KOS_DYN_CAP_CC,
  [KOS_DYN_PARAM] =
      KOS_DYN_CAP_WINDS | KOS_DYN_CAP_EFFECT | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_WITH] =
      KOS_DYN_CAP_LEAVES | KOS_DYN_CAP_CATCH | KOS_DYN_CAP_MAJOR,
  [KOS_DYN_GEN] = KOS_DYN_CAP_INTERCEPT | KOS_DYN_CAP_GEN,
};


/**
   Initialize base KosDynNode fields (parent and skip link, kind, flags,
   caps). caps is what varies within the kind; the kind's own caps are
   added. Per-kind constructors call this before filling the union
   payload.
*/
static void kos_dynnode_init(
    KosDynNode *node,
    KosDynKind kind,
    KosDynNode *parent,
    uint32_t caps) {

  KosDynNode_PARENT(node) = parent;
  KosDynNode_SKIP(node) = kos_dynnode_skip_under(parent);
  KosDynNode_KIND(node) = (uint8_t) kind;
  KosDynNode_FLAGS(node) = KOS_DYNF_NONE;
  KosDynNode_CAPS(node) = (uint16_t) (caps | kos_dyn_kind_caps[kind]);
  KosDynNode_NODE_ID(node) = 0;  /* minted on first read, see kos_dynnode_id */
  KosDynNode_STACK(node) = NULL;
  KosDynNode_NS(node) = NULL;
}


/* A node comes in two sizes. A major node, one whose kind carries
   KOS_DYN_CAP_MAJOR, is the whole KosDynNode: the largest payload and
   the embedded operand segment. A minor node, a PROMPT, CC or GEN,
   owns no segment and ends after the largest of those three payloads,
   before anything a major kind uses. The size is not stored: the cap
   says which at alloc, each kind's clone and free name the size
   themselves, and each size has a freelist of its own. */
#define KOS_DYN_MAX2(a, b)  ((a) > (b) ? (a) : (b))

#define KOS_DYN_MINOR_PAYLOAD                                      \
  KOS_DYN_MAX2(sizeof(((KosDynNode *) 0)->u.prompt),               \
               KOS_DYN_MAX2(sizeof(((KosDynNode *) 0)->u.cc),      \
                            sizeof(((KosDynNode *) 0)->u.gen)))

#define KOS_DYN_MINOR_SIZE  (offsetof(KosDynNode, u) + KOS_DYN_MINOR_PAYLOAD)
#define KOS_DYN_MAJOR_SIZE  sizeof(KosDynNode)

static size_t dyn_major_freecount = 0;
static KosDynNode *dyn_major_freelist = NULL;
static size_t dyn_minor_freecount = 0;
static KosDynNode *dyn_minor_freelist = NULL;
static uint32_t dyn_node_id_counter = 1;  /* 0 reserved for unset / no graft point */


/**
   Mint a fresh, never-zero node id. Minted on first read through
   kos_dynnode_id; a call/cc clone copies the original's id for LCA
   matching. Every node of a delimited continuation's template, and of
   each copy attached from it, mints anew, so an attached copy is a
   distinct instance from the live original.
*/
uint32_t kos_dynnode_mint_id(void) {
  uint32_t id = dyn_node_id_counter++;
  if (! dyn_node_id_counter)
    dyn_node_id_counter = 1;  /* avoid 0 on rollover */
  return id;
}


size_t kos_dyn_kind_size(KosDynKind kind) {
  return (kos_dyn_kind_caps[kind] & KOS_DYN_CAP_MAJOR)
      ? KOS_DYN_MAJOR_SIZE : KOS_DYN_MINOR_SIZE;
}


/**
   A node of the given size from the allocator: the freelist was empty.
   Returns NULL with MemoryError set.
*/
static KosDynNode *kos_dynnode_alloc_fresh(int major) {
  KosDynNode *p;

  if (major) {
    KOS_TRACE_FL_ALLOC("dyn_node", 0);
    p = PyMem_Malloc(KOS_DYN_MAJOR_SIZE);
  } else {
    KOS_TRACE_FL_ALLOC("dyn_node_minor", 0);
    p = PyMem_Malloc(KOS_DYN_MINOR_SIZE);
  }

  if (! p)
    PyErr_NoMemory();
  return p;
}


/* A major node: from its freelist, else fresh. */
static inline KosDynNode *kos_dynnode_alloc_major(void) {
  KosDynNode *p = dyn_major_freelist;

  if (likely(p)) {
    dyn_major_freelist = KosDynNode_PARENT(p);
    dyn_major_freecount--;
    KOS_TRACE_FL_ALLOC("dyn_node", 1);
    return p;
  }
  return kos_dynnode_alloc_fresh(1);
}


/* A minor node: from its freelist, else fresh. */
static inline KosDynNode *kos_dynnode_alloc_minor(void) {
  KosDynNode *p = dyn_minor_freelist;

  if (likely(p)) {
    dyn_minor_freelist = KosDynNode_PARENT(p);
    dyn_minor_freecount--;
    KOS_TRACE_FL_ALLOC("dyn_node_minor", 1);
    return p;
  }
  return kos_dynnode_alloc_fresh(0);
}


/**
   Allocate a node for kind, major or minor as the kind's caps say.
   Prefer reuse from that size's freelist; else PyMem_Malloc. Returns
   NULL on failure (sets PyErr_NoMemory). The memory is not zeroed:
   kos_dynnode_init writes the head and every kind's constructor
   writes its whole union member. A major node's embedded segment has
   its header initialized on use (kos_dynnode_use_inline_segment) and
   its slots are gated by len; a minor node has none. A constructor
   passes its kind as a constant, so the size test folds away there.
*/
static inline KosDynNode *kos_dynnode_alloc(KosDynKind kind) {
  return (kos_dyn_kind_caps[kind] & KOS_DYN_CAP_MAJOR)
      ? kos_dynnode_alloc_major() : kos_dynnode_alloc_minor();
}


/* What a clone's head takes from its source. See kos_dynnode_clone_base. */
static inline void kos_dynnode_clone_head(KosDynNode *clone, KosDynNode *src) {
  kos_dynnode_init(clone, KosDynNode_KIND(src), NULL, KosDynNode_CAPS(src));
  KosDynNode_FLAGS(clone) =
      (KosDynNode_FLAGS(src) & ~KOS_DYNF_GOAL_WAIT) | KOS_DYNF_CLONED;
  KosDynNode_NODE_ID(clone) = kos_dynnode_id(src);
}


/**
   The node every clone for continuation capture starts from: a fresh
   node of the source's kind and caps with no parent, the source's
   flags plus KOS_DYNF_CLONED, and the source's id, so the clone matches
   its original by id. A goal's wait on the source is not the clone's,
   so KOS_DYNF_GOAL_WAIT stays behind. The kind's clone fills its own
   payload after. NULL with an exception set on allocation failure.
   This one is for a major kind; a PROMPT or CC clones from
   kos_dynnode_clone_base_minor. Each kind's clone knows which it is,
   so neither tests the size.
*/
static KosDynNode *kos_dynnode_clone_base(KosDynNode *src) {
  KosDynNode *clone = kos_dynnode_alloc_major();

  if (clone)
    kos_dynnode_clone_head(clone, src);
  return clone;
}


static KosDynNode *kos_dynnode_clone_base_minor(KosDynNode *src) {
  KosDynNode *clone = kos_dynnode_alloc_minor();

  if (clone)
    kos_dynnode_clone_head(clone, src);
  return clone;
}


/**
   Return a major node to its freelist or free it. Call only after
   kind-specific cleanup (refs released). The payload stays as it was:
   stale pointers on a freelisted node are never traversed, and the
   next constructor writes every field. See kos_dynnode_alloc. Each
   kind's free knows its size, so the node's cap is not read: a PROMPT,
   CC or GEN goes back through kos_dynnode_return_minor.
*/
static void kos_dynnode_return_to_freelist(KosDynNode *node) {
  KosSegment *seg = KosDynNode_STACK(node);

  if (seg) {
    /* An empty inline segment is the common case, and its release is
       the two stores KosStack_Release would make for it. */
    if (KosSegment_IS_INLINE(seg) && KosSegment_LEN(seg) == 0)
      KosSegment_BACK(seg) = NULL;
    else
      KosStack_Release(seg);
    KosDynNode_STACK(node) = NULL;
  }

  /* The base ns field is uniformly owned (introducers attach their
     own; every other pushed node carries a fill of the live one). */
  Py_CLEAR(KosDynNode_NS(node));

  if (dyn_major_freecount < DYN_MAJOR_MAX_FREE) {
    KOS_TRACE_FL_RETURN("dyn_node", 0);
    KosDynNode_PARENT(node) = dyn_major_freelist;
    dyn_major_freelist = node;
    dyn_major_freecount++;
  } else {
    KOS_TRACE_FL_RETURN("dyn_node", 1);
    PyMem_Free(node);
  }
}


/**
   Return a minor node, which owns no segment, to its freelist or free
   it. Call only after kind-specific cleanup.
*/
static void kos_dynnode_return_minor(KosDynNode *node) {

  Py_CLEAR(KosDynNode_NS(node));

  if (dyn_minor_freecount < DYN_MINOR_MAX_FREE) {
    KOS_TRACE_FL_RETURN("dyn_node_minor", 0);
    KosDynNode_PARENT(node) = dyn_minor_freelist;
    dyn_minor_freelist = node;
    dyn_minor_freecount++;
  } else {
    KOS_TRACE_FL_RETURN("dyn_node_minor", 1);
    PyMem_Free(node);
  }
}


/**
   Store value under key in dict, taking ownership of value. Returns -1
   when value is NULL (a constructor failed, exception set) or when the
   store fails; value is released on every path.
*/
static int snapshot_set_item(PyObject *dict, const char *key, PyObject *value) {

  if (! value)
    return -1;
  if (PyDict_SetItemString(dict, key, value) < 0) {
    Py_DECREF(value);
    return -1;
  }
  Py_DECREF(value);
  return 0;
}


static int snapshot_set_uint(PyObject *dict, const char *key, uint32_t value) {

  return snapshot_set_item(dict, key, PyLong_FromUnsignedLong((unsigned long) value));
}


static int snapshot_set_int(PyObject *dict, const char *key, int value) {

  return snapshot_set_item(dict, key, PyLong_FromLong((long) value));
}


static int snapshot_set_obj(PyObject *dict, const char *key, PyObject *obj) {

  if (! obj) {
    Py_INCREF(Py_None);
    return snapshot_set_item(dict, key, Py_None);
  }
  Py_INCREF(obj);
  return snapshot_set_item(dict, key, obj);
}


static PyObject *snapshot_stack_to_list(KosSegment *stack) {

  size_t len = stack ? KosSegment_LEN(stack) : 0;

  PyObject *out = PyList_New((Py_ssize_t) len);
  if (! out)
    return NULL;

  for (size_t i = 0; i < len; i++) {
    PyObject *item = stack->objs[i];
    Py_INCREF(item);
    PyList_SET_ITEM(out, (Py_ssize_t) i, item);
  }

  return out;
}


/* === Context exception stash (stored propagation state) === */


/**
   Chain a superseded exception triple as __context__ of the superseding
   one (Python raise-during-handling semantics). Normalizes both triples;
   consumes the old triple's references. The new triple is left owned by
   the caller (normalized in place). An existing __context__ on the new
   value is preserved.
*/
static void kos_exc_supersede_chain(
    PyObject **new_typ, PyObject **new_val, PyObject **new_tb,
    PyObject *old_typ, PyObject *old_val, PyObject *old_tb) {

  PyErr_NormalizeException(new_typ, new_val, new_tb);
  PyErr_NormalizeException(&old_typ, &old_val, &old_tb);

  if (old_val && old_tb)
    PyException_SetTraceback(old_val, old_tb);

  if (*new_val && old_val == *new_val) {
    /* the same exception raised again, by a bare raise or an __exit__
       raising what it was given: it is not its own context */
    Py_DECREF(old_val);
  } else if (*new_val && old_val) {
    PyObject *existing = PyException_GetContext(*new_val);
    if (existing) {
      Py_DECREF(existing);
      Py_DECREF(old_val);
    } else {
      /* steals the old_val reference */
      PyException_SetContext(*new_val, old_val);
    }
  } else {
    Py_XDECREF(old_val);
  }

  Py_XDECREF(old_typ);
  Py_XDECREF(old_tb);
}


/**
   Guard a kos_dyn_pop_* teardown against a foreign node. Being at the
   top of the chain is not enough: a node left behind by a mishandled
   transfer satisfies that check and is then torn down as the expected
   kind -- freeing fields it does not have (e.g. Py_DECREF of an absent
   namespace) instead of reporting the topology fault. Names the kind
   actually on top and fails the pop. A macro, not a helper: these sit
   on every dynchain pop.
*/
#define KOS_DYN_POP_REQUIRE_KIND(node, kind, who, want)                 \
  do {                                                                  \
    if (KosDynNode_KIND((KosDynNode *) (node)) != (kind)) {             \
      PyErr_Format(PyExc_RuntimeError,                                  \
                   who ": top of chain is %s, not " want,               \
                   kos_dynnode_kind_name(                               \
                       KosDynNode_KIND((KosDynNode *) (node))));        \
      return -1;                                                        \
    }                                                                   \
  } while (0)


/* === Continuation capture errors === */


static PyObject *exc_prompt_not_found = NULL;
static PyObject *exc_prompt_unreachable = NULL;


/**
   Lazily resolve the capture error classes from koskari.exceptions.
   Capture only runs long after the package is fully imported, so the
   import never cycles; the classes are cached for the process lifetime.
*/
static int kos_load_capture_excs(void) {
  PyObject *mod;

  if (exc_prompt_not_found && exc_prompt_unreachable)
    return 0;

  mod = PyImport_ImportModule("koskari.exceptions");
  if (! mod)
    return -1;

  exc_prompt_not_found =
      PyObject_GetAttrString(mod, "KoskariPromptNotFound");
  exc_prompt_unreachable =
      PyObject_GetAttrString(mod, "KoskariPromptUnreachable");
  Py_DECREF(mod);

  if (! exc_prompt_not_found || ! exc_prompt_unreachable) {
    Py_CLEAR(exc_prompt_not_found);
    Py_CLEAR(exc_prompt_unreachable);
    return -1;
  }
  return 0;
}


/**
   Raise KoskariPromptNotFound for a capture walk that exhausted the
   chain without meeting a prompt tagged tag. A NULL tag is the default
   tag, which the exception reports as None, and is what a shift or an
   abort seeks; any other is a shift-at's or an abort-at's, which seeks
   a reset-at carrying it. operation is "shift" or "abort".
*/
static int kos_raise_prompt_not_found(PyObject *tag, const char *operation) {
  PyObject *msg;
  PyObject *exc;

  if (kos_load_capture_excs())
    return -1;

  msg = PyUnicode_FromFormat(
      tag ? "%s-at has no enclosing reset-at carrying its tag"
          : "%s has no enclosing reset",
      operation);
  if (! msg)
    return -1;

  exc = PyObject_CallFunction(
      exc_prompt_not_found, "NOs", msg, tag ? tag : Py_None, operation);
  if (! exc)
    return -1;
  PyErr_SetObject(exc_prompt_not_found, exc);
  Py_DECREF(exc);
  return -1;
}


/**
   Raise KoskariPromptUnreachable at a node that refused a capture: a
   node that denied handle(ABORT), or one whose clone
   refused because its call is in flight. fmt takes the boundary word
   once. A capture's refuse
   site does not know which prompt the walk was seeking, and a clone
   site does not know which construct is capturing, so the tag is
   left None and operation may be NULL for None; kos_capture_note
   fills them in when the capture owner regains control.
*/
void kos_raise_prompt_unreachable(
    const char *operation,
    const char *boundary,
    const char *fmt) {

  PyObject *msg;
  PyObject *op;
  PyObject *exc;

  if (kos_load_capture_excs())
    return;

  msg = PyUnicode_FromFormat(fmt, boundary);
  if (! msg)
    return;

  op = operation ? PyUnicode_FromString(operation) : Py_NewRef(Py_None);
  if (! op) {
    Py_DECREF(msg);
    return;
  }

  exc = PyObject_CallFunction(
      exc_prompt_unreachable, "OOOs",
      msg, Py_None, op, boundary);
  Py_DECREF(msg);
  Py_DECREF(op);
  if (! exc)
    return;
  PyErr_SetObject(exc_prompt_unreachable, exc);
  Py_DECREF(exc);
}


/**
   Note the sought prompt tag and the capturing construct on an
   in-flight KoskariPromptUnreachable: the tag when there is one (NULL
   for the default tag and for call/cc, which both leave it None), the
   operation when the refuse site left it None. Any other in-flight
   exception is left untouched.
*/
static void kos_capture_note(PyObject *tag, const char *operation) {
  PyObject *typ;
  PyObject *val;
  PyObject *tb;

  if (! exc_prompt_unreachable
      || ! PyErr_ExceptionMatches(exc_prompt_unreachable))
    return;

  PyErr_Fetch(&typ, &val, &tb);
  PyErr_NormalizeException(&typ, &val, &tb);

  if (tag && PyObject_SetAttrString(val, "tag", tag))
    PyErr_Clear();

  {
    PyObject *have = PyObject_GetAttrString(val, "operation");

    if (! have) {
      PyErr_Clear();
    } else {
      if (have == Py_None) {
        PyObject *op = PyUnicode_FromString(operation);

        if (op) {
          if (PyObject_SetAttrString(val, "operation", op))
            PyErr_Clear();
          Py_DECREF(op);
        }
      }
      Py_DECREF(have);
    }
  }

  PyErr_Restore(typ, val, tb);
}


/**
   Debug cross-check (KOS_DEBUG_PATCH_DYN_CACHES): compare a cached
   live-fact answer against the chain walk from anchor and raise
   SystemError on drift. Each expectation is compared only when its
   check flag is set; the ns comparison additionally requires the walk
   to have found one (a NULL walk result proves nothing). Compiles to
   nothing in normal builds.
*/
#if KOS_DEBUG_PATCH_DYN_CACHES
static void kos_dyn_debug_check_walk(
    KosDynNode *anchor,
    KosDynFrame *expect_ft, int check_ft,
    KosSegment **expect_bl, int check_bl,
    PyObject *expect_ns, int check_ns) {

  KosDynFrame *ft_dbg = NULL;
  KosSegment **bl_dbg = NULL;
  PyObject *ns_dbg = NULL;

  kos_dyn_resync_from(anchor, &ft_dbg, &bl_dbg, &ns_dbg);

  if ((check_ft && expect_ft != ft_dbg)
      || (check_bl && expect_bl != bl_dbg)
      || (check_ns && ns_dbg && expect_ns != ns_dbg))
    PyErr_SetString(PyExc_SystemError, "unwind cache drift vs walk");
}
#define KOS_DYN_DEBUG_CHECK_WALK(...) kos_dyn_debug_check_walk(__VA_ARGS__)
#else
#define KOS_DYN_DEBUG_CHECK_WALK(...) ((void) 0)
#endif


/**
   Region kinds own an operand segment; transfer bookmarks (cc,
   prompt, gen) own none and stay transparent.
   The compiler emits bookmark pushes mid-expression -- PUSH_CC inside
   an open call window, OBJECT_NEXT between operand loads -- so their
   extents legitimately straddle operand windows on the enclosing
   segment and must not capture them. Block-structured regions
   (PUSH_X body POP_X) isolate their body's operands on their own
   segment. Frame, try, finally, loop, foreach and with allocate in
   their constructors; this covers param, ns, wind and collect.
*/
static void kos_dyn_ensure_region_segment(KosDynNode *node) {

  if (KosDynNode_STACK(node))
    return;

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_PARAM:
    case KOS_DYN_NS:
    case KOS_DYN_WIND:
    case KOS_DYN_COLLECT:
      kos_dynnode_use_inline_segment(node);
      break;
    default:
      break;
  }
}


/**
   Shared push preparation: attach the region segment and run the
   namespace owned fill. A node that does not introduce its own
   namespace carries an owned reference to the live one, so on pop the
   revealed node always answers the namespace question. Frames keep
   their exact semantics (a placeholder frame's NULL ns stays NULL
   until its real namespace is bound).
*/
static void kos_dyn_prepare_push(KosContext *ctx, KosDynNode *node) {

  kos_dyn_ensure_region_segment(node);

  if (! KosDynNode_IS_FRAME(node) && ! KosDynNode_NS(node)) {
    PyObject *live_ns = KosContext_NAMESPACE(ctx);
    if (live_ns) {
      Py_INCREF(live_ns);
      KosDynNode_NS(node) = live_ns;
    }
  }
}




/**
   Copy a source node's segment onto a stackless clone: into the
   clone's embedded storage when it fits, a heap deep copy otherwise.
   Copies are born with back NULL. No-op when the clone already has a
   segment or the source has none.

   :return: 0 on success, -1 on allocation failure
*/
static int kos_dyn_clone_copy_segment(KosDynNode *cloned, KosDynNode *src) {

  KosSegment *seg = KosDynNode_STACK(src);

  if (KosDynNode_STACK(cloned) || ! seg)
    return 0;

  size_t len = KosSegment_LEN(seg);

  if (len <= KOS_SEGMENT_INLINE_SLOTS) {
    KosSegment *dst = kos_dynnode_use_inline_segment(cloned);
    for (size_t i = 0; i < len; i++) {
      PyObject *val = seg->objs[i];
      Py_INCREF(val);
      dst->objs[i] = val;
    }
    KosSegment_LEN(dst) = len;
    return 0;
  }

  KosDynNode_STACK(cloned) = KosStack_DeepCopy(seg);
  return KosDynNode_STACK(cloned) ? 0 : -1;
}


/**
   Install-time segment stamp: record the displaced owning slot as the
   unwind cache and count inline installs.
*/
static inline void kos_dyn_stamp_installed_segment(
    KosSegment *seg,
    KosSegment **live_slot) {

  KosSegment_BACK(seg) = live_slot;
  if (KosSegment_IS_INLINE(seg))
    KOS_TRACE_EVENTS_INC(KOS_TE_SEG_INLINE_INSTALL);
}


/**
   Steal every value remaining on a transparent extent's segment ahead
   of its pop. Pair with kos_dyn_repush_stolen after the pop completes:
   the values flow onto the revealed segment exactly as they did when
   the extent shared its parent's segment. Refcount-free in both
   halves: references move, they are never duplicated or dropped.
*/
static int kos_dyn_steal_extent_values(
    KosDynNode *node,
    KosStackSteal *vals) {

  KosSegment *seg = KosDynNode_STACK(node);
  size_t count = seg ? KosSegment_LEN(seg) : 0;

  return KosStackSteal_Tail(vals, count, &KosDynNode_STACK(node));
}


/**
   Push values stolen by kos_dyn_steal_extent_values onto the live
   segment, bottom-first, consuming vals. On a push failure the failed
   value has been released by the push; the unpushed remainder is
   released here.
*/
static int kos_dyn_repush_stolen(KosContext *ctx, KosStackSteal *vals) {

  for (size_t i = 0; i < vals->len; i++) {
    if (kos_stack_push_steal_fast(KosContext_BLOCK(ctx), vals->vals[i]) < 0) {
      vals->owned_start = i + 1;
      KosStackSteal_Free(vals);
      return -1;
    }
  }

  vals->len = 0;
  KosStackSteal_Free(vals);
  return 0;
}


/**
   Pop a transparent extent at dyn_top: steal its remaining values,
   commit the parent as the new top, free the node, and repush the
   values onto the revealed segment. The caller performs any per-kind
   teardown (e.g. param restore) first.
*/
static int kos_dyn_pop_transparent_deliver(
    KosContext *ctx,
    KosDynNode *node) {

  KosStackSteal vals;
  KosDynNode *parent = KosDynNode_PARENT(node);

  if (kos_dyn_steal_extent_values(node, &vals) < 0)
    return -1;

  kos_dyn_commit_dyn_top(ctx, parent);
  KosDynNode_PARENT(node) = NULL;
  kos_dynnode_free(node);

  return kos_dyn_repush_stolen(ctx, &vals);
}


/**
   The result of the call a node is settling, when its delivery was
   staged: the frame under the node carried a resume, so the return put
   the value in the pending slot and not on the live block. Returns the
   value, a new reference, with the slot emptied, or NULL when nothing
   is staged and the result is the top of the live block.
*/
static PyObject *kos_dyn_take_staged_result(KosContext *ctx) {

  PyObject *val = KosContext_PENDING_VALUE(ctx);

  KosContext_PENDING_VALUE(ctx) = NULL;
  return val;
}


/* === Skip links === */


/**
   Recompute the skip links of a segment. See dynchain.h. The walk goes
   top down, so a node's nearest skip-bit ancestor is not known when
   the node is met: the nodes still waiting for one are threaded
   through their own skip fields, and the next skip-bit node resolves
   them all. Those left at the end reach below the segment and take
   what a node on stop takes.
*/
void kos_dyn_relink_skips(KosDynNode *top, KosDynNode *stop) {

  KosDynNode *waiting = NULL;
  KosDynNode *outer = kos_dynnode_skip_under(stop);

  for (KosDynNode *n = top; n && n != stop; n = KosDynNode_PARENT(n)) {
    if (KosDynNode_CAPS(n) & KOS_DYN_CAP_SKIP) {
      while (waiting) {
        KosDynNode *next = KosDynNode_SKIP(waiting);

        KosDynNode_SKIP(waiting) = n;
        waiting = next;
      }
    }
    KosDynNode_SKIP(n) = waiting;
    waiting = n;
  }

  while (waiting) {
    KosDynNode *next = KosDynNode_SKIP(waiting);

    KosDynNode_SKIP(waiting) = outer;
    waiting = next;
  }
}


int kos_dyn_skips_hold(KosDynNode *top, KosDynNode *stop) {

  for (KosDynNode *n = top; n && n != stop; n = KosDynNode_PARENT(n)) {
    if (KosDynNode_SKIP(n) != kos_dynnode_skip_under(KosDynNode_PARENT(n)))
      return 0;
  }
  return 1;
}


/* === Effect lists === */


/**
  The effect a node holds outside itself (KOS_DYN_CAP_EFFECT): a
  PARAM's cells in the context's table, a TRY's or FINALLY's handled
  exception on the thread. A span that rests off the chain moves
  intact, and only these act: lists says whether the node has an
  effect to take out and changes nothing, out takes it out, and in
  puts it back over the tables as they are then. A PARAM is always
  live; a TRY or FINALLY is while it handles an exception that is not
  out already. out cannot fail and does nothing on a node that is not
  live. in returns 0, or -1 with PyErr set and the node's effect not
  applied. Defined below, after the region exchanges they call.

  lists also answers for a winder, which a generator's yield lists
  among the effects, and counts it in *winders. The winder test sits
  in the arm of the kind switch that no kind with an effect reaches,
  so a node with an effect, live or not, costs a walk nothing for the
  winders it looks for.

  Callers: the effect list functions here, and the keep of a node for
  a continuation (out).
*/
KOS_OP_INLINE int kos_dyn_effect_lists(
    const KosDynNode *node,
    int *winders);

static inline void kos_dyn_effect_out(KosContext *ctx, KosDynNode *node);

static inline int kos_dyn_effect_in(KosContext *ctx, KosDynNode *node);


static inline KosDynNode **kos_dyn_effects_items(KosDynEffects *fx) {
  return fx->cap ? fx->items.heap : fx->items.pair;
}


/**
   Room for count entries. The inline pair serves two; past that the
   heap array is made or grown, and kept. Returns 0, or -1 with
   MemoryError set and the list as it was.
*/
static int kos_dyn_effects_reserve(KosDynEffects *fx, size_t count) {

  KosDynNode **heap;

  if (count <= (fx->cap ? (size_t) fx->cap : 2u))
    return 0;
  if (count > UINT16_MAX) {
    PyErr_NoMemory();
    return -1;
  }

  heap = PyMem_Realloc(fx->cap ? fx->items.heap : NULL,
                       count * sizeof(KosDynNode *));
  if (! heap) {
    PyErr_NoMemory();
    return -1;
  }
  fx->items.heap = heap;
  fx->cap = (uint16_t) count;
  return 0;
}


static void kos_dyn_effects_clear(KosDynEffects *fx) {

  if (fx->cap)
    PyMem_Free(fx->items.heap);
  *fx = (KosDynEffects) { 0 };
}


/**
   The first node at or under top that carries a skip bit: where a
   walk by skip links starts.
*/
static inline KosDynNode *kos_dyn_skip_from(KosDynNode *top) {
  if (! top || (KosDynNode_CAPS(top) & KOS_DYN_CAP_SKIP))
    return top;
  return KosDynNode_SKIP(top);
}


/**
   A winder: a node a transfer runs whose wind is not its effect, a
   dyn-wind or a dyn-with. A PARAM's effect is its wind.
*/
static inline int kos_dyn_node_winder(const KosDynNode *node) {
  return (KosDynNode_CAPS(node) & (KOS_DYN_CAP_WINDS | KOS_DYN_CAP_EFFECT))
      == KOS_DYN_CAP_WINDS;
}


/**
   List the live effects and the winders of the nodes from top down to
   stop, innermost first, by a walk over the skip links that changes
   nothing: what a generator's yield takes out and leaves. The walk
   fills the room the list has as it counts; a list that needs more is
   sized and the walk made again. stop carries a skip bit or is NULL,
   so the walk meets it. A function of its own, so that it is not
   folded into a caller whose common path never lists. The list is
   empty on entry. Returns the number of winders listed, or -1 with
   MemoryError set and the list still empty.
*/
static KOS_NOINLINE int kos_dyn_effects_collect_winds(
    KosDynEffects *fx,
    KosDynNode *top,
    KosDynNode *stop) {

  KosDynNode *first = kos_dyn_skip_from(top);
  KosDynNode **items = kos_dyn_effects_items(fx);
  size_t room = fx->cap ? (size_t) fx->cap : 2u;
  size_t count = 0;
  int winders = 0;

  for (KosDynNode *n = first; n && n != stop; n = KosDynNode_SKIP(n)) {
    if (kos_dyn_effect_lists(n, &winders)) {
      if (count < room)
        items[count] = n;
      count++;
    }
  }

  if (unlikely(count > room)) {
    size_t at = 0;

    if (kos_dyn_effects_reserve(fx, count) < 0)
      return -1;
    items = kos_dyn_effects_items(fx);
    for (KosDynNode *n = first; at < count; n = KosDynNode_SKIP(n)) {
      int again = 0;

      if (kos_dyn_effect_lists(n, &again))
        items[at++] = n;
    }
  }
  fx->count = (uint16_t) count;
  return winders;
}


/**
   Take every listed effect out, innermost first.
*/
static void kos_dyn_effects_out(KosContext *ctx, KosDynEffects *fx) {

  KosDynNode **items = kos_dyn_effects_items(fx);

  for (size_t i = 0; i < fx->count; i++)
    kos_dyn_effect_out(ctx, items[i]);
}


/**
   Put every listed effect back, outermost first, so each node's record
   of the table beneath it is the table as it is now, and empty the
   list. On a refusal the effects already back are taken out again and
   the list stands. Returns 0, or -1 with PyErr set.
*/
static int kos_dyn_effects_in(KosContext *ctx, KosDynEffects *fx) {

  KosDynNode **items = kos_dyn_effects_items(fx);

  for (size_t i = fx->count; i; i--) {
    if (kos_dyn_effect_in(ctx, items[i - 1]) < 0) {
      for (; i < fx->count; i++)
        kos_dyn_effect_out(ctx, items[i]);
      return -1;
    }
  }
  fx->count = 0;
  return 0;
}


#include "dynchain/dyn_frame.c"
#include "dynchain/dyn_prompt.c"
#include "dynchain/dyn_cc.c"
#include "dynchain/dyn_shift.c"
#include "dynchain/dyn_gen.c"


/* === Region exception restore === */


/* An empty slot */
static inline void kos_exc_slot_init(KosExcSlot *slot) {
  KosExc_Init(&slot->saved);
  slot->state = KOS_EXC_NONE;
}


/* A clone's slot: the source's state and its own references */
static inline void kos_exc_slot_copy(KosExcSlot *dst, const KosExcSlot *src) {
  KosExc_Init(&dst->saved);
  KosExc_Copy(&dst->saved, &src->saved);
  dst->state = src->state;
}


/**
   The owner takes over as the handler: saved takes the handler-visible
   state the thread shows, for the caller to install the owner's
   exception in its place.
*/
static inline void kos_exc_slot_displace(KosExcSlot *slot) {
  KosExc_Fetch(&slot->saved);
  slot->state = KOS_EXC_HANDLING;
}


/**
   The owner is done handling: the state it displaced is given back,
   the way POP_EXCEPT restores the previous handled exception in
   CPython. A slot that holds nothing changes nothing. An empty saved
   state clears the thread's, which is right: the owner's exception
   stops being visible when the owner is done.
*/
static inline void kos_exc_slot_leave(KosExcSlot *slot) {
  if (slot->state != KOS_EXC_NONE) {
    KosExc_Install(&slot->saved);
    slot->state = KOS_EXC_NONE;
  }
}


/**
   Take the exception in flight onto node, as the obligation the call
   its leave makes is handling: the call may suspend, and the unlink
   raises the exception again. Nothing is taken when none is pending.

   :return: 0, or -1 with an error set
*/
static int kos_dyn_ob_take_raised(KosDynNode *node) {

  PyObject *typ = NULL, *val = NULL, *tb = NULL;

  if (! PyErr_Occurred())
    return 0;
  PyErr_Fetch(&typ, &val, &tb);
  return kos_dyn_ob_store_exception(node, typ, val, tb);
}


/**
   The call a leave makes, an __exit__ or an after segment, runs as a
   handler of the exception ob holds, as CPython runs __exit__ and a
   finally block inside the except block: sys.exc_info(), a bare raise
   and logging.exception in it see the exception. The state displaced
   goes to slot, and is given back when the call is done, by any route
   (kos_exc_slot_leave). A leave with no exception displaces nothing.
*/
static void kos_dyn_ob_handle(KosObligation *ob, KosExcSlot *slot) {

  KosExcState handling;

  if (ob->kind != KOS_OB_EXCEPTION)
    return;

  KosExc_Init(&handling);
  KosExc_Copy(&handling, &ob->u.exc);
  kos_exc_slot_displace(slot);
  KosExc_Install(&handling);
}


/**
   Where ctx's handler-visible exception is. The evaluator swaps the
   context's own slot onto the thread on its way in and back on its
   way out (koskari_eval), so a running context's is on the thread,
   and one that is not running keeps it in its slot. kos_exc_slot_out
   and kos_exc_slot_in exchange with whichever this answers: an
   install made before the evaluator is entered (a generator stepped
   from Python on a context that is not running) exchanges with the
   slot, which the entry swap then installs, and undoing that install
   exchanges with the slot again.
*/
static inline int kos_exc_on_thread(KosContext *ctx) {
  return (KosContext_FLAGS(ctx) & KOS_CTX_RUNNING) != 0;
}


/**
   The owner goes to rest off the chain: its own exception comes off
   the handler-visible state into saved and the displaced one goes
   back, innermost first, so whoever runs meanwhile sees its own
   handled exception, as CPython pops a generator's exc_info at a
   yield. Only a HANDLING slot acts.
*/
static inline void kos_exc_slot_out(KosContext *ctx, KosExcSlot *slot) {
  KosExcState own;

  if (slot->state != KOS_EXC_HANDLING)
    return;

  KosExc_Init(&own);
  if (kos_exc_on_thread(ctx)) {
    KosExc_Fetch(&own);
    KosExc_Install(&slot->saved);
  } else {
    KosExcState *info = KosContext_EXC_INFO(ctx);

    KosExc_Move(&own, info);
    KosExc_Move(info, &slot->saved);
  }
  KosExc_Move(&slot->saved, &own);
  slot->state = KOS_EXC_FROZEN;
}


/**
   The reverse, outermost first: saved takes the handler-visible state
   as it is now (the consumer's current handled exception, or the
   exception of the owner outside this one, just put back), and the
   owner's own exception becomes handler-visible again. The owner
   later leaves by giving back a current state, not the one it
   displaced in an earlier run. Only a FROZEN slot acts.
*/
static inline void kos_exc_slot_in(KosContext *ctx, KosExcSlot *slot) {
  KosExcState own;

  if (slot->state != KOS_EXC_FROZEN)
    return;

  KosExc_Init(&own);
  KosExc_Move(&own, &slot->saved);
  if (kos_exc_on_thread(ctx)) {
    KosExc_Fetch(&slot->saved);
    KosExc_Install(&own);
  } else {
    KosExcState *info = KosContext_EXC_INFO(ctx);

    KosExc_Move(&slot->saved, info);
    KosExc_Move(info, &own);
  }
  slot->state = KOS_EXC_HANDLING;
}


/**
   A template's copy of a live slot goes to rest as kos_exc_slot_out
   takes a live one there, with handled in the thread's place: handled
   holds the handler-visible state above the owner at the capture,
   which is the owner's own exception, and the two are exchanged. The
   copy is FROZEN with its own exception, and handled holds what the
   owner displaced, the state the next owner down shows. Only a
   HANDLING slot acts; the live slot the copy came from is untouched.
*/
static inline void kos_exc_slot_capture(
    KosExcSlot *slot,
    KosExcState *handled) {

  KosExcState own;

  if (slot->state != KOS_EXC_HANDLING)
    return;

  KosExc_Init(&own);
  KosExc_Move(&own, handled);
  KosExc_Move(handled, &slot->saved);
  KosExc_Move(&slot->saved, &own);
  slot->state = KOS_EXC_FROZEN;
}


/* The slot of a TRY or FINALLY region */
static inline KosExcSlot *kos_dyn_region_slot(KosDynNode *node) {
  return KosDynNode_IS_TRY(node)
      ? KosDynTry_EXC(node) : KosDynFinally_EXC(node);
}


/**
   A TRY or FINALLY region leaving the chain gives back the
   handler-visible exception it displaced when it consumed a raise. A
   region that consumed nothing changes nothing. Every path off the
   chain runs this: the fast pops, and the uninstall the raise walk
   and the return and break teardowns go through.
*/
static void kos_dyn_region_leave_exc(KosDynNode *node) {
  kos_exc_slot_leave(kos_dyn_region_slot(node));
}


#include "dynchain/dyn_try.c"
#include "dynchain/dyn_finally.c"
#include "dynchain/dyn_loop.c"
#include "dynchain/dyn_foreach.c"
#include "dynchain/dyn_ns.c"
#include "dynchain/dyn_collect.c"
#include "dynchain/dyn_param.c"
#include "dynchain/dyn_with.c"
#include "dynchain/dyn_wind.c"
#include "dynchain/dyn_iter_node.c"


/* === Obligations === */


/* The extent of a WIND or a WITH, or NULL for any other kind */
static inline KosExtent *kos_dyn_node_extent(const KosDynNode *node) {
  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_WIND:
      return KosDynWind_EXTENT(node);
    case KOS_DYN_WITH:
      return KosDynWith_EXTENT(node);
    default:
      return NULL;
  }
}


KosObligation *kos_dyn_node_ob(KosDynNode *node) {
  KosExtent *ext = kos_dyn_node_extent(node);

  return ext ? &ext->ob : NULL;
}


void kos_dyn_ob_clear(KosObligation *ob) {
  switch (ob->kind) {
    case KOS_OB_VALUE:
      Py_CLEAR(ob->u.value);
      break;
    case KOS_OB_EXCEPTION:
      KosExc_Clear(&ob->u.exc);
      break;
    case KOS_OB_RETURN:
      Py_CLEAR(ob->u.ret.value);
      break;
    default:
      break;
  }
  ob->kind = KOS_OB_NONE;
}


int kos_dyn_ob_traverse(KosObligation *ob, visitproc visit, void *arg) {
  switch (ob->kind) {
    case KOS_OB_VALUE:
      Py_VISIT(ob->u.value);
      break;
    case KOS_OB_EXCEPTION:
      return KosExc_Traverse(&ob->u.exc, visit, arg);
    case KOS_OB_RETURN:
      Py_VISIT(ob->u.ret.value);
      break;
    default:
      break;
  }
  return 0;
}


/**
   The empty slot of a node that carries one, or NULL with PyErr set.
*/
static KosObligation *kos_dyn_ob_slot_for(KosDynNode *node) {
  KosObligation *ob;

  if (! KosDynNode_HAS_CAP(node, KOS_DYN_CAP_LEAVES)) {
    PyErr_Format(PyExc_SystemError,
                 "obligation stored on a %s node, which carries none",
                 kos_dynnode_kind_name(KosDynNode_KIND(node)));
    return NULL;
  }
  ob = kos_dyn_node_ob(node);
  if (ob->kind != KOS_OB_NONE) {
    PyErr_Format(PyExc_SystemError,
                 "obligation stored on a %s node already holding one",
                 kos_dynnode_kind_name(KosDynNode_KIND(node)));
    return NULL;
  }
  return ob;
}


int kos_dyn_ob_store_value(KosDynNode *node, PyObject *val) {
  KosObligation *ob = kos_dyn_ob_slot_for(node);

  if (! ob) {
    Py_XDECREF(val);
    return -1;
  }
  ob->kind = KOS_OB_VALUE;
  ob->u.value = val;
  return 0;
}


int kos_dyn_ob_store_exception(
    KosDynNode *node,
    PyObject *typ,
    PyObject *val,
    PyObject *tb) {

  KosObligation *ob = kos_dyn_ob_slot_for(node);

  if (! ob) {
    Py_XDECREF(typ);
    Py_XDECREF(val);
    Py_XDECREF(tb);
    return -1;
  }
  PyErr_NormalizeException(&typ, &val, &tb);
  if (val && tb)
    PyException_SetTraceback(val, tb);
  ob->kind = KOS_OB_EXCEPTION;
  ob->u.exc.type = typ;
  ob->u.exc.value = val;
  ob->u.exc.tb = tb;
  return 0;
}


int kos_dyn_ob_store_return(
    KosDynNode *node,
    PyObject *val,
    uint8_t path) {

  KosObligation *ob = kos_dyn_ob_slot_for(node);

  if (! ob) {
    Py_XDECREF(val);
    return -1;
  }
  ob->kind = KOS_OB_RETURN;
  ob->u.ret.value = val;
  ob->u.ret.path = path;
  return 0;
}


/**
   Resume a stored exception's propagation. With another exception
   already in flight (PyErr set) the stored one has been superseded and
   becomes its __context__; otherwise the stored one is raised again.
   The obligation is released either way.

   :return: EVAL_RAISE
*/
static KosOpResult kos_dyn_ob_resume_exception(KosObligation *ob) {

  PyObject *ntyp = NULL, *nval = NULL, *ntb = NULL;

  if (! PyErr_Occurred()) {
    KosExc_Reraise(&ob->u.exc);
    ob->kind = KOS_OB_NONE;
    return EVAL_RAISE();
  }
  PyErr_Fetch(&ntyp, &nval, &ntb);
  kos_exc_supersede_chain(&ntyp, &nval, &ntb,
                          ob->u.exc.type, ob->u.exc.value, ob->u.exc.tb);
  KosExc_Init(&ob->u.exc);
  ob->kind = KOS_OB_NONE;
  PyErr_Restore(ntyp, nval, ntb);
  return EVAL_RAISE();
}


/* === The extent contract === */


/**
   The handled-exception slot of an extent's node: where the call its
   leave makes keeps the state it displaced.
*/
static inline KosExcSlot *kos_dyn_extent_slot(KosDynNode *node) {
  return KosDynNode_KIND(node) == KOS_DYN_WITH
      ? KosDynWith_EXC(node) : KosDynWind_EXC(node);
}


/**
   The call in flight is gone and left nothing to take. An __exit__ or
   an after segment gives back the handler-visible state it displaced;
   what the node stored stays for the unlink to chain or discard.
*/
static inline void kos_dyn_extent_aborted(KosDynNode *node, KosExtent *ext) {

  kos_exc_slot_leave(kos_dyn_extent_slot(node));
  KosExtent_PHASE(ext) = KOS_EXTENT_LEFT;
}


KosOpResult kos_dyn_extent_enter(KosContext *ctx, KosDynNode *node) {

  KosExtent *ext;

  if (KosDynNode_KIND(node) == KOS_DYN_PARAM) {
    if (kos_dyn_param_wind(ctx, (KosDynParam *) node) < 0)
      return EVAL_RAISE();
    return EVAL_NORMAL();
  }

  ext = kos_dyn_node_extent(node);
  if (! ext) {
    PyErr_Format(PyExc_RuntimeError,
                 "kos_dyn_extent_enter: node kind %u has no enter",
                 (unsigned) KosDynNode_KIND(node));
    return EVAL_RAISE();
  }

  /* the enter runs once */
  if (KosExtent_PHASE(ext) == KOS_EXTENT_LEFT || KosExtent_ENTERED(ext))
    return EVAL_NORMAL();
  if (KosExtent_PHASE(ext) == KOS_EXTENT_ENTERING)
    return EVAL_REPROLOGUE();  /* the enter call is in flight */

  return KosDynNode_IS_WIND(node)
      ? kos_dyn_wind_call_enter(ctx, (KosDynWind *) node)
      : kos_dyn_with_call_enter(ctx, (KosDynWith *) node);
}


KosOpResult kos_dyn_extent_leave(KosContext *ctx, KosDynNode *node) {

  KosExtent *ext = kos_dyn_node_extent(node);

  if (! ext) {
    PyErr_Format(PyExc_RuntimeError,
                 "kos_dyn_extent_leave: node kind %u has no leave",
                 (unsigned) KosDynNode_KIND(node));
    return EVAL_RAISE();
  }

  switch (KosExtent_PHASE(ext)) {
    case KOS_EXTENT_LEFT:
      return EVAL_NORMAL();

    case KOS_EXTENT_ENTERING:
    case KOS_EXTENT_LEAVING:
      /* A call in flight sat in a frame above this node. The node is
         dyn_top, so that frame is gone (it raised, or the walk crossed
         it) and the call is dead: nothing to wait for and, for an
         enter, never entered. An __exit__ that raised has replaced
         the exception it was handling. */
      kos_dyn_extent_aborted(node, ext);
      return EVAL_NORMAL();

    default:
      break;
  }

  if (! KosExtent_ENTERED(ext)) {
    /* never entered: nothing to run. A dyn-with's or dyn-wind's copy
       that a transfer attached and has not yet entered arrives this
       way. */
    KosExtent_PHASE(ext) = KOS_EXTENT_LEFT;
    return EVAL_NORMAL();
  }

  return KosDynNode_IS_WIND(node)
      ? kos_dyn_wind_call_leave(ctx, (KosDynWind *) node)
      : kos_dyn_with_call_leave(ctx, (KosDynWith *) node);
}


/**
   Whether node is a TRY or FINALLY region holding its own handled
   exception off the thread: frozen with a generator's span, or kept
   for a continuation.
*/
static int kos_dyn_region_frozen(KosDynNode *node) {

  if (KosDynNode_IS_TRY(node))
    return KosDynTry_EXC(node)->state == KOS_EXC_FROZEN;
  if (KosDynNode_IS_FINALLY(node))
    return KosDynFinally_EXC(node)->state == KOS_EXC_FROZEN;
  return 0;
}


int kos_dyn_span_handles(const KosDynNode *top) {

  const uint32_t region = KOS_DYN_CAP_INTERCEPT | KOS_DYN_CAP_EFFECT;

  for (const KosDynNode *n = top;
       n && ! (KosDynNode_CAPS(n) & KOS_DYN_CAP_GEN);
       n = KosDynNode_PARENT(n)) {
    if ((KosDynNode_CAPS(n) & region) == region
        && kos_dyn_region_slot((KosDynNode *) n)->state == KOS_EXC_HANDLING)
      return 1;
  }
  return 0;
}


KOS_OP_INLINE int kos_dyn_effect_lists(
    const KosDynNode *node,
    int *winders) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_PARAM:
      return 1;
    case KOS_DYN_TRY:
      return KosDynTry_EXC(node)->state == KOS_EXC_HANDLING;
    case KOS_DYN_FINALLY:
      return KosDynFinally_EXC(node)->state == KOS_EXC_HANDLING;
    default:
      /* no kind left here carries an effect: one a transfer runs is a
         winder, a dyn-wind or a dyn-with */
      if (KosDynNode_CAPS(node) & KOS_DYN_CAP_WINDS) {
        (*winders)++;
        return 1;
      }
      return 0;
  }
}


static inline void kos_dyn_effect_out(KosContext *ctx, KosDynNode *node) {

  /* A span at rest moves intact, so a kind whose effect is the node
     rides it as it is: a plain WITH's __enter__ stays done. PARAM's
     effect is the cells it swapped into the context's table, which the
     consumer shares; that leaves with the node. A TRY's or FINALLY's
     effect is the handled exception it installed on the thread, which
     the consumer shares the same way. A dyn-wind and a dyn-with are
     not effects: a generator's yield leaves them and its next step
     enters them (kos_dyn_gen_wind_out_next). */
  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_PARAM:
      kos_dyn_param_unwind(ctx, (KosDynParam *) node);
      break;
    case KOS_DYN_TRY:
    case KOS_DYN_FINALLY:
      kos_exc_slot_out(ctx, kos_dyn_region_slot(node));
      break;
    default:
      break;
  }
}


static inline int kos_dyn_effect_in(KosContext *ctx, KosDynNode *node) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_PARAM:
      return kos_dyn_param_wind(ctx, (KosDynParam *) node);
    case KOS_DYN_TRY:
    case KOS_DYN_FINALLY:
      kos_exc_slot_in(ctx, kos_dyn_region_slot(node));
      return 0;
    default:
      return 0;
  }
}


int kos_dyn_extent_settle(KosContext *ctx, KosDynNode *node) {

  KosExtent *ext = kos_dyn_node_extent(node);
  int wind = KosDynNode_IS_WIND(node);

  if (! ext)
    return 0;

  switch (KosExtent_PHASE(ext)) {
    case KOS_EXTENT_ENTERING:
      if ((wind ? kos_dyn_wind_call_done(ctx)
                : kos_dyn_with_enter_done(ctx, (KosDynWith *) node)) < 0)
        return -1;
      KosExtent_ENTERED(ext) = 1;
      KosExtent_PHASE(ext) = KOS_EXTENT_IDLE;
      return 0;

    case KOS_EXTENT_LEAVING:
      /* a WITH whose result could not be classified stays in flight
         for the raise walk to abort */
      if ((wind ? kos_dyn_wind_call_done(ctx)
                : kos_dyn_with_leave_done(ctx, (KosDynWith *) node)) < 0)
        return -1;
      /* the after segment is done handling; a with gave its state
         back as its result was classified */
      if (wind)
        kos_exc_slot_leave(KosDynWind_EXC(node));
      KosExtent_PHASE(ext) = KOS_EXTENT_LEFT;
      return 0;

    default:
      return 0;
  }
}


void kos_dyn_extent_abort(KosDynNode *node) {

  KosExtent *ext = kos_dyn_node_extent(node);

  if (ext && (KosExtent_PHASE(ext) == KOS_EXTENT_ENTERING
              || KosExtent_PHASE(ext) == KOS_EXTENT_LEAVING))
    kos_dyn_extent_aborted(node, ext);
}


int kos_dyn_extent_in_flight(const KosDynNode *node) {

  const KosExtent *ext = kos_dyn_node_extent(node);

  return ext && (KosExtent_PHASE(ext) == KOS_EXTENT_ENTERING
                 || KosExtent_PHASE(ext) == KOS_EXTENT_LEAVING);
}


KosOpResult kos_dyn_settle_top(KosContext *ctx, KosObligation *out_return) {
  KosDynNode *top = KosContext_DYN_TOP(ctx);
  int was_leave;

  if (! top || ! KosDynNode_HAS_CAP(top, KOS_DYN_CAP_LEAVES))
    return EVAL_NORMAL();
  if (! kos_dyn_extent_in_flight(top))
    return EVAL_NORMAL();
  if (kos_xfer_goal_waits_on(ctx, top))
    return EVAL_NORMAL();

  was_leave =
      KosExtent_PHASE(kos_dyn_node_extent(top)) == KOS_EXTENT_LEAVING;

  if (kos_dyn_extent_settle(ctx, top) < 0)
    return EVAL_RAISE();
  if (! was_leave)
    return EVAL_NORMAL();

  /* the leave was the running frame's own, not a transfer's: a with
     says where that frame goes on */
  if (KosDynNode_IS_WITH(top))
    kos_dyn_with_exit_resume(ctx, (KosDynWith *) top);

  return kos_dyn_unlink_top_take(ctx, KOS_XFER_EVENT_NONE, 0, out_return);
}


/* === Generic DynNode operations === */


/**
   Release kind-specific payload and PyObject refs, then return the struct to
   the freelist or PyMem_Free. Does not walk parent links. Callers:
   kos_dyn_uninstall_handler, kos_dynchain_free, error paths after failed
   push.
*/
void kos_dynnode_free(KosDynNode *node) {
  if (! node)
    return;

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      kos_dynframe_free((KosDynFrame *) node);
      break;
    case KOS_DYN_PROMPT:
      kos_dynprompt_free((KosDynPrompt *) node);
      break;
    case KOS_DYN_WIND:
      kos_dynwind_free((KosDynWind *) node);
      break;
    case KOS_DYN_TRY:
      kos_dyntry_free((KosDynTry *) node);
      break;
    case KOS_DYN_FINALLY:
      kos_dynfinally_free((KosDynFinally *) node);
      break;
    case KOS_DYN_LOOP:
      kos_dynloop_free((KosDynLoop *) node);
      break;
    case KOS_DYN_FOREACH:
      kos_dynforeach_free((KosDynForeach *) node);
      break;
    case KOS_DYN_NS:
      kos_dynns_free((KosDynNs *) node);
      break;
    case KOS_DYN_CC:
      kos_dyncc_free((KosDynCC *) node);
      break;
    case KOS_DYN_PARAM:
      kos_dynparam_free((KosDynParam *) node);
      break;
    case KOS_DYN_WITH:
      kos_dynwith_free((KosDynWith *) node);
      break;

    case KOS_DYN_GEN:
      /* freed with its chain, and the span it marked went with the
         chain. Neither the owner nor its state is touched: the owner
         is borrowed, and the chain may outlive it (a transform's
         context, held by its stepper, freed after the transform's
         clear released the generator). An installed node is not in
         the state's node slot, kos_dyngen_new having taken it out.
         The step's busy mark is not reset here: every path that
         finishes the owner resets it (the unlink of a flattened GEN,
         through kos_dyngen_finish_owner, and a consumer's resume
         through ki_finish,
         KosPyAsyncGen_Teardown itself, transform_finalize finishing
         each owner on its chain). Only a raw chain free, a context's
         clear or KosContext_ReleaseChain, leaves a consumer's step
         marked running, the state of a step that never finished. */
      kos_dyngen_free((KosDynGen *) node);
      break;
    case KOS_DYN_COLLECT:
      kos_dyncollect_free((KosDynCollect *) node);
      break;
    default:
      PyErr_Format(PyExc_RuntimeError,
                   "kos_dynnode_free: unknown node kind %u",
                   (unsigned) KosDynNode_KIND(node));
      break;
  }
}


/**
   Free nodes from node toward the root, stopping before stop (stop is not
   freed). Used to tear down a suffix of chain or a cloned template.
*/
void kos_dynchain_free(KosDynNode *node, const KosDynNode *stop) {

  while (node && node != stop) {
    KosDynNode *parent = node->parent;
    kos_dynnode_free(node);
    node = parent;
  }
}


/**
   Whether a node of a copy made for an attach is a split point: one
   with an enter of its own, which a transfer runs with only the nodes
   outside it on the chain. A node that winds runs its thunk
   (KOS_DYN_CAP_WINDS); a GEN, a frame whose resume is held as a
   capture, and a TRY or FINALLY holding its handled exception are
   applied (kos_dyn_apply).
*/
static int kos_dyn_copy_splits(KosDynNode *node) {

  if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_WINDS))
    return 1;
  if (KosDynNode_IS_GEN(node))
    return 1;
  if (KosDynNode_IS_FRAME(node))
    return KosDynFrame_RESUME_KIND(node) == &kos_capture_resume_kind;
  return kos_dyn_region_frozen(node);
}


/**
   Record cut as a split point of a copy, with rest the node resting on
   it, its registers open. Grows the array by doubling.

   :return: 0, or -1 with PyErr set
*/
static int kos_clone_add_piece(
    KosCloneShape *shape,
    size_t *cap,
    KosDynNode *cut,
    KosDynNode *rest) {

  KosXferPiece *piece;

  if (shape->piece_count == *cap) {
    size_t grow = *cap ? *cap * 2 : 4;
    KosXferPiece *next = PyMem_Realloc(
        shape->pieces, grow * sizeof(KosXferPiece));

    if (! next) {
      PyErr_NoMemory();
      return -1;
    }
    shape->pieces = next;
    *cap = grow;
  }

  piece = &shape->pieces[shape->piece_count++];
  memset(piece, 0, sizeof(*piece));
  piece->rest = rest;
  piece->regs.top = cut;
  return 0;
}


/**
   Give each non-frame node from from down to end (not included), a
   run carrying no namespace, the namespace below the run, as a node
   pushed on the chain carries the live one. A frame's NULL namespace is
   its placeholder window and stays NULL.
*/
static void kos_clone_fill_ns(
    KosDynNode *from,
    KosDynNode *end,
    PyObject *ns) {

  for (KosDynNode *node = from; node != end; node = KosDynNode_PARENT(node)) {
    if (! KosDynNode_IS_FRAME(node)) {
      Py_INCREF(ns);
      KosDynNode_NS(node) = ns;
    }
  }
}


/**
   Deep-clone a chain suffix from top down to (but not including) stop,
   top down in one pass, recording what the pass meets in shape. See
   dynchain.h. On failure, frees the partial clone. A node is copied
   by kos_dyn_apply_copy for an attach and by kos_dyn_capture for a
   template.

   For an attach, each node is completed while the pass holds it. The
   frames are met topmost first, so each takes its depth from the
   count met so far. A frame's back link is the next frame below it,
   and a segment's back the slot of the next segment below it, so the
   frame or segment met last waits open for the next one, and the
   lowest stays open for the seam. Split points wait for their
   registers the same way: each frame, block or namespace met is the
   one live at every split point recorded since the last such. A run
   of nodes with no namespace waits for the next namespace met.

   For a template, handled is the handler-visible state above the node
   the pass is at: each region handling an exception takes it into its
   copy and gives it what the region displaced (kos_dyn_capture).
*/
KosDynNode *kos_dyn_clone_segment(
    KosDynNode *top,
    KosDynNode *stop,
    int fresh_ids,
    int for_attach,
    unsigned top_depth,
    KosExcState *handled,
    KosCloneShape *shape) {

  KosDynNode *prev = NULL;
  /* the topmost clone with no skip-bit clone below it yet: it and the
     clones under it, down to prev, wait for one */
  KosDynNode *run = NULL;
  size_t cap = 0;
  size_t open_frame = 0;
  size_t open_block = 0;
  size_t open_ns = 0;

  memset(shape, 0, sizeof(*shape));

  for (KosDynNode *node = top; node && node != stop;
       node = KosDynNode_PARENT(node)) {
    /* a template's node is copied by apply for an attach; a live node
       is copied by capture for a template */
    KosDynNode *cloned = for_attach
        ? kos_dyn_apply_copy(node) : kos_dyn_capture(node, handled);

    if (! cloned) {
      SAYF("[xfer] clone_segment failed node=%p kind=%u",
           (void *) node, (unsigned) KosDynNode_KIND(node));
      goto fail;
    }
    /* a new instance: the clone base took the source's id */
    if (fresh_ids)
      KosDynNode_NODE_ID(cloned) = 0;
    if (prev) {
      KosDynNode_PARENT(prev) = cloned;
      kos_dynnode_note_parent(prev);
    } else {
      shape->top.top = cloned;
    }

    /* a clone is made with no skip link, and one that never meets a
       skip-bit clone below it keeps none: the attach repairs those */
    if (KosDynNode_CAPS(cloned) & KOS_DYN_CAP_SKIP) {
      for (KosDynNode *n = run; n && n != cloned; n = KosDynNode_PARENT(n))
        KosDynNode_SKIP(n) = cloned;
      run = cloned;
      shape->tail = cloned;
    } else if (! run) {
      run = cloned;
    }

    if (for_attach && kos_dyn_copy_splits(cloned)
        && kos_clone_add_piece(shape, &cap, cloned, prev) < 0)
      goto fail;

    if (KosDynNode_IS_FRAME(cloned)) {
      if (for_attach) {
        KosDynFrame_DEPTH(cloned) = (uint16_t) (top_depth - shape->frames);
        if (shape->open_frame)
          KosDynFrame_BACK_FRAME(shape->open_frame) = cloned;
        shape->open_frame = cloned;
        for (; open_frame < shape->piece_count; open_frame++)
          shape->pieces[open_frame].regs.frame = cloned;
      }
      if (! shape->top.frame)
        shape->top.frame = cloned;
      shape->frames++;
    }

    if (KosDynNode_STACK(cloned)) {
      KosSegment **slot = &KosDynNode_STACK(cloned);

      if (for_attach) {
        if (shape->open_segment)
          KosSegment_BACK(shape->open_segment) = slot;
        shape->open_segment = *slot;
        for (; open_block < shape->piece_count; open_block++)
          shape->pieces[open_block].regs.block = slot;
      }
      if (! shape->top.block)
        shape->top.block = slot;
    }

    if (KosDynNode_NS(cloned)) {
      PyObject *ns = KosDynNode_NS(cloned);

      if (shape->ns_open) {
        kos_clone_fill_ns(shape->ns_open, cloned, ns);
        shape->ns_open = NULL;
      }
      for (; open_ns < shape->piece_count; open_ns++)
        shape->pieces[open_ns].regs.ns = ns;
      if (! shape->top.ns)
        shape->top.ns = ns;
    } else if (for_attach && ! shape->ns_open) {
      shape->ns_open = cloned;
    }

    prev = cloned;
  }

  if (prev) {
    KosDynNode_PARENT(prev) = stop;
    kos_dynnode_note_parent(prev);
  }
  shape->bottom = prev;

  /* the clones still waiting reach below the clone: the attach repairs
     them, from the lowest skip-bit clone or from the top */
  if (! shape->tail)
    shape->tail = shape->top.top;

  /* met innermost first; attached outermost first */
  for (size_t i = 0; i < shape->piece_count / 2; i++) {
    KosXferPiece swap = shape->pieces[i];

    shape->pieces[i] = shape->pieces[shape->piece_count - 1 - i];
    shape->pieces[shape->piece_count - 1 - i] = swap;
  }
  return shape->top.top;

fail:
  kos_dynchain_free(shape->top.top, NULL);
  PyMem_Free(shape->pieces);
  memset(shape, 0, sizeof(*shape));
  return NULL;
}


/**
   A register field the copy left open takes the live value.
*/
static void kos_live_regs_settle(
    KosLiveRegs *regs,
    KosDynNode *frame,
    KosSegment **block,
    PyObject *ns) {

  if (! regs->frame)
    regs->frame = frame;
  if (! regs->block)
    regs->block = block;
  if (! regs->ns)
    regs->ns = ns;
}


/**
   Complete a copy from the facts below it. See dynchain.h.
*/
void kos_dyn_settle_clone(KosContext *ctx, KosCloneShape *shape) {

  KosDynNode *frame = (KosDynNode *) KosContext_FRAME(ctx);
  KosSegment **block = KosContext_BLOCK(ctx);
  PyObject *ns = KosContext_NAMESPACE(ctx);

  if (shape->open_frame)
    KosDynFrame_BACK_FRAME(shape->open_frame) = frame;
  if (shape->open_segment)
    KosSegment_BACK(shape->open_segment) = block;
  /* the run reaches the copy's bottom, whose parent is not set yet */
  if (shape->ns_open && ns)
    kos_clone_fill_ns(shape->ns_open, NULL, ns);
  shape->ns_open = NULL;

  kos_live_regs_settle(&shape->top, frame, block, ns);
  for (size_t i = 0; i < shape->piece_count; i++)
    kos_live_regs_settle(&shape->pieces[i].regs, frame, block, ns);
}


/* === live register retarget === */


/**
   Write frame, operand-segment slot, and namespace onto the context's
   live registers.

   Call only from kos_dyn_resync_after_push, kos_dyn_resync_after_pop, or
   kos_dyn_resync_chain after dyn_top is already correct. When the
   frame pointer changes and flush is non-zero, flushes live pc and acting_pc
   onto the outgoing frame before loading code and PCs from the new frame.
   Pass flush=0 when the outgoing frame is about to be freed (return path) so
   the write is skipped. When only block or namespace change, updates those
   slots without clobbering live PCs.
*/
static void kos_dyn_resync_apply(
    KosContext *ctx,
    KosDynFrame *ft,
    KosSegment **bl,
    PyObject *ns,
    int flush) {

  if (! ctx)
    return;

  KosDynFrame *const ef = KosContext_FRAME(ctx);
  if (ef != ft) {
    if (ef && flush)
      KosContext_FlushLiveRegsToFrame(ctx);
    if (ft) {
      KosContext_LoadFrame(ctx, ft, bl, ns);
    } else {
      KosContext_FRAME(ctx) = NULL;
      KosContext_BLOCK(ctx) = bl;
      KosContext_NAMESPACE(ctx) = ns;
      ctx->pc = NULL;
      ctx->acting_pc = NULL;
    }
    return;
  }

  KosContext_BLOCK(ctx) = bl;
  KosContext_NAMESPACE(ctx) = ns;
}


/**
   Find innermost frame, stack slot, and namespace along the chain from start.

   Walks parent links from start toward older nodes. Stops when all three
   pointers are resolved or the chain ends. Any output pointer may be NULL to
   skip that result. Used by kos_dyn_resync_after_pop when a popped node
   owned one or more live slots, and by the same walk logic as rebuild.
*/
static void kos_dyn_resync_from(
    KosDynNode *start,
    KosDynFrame **ft_out,
    KosSegment ***bl_out,
    PyObject **ns_out) {

  KosDynFrame *ft = NULL;
  KosSegment **bl = NULL;
  PyObject *ns = NULL;
  KosDynNode *node;

  if (ft_out)
    *ft_out = NULL;
  if (bl_out)
    *bl_out = NULL;
  if (ns_out)
    *ns_out = NULL;

  for (node = start; node; node = KosDynNode_PARENT(node)) {
    if (! bl && KosDynNode_STACK(node))
      bl = &KosDynNode_STACK(node);

    /* under the owned fill, any carried ns is the live value */
    if (! ns && KosDynNode_NS(node))
      ns = KosDynNode_NS(node);

    if (! ft && KosDynNode_IS_FRAME(node))
      ft = (KosDynFrame *) node;

    if (ft && bl && ns)
      break;
  }

  if (ft_out)
    *ft_out = ft;
  if (bl_out)
    *bl_out = bl;
  if (ns_out)
    *ns_out = ns;
}


/**
   O(1) live-field update after a single-node push onto dyn_top.

   Call from kos_dyn_push immediately after new_node is
   KosContext_DYN_TOP(ctx).
   Frame nodes replace frame, code, block, and namespace; other nodes update
   only the slots they carry. Passes flush=1 to kos_dyn_resync_apply so the
   outgoing frame's PCs are saved before the new frame is loaded. Do not use
   after splices, gen install, or
   xfer INSTALL/PUSH; use kos_dyn_resync_chain instead.
*/
static void kos_dyn_resync_after_push(
    KosContext *ctx,
    KosDynNode *new_node) {

  KosDynFrame *ft = NULL;
  KosSegment **bl = NULL;
  PyObject *ns = NULL;

  KOS_TRACE_EVAL_SYNC_BEGIN();

  if (! ctx || ! new_node)
    goto done;

  if (KosDynNode_IS_FRAME(new_node)) {
    ft = (KosDynFrame *) new_node;
    bl = &KosDynNode_STACK(new_node);
    ns = KosDynNode_NS(new_node);
    /* install-time back link for uninstall restoration */
    KosDynFrame_BACK_FRAME(new_node) =
        (KosDynNode *) KosContext_FRAME(ctx);
  } else {
    ft = KosContext_FRAME(ctx);
    /* the fill ran at push, so the node's ns is the live value; NULL
       only in the placeholder-frame window, where the mirror stands */
    ns = KosDynNode_NS(new_node)
        ? KosDynNode_NS(new_node)
        : KosContext_NAMESPACE(ctx);
    if (KosDynNode_STACK(new_node))
      bl = &KosDynNode_STACK(new_node);
    else
      bl = KosContext_BLOCK(ctx);
  }

  /* Install-time back link: the pushed node's segment remembers the
     owning slot it displaced, for uninstall restoration and parent
     delivery. Inheriting nodes (bl == live slot) link nothing. */
  if (bl != KosContext_BLOCK(ctx) && *bl)
    kos_dyn_stamp_installed_segment(*bl, KosContext_BLOCK(ctx));

  kos_dyn_resync_apply(ctx, ft, bl, ns, 1);

#if KOS_DEBUG_PATCH_DYN_CACHES
  {
    KosDynFrame *ft_dbg = KosContext_FRAME(ctx);
    KosSegment **bl_dbg = KosContext_BLOCK(ctx);
    PyObject *ns_dbg = KosContext_NAMESPACE(ctx);

    kos_dyn_resync_chain(ctx);
    if (ft_dbg != KosContext_FRAME(ctx)
        || bl_dbg != KosContext_BLOCK(ctx)
        || ns_dbg != KosContext_NAMESPACE(ctx)) {
      PyErr_SetString(PyExc_SystemError,
                      "kos_dyn_resync_after_push: live drift vs rebuild");
    }
  }
#endif

done:
  KOS_TRACE_EVAL_SYNC_END(KOS_TEVS_retarget_after_push);
}


/**
   Live-field update after dyn_top changes to new_top and removed is unlinked.

   Call from kos_dyn_commit_dyn_top only. Caller must pass the previous
   dyn_top as removed and the new head as new_top. Passes flush=0 to
   kos_dyn_resync_apply — the outgoing frame's PCs were already saved when it was
   pushed, and on the return path the frame is about to be freed. When new_top
   does not equal parent(removed) (splice/gen replace), delegates to
   kos_dyn_resync_chain. For a normal single-head pop, updates only
   the live slots the removed node owned; returns
   without work when the pop did not own frame, block, or namespace on ctx.
*/
static void kos_dyn_resync_after_pop(
    KosContext *ctx,
    KosDynNode *removed,
    KosDynNode *new_top) {

  int need_frame = 0;
  int need_block = 0;
  int walk_ns = 0;
  PyObject *ns_new;

  if (! ctx)
    return;

  if (! removed || new_top != KosDynNode_PARENT(removed)) {
    kos_dyn_resync_chain(ctx);
    return;
  }

  if (KosContext_FRAME(ctx) == (KosDynFrame *) removed)
    need_frame = 1;

  if (KosDynNode_STACK(removed)
      && KosContext_BLOCK(ctx) == &KosDynNode_STACK(removed))
    need_block = 1;

  /* Namespace reconcile: under the owned fill the revealed node
     carries the live namespace, so the answer is read from the
     survivor -- never from the dying node. A node that reached the
     chain without passing through push (a splice) may carry none;
     fall back to the introduces-walk for that case. */
  ns_new = KosContext_NAMESPACE(ctx);
  {
    PyObject *ns_top = new_top ? KosDynNode_NS(new_top) : NULL;
    if (ns_top) {
      KOS_DYN_DEBUG_CHECK_WALK(new_top, NULL, 0, NULL, 0, ns_top, 1);
      ns_new = ns_top;
    } else if (KosDynNode_NS(removed)
               && KosContext_NAMESPACE(ctx) == KosDynNode_NS(removed)) {
      /* unfilled survivor and the dying node carried the live ns:
         recompute by walk */
      walk_ns = 1;
    }
  }

  if (! need_frame && ! need_block && ! walk_ns) {
    if (ns_new != KosContext_NAMESPACE(ctx))
      kos_dyn_resync_apply(ctx, KosContext_FRAME(ctx), KosContext_BLOCK(ctx),
                         ns_new, 0);
    return;
  }

  /* Block-only restore: the removed owner's segment remembers the
     slot it displaced at install (still alive here -- uninstall frees
     the node only after this retarget completes); a survivor that
     owns a stack supplies the same answer when the cache is missing.
     When frame or ns also changed, the last case below answers. */
  if (need_block && ! need_frame && ! walk_ns) {
    KosSegment **slot = KosSegment_BACK(KosDynNode_STACK(removed));
    if (! slot && new_top && KosDynNode_STACK(new_top))
      slot = &KosDynNode_STACK(new_top);
    if (slot) {
      KOS_DYN_DEBUG_CHECK_WALK(new_top, NULL, 0, slot, 1, NULL, 0);
      kos_dyn_resync_apply(ctx, KosContext_FRAME(ctx), slot, ns_new, 0);
      return;
    }
  }

  /* Frame pop: every fact is cache-available -- the back frame
     recorded at install, the frame segment's displaced owning slot,
     and the reconciled ns from the survivor. A namespace walk, or a
     missing link, falls through to the last case. */
  if (need_frame && ! walk_ns
      && KosDynFrame_BACK_FRAME(removed)
      && (! need_block
          || (KosDynNode_STACK(removed)
              && KosSegment_BACK(KosDynNode_STACK(removed))))) {
    KosDynFrame *cached_ft = (KosDynFrame *) KosDynFrame_BACK_FRAME(removed);
    KosSegment **cached_bl = need_block
        ? KosSegment_BACK(KosDynNode_STACK(removed))
        : KosContext_BLOCK(ctx);
    KOS_DYN_DEBUG_CHECK_WALK(new_top, cached_ft, 1, cached_bl, need_block,
                             ns_new, 1);
    kos_dyn_resync_apply(ctx, cached_ft, cached_bl, ns_new, 0);
    return;
  }

  /* The cache model is authoritative for frame and block: a missing
     link puts NULL in the live register and fails fast nearby. The one
     question it cannot answer is the namespace when the survivor
     carries no namespace and the dying node held the live one; native
     frames carry an owned reference to the empty namespace
     (kos_dyn_push_frame_native), so this arises only when the surviving
     extent has no namespace anywhere -- a native frame at the root of
     an adapter whose slot was NULL. That namespace is recomputed by
     walk; applying ns_new there would republish the dying frame's
     namespace, which the pop is about to release. */
  if (walk_ns) {
    KOS_TRACE_EVENTS_INC(KOS_TE_RETARGET_WALK_FALLBACK);
    ns_new = NULL;
    kos_dyn_resync_from(new_top, NULL, NULL, &ns_new);
  }
  kos_dyn_resync_apply(
      ctx,
      need_frame
          ? (KosDynFrame *) KosDynFrame_BACK_FRAME(removed)
          : KosContext_FRAME(ctx),
      (need_block && KosDynNode_STACK(removed))
          ? KosSegment_BACK(KosDynNode_STACK(removed))
          : KosContext_BLOCK(ctx),
      ns_new,
      0);
}


/**
   Restamp the unstamped top region of the chain after a splice.
   Spliced spans arrive with NULL unwind caches: clones are born
   clear, detaches clear, and direct links never stamp. (A
   continuation's copy is the exception: its clone stamps it as it
   goes, and the attach stamps its bottom from the seam.) Chain
   mutations are top-regional (installs, attaches, and thaws happen at
   or near dyn_top), so unstamped nodes form a contiguous prefix;
   measure it, then stamp it rootward-first in chunks -- segment
   backs, frame back links, and ns fills -- so the pop-side caches are
   complete for every resident node. Each chunk is collected by a walk
   from dyn_top into a fixed buffer and stamped from the facts live at
   its own base; the first chunk's base is the stamped node that ended
   the prefix, every later chunk's base is the top of the chunk just
   stamped. No allocation, so there is no failure path: a prefix
   longer than the buffer costs one extra walk per chunk. Stamps never
   overwrite: a non-NULL cache is valid by the detach hygiene
   invariant.

   Known, accepted waste: the scan keys on positive stamp evidence,
   and two node classes never provide any -- bookmarks (no
   restampable caches at all) and the bottom of the chain, whose
   caches are legitimately NULL (the root frame displaced no frame;
   nothing encloses the root owner's segment). Such nodes are
   re-collected and idempotently re-stamped on every rebuild whose
   scan reaches them -- most visibly when the root frame itself is
   dyn_top. Bounded to a few loads per rebuild and measured invisible
   on the rebuild-heavy benchmarks; an exactness flag would cost more
   in detach-path hygiene than it saves.
*/
#define KOS_RESTAMP_FIXED 64


/**
   True when node ends an unstamped prefix: at least one cache set and
   none missing. Absence of evidence is not stamped-ness -- a bookmark
   carries no restampable caches at all (its ns fill is stamped like
   any other node's and a GEN's is cleared at the freeze, so it proves
   nothing about the nodes below it), and the caches at the bottom of
   the chain are legitimately NULL. A partially stamped node (e.g. a
   frame whose back link survived while its restored segment's did
   not) still needs collecting.
*/
static inline int kos_dyn_node_fully_stamped(KosDynNode *node) {

  int seg_set = KosDynNode_STACK(node)
      && KosSegment_BACK(KosDynNode_STACK(node)) != NULL;
  int seg_missing = KosDynNode_STACK(node)
      && KosSegment_BACK(KosDynNode_STACK(node)) == NULL;
  int bf_set = KosDynNode_IS_FRAME(node)
      && KosDynFrame_BACK_FRAME(node) != NULL;
  int bf_missing = KosDynNode_IS_FRAME(node)
      && KosDynFrame_BACK_FRAME(node) == NULL;

  return (seg_set || bf_set) && ! seg_missing && ! bf_missing;
}


static void kos_dyn_restamp_spliced_prefix(KosContext *ctx) {

  KosDynNode *chunk[KOS_RESTAMP_FIXED];
  KosDynNode *top = KosContext_DYN_TOP(ctx);
  KosDynNode *node;
  size_t total = 0;
  size_t remaining;

  /* Measure the prefix: every node above the first completely stamped
     one. */
  for (node = top; node && ! kos_dyn_node_fully_stamped(node);
       node = KosDynNode_PARENT(node))
    total++;

  /* Stamp it bottom chunk first. The chunk at prefix positions
     [remaining - len, remaining) is collected by walking down from
     dyn_top; the node below it is its base, which is stamped by the
     time the chunk is reached. */
  remaining = total;
  while (remaining) {
    size_t len = remaining < KOS_RESTAMP_FIXED
        ? remaining : KOS_RESTAMP_FIXED;
    size_t skip = remaining - len;
    size_t i;
    KosDynFrame *rft = NULL;
    KosSegment **rbl = NULL;
    PyObject *rns = NULL;

    node = top;
    for (i = 0; i < skip; i++)
      node = KosDynNode_PARENT(node);
    for (i = 0; i < len; i++) {
      chunk[i] = node;
      node = KosDynNode_PARENT(node);
    }

    /* facts live at the base of the chunk */
    kos_dyn_resync_from(node, &rft, &rbl, &rns);
    kos_dyn_stamp_span(chunk, len, rft, rbl, rns);
    remaining -= len;
  }
}


/**
   Stamp the collected nodes span[0..len), span[0] nearest dyn_top,
   rootward-first from the facts live at their base, threading the
   running facts upward: a frame's back link, a segment's displaced
   owning slot, and a non-frame node's namespace fill. Stamps never
   overwrite.
*/
static void kos_dyn_stamp_span(
    KosDynNode **span,
    size_t len,
    KosDynFrame *rft,
    KosSegment **rbl,
    PyObject *rns) {

  for (size_t i = len; i--; ) {
    KosDynNode *n = span[i];

    if (! KosDynNode_NS(n)) {
      /* fill non-frames only; a frame's NULL ns is the placeholder
         window and stays NULL until its real namespace is bound */
      if (rns && ! KosDynNode_IS_FRAME(n)) {
        Py_INCREF(rns);
        KosDynNode_NS(n) = rns;
      }
    } else {
      rns = KosDynNode_NS(n);
    }

    if (KosDynNode_IS_FRAME(n)) {
      if (! KosDynFrame_BACK_FRAME(n))
        KosDynFrame_BACK_FRAME(n) = (KosDynNode *) rft;
      rft = (KosDynFrame *) n;
    }

    if (KosDynNode_STACK(n)) {
      if (! KosSegment_BACK(KosDynNode_STACK(n)))
        KosSegment_BACK(KosDynNode_STACK(n)) = rbl;
      rbl = &KosDynNode_STACK(n);
    }
  }
}


/**
   Full chain walk: recompute live frame, block, and namespace on ctx from dyn_top.

   Use when incremental push or pop retarget does not apply:
   kos_dyn_gen_install, koskari_eval entry, tail koscall frame
   replacement, opcode paths that assign a segment after push, or any
   time dyn_top was published without new_top == parent(removed). A
   transfer attaching a continuation's copy does not need it: the clone
   recorded the registers each piece leaves live, and the attach loads
   them (kos_live_regs_apply). Walks from
   ctx->dyn_top toward parents, then kos_dyn_resync_apply.
   Prefer kos_dyn_resync_after_push or kos_dyn_resync_after_pop inside
   kos_dyn_push and kos_dyn_commit_dyn_top when the edit is a single-head push
   or parent pop.
*/
void kos_dyn_resync_chain(KosContext *ctx) {

  KOS_TRACE_EVENTS_INC(KOS_TE_LIVE_REBUILD);

  KosDynFrame *ft = NULL;
  KosSegment **bl = NULL;
  PyObject *ns = NULL;
  KosDynNode *node;

  KOS_TRACE_EVAL_SYNC_BEGIN();

  if (! ctx)
    goto done;

  node = KosContext_DYN_TOP(ctx);
  while (node) {
    if (! bl && KosDynNode_STACK(node))
      bl = &KosDynNode_STACK(node);

    /* under the owned fill, any carried ns is the live value */
    if (! ns && KosDynNode_NS(node))
      ns = KosDynNode_NS(node);

    if (! ft && KosDynNode_IS_FRAME(node)) {
      ft = (KosDynFrame *) node;
      SAYF("[gen] rebuild_live_from_chain dyn_top=%p -> frame_top=%p (%s)\n",
           (void *) KosContext_DYN_TOP(ctx), (void *) node,
           kos_dynnode_kind_name(KosDynNode_KIND(node)));
    }

    if (ft && bl && ns)
      break;

    node = KosDynNode_PARENT(node);
  }

  if (! ft)
    SAYF("[gen] rebuild_live_from_chain dyn_top=%p -> frame_top=NULL (no frame)\n",
         (void *) KosContext_DYN_TOP(ctx));

  kos_dyn_resync_apply(ctx, ft, bl, ns, 1);

  kos_dyn_restamp_spliced_prefix(ctx);

done:
  KOS_TRACE_EVAL_SYNC_END(KOS_TEVS_rebuild_live_from_chain);
}


/**
   Link node as DYN_TOP and retarget live fields. A kind with enter-time
   work (PARAM, WITH, WIND) runs it explicitly around the push; the push
   itself only links.

   kos_dyn_resync_after_push updates ctx; the frame-crossing flush runs in
   kos_dyn_resync_apply when the pushed node is a frame.
*/
int kos_dyn_push(KosContext *ctx, KosDynNode *node) {
  // CONTEXT: dirty, touches context directly
  if (! node)
    return -1;

  kos_dyn_prepare_push(ctx, node);

  KosContext_DYN_TOP(ctx) = node;
  kos_dyn_resync_after_push(ctx, node);
  return 0;
}


/**
   Flush live PCs, set dyn_top to new_top, retarget live fields on ctx.

   Central commit for pops and any dyn_top publish that is not a push. Captures
   the old dyn_top as removed and calls kos_dyn_resync_after_pop. Use for
   kos_dyn_uninstall_handler, fast kos_dyn_pop_* paths, gen install, and
   manual splices.
   Do not use for kos_dyn_push; use kos_dyn_resync_after_push via push instead.
*/
void kos_dyn_commit_dyn_top(KosContext *ctx, KosDynNode *new_top) {

  KosDynNode *removed;

  removed = KosContext_DYN_TOP(ctx);
  KosContext_DYN_TOP(ctx) = new_top;
  kos_dyn_resync_after_pop(ctx, removed, new_top);
}


/**
   kos_dyn_unlink_top with a slot for a detached RETURN obligation: the
   hook passes one, so a return stored on the node it settled resumes
   through the caller; every other caller passes NULL and a RETURN
   under KOS_XFER_EVENT_NONE is a fault.
*/
static KosOpResult kos_dyn_unlink_top_take(
    KosContext *ctx,
    KosXferEvent ev,
    int allow_barrier,
    KosObligation *out_return) {

  KosDynNode *node = KosContext_DYN_TOP(ctx);
  KosDynNode *parent;
  KosObligation ob;
  KosAfterFree after = { NULL, NULL };

  /* detached state, acted on once the node is gone */
  PyObject *deliver = NULL;   /* a stored VALUE: a body value */

  ob.kind = KOS_OB_NONE;

  if (! node) {
    PyErr_SetString(PyExc_RuntimeError, "cannot pop from empty dynamic chain");
    return EVAL_RAISE();
  }
  if (! allow_barrier && KosDynNode_HAS_CAP(node, KOS_DYN_CAP_BARRIER)) {
    PyErr_SetString(PyExc_RuntimeError, "cannot unwind past barrier node");
    return EVAL_RAISE();
  }

  if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_LEAVES)) {
    KosObligation *slot;

    if (ev == KOS_XFER_EVENT_TRANSFER
        && ! KosDynNode_HAS_CAP(node, KOS_DYN_CAP_WINDS)) {
      /* a transfer does not run a local extent: a call in flight is
         discharged, and nothing else of it runs */
      kos_dyn_extent_abort(node);
    } else {
      KosOpResult r = kos_dyn_extent_leave(ctx, node);
      if (r.kind != KOS_RES_NORMAL)
        return r;
    }

    /* the extent is left: what it stored is taken off the node */
    slot = kos_dyn_node_ob(node);
    ob = *slot;
    slot->kind = KOS_OB_NONE;
  } else {
    KosOpResult r = kos_dyn_uninstall_handler(ctx, node, &after);
    if (r.kind != KOS_RES_NORMAL)
      return r;
  }

  parent = KosDynNode_PARENT(node);
  if (after.fn) {
    /* The work after the free runs Python, and so may the free: the
       exception in flight, if any, is held across the commit and the
       free, and is pending again when fn runs. */
    PyObject *typ = NULL, *val = NULL, *tb = NULL;

    PyErr_Fetch(&typ, &val, &tb);
    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT(node) = NULL;
    kos_dynnode_free(node);
    PyErr_Restore(typ, val, tb);
    after.fn(after.arg);
    Py_DECREF(after.arg);
  } else {
    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT(node) = NULL;
    kos_dynnode_free(node);
  }

  /* Step 5: act on the obligation by kind and event. */
  switch (ob.kind) {
    case KOS_OB_EXCEPTION:
      if (ev == KOS_XFER_EVENT_NONE || ev == KOS_XFER_EVENT_RAISE) {
        /* the leave that ran under this exception is done, or died:
           propagation continues, chained under whatever superseded it */
        return kos_dyn_ob_resume_exception(&ob);
      }
      kos_dyn_ob_clear(&ob);
      return EVAL_NORMAL();

    case KOS_OB_RETURN:
      if (ev != KOS_XFER_EVENT_NONE) {
        /* a raise or a transfer crossed the return: it is void */
        kos_dyn_ob_clear(&ob);
        return EVAL_NORMAL();
      }
      if (! out_return) {
        kos_dyn_ob_clear(&ob);
        PyErr_SetString(PyExc_SystemError,
                        "a stored return was unlinked with no one to"
                        " resume it");
        return EVAL_RAISE();
      }
      *out_return = ob;
      return EVAL_NORMAL();

    case KOS_OB_VALUE:
      deliver = ob.u.value;
      break;

    case KOS_OB_SWALLOWED:
      /* __exit__ consumed the raise: None stands in for the body value
         at the with's resume pc, whatever event brought the raise */
      if (KosContext_StackPushRef(ctx, Py_None) < 0)
        return EVAL_RAISE();
      return EVAL_NORMAL();

    default:
      break;
  }

  if (deliver) {
    if (ev != KOS_XFER_EVENT_NONE) {
      /* a return, raise, or transfer crossed the extent: the body
         value is not the value of anything */
      Py_DECREF(deliver);
      return EVAL_NORMAL();
    }
    if (KosContext_StackPushRef(ctx, deliver) < 0) {
      Py_DECREF(deliver);
      return EVAL_RAISE();
    }
    Py_DECREF(deliver);
  }
  return EVAL_NORMAL();
}


KosOpResult kos_dyn_unlink_top(
    KosContext *ctx,
    KosXferEvent ev,
    int allow_barrier) {

  return kos_dyn_unlink_top_take(ctx, ev, allow_barrier, NULL);
}


/* === Generic dispatch: switch-based per-kind handlers === */


/**
   Run the pop handler for a node being popped off the chain.  Types with
   no pop action return EVAL_NORMAL() immediately via the default case.
   A kind whose work must wait until the node is freed puts it in after
   (zeroed by the caller; NULL for a caller that never pops such a
   kind).

   A GEN is a generator's span boundary. A flattened one, with the
   consumer below it, is left with its generator finished once the GEN
   is gone; the root of a generator's own context is the driver
   boundary, which no transfer leaves.

   :return: EVAL_NORMAL on success, EVAL_RAISE on error,
     EVAL_AWAIT or EVAL_REPROLOGUE when async started
*/
static KosOpResult kos_dyn_uninstall_handler(
    KosContext *ctx,
    KosDynNode *node,
    KosAfterFree *after) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_GEN:
      if (! KosDynNode_PARENT(node)) {
        PyErr_SetString(PyExc_SystemError,
                        "transfer would leave a generator context");
        return EVAL_RAISE();
      }
      if (after) {
        after->fn = kos_dyngen_finish_owner;
        after->arg = Py_NewRef(KosDynGen_OWNER(node));
      }
      return EVAL_NORMAL();
    case KOS_DYN_PARAM:
      kos_dyn_param_unwind(ctx, (KosDynParam *) node);
      return EVAL_NORMAL();
    case KOS_DYN_FOREACH:
      kos_dyn_foreach_unwind(ctx, (KosDynForeach *) node);
      return EVAL_NORMAL();
    case KOS_DYN_TRY:
    case KOS_DYN_FINALLY:
      kos_dyn_region_leave_exc(node);
      return EVAL_NORMAL();
    default:
      return EVAL_NORMAL();
  }
}


/* === Keeping a node for a continuation === */


/**
   What a kept node's leaving does outside itself, by kind, run while
   it is still dyn_top: a PARAM puts the outer cells back, a FOREACH
   finishes the request of a step in flight, and a TRY or FINALLY that
   is handling an exception freezes as it does with a generator's
   span, taking its own exception off the thread into itself and
   giving back the one it displaced. A copy of the region is handling
   that exception again once it is attached (kos_dyn_apply). A GEN
   never comes here: the seek for the shift's prompt denied it.
   Callers: kos_dyn_unlink_top_keep.
*/
static void kos_dyn_keep_leave(KosContext *ctx, KosDynNode *node) {

  if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_EFFECT))
    kos_dyn_effect_out(ctx, node);
  else if (KosDynNode_KIND(node) == KOS_DYN_FOREACH)
    kos_dyn_foreach_keep(ctx, (KosDynForeach *) node);
}


/**
   What a node kept for a continuation gives up once it is off the
   chain, by kind: what its clone would not have carried. A goal's wait
   on the node ended with its leave. A frame gives up a holder's
   cache slot and the links below it; a node that introduces a
   namespace has it revealed, as the clone that shares it would.
   Callers: kos_dyn_unlink_top_keep, kos_dyn_keep_top.

   :return: 0, or -1 with the error set when a frame's resume could not
       be captured; the node is the caller's either way
*/
KOS_OP_INLINE int kos_dyn_keep_node(KosDynNode *node) {

  KosDynNode_FLAGS(node) &= ~KOS_DYNF_GOAL_WAIT;

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return kos_dynframe_keep((KosDynFrame *) node);
    case KOS_DYN_NS:
    case KOS_DYN_COLLECT:
      KosNamespace_TrackChain(KosDynNode_NS(node));
      return 0;
    default:
      return 0;
  }
}


/**
   Unlink dyn_top and hand it to the caller. See dynchain.h. A node
   with a thunk of its own (KOS_DYN_CAP_WINDS) runs it and stays on
   the chain until it is done; a local one (a plain with) discharges a
   call in flight; either way what it stored for its completion is
   detached and, once the node is off the chain, discarded, as a
   transfer discards it. Any other kind does what its leaving does
   outside itself. Then the parent becomes dyn_top and the node is the
   caller's, also when the keep fails and the answer is EVAL_RAISE.
*/
KosOpResult kos_dyn_unlink_top_keep(KosContext *ctx, KosDynNode **out_kept) {

  KosDynNode *node = KosContext_DYN_TOP(ctx);
  KosObligation ob;
  int kept;

  ob.kind = KOS_OB_NONE;

  if (! node) {
    PyErr_SetString(PyExc_RuntimeError, "cannot pop from empty dynamic chain");
    return EVAL_RAISE();
  }

  if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_LEAVES)) {
    if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_WINDS)) {
      KosOpResult r = kos_dyn_extent_leave(ctx, node);
      if (r.kind != KOS_RES_NORMAL)
        return r;
    } else {
      kos_dyn_extent_abort(node);
    }
    {
      KosObligation *slot = kos_dyn_node_ob(node);

      ob = *slot;
      slot->kind = KOS_OB_NONE;
    }
  } else {
    kos_dyn_keep_leave(ctx, node);
  }

  kos_dyn_commit_dyn_top(ctx, KosDynNode_PARENT(node));
  KosDynNode_PARENT(node) = NULL;
  kept = kos_dyn_keep_node(node);
  *out_kept = node;
  kos_dyn_ob_clear(&ob);
  return kept < 0 ? EVAL_RAISE() : EVAL_NORMAL();
}


int kos_dyn_node_capturable(KosDynNode *node) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return kos_dynframe_capturable((KosDynFrame *) node);
    case KOS_DYN_WIND:
      return kos_dynwind_capturable((KosDynWind *) node);
    case KOS_DYN_WITH:
      return kos_dyn_with_capturable((KosDynWith *) node);
    default:
      return 0;
  }
}


/**
   Whether a live node is still in the phase its template clone
   recorded at capture. Identity says the two are one region; phase
   says the region is still where the capture left it. A TRY running
   its handler, a FINALLY handling a raise, a WIND inside a thunk, a
   loop whose else clause has started, a for-each with a step in flight
   (the iteration cap), or a WITH past its body is not the state the
   continuation describes, so an invoke leaves it and attaches the
   template's copy instead. Kinds with no phase match on identity.
   Callers: the seam search (seam_pair_matches), and its reference
   under KOS_DEBUG_PATCH_DYN_CACHES.
*/
int kos_dyn_node_same_phase(KosDynNode *live, KosDynNode *tmpl) {

  if (KosDynNode_CAPS(live) != KosDynNode_CAPS(tmpl))
    return 0;

  switch (KosDynNode_KIND(live)) {
    case KOS_DYN_TRY:
      return KosDynTry_ENABLED(live) == KosDynTry_ENABLED(tmpl)
          && (KosDynTry_EXC(live)->state != KOS_EXC_NONE)
             == (KosDynTry_EXC(tmpl)->state != KOS_EXC_NONE);

    case KOS_DYN_FINALLY:
      return KosDynFinally_ENABLED(live) == KosDynFinally_ENABLED(tmpl)
          && KosDynFinally_HANDLING_RAISE(live)
             == KosDynFinally_HANDLING_RAISE(tmpl)
          && KosDynFinally_HANDLING_CONTROL(live)
             == KosDynFinally_HANDLING_CONTROL(tmpl)
          && (KosDynFinally_EXC(live)->state != KOS_EXC_NONE)
             == (KosDynFinally_EXC(tmpl)->state != KOS_EXC_NONE);

    case KOS_DYN_WIND:
      /* a template WIND is always idle (its clone resets the phase, to
         be entered by the ENTERING replay); the live one matches only
         while its body runs */
      /* one that never ran a before segment matches no template, as
         it did while entering that way left it in no phase of its own */
      return KosDynWind_ENTERED(live)
          && KosDynWind_PHASE(live) == KOS_EXTENT_IDLE
          && KosDynWind_BEFORE(live);

    case KOS_DYN_WITH:
      /* likewise always idle as a template; the live one matches while
         its body runs: entered, and no enter or exit in flight or
         awaited */
      return KosDynWith_ENTERED(live)
          && KosDynWith_PHASE(live) == KOS_EXTENT_IDLE
          && KosDynWith_OB(live)->kind == KOS_OB_NONE;

    default:
      /* a loop region's enabled state is a capability, compared above */
      return 1;
  }
}


/**
   Offer a control transit to dyn_top without unlinking: PASS, CONSUMED,
   or ERROR. Central dispatch for exception, return, break and
   continue semantics (TRY/FINALLY except/finally PCs, GEN node).
   Callers: the raise walk (kos_dyn_unwind_raise), and kos_dyn_walk for
   a walk that offers its event.
   An abort's seek for its prompt does not come here (kos_prompt_seek).

   TRY: CONSUMED when RAISE, enabled, PyErr set, and extent has except_pc.
   FINALLY: CONSUMED when RAISE, RETURN, BREAK or CONTINUE and finally
   enabled. A transfer never comes here and never runs a finally body:
   its LEAVING unlinks the region.
*/
KosHandleResult kos_dyn_handle(KosContext *ctx, KosDynNode *node,
                               KosXferEvent event) {

  KOS_TRACE_EVENTS_INC(KOS_TE_DYN_HANDLE_ENTER);

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_TRY:
      if (event == KOS_XFER_EVENT_RAISE) {
        /* Node-authoritative: a live (enabled) TRY consumes; its
           handler pc was fixed from the extent table at push time. */
        int en = KosDynTry_ENABLED((KosDynTry *) node);
        int py = PyErr_Occurred() ? 1 : 0;
        KosDynFrame *frame = KosContext_FRAME(ctx);
        if (! en || ! py || ! frame) {
          SAYF("[xfer] kos_dyn_handle TRY RAISE skip enabled=%d pyerr=%d frame=%p\n",
               en, py, (void *) frame);
          return KOS_HANDLE_PASS;
        }
        return KOS_HANDLE_CONSUMED;
      }
      return KOS_HANDLE_PASS;
    case KOS_DYN_FINALLY:
      /* Every control transit out of the body runs the finally block:
         a raise, a return, and a loop's break or continue alike. */
      if (KosDynFinally_ENABLED((KosDynFinally *) node)
          && (event == KOS_XFER_EVENT_RAISE
              || event == KOS_XFER_EVENT_RETURN
              || event == KOS_XFER_EVENT_BREAK
              || event == KOS_XFER_EVENT_CONTINUE))
        return KOS_HANDLE_CONSUMED;
      return KOS_HANDLE_PASS;
    case KOS_DYN_GEN:
      if (event == KOS_XFER_EVENT_RETURN
          || event == KOS_XFER_EVENT_RAISE)
        return KOS_HANDLE_CONSUMED;
      return KOS_HANDLE_PASS;
    default:
      return KOS_HANDLE_PASS;
  }
}


/**
   Handler PC for a TRY or FINALLY region, merged with extent table lookup on
   the current frame. Callers: kos_dyn_unwind_raise when routing RAISE
   into except/finally.
*/
KosOp *kos_dynnode_raise_handler_pc_for_try_finally(
    KosContext *ctx,
    KosDynNode *region) {

  /* Node-authoritative: the handler pc was fixed from the extent table
     at push time; no runtime extent lookup. */
  (void) ctx;
  if (KosDynNode_IS_TRY(region))
    return KosDynTry_HANDLER_PC((KosDynTry *) region);
  return KosDynFinally_HANDLER_PC((KosDynFinally *) region);
}


/**
   The resume instruction for nodes that may swallow exceptions (WITH).
   Used when a pop cleared PyErr and execution should continue at a
   catch label.
*/
KosOp *kos_dynnode_catch_resume_pc(KosDynNode *node) {

  if (! node || ! KosDynNode_HAS_CAP(node, KOS_DYN_CAP_CATCH))
    return NULL;
  if (KosDynNode_IS_WITH(node))
    return KosDynWith_RESUME_PC((KosDynWith *) node);
  return NULL;
}


#include "dynchain/dyn_walk.c"


/**
   The copy of a live node for a continuation's template, by kind: the
   kind's clone, but for a frame, whose resume may be captured, and a
   TRY or FINALLY, whose copy holds a handled exception at rest with
   handled (see kos_dyn_capture). Returns NULL on error or if the node
   kind does not support it.
*/
static KosDynNode *kos_dyn_capture_dispatch(
    KosDynNode *node,
    KosExcState *handled) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return (KosDynNode *) kos_dynframe_capture((KosDynFrame *) node);
    case KOS_DYN_PROMPT:
      return (KosDynNode *) kos_dynprompt_clone((KosDynPrompt *) node);
    case KOS_DYN_WIND:
      return (KosDynNode *) kos_dynwind_clone((KosDynWind *) node);
    case KOS_DYN_TRY:
      return (KosDynNode *) kos_dyntry_capture((KosDynTry *) node, handled);
    case KOS_DYN_FINALLY:
      return (KosDynNode *) kos_dynfinally_capture(
          (KosDynFinally *) node, handled);
    case KOS_DYN_LOOP:
      return (KosDynNode *) kos_dynloop_clone((KosDynLoop *) node);
    case KOS_DYN_FOREACH:
      return (KosDynNode *) kos_dynforeach_clone((KosDynForeach *) node);
    case KOS_DYN_NS:
      return (KosDynNode *) kos_dynns_clone((KosDynNs *) node);
    case KOS_DYN_CC:
      return (KosDynNode *) kos_dyncc_clone((KosDynCC *) node);
    case KOS_DYN_PARAM:
      return (KosDynNode *) kos_dynparam_clone((KosDynParam *) node);
    case KOS_DYN_WITH:
      return (KosDynNode *) kos_dyn_with_clone((KosDynWith *) node);

    case KOS_DYN_GEN:
      return (KosDynNode *) kos_dyngen_clone((KosDynGen *) node);
    case KOS_DYN_COLLECT:
      return (KosDynNode *) kos_dyncollect_clone((KosDynCollect *) node);
    default:
      PyErr_Format(PyExc_RuntimeError,
                   "kos_dyn_capture: unknown node kind %u",
                   (unsigned) KosDynNode_KIND(node));
      return NULL;
  }
}


/**
   The copy of a template's node that an application attaches, by
   kind: the kind's clone. Returns NULL on error or if the node kind
   does not support it.
*/
static KosDynNode *kos_dyn_apply_copy_dispatch(KosDynNode *node) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return (KosDynNode *) kos_dynframe_clone((KosDynFrame *) node);
    case KOS_DYN_PROMPT:
      return (KosDynNode *) kos_dynprompt_clone((KosDynPrompt *) node);
    case KOS_DYN_WIND:
      return (KosDynNode *) kos_dynwind_clone((KosDynWind *) node);
    case KOS_DYN_TRY:
      return (KosDynNode *) kos_dyntry_clone((KosDynTry *) node);
    case KOS_DYN_FINALLY:
      return (KosDynNode *) kos_dynfinally_clone((KosDynFinally *) node);
    case KOS_DYN_LOOP:
      return (KosDynNode *) kos_dynloop_clone((KosDynLoop *) node);
    case KOS_DYN_FOREACH:
      return (KosDynNode *) kos_dynforeach_clone((KosDynForeach *) node);
    case KOS_DYN_NS:
      return (KosDynNode *) kos_dynns_clone((KosDynNs *) node);
    case KOS_DYN_CC:
      return (KosDynNode *) kos_dyncc_clone((KosDynCC *) node);
    case KOS_DYN_PARAM:
      return (KosDynNode *) kos_dynparam_clone((KosDynParam *) node);
    case KOS_DYN_WITH:
      return (KosDynNode *) kos_dyn_with_clone((KosDynWith *) node);

    case KOS_DYN_GEN:
      return (KosDynNode *) kos_dyngen_clone((KosDynGen *) node);
    case KOS_DYN_COLLECT:
      return (KosDynNode *) kos_dyncollect_clone((KosDynCollect *) node);
    default:
      PyErr_Format(PyExc_RuntimeError,
                   "kos_dyn_apply_copy: unknown node kind %u",
                   (unsigned) KosDynNode_KIND(node));
      return NULL;
  }
}


/**
   What every kind's copy takes from its source once the kind has made
   it, for a capture and for an apply's copy alike: the namespace fill
   and the operand segment. Frees the copy and returns NULL when the
   segment cannot be copied.
*/
static KosDynNode *kos_dyn_copy_fill(KosDynNode *cloned, KosDynNode *node) {

  if (! cloned)
    return NULL;

  /* Filled namespaces are copied generically: a per-kind clone that
     attached no ns of its own (every non-introducing kind) carries
     the same live-ns fill its source held. Introducing kinds handle
     their own (frame goes through KosNamespace_Reveal). */
  if (! KosDynNode_NS(cloned) && KosDynNode_NS(node))
    KosDynNode_NS(cloned) = KosNamespace_Reveal(KosDynNode_NS(node));

  /* Segment copy is centralized here for copies built through either
     dispatch; a frame's copy takes its own segment so a direct caller
     of kos_dynframe_clone stays faithful too. */
  if (kos_dyn_clone_copy_segment(cloned, node) < 0) {
    kos_dynnode_free(cloned);
    return NULL;
  }

  return cloned;
}


KosDynNode *kos_dyn_capture(KosDynNode *node, KosExcState *handled) {

  if (! node)
    return NULL;

  return kos_dyn_copy_fill(kos_dyn_capture_dispatch(node, handled), node);
}


KosDynNode *kos_dyn_apply_copy(KosDynNode *node) {

  if (! node)
    return NULL;

  return kos_dyn_copy_fill(kos_dyn_apply_copy_dispatch(node), node);
}


int kos_dyn_apply(KosContext *ctx, KosDynNode *node) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return kos_dynframe_apply(ctx, (KosDynFrame *) node);
    case KOS_DYN_TRY:
      kos_dyntry_apply(ctx, (KosDynTry *) node);
      return 0;
    case KOS_DYN_FINALLY:
      kos_dynfinally_apply(ctx, (KosDynFinally *) node);
      return 0;
    case KOS_DYN_GEN:
      return kos_dyngen_apply(ctx, (KosDynGen *) node);
    default:
      /* a copy of any other kind is whole as it was cloned */
      return 0;
  }
}


void kos_dyn_piece_linked(
    KosContext *ctx,
    KosDynNode *node,
    KosDynNode *bottom) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_GEN:
      kos_dyngen_piece_linked(ctx, (KosDynGen *) node, bottom);
      break;
    default:
      /* a node of any other kind keeps nothing of what is linked
         onto it */
      break;
  }
}


/* === CC lookup === */


/**
   Innermost CC node from dyn_top. Callers: kos_capture_cc.
*/
KosDynCC *kos_dyn_find_cc(KosContext *ctx) {
  KosDynNode *node = KosContext_DYN_TOP(ctx);

  while (node) {
    if (KosDynNode_IS_CC(node))
      return (KosDynCC *) node;
    node = KosDynNode_PARENT(node);
  }

  return NULL;
}


/* === Continuation capture and free === */


/**
   Allocate and initialize a continuation. Takes ownership of captured_chain.
   token_ref is INCREF'd. Returns NULL on alloc failure (PyErr_NoMemory set);
   caller must free captured_chain on failure.
*/
#define CONT_MAX_FREE KOS_FREELIST_CAP(64)  /* cached KosContinuation cap; tunable */

static size_t cont_freecount = 0;
static KosContinuation *cont_freelist = NULL;


/**
   Allocate or reuse a KosContinuation struct and wire captured chain, resume
   pc, delimited bit, token ref. Callers: kos_shift_capture,
   kos_capture_cc.
*/
static KosContinuation *kos_continuation_create(
    KosDynNode *captured_chain,
    KosOp *resume_pc,
    int delimited,
    PyObject *token_ref) {

  KosContinuation *k = cont_freelist;
  if (k) {
    cont_freelist = (KosContinuation *) KosContinuation_CAPTURED_CHAIN(k);
    cont_freecount--;
    KOS_TRACE_FL_ALLOC("continuation", 1);
    memset(k, 0, sizeof(KosContinuation));
  } else {
    KOS_TRACE_FL_ALLOC("continuation", 0);
    k = PyMem_Malloc(sizeof(KosContinuation));
    if (! k) {
      PyErr_NoMemory();
      return NULL;
    }
    memset(k, 0, sizeof(KosContinuation));
  }

  KosContinuation_CAPTURED_CHAIN(k) = captured_chain;
  KosContinuation_RESUME_PC(k) = resume_pc;
  KosContinuation_DELIMITED(k) = delimited ? 1 : 0;
  KosContinuation_TOKEN_REF(k) = token_ref;
  if (KosContinuation_TOKEN_REF(k))
    Py_INCREF(KosContinuation_TOKEN_REF(k));

  return k;
}


/**
   Clone segment_top..stop and wire KosContinuation. Caller
   supplies whether the capture is delimited (a shift) or not (call/cc),
   the sought prompt tag (NULL for the default tag and for call/cc) and
   no_frame_err text.
*/
static KosContinuation *kos_continuation_capture_segment(
    KosContext *ctx,
    KosDynNode *segment_top,
    KosDynNode *stop,
    KosOp *resume_pc,
    int delimited,
    PyObject *tag,
    const char *no_frame_err) {

  KosCloneShape shape;
  KosExcState handled;
  KosDynNode *captured_chain;
  KosContinuation *k;
  PyObject *token;

  /* What the handlers above segment_top show: nothing above it handles
     an exception, so this is the handled exception of the region
     innermost on the chain, which the pass gives to that region's copy
     and replaces with the one below (kos_exc_slot_capture). */
  KosExc_Init(&handled);
  if (kos_exc_on_thread(ctx))
    KosExc_Fetch(&handled);
  else
    KosExc_Copy(&handled, KosContext_EXC_INFO(ctx));

  /* a delimited template's nodes are new instances, and so is each
     copy attached from it; call/cc clones keep their source's id */
  captured_chain = kos_dyn_clone_segment(segment_top, stop, delimited, 0, 0,
                                         &handled, &shape);
  KosExc_Clear(&handled);
  if (! captured_chain && segment_top != stop) {
    /* a clone that refused names the boundary; the construct and the
       prompt are known here */
    kos_capture_note(tag, delimited ? "shift" : "call/cc");
    return NULL;
  }
  /* the template owns no part of the live chain below it */
  if (captured_chain)
    KosDynNode_PARENT(shape.bottom) = NULL;

  if (! shape.top.frame) {
    if (captured_chain)
      kos_dynchain_free(captured_chain, NULL);
    PyErr_SetString(PyExc_RuntimeError, no_frame_err);
    return NULL;
  }

  token = (PyObject *) KosContext_EnsureToken(ctx);
  if (! token) {
    if (captured_chain)
      kos_dynchain_free(captured_chain, NULL);
    return NULL;
  }
  k = kos_continuation_create(
      captured_chain,
      resume_pc,
      delimited,
      token);
  if (! k) {
    if (captured_chain)
      kos_dynchain_free(captured_chain, NULL);
    return NULL;
  }
  /* what an invoke's depth check needs, counted once here */
  KosContinuation_FRAMES(k) = shape.frames;
  return k;
}


/**
   The nearest prompt carrying tag, for an abort or the abort a shift
   makes. One walk from dyn_top, for the two caps that decide it: a
   generator's node denies (no abort crosses one), and a barrier, a
   PROMPT, is the match when its tag agrees, crossed when it does not,
   so the walk goes on to the parent. Every other node is crossed.
   Reachability is implied by the walk itself. Returns NULL with an
   exception set. With capturing set, for a shift, each node crossed
   before the prompt is also one the continuation will hold, and one
   that cannot be (kos_dyn_node_capturable) fails the seek: that walk
   visits every node. An abort asks nothing of the nodes it crosses,
   and both deciding caps are skip bits' company (a barrier and a
   generator's node each carry INTERCEPT), so its walk follows the
   skip links.
*/
static KosDynPrompt *kos_prompt_seek(
    KosContext *ctx,
    PyObject *tag,
    const char *operation,
    int capturing) {

  KosDynNode *node = capturing
      ? KosContext_DYN_TOP(ctx)
      : kos_dyn_skip_from(KosContext_DYN_TOP(ctx));

  while (node) {
    if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_BARRIER)) {
      if (KosDynPrompt_TAG((KosDynPrompt *) node) == tag)
        return (KosDynPrompt *) node;
    } else if (KosDynNode_IS_GEN(node)) {
      kos_raise_prompt_unreachable(
          NULL, "generator", "cannot abort across a %s boundary");
      kos_capture_note(tag, operation);
      return NULL;
    }

    if (! capturing) {
      node = KosDynNode_SKIP(node);
      continue;
    }

    /* a node the capture will keep: what its clone would refuse is
       refused here, while every node is still on the chain */
    if (kos_dyn_node_capturable(node) < 0) {
      kos_capture_note(tag, operation);
      return NULL;
    }
    node = KosDynNode_PARENT(node);
  }

  kos_raise_prompt_not_found(tag, operation);
  return NULL;
}


/**
   The prompt an abort goes to. See dynchain.h for the contract.
   Callers: opcode ABORT.
*/
KosDynPrompt *kos_abort_prompt(KosContext *ctx, PyObject *tag) {
  return kos_prompt_seek(ctx, tag, "abort", 0);
}


/**
   Delimited shift: locate the prompt, check that every node up to it
   can be captured, and build the KosContinuation the abort fills. See
   dynchain.h. Callers: opcode SHIFT.
*/
int kos_shift_capture(
    KosContext *ctx,
    PyObject *tag,
    KosContinuation **out_k,
    KosDynPrompt **out_prompt) {

  KosDynPrompt *prompt = kos_prompt_seek(ctx, tag, "shift", 1);
  KosDynNode *bottom;
  KosContinuation *k;
  PyObject *token;

  if (! prompt)
    return -1;

  /* The template is whole frames from the running one down through
     the prompt: the reset's body frame sits on the prompt, so the
     region's code, namespace, operands and mid-region pc all come
     with it, and the prompt's copy ends the copy of the body as the
     prompt ends the body. A prompt of another tag the shift crossed is
     region content and ends its own body's copy the same way.

     The nodes above the prompt are the ones the abort leaves, and it
     keeps them into the template as it goes; the prompt stays, for the
     handler to run above, so the template starts as its copy alone, a
     new instance as every template node is. The running frame stands
     after the SHIFT, the position its copy resumes from once its pc is
     in the frame, so no resume pc is recorded. */
  KosContext_FlushLiveRegsToFrame(ctx);

  /* a prompt holds no exception slot */
  bottom = kos_dyn_capture((KosDynNode *) prompt, NULL);
  if (! bottom)
    return -1;
  KosDynNode_NODE_ID(bottom) = 0;

  token = (PyObject *) KosContext_EnsureToken(ctx);
  k = token ? kos_continuation_create(bottom, NULL, 1, token) : NULL;
  if (! k) {
    kos_dynchain_free(bottom, NULL);
    return -1;
  }

  *out_k = k;
  *out_prompt = prompt;
  return 0;
}


/**
   Undelimited call/cc: clone the chain from the CC block's parent down
   to root into a multi-shot continuation. Callers: opcode CAPTURE_CC.
*/
int kos_capture_cc(KosContext *ctx, KosContinuation **out_k) {

  KosDynCC *cc = kos_dyn_find_cc(ctx);
  if (! cc) {
    PyErr_SetString(PyExc_RuntimeError, "CAPTURE_CC: no CC block on dynamic chain");
    return -1;
  }

  /* Capture from the CC block's parent down to root. On invoke we
   * install this segment and resume at resume_pc in its innermost frame. */
  KosDynNode *segment_top = KosDynNode_PARENT(cc);
  if (! segment_top) {
    PyErr_SetString(PyExc_RuntimeError, "CAPTURE_CC: CC block has no parent");
    return -1;
  }

  {
    KosContinuation *k = kos_continuation_capture_segment(
        ctx,
        segment_top,
        NULL,
        KosDynCC_RESUME_PC(cc),
        0,
        NULL,
        "CAPTURE_CC: no frame in captured segment");

    if (! k)
      return -1;
    *out_k = k;
  }
  return 0;
}


/**
   Return a KosContinuation struct to the freelist or free it.  Struct
   teardown only; callers must have released all owned resources.
*/
static void kos_continuation_release_struct(KosContinuation *k) {
  if (cont_freecount < CONT_MAX_FREE) {
    KOS_TRACE_FL_RETURN("continuation", 0);
    memset(k, 0, sizeof(KosContinuation));
    KosContinuation_CAPTURED_CHAIN(k) = (KosDynNode *) cont_freelist;
    cont_freelist = k;
    cont_freecount++;
  } else {
    KOS_TRACE_FL_RETURN("continuation", 1);
    PyMem_Free(k);
  }
}


/**
   Free continuation and captured chain. Callers: error paths, wrapper dealloc.
*/
void kos_continuation_free(KosContinuation *k) {

  KosDynNode *chain;

  if (! k)
    return;

  Py_XDECREF(KosContinuation_TOKEN_REF(k));
  KosContinuation_TOKEN_REF(k) = NULL;

  /* Detach first, free second: freeing a node runs Python, and the
     continuation's traverse reads captured_chain, so a collection
     from inside the free must find it empty. The wrappers unlink the
     struct before calling here; the order holds on its own too. */
  chain = KosContinuation_CAPTURED_CHAIN(k);
  KosContinuation_CAPTURED_CHAIN(k) = NULL;
  kos_dynchain_free(chain, NULL);

  kos_continuation_release_struct(k);
}


#include "dynchain/xfer_plan.c"


static int dynnode_to_dict_payload(KosDynNode *node, PyObject *data) {

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return dynnode_to_dict_frame(node, data);
    case KOS_DYN_PROMPT:
      return dynnode_to_dict_prompt(node, data);
    case KOS_DYN_WIND:
      return dynnode_to_dict_wind(node, data);
    case KOS_DYN_TRY:
      return dynnode_to_dict_try(node, data);
    case KOS_DYN_FINALLY:
      return dynnode_to_dict_finally(node, data);
    case KOS_DYN_LOOP:
      return dynnode_to_dict_loop(node, data);
    case KOS_DYN_FOREACH:
      return dynnode_to_dict_foreach(node, data);
    case KOS_DYN_NS:
      return dynnode_to_dict_ns(node, data);
    case KOS_DYN_COLLECT:
      return dynnode_to_dict_collect(node, data);
    case KOS_DYN_CC:
      return dynnode_to_dict_cc(node, data);
    case KOS_DYN_PARAM:
      return dynnode_to_dict_param(node, data);
    case KOS_DYN_WITH:
      return dynnode_to_dict_with(node, data);

    case KOS_DYN_GEN:
      return dynnode_to_dict_gen(node, data);
    default:
      PyErr_Format(PyExc_RuntimeError,
                   "unknown dynnode kind for snapshot: %u",
                   (unsigned) KosDynNode_KIND(node));
      return -1;
  }
}


static PyObject *dynnode_to_dict_generic(KosDynNode *node) {

  PyObject *out = PyDict_New();
  if (! out)
    return NULL;

  /* The snapshot hands the namespace to Python; reveal it. */
  PyObject *ns = kos_dynnode_introduces_ns(node) ? KosDynNode_NS(node) : NULL;
  if (ns)
    KosNamespace_TrackChain(ns);

  if (snapshot_set_uint(out, "node_id", kos_dynnode_id(node)) < 0
      || snapshot_set_item(out, "kind",
          PyUnicode_FromString(kos_dynnode_kind_name(KosDynNode_KIND(node)))) < 0
      || snapshot_set_obj(out, "namespace", ns) < 0) {
    Py_DECREF(out);
    return NULL;
  }

  if (KosDynNode_STACK(node)) {
    PyObject *stack = snapshot_stack_to_list(KosDynNode_STACK(node));
    if (! stack) {
      Py_DECREF(out);
      return NULL;
    }
    if (snapshot_set_item(out, "stack", stack) < 0) {
      Py_DECREF(out);
      return NULL;
    }
  } else if (snapshot_set_obj(out, "stack", NULL) < 0) {
    Py_DECREF(out);
    return NULL;
  }

  PyObject *data = PyDict_New();
  if (! data) {
    Py_DECREF(out);
    return NULL;
  }
  if (snapshot_set_item(out, "data", data) < 0) {
    Py_DECREF(out);
    return NULL;
  }

  if (dynnode_to_dict_payload(node, data) < 0) {
    Py_DECREF(out);
    return NULL;
  }

  return out;
}


PyObject *kos_dynchain_snapshot_to_list(KosDynNode *node) {

  PyObject *out = PyList_New(0);
  if (! out)
    return NULL;

  for (KosDynNode *walk = node; walk; walk = KosDynNode_PARENT(walk)) {
    PyObject *entry = dynnode_to_dict_generic(walk);
    if (! entry || PyList_Append(out, entry) < 0) {
      Py_XDECREF(entry);
      Py_DECREF(out);
      return NULL;
    }
    Py_DECREF(entry);
  }

  return out;
}


/* === GC traversal === */


/**
   GC traverse a single dynamic chain node.  Dispatches on node kind to
   per-kind helpers in dynchain/dyn_*.c.  Used by kos_dynchain_traverse and
   by continuation and transfer goal traversals.
*/
int kos_dynnode_traverse(KosDynNode *node, visitproc visit, void *arg) {
  if (! node)
    return 0;

  /* The base ns and stack fields are uniformly owned; visit them
     here, once, for every kind. Per-kind traversals cover only their
     payloads. A namespace that was never revealed is untracked, so its
     contents are reported through the node that introduced it, and
     only there: every other node holds that same namespace as its
     live-ns fill, and reporting it again would count each of its
     references once per holder. Its parent is either revealed or
     introduced by another node on the chain, which reports it. Only a
     KOS_DYN_CAP_OWNS_NS node introduces one: a code frame, a let, a
     collect. A native or code-less frame carries a fill of the live
     namespace like any other non-introducer, and a cached function
     frame keeps the cap with the namespace it still holds. */
  Py_VISIT(KosDynNode_NS(node));
  if (KosDynNode_HAS_CAP(node, KOS_DYN_CAP_OWNS_NS)) {
    int tr = KosNamespace_TraverseUntracked(KosDynNode_NS(node), visit, arg);
    if (tr != 0)
      return tr;
  }
  {
    int tr = KosStack_Traverse(KosDynNode_STACK(node), visit, arg);
    if (tr != 0)
      return tr;
  }

  switch (KosDynNode_KIND(node)) {
    case KOS_DYN_FRAME:
      return dynnode_traverse_frame(node, visit, arg);
    case KOS_DYN_NS:
      return dynnode_traverse_ns(node, visit, arg);
    case KOS_DYN_PROMPT:
      return dynnode_traverse_prompt(node, visit, arg);
    case KOS_DYN_CC:
      return dynnode_traverse_cc(node, visit, arg);
    case KOS_DYN_WIND:
      return dynnode_traverse_wind(node, visit, arg);

    case KOS_DYN_GEN:
      return dynnode_traverse_gen(node, visit, arg);
    case KOS_DYN_TRY:
      return dynnode_traverse_try(node, visit, arg);
    case KOS_DYN_FINALLY:
      return dynnode_traverse_finally(node, visit, arg);
    case KOS_DYN_LOOP:
      return dynnode_traverse_loop(node, visit, arg);
    case KOS_DYN_FOREACH:
      return dynnode_traverse_foreach(node, visit, arg);
    case KOS_DYN_PARAM:
      return dynnode_traverse_param(node, visit, arg);
    case KOS_DYN_WITH:
      return dynnode_traverse_with(node, visit, arg);
    case KOS_DYN_COLLECT:
      return dynnode_traverse_collect(node, visit, arg);
    default:
      PyErr_Format(PyExc_RuntimeError,
                   "kos_dynnode_traverse: unknown node kind %u",
                   (unsigned) KosDynNode_KIND(node));
      return -1;
  }
}


/**
   Visit every node from node down to stop (exclusive) with kos_dynnode_traverse.
   Callers: kos_continuation_traverse, GC of captured segments.
*/
int kos_dynchain_traverse(
    KosDynNode *node,
    const KosDynNode *stop,
    visitproc visit,
    void *arg) {

  while (node && node != stop) {
    int res = kos_dynnode_traverse(node, visit, arg);
    if (res)
      return res;
    node = KosDynNode_PARENT(node);
  }

  return 0;
}


/**
   GC: visit token ref and captured chain. Used by continuation wrapper type.
*/
int kos_continuation_traverse(
    KosContinuation *k,
    visitproc visit,
    void *arg) {

  if (! k)
    return 0;

  Py_VISIT(KosContinuation_TOKEN_REF(k));
  return kos_dynchain_traverse(KosContinuation_CAPTURED_CHAIN(k), NULL, visit, arg);
}


/* === Unit lifecycle === */


/**
   Module init: param sentinel singleton for parameterize unset markers.
*/
int koskari_dynchain_init(PyObject *mod) {
  (void) mod;

  Py_CLEAR(_param_sentinel_unset);
  _param_sentinel_unset = Py_BuildValue("(s)", "<param was unset>");
  if (! _param_sentinel_unset)
    return -1;
  return 0;
}


/**
   Interpreter shutdown: clear the param sentinel and drain the dyn_node
   and continuation freelists.
*/
int koskari_dynchain_clear(PyObject *mod) {
  (void) mod;

  Py_CLEAR(_param_sentinel_unset);

  while (dyn_major_freelist) {
    KosDynNode *next = KosDynNode_PARENT(dyn_major_freelist);
    PyMem_Free(dyn_major_freelist);
    dyn_major_freelist = next;
  }
  dyn_major_freecount = 0;

  while (dyn_minor_freelist) {
    KosDynNode *next = KosDynNode_PARENT(dyn_minor_freelist);
    PyMem_Free(dyn_minor_freelist);
    dyn_minor_freelist = next;
  }
  dyn_minor_freecount = 0;

  while (cont_freelist) {
    KosContinuation *next = (KosContinuation *) KosContinuation_CAPTURED_CHAIN(cont_freelist);
    PyMem_Free(cont_freelist);
    cont_freelist = next;
  }
  cont_freecount = 0;
  return 0;
}


// The end.
