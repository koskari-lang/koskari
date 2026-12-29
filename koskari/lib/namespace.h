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


#ifndef KOSKARI_NAMESPACE_H
#define KOSKARI_NAMESPACE_H


#include <Python.h>
#include "hints.h"
#include <stdint.h>


/* === NamespaceSpec === */


extern PyTypeObject KosNamespaceSpecType;


typedef struct KosNamespaceSpec {
  PyObject_HEAD

  PyObject *ns_name;
  PyObject *local_syms;
  PyObject *closure_syms;
  PyObject *global_syms;

  /* The names read from another module: a tuple of
     (sym, origin, name, written) entries, empty for most specs. The
     sym is the slot's name here, name is what the origin binds, and
     written says some code stores through the slot. origin is a weak
     reference to the ModuleNamespace; the origin of a spec no loader
     has resolved is the module's name, a str. */
  PyObject *extern_syms;

  /* Cached at construction time, shared across all calls via incref. */
  PyObject *fast_names;      // tuple of local+closure+global syms and
                             // extern syms, every name
  uint64_t fast_raw[2];      // initial raw-flag bits for slots 0-127: locals set
  uint64_t *fast_raw_more;   // bits for slots 128 and up, PyMem-owned, or NULL

  /* Where each closure sym lives in the namespace of the scope this
     spec's scope is written in: slot indices parallel to closure_syms,
     KOS_NS_NO_SLOT for a name that scope holds in no slot, PyMem-owned,
     or NULL when nothing was recorded. Filled when the Code holding
     the spec is built (KosNamespaceSpec_RecordClosureSlots), never
     given or stored. A record, checked at use: a namespace built from
     another spec is searched by name instead. */
  uint16_t *closure_slot;
} KosNamespaceSpec;


/* a closure sym with no recorded slot */
#define KOS_NS_NO_SLOT 0xFFFFu


PyObject *KosNamespaceSpec_New(
    PyObject *name,
    PyObject *local_syms,
    PyObject *closure_syms,
    PyObject *global_syms);


/**
   KosNamespaceSpec_New with the extern entries another spec holds.
   extern_syms is a spec's own KosNamespaceSpec_EXTERN_SYMS, taken as
   it is, or NULL for none. Callers: the formals' spec derivation.
*/
PyObject *KosNamespaceSpec_NewFull(
    PyObject *name,
    PyObject *local_syms,
    PyObject *closure_syms,
    PyObject *global_syms,
    PyObject *extern_syms);


/**
   Record where nspec's closure syms live in the namespace built from
   enclosing, the spec of the scope nspec's scope is written in. Both
   are exact NamespaceSpecs. A spec recorded against a second scope
   keeps only the slots the two agree on. Callers: the Code build, for
   each inline scope's spec it meets. Returns 0, or -1 with PyErr set.
*/
int KosNamespaceSpec_RecordClosureSlots(PyObject *nspec, PyObject *enclosing);


/**
   Give nspec the closure slots recorded on from, a spec with the same
   closure syms: the spec a function's formals derive from its code's.
   Callers: the formals' spec derivation. Returns 0, or -1 with PyErr
   set.
*/
int KosNamespaceSpec_CopyClosureSlots(PyObject *nspec, PyObject *from);


#define KosNamespaceSpec_NAME(nspec)            \
  (((KosNamespaceSpec *) nspec)->ns_name)

#define KosNamespaceSpec_LOCAL_SYMS(nspec)      \
  (((KosNamespaceSpec *) nspec)->local_syms)

#define KosNamespaceSpec_CLOSURE_SYMS(nspec)    \
  (((KosNamespaceSpec *) nspec)->closure_syms)

#define KosNamespaceSpec_GLOBAL_SYMS(nspec)     \
  (((KosNamespaceSpec *) nspec)->global_syms)

#define KosNamespaceSpec_EXTERN_SYMS(nspec)     \
  (((KosNamespaceSpec *) nspec)->extern_syms)

#define KosNamespaceSpec_CLOSURE_SLOT(nspec)    \
  (((KosNamespaceSpec *) nspec)->closure_slot)

#define KosNamespaceSpec_FAST_NAMES(nspec)      \
  (((KosNamespaceSpec *) nspec)->fast_names)

#define KosNamespaceSpec_FAST_RAW(nspec)        \
  (((KosNamespaceSpec *) nspec)->fast_raw)

#define KosNamespaceSpec_FAST_RAW_MORE(nspec)   \
  (((KosNamespaceSpec *) nspec)->fast_raw_more)

#define KosNamespaceSpec_CheckExact(obj)                \
  ((obj) && ((obj)->ob_type == &KosNamespaceSpecType))


/* === Namespace === */


extern PyTypeObject KosNamespaceType;
extern PyTypeObject KosModuleNamespaceType;
extern PyTypeObject KosCollectorNamespaceType;
extern PyTypeObject KosExpressionNamespaceType;


/* Fast slots a FAST-style operand can address: the immediates are 16
   bits. Storage itself is unbounded; the compiler keeps a name whose slot
   index would not fit as a VAR access. */
#define KosNamespace_FAST_SLOT_MAX  65536

/* Raw-flag bits held inline in the namespace and spec structs: two words
   cover slots 0-127. Slots past that use fast_raw_more, which a
   namespace keeps in its own allocation right after the slot array. */
#define KOS_NS_RAW_INLINE  128

/* Words of overflow raw-flag storage a namespace of count slots needs */
static inline size_t kos_ns_raw_more_words(size_t count) {
  return count > KOS_NS_RAW_INLINE
      ? (count - KOS_NS_RAW_INLINE + 63) / 64
      : 0;
}


/* Copy the raw-flag bits for count slots from one holder to another:
   the two inline words, then the overflow words when count needs them. */
static inline void kos_ns_copy_raw_bits(
    uint64_t *dst, uint64_t *dst_more,
    const uint64_t *src, const uint64_t *src_more,
    size_t count) {

  dst[0] = src[0];
  dst[1] = src[1];
  size_t words = kos_ns_raw_more_words(count);
  if (words)
    memcpy(dst_more, src_more, words * sizeof(uint64_t));
}

/* Minimum allocation size for freelisted KosNamespace objects.  All
   namespaces with fast_count <= this value share one pool.  Tune by
   reading KOS_TRACE_FREELIST alloc_misses at runtime. */
#ifndef KOS_NS_MIN_SLOTS
#define KOS_NS_MIN_SLOTS 32
#endif

/* Maximum depth of the KosNamespace freelist. */
#define KOS_NS_FREELIST_MAX KOS_FREELIST_CAP(256)


/**
   The fields every namespace kind shares, at one offset in every kind:
   past the head, which is a var-object head with the fast-slot fields
   on a function or collector namespace and a PyDictObject on a module
   namespace (a dict subclass, so Python's exec and eval accept it as
   globals). KosNamespace_CORE reaches it from any kind.
*/
typedef struct KosNamespaceCore {
  PyObject *name;       // PyUnicodeObject

  PyObject *parent;     // KosNamespace of any kind
  PyObject *binds;      // PyDictObject
  PyObject *template_ns; // the namespace this one was copied from, or NULL.
                         // When set, name and parent here and fast_names in
                         // the head are borrowed through it (it owns them for
                         // at least as long as this copy holds it); when NULL
                         // they are owned here.
  uint64_t fast_raw[2];  // raw-flag bits for slots 0-127; zero on a module
} KosNamespaceCore;


/* The head of a function or collector namespace: the var-object head
   and the fast-slot fields. */
typedef struct KosNamespaceHead {
  PyObject_VAR_HEAD

  uint32_t fast_count;     // number of fast slots, at most
                           // KosNamespace_FAST_SLOT_MAX
  uint32_t fast_locals;    // the slots the scope declared itself: slots 0
                           // to fast_locals - 1; the closure, global and
                           // extern captures sharing the namespace follow
                           // them
  PyObject *fast_names;    // PyTupleObject of slot names, shared across copies
  uint64_t *fast_raw_more; // bits for slots 128 and up: &fast[fast_count],
                           // inside this allocation, or NULL when unneeded
} KosNamespaceHead;


/* Either head, padded to the larger, so the core sits at one offset in
   every kind. */
typedef union KosNamespaceHeadPad {
  KosNamespaceHead fast;
  PyDictObject dict;
} KosNamespaceHeadPad;


/* A function or collector namespace. */
typedef struct KosNamespace {
  union {
    KosNamespaceHead head;
    KosNamespaceHeadPad pad;
  } u;
  KosNamespaceCore core;
  PyObject *fast[0];       // slot values: raw value (if raw bit set) or KosRef
} KosNamespace;


/* The view through which the core is reached from any kind. */
typedef struct KosNamespaceAny {
  KosNamespaceHeadPad head;
  KosNamespaceCore core;
} KosNamespaceAny;


/* Built from the spec's local, closure and global lists alone: its
   extern entries get no slots. KosNamespace_FromSpec lays out a whole
   spec. */
PyObject *KosNamespace_New(
    PyObject *parent,
    PyObject *spec);


PyObject *KosNamespace_NewFull(
    PyObject *name,
    PyObject *parent,
    PyObject *local_syms,
    PyObject *closure_syms,
    PyObject *global_syms);


/**
   The empty namespace: no parent, no symbols, no bindings, so a store
   through it raises NameError, and Namespace.bind refuses it. The
   fill of every native frame, which introduces no scope of its own but
   must never leave the live namespace register NULL. One static
   instance, immortal and outside the collector like the nil
   singletons; a borrowed reference, which holders take and release
   like any other. Never NULL. The object itself is visible so the
   reveal predicate can compare against its address.
*/
extern KosNamespace kos_ns_empty_object;
PyObject *KosNamespace_Empty(void);


/**
   Build a namespace from the given NamespaceSpec and parent.
   Same as NSPEC.get_namespace(parent). New reference or NULL on error.
*/
PyObject *KosNamespace_FromSpec(PyObject *nspec, PyObject *parent);


/**
   Copy the top-level namespace only. Does not copy the parent chain.
   Returns a new namespace with the same shape and closure refs; local
   slots are left empty. New reference or NULL on error.
*/
PyObject *KosNamespace_Copy(PyObject *template_ns);


/**
   Looks up Ref matching key. A module namespace creates the binding
   on a miss and keeps it; this is a request for a Ref to hold.

   Borrowed reference, or NULL with error set
 */
PyObject *KosNamespace_ClaimRef(PyObject *ns, PyObject *key);


/**
   Looks up Ref matching key. Never creates a binding: a module
   namespace miss yields NULL even when a builtin of that name exists.

   Borrowed reference, or NULL. Does not set error if no match is found,
   but may set an error if some other failure occured in the lookup.
 */
PyObject *KosNamespace_BorrowRef(PyObject *ns, PyObject *key);


/**
   Looks up Ref matching key.

   Borrowed reference, Py_None, or NULL. Does not set error if no
   match is found, but may set an error if some other failure occurred
   in the lookup.

   The Py_None value is used as a sentinel to indicate that the
   namespace has the binding, but it is in fast raw mode. The
   binding's value will be lazily wrapped in a KosSymbolicRef instance
   if accessed via KosNamespace_BorrowRef, KosNamespace_ClaimRef, or
   KosNamespace_FastRef
 */
PyObject *KosNamespace_BorrowLooseRef(PyObject *ns, PyObject *key);


/**
   Tier 3 read: the value stored in this namespace's own binding for
   key. Never consults builtins and never creates a binding.

   New reference, or NULL with NameError set when key is unbound here
   or the binding is empty.
*/
PyObject *KosNamespace_Deref(PyObject *ns, PyObject *key);


/**
   Resolution: the value a symbol evaluated in this namespace sees.
   Tier 3 first; a module namespace miss falls through to its builtins
   (tier 1). Never creates a binding.

   New reference, or NULL with NameError set.
*/
PyObject *KosNamespace_Resolve(PyObject *ns, PyObject *key);


/**
   Looks up Ref matching key. If not found in ns, check the parent of
   ns, and so forth.

   If a match is discovered, a borrowed reference is stored in the found
   pointer. Otherwise it is left unchanged.

   returns -1 if an error occurs, 0 otherwise.
 */
int KosNamespace_FindRef(PyObject *ns, PyObject *key, PyObject **found);


/**
   Tier 2 test: is key bound in this namespace. An emptied Ref and a
   raw fast slot both count; builtins do not.

   1 if bound, 0 if not, -1 with an error set.
 */
int KosNamespace_IsBound(PyObject *ns, PyObject *key);


/**
   Tier 3 test: does this namespace's binding for key hold a value.
   Builtins do not count.

   1 if a value is held, 0 if not, -1 with an error set.
 */
int KosNamespace_HasValue(PyObject *ns, PyObject *key);


int KosNamespace_Store(PyObject *ns, PyObject *key, PyObject *val);


int KosNamespace_Clear(PyObject *ns, PyObject *key);


/**
   Binds a name to a reference in this namespace
 */
int KosNamespace_Bind(PyObject *ns, PyObject *key, PyObject *ref);


/**
   find the fast index of a reference based on its key.

   A negative result means there is no fast slot for key. That is not
   in itself a failure, so a caller that can meet a real error --
   a key that is not a str -- must test PyErr_Occurred and propagate.

   returns index, or -1 if there is no slot or the lookup failed
 */
int KosNamespace_FastIndex(PyObject *ns, PyObject *key);


/**
   borrowed reference to a KosRef instance at fast index

   returns NULL and sets err if index is out of bounds
 */
PyObject *KosNamespace_FastRef(PyObject *ns, size_t index);


/**
   new reference to the binding's value

   returns NULL and sets err if index is out of bounds, or if
   reference was empty
 */
PyObject *KosNamespace_FastDeref(PyObject *ns, size_t index);


/**
   stores value ad fast index

   returns 0 for success, or -1 and sets err if index is out of bounds
 */
int KosNamespace_FastStore(
    PyObject *ns,
    size_t index,
    PyObject *value);


/**
   clears a reference at fast index

   returns 0 for success, or -1 and sets err if index is out of bounds
 */
int KosNamespace_FastClear(PyObject *ns, size_t index);


/**
   Deref and clear a fast slot in one step. On raw slots the value
   pointer is stolen without an extra INCREF. Returns a new reference
   to the taken value, or NULL with err set if the slot is empty.
 */
PyObject *KosNamespace_FastTake(PyObject *ns, size_t index);


/**
   replaces reference at fast index with a new reference

   returns 0 for success, or -1 and sets err if index is out of bounds
 */
int KosNamespace_FastBind(
    PyObject *ns,
    size_t index,
    PyObject *ref);


/* The shared core, valid on every namespace kind. */
#define KosNamespace_CORE(ns)               \
  (&((KosNamespaceAny *) (ns))->core)

#define KosNamespace_NAME(ns)               \
  (KosNamespace_CORE(ns)->name)

#define KosNamespace_PARENT(ns)             \
  (KosNamespace_CORE(ns)->parent)

#define KosNamespace_BINDS(ns)               \
  (KosNamespace_CORE(ns)->binds)

#define KosNamespace_TEMPLATE(ns)            \
  (KosNamespace_CORE(ns)->template_ns)

#define KosNamespace_FAST_RAW(ns)               \
  (KosNamespace_CORE(ns)->fast_raw)

/* The fast-slot fields, valid on a function or collector namespace
   only: a module namespace has a dict where these live. Guard with
   KosNamespace_SupportsFast where a module namespace can arrive. */
#define KosNamespace_FAST_COUNT(ns)             \
  (((KosNamespace *) ns)->u.head.fast_count)

#define KosNamespace_FAST_LOCALS(ns)            \
  (((KosNamespace *) ns)->u.head.fast_locals)

#define KosNamespace_FAST_NAMES(ns)             \
  (((KosNamespace *) ns)->u.head.fast_names)

#define KosNamespace_FAST_RAW_MORE(ns)          \
  (((KosNamespace *) ns)->u.head.fast_raw_more)

#define KosNamespace_GET_FAST_VAL(ns, i)        \
  (((KosNamespace *) ns)->fast[(i)])

/* Every namespace kind: the function, collector and expression kinds
   derive from KosNamespaceType, the module kind derives from dict.

   The test is four type compares and no call to PyType_IsSubtype.
   The family is closed: all four types are static and none is
   BASETYPE, so no subclass of any of them can exist and an object is a
   namespace only when its type is one of the four. The test runs for
   every name a VAR opcode reads or stores, for every scope a let
   enters and for every function built, so it stays free of a call
   into libpython. The plain kind is tested first, as the most common.
   A new namespace type, or BASETYPE on one of these, must be added
   here. */
#define KosNamespace_Check(obj)                                 \
  ((obj) && ((obj)->ob_type == &KosNamespaceType               \
             || (obj)->ob_type == &KosModuleNamespaceType      \
             || (obj)->ob_type == &KosCollectorNamespaceType   \
             || (obj)->ob_type == &KosExpressionNamespaceType))

#define KosNamespace_CheckExact(obj)                    \
  ((obj) && ((obj)->ob_type == &KosNamespaceType))


/**
   Reveal a namespace to the cyclic collector: GC-track it and every
   untracked ancestor.

   Namespaces are GC-allocated but born untracked, keeping the call
   fast path invisible to the collector. Any operation that lets a
   namespace reference escape into storage (LOCALS, function creation
   capturing a parent, continuation capture, Python exposure) must
   reveal it first, since a stored reference is what makes a reference
   cycle through the namespace possible.

   Invariant: a tracked namespace's parent chain is tracked, so the
   walk stops at the first tracked ancestor. Idempotent; safe on NULL.
*/
void KosNamespace_TrackChain(PyObject *ns);


/**
   KosNamespace_TrackChain plus a new reference to ns, ready for
   storage. Safe on NULL (returns NULL).
*/
PyObject *KosNamespace_Reveal(PyObject *ns);


/**
   Has ns been revealed: is a reference to it already held somewhere a
   frame does not own? The reveal's record is the GC tracked bit, read
   from the object's GC head. A namespace outside the collector has no
   head to read, and the one such namespace, the static empty one, is
   held by every native and code-less frame at once, so it is never
   private and answers revealed; its address is the test, not the
   type's tp_is_gc. The frame cache asks this of a released frame's
   namespace before taking the frame. Never NULL.
*/
static inline int KosNamespace_IsRevealed(PyObject *ns) {
  return ns == (PyObject *) &kos_ns_empty_object || kos_gc_is_tracked(ns);
}


/**
   Attribute the references of an untracked namespace to the holder
   being traversed. A namespace is born untracked, so a frame or cached
   namespace that was never revealed is invisible to the collector: the
   holder that introduced it must report what it holds. One level only:
   the parent is either revealed, and the collector visits it on its
   own, or introduced by another holder, which reports it. Reporting a
   namespace from more than one holder counts its references once per
   holder and frees live objects. Returns the first non-zero visit
   result, else 0.
*/
int KosNamespace_TraverseUntracked(PyObject *ns, visitproc visit, void *arg);


/* === CollectorNamespace === */


extern PyTypeObject KosCollectorNamespaceType;


typedef struct KosCollectorNamespace {
  KosNamespace super;

} KosCollectorNamespace;


/**
  A KosCollectorNamespace acts just like a Namespace except that it
  will not give up its refs via KosNamespace_FindRef, preventing
  child namespaces from taking closures over its references. The most
  common use case is in the collection of members for a class
  definition, where we do not want the class members to have closures
  over each other, as that behavior conflicts heavily with the Python
  class model of members.
*/
PyObject *KosCollectorNamespace_New(
    PyObject *parent,
    PyObject *spec);


PyObject *KosCollectorNamespace_NewFull(
    PyObject *name,
    PyObject *parent,
    PyObject *local_syms,
    PyObject *closure_syms,
    PyObject *global_syms);


#define KosCollectorNamespace_Check(obj)                                \
  ((obj) && PyType_IsSubtype((obj)->ob_type, &KosCollectorNamespaceType))

#define KosCollectorNamespace_CheckExact(obj)                   \
  ((obj) && ((obj)->ob_type == &KosCollectorNamespaceType))

/* === ExpressionNamespace === */


extern PyTypeObject KosExpressionNamespaceType;


/**
   The namespace top-level code with extern entries runs in: a
   KosNamespace whose slots are the refs of those entries and nothing
   else, over the namespace the code was given, its parent. A name it
   holds no slot for is the parent's at every by-name entry point, so
   a declaration, a store or a lookup lands where it would without
   it, and through the mapping protocol it is the parent. Root code
   reaches it by name only; it takes no fast-slot row. From Python it
   is built by NamespaceSpec.get_expression_namespace, not by calling
   the type.
*/
PyObject *KosExpressionNamespace_New(PyObject *parent, PyObject *nspec);


#define KosExpressionNamespace_CheckExact(obj)                  \
  ((obj) && ((obj)->ob_type == &KosExpressionNamespaceType))


/**
   The namespace code running in ns sees as its own: the parent of an
   expression namespace, ns itself otherwise. Borrowed; safe on NULL.
*/
static inline PyObject *KosNamespace_Visible(PyObject *ns) {
  return KosExpressionNamespace_CheckExact(ns) ? KosNamespace_PARENT(ns) : ns;
}


#define KosNamespace_SupportsFast(ns)                                   \
  (KosNamespace_CheckExact(ns) || KosCollectorNamespace_CheckExact(ns))


/* === Raw-bit helpers (available to all includers) === */


/* The word holding slot idx's raw bit: inline for the first 128 slots,
   the trailing overflow area past that. */
static inline uint64_t *kos_ns_raw_word(PyObject *ns, size_t idx) {
  if (idx < KOS_NS_RAW_INLINE)
    return &KosNamespace_FAST_RAW(ns)[idx >> 6];
  return &KosNamespace_FAST_RAW_MORE(ns)[(idx - KOS_NS_RAW_INLINE) >> 6];
}


static inline int kos_ns_is_raw(PyObject *ns, size_t idx) {
  return (int) ((*kos_ns_raw_word(ns, idx) >> (idx & 63)) & 1ULL);
}


static inline void kos_ns_set_raw(PyObject *ns, size_t idx, int raw) {
  uint64_t *word = kos_ns_raw_word(ns, idx);
  uint64_t bit = 1ULL << (idx & 63);
  if (raw)
    *word |= bit;
  else
    *word &= ~bit;
}


/**
  Restore a call namespace to the state KosNamespace_Copy produced from
  its template: every local slot is emptied, then the template's raw
  words are copied back. The locals are the prefix 0..FAST_LOCALS-1,
  the only slots a template holds raw: the spec sets those bits and
  nothing writes a template's bits afterward. Emptying releases a raw
  local, and also a cell a closure promoted the slot to during the
  call, which the closure keeps alone; the word copy marks the slot
  raw again. Slots the template holds as refs (closure and global
  cells) are not visited. Used by the per-function frame cache when a
  frame is stored, and by the self-tail rebind.
*/
KOS_OP_INLINE void KosNamespace_ResetToTemplate(PyObject *ns) {

  PyObject *template_ns = KosNamespace_TEMPLATE(ns);
  size_t locals = KosNamespace_FAST_LOCALS(ns);

  for (size_t i = 0; i < locals; i++)
    Py_CLEAR(KosNamespace_GET_FAST_VAL(ns, i));

  kos_ns_copy_raw_bits(KosNamespace_FAST_RAW(ns),
                       KosNamespace_FAST_RAW_MORE(ns),
                       KosNamespace_FAST_RAW(template_ns),
                       KosNamespace_FAST_RAW_MORE(template_ns),
                       KosNamespace_FAST_COUNT(ns));
}


/* === Fast-slot inline helpers === */
/*
   The following inlines skip the type and bounds checks the public API
   performs. The caller must already hold a namespace that supports fast
   slots and a slot index known to be in range: the compiler establishes
   both for opcode rows and the elector bodies, the frame builder for
   formals binding, and the slot-map layout for its own namespace.
*/

#include "ref.h"
#include "hints.h"


/* Out-of-line cold path for kos_ns_fast_deref: raise NameError for an empty
   raw slot.  Always returns NULL.  Kept out of line so the error string and
   formatting do not bloat every FAST-family handler in the dispatch loop. */
PyObject *kos_ns_deref_empty_raw(PyObject *ns, size_t idx);


/* Out-of-line general deref of a ref slot, for kos_ns_fast_deref: a
   ref kind the inline arm does not read, or an empty one. An empty
   extern slot raises for its own name and module. New reference or
   NULL with the error set. */
PyObject *kos_ns_deref_slot_ref(PyObject *ns, size_t idx);


static inline PyObject *kos_ns_fast_deref(PyObject *ns, size_t idx) {
  PyObject *slot = KosNamespace_GET_FAST_VAL(ns, idx);
  if (kos_ns_is_raw(ns, idx)) {
    if (likely(slot != NULL)) {
      Py_INCREF(slot);
      return slot;
    }
    return kos_ns_deref_empty_raw(ns, idx);
  }
  /* The symbolic arm of KosRef_Deref, inline: a plain or constant ref
     holds its value in the one field, and a bound one is the common
     case for a closure slot. Everything else, an empty ref included,
     takes the out-of-line dispatch. */
  {
    PyTypeObject *tp = Py_TYPE(slot);
    if (likely(tp == &KosRefType || tp == &KosConstantRefType)) {
      PyObject *value = KosSymbolicRef_VALUE(slot);
      if (likely(value)) {
        Py_INCREF(value);
        return value;
      }
    }
  }
  return kos_ns_deref_slot_ref(ns, idx);
}


/**
   Borrowed peek at a fast slot: the bound value of a raw slot or of a
   plain or constant ref, or NULL when the slot would need the general
   deref (empty, or another ref kind). For a handler that can act on the
   value without running code that could rebind the slot.
*/
static inline PyObject *kos_ns_fast_peek(PyObject *ns, size_t idx) {
  PyObject *slot = KosNamespace_GET_FAST_VAL(ns, idx);
  if (kos_ns_is_raw(ns, idx))
    return slot;
  if (slot) {
    PyTypeObject *tp = Py_TYPE(slot);
    if (tp == &KosRefType || tp == &KosConstantRefType)
      return KosSymbolicRef_VALUE(slot);
  }
  return NULL;
}


/**
   kos_ns_fast_peek with the slot's raw bit returned as well, for a
   handler that goes on to store and wants the one read.
*/
static inline PyObject *kos_ns_fast_peek_raw(
    PyObject *ns, size_t idx, int *raw) {

  PyObject *slot = KosNamespace_GET_FAST_VAL(ns, idx);
  *raw = kos_ns_is_raw(ns, idx);
  if (*raw)
    return slot;
  if (slot) {
    PyTypeObject *tp = Py_TYPE(slot);
    if (tp == &KosRefType || tp == &KosConstantRefType)
      return KosSymbolicRef_VALUE(slot);
  }
  return NULL;
}


/**
   kos_ns_fast_peek with home set when the value's holder may be
   written in place: a raw slot, or a plain ref, which alone holds its
   value. A constant ref's value is read but never a home: its store
   refuses, and a result written into its value would bypass that.
*/
static inline PyObject *kos_ns_fast_peek_home(
    PyObject *ns, size_t idx, int *home) {

  PyObject *slot = KosNamespace_GET_FAST_VAL(ns, idx);
  *home = kos_ns_is_raw(ns, idx);
  if (*home)
    return slot;
  if (slot) {
    PyTypeObject *tp = Py_TYPE(slot);
    if (tp == &KosRefType) {
      *home = 1;
      return KosSymbolicRef_VALUE(slot);
    }
    if (tp == &KosConstantRefType)
      return KosSymbolicRef_VALUE(slot);
  }
  return NULL;
}


/* Bind var to the fast slot's value, borrowed on a peek hit. On a
   miss (an empty slot, or a ref kind the peek does not read) bind
   var_ref to the owned general deref, which raises NameError for an
   empty slot, and var to it; var_ref is NULL on the hit path and is
   what the handler releases.
   The borrow is safe while nothing that can run user code or a GC
   collection sees var; a handler that passes var on relies on the
   callee holding it before that point, as the item entry points in
   eval_item.c do. on_error runs with the error set. */
#define KOS_NS_FAST_BORROW(var, var_ref, ns, idx, on_error)             \
  do {                                                                  \
    (var_ref) = NULL;                                                   \
    (var) = kos_ns_fast_peek((ns), (size_t) (idx));                     \
    if (unlikely(! (var))) {                                            \
      (var_ref) = kos_ns_fast_deref((ns), (size_t) (idx));              \
      if (unlikely(! (var_ref))) {                                      \
        on_error;                                                       \
      }                                                                 \
      (var) = (var_ref);                                                \
    }                                                                   \
  } while (0)


/* Turn a borrowed operand into a held one: var_ref takes a reference
   to var when it does not own one yet. For a handler about to run
   code that can rebind the slot var was peeked from. */
#define KOS_NS_HOLD(var, var_ref)                                       \
  do {                                                                  \
    if (! (var_ref)) {                                                  \
      Py_INCREF(var);                                                   \
      (var_ref) = (var);                                                \
    }                                                                   \
  } while (0)


/* KOS_NS_FAST_BORROW for an operand fetched after another operand was
   borrowed. The general deref of a ref kind the peek does not read can
   run user code (an attribute or item ref getter, a dynamic ref), and
   that code can rebind the slot an earlier operand was peeked from.
   The hold statement runs before that deref and holds each earlier
   operand (KOS_NS_HOLD); the peek-hit path runs no code and holds
   nothing. */
#define KOS_NS_FAST_BORROW_HOLDING(var, var_ref, ns, idx, hold, on_error) \
  do {                                                                  \
    (var_ref) = NULL;                                                   \
    (var) = kos_ns_fast_peek((ns), (size_t) (idx));                     \
    if (unlikely(! (var))) {                                            \
      hold;                                                             \
      (var_ref) = kos_ns_fast_deref((ns), (size_t) (idx));              \
      if (unlikely(! (var_ref))) {                                      \
        on_error;                                                       \
      }                                                                 \
      (var) = (var_ref);                                                \
    }                                                                   \
  } while (0)


/* An owned fast-slot read fetched after other operands were borrowed:
   the peek-hit path takes its reference without running code; the
   general deref path runs the hold statement first, as
   KOS_NS_FAST_BORROW_HOLDING does. var is NULL with the error set on
   failure, after on_error. */
#define KOS_NS_FAST_DEREF_HOLDING(var, ns, idx, hold, on_error)         \
  do {                                                                  \
    (var) = kos_ns_fast_peek((ns), (size_t) (idx));                     \
    if (likely(var)) {                                                  \
      Py_INCREF(var);                                                   \
    } else {                                                            \
      hold;                                                             \
      (var) = kos_ns_fast_deref((ns), (size_t) (idx));                  \
      if (unlikely(! (var))) {                                          \
        on_error;                                                       \
      }                                                                 \
    }                                                                   \
  } while (0)


static inline int kos_ns_fast_store(PyObject *ns, size_t idx, PyObject *val) {
  if (kos_ns_is_raw(ns, idx)) {
    PyObject *old = KosNamespace_GET_FAST_VAL(ns, idx);
    Py_INCREF(val);
    KosNamespace_GET_FAST_VAL(ns, idx) = val;
    Py_XDECREF(old);
    return 0;
  } else {
    return KosRef_Store(KosNamespace_GET_FAST_VAL(ns, idx), val);
  }
}


/**
   Store an OWNED value into a fast slot, consuming the reference on
   every path: a raw slot takes it without a refcount round trip, a ref
   slot stores through the ref and releases it. The old value is
   released after the slot holds the new one.
*/
static inline int kos_ns_fast_store_steal(
    PyObject *ns,
    size_t idx,
    PyObject *val) {

  PyObject *slot = KosNamespace_GET_FAST_VAL(ns, idx);

  if (kos_ns_is_raw(ns, idx)) {
    KosNamespace_GET_FAST_VAL(ns, idx) = val;
    Py_XDECREF(slot);
    return 0;
  }

  /* a plain ref takes the reference as a raw slot does; the store
     arm of every other ref kind runs code and keeps its own */
  if (likely(Py_TYPE(slot) == &KosRefType)) {
    PyObject *old = KosSymbolicRef_VALUE(slot);
    KosSymbolicRef_VALUE(slot) = val;
    Py_XDECREF(old);
    return 0;
  }

  {
    int res = KosRef_Store(slot, val);
    Py_DECREF(val);
    return res;
  }
}


/* === ModuleNamespace === */


extern PyTypeObject KosModuleNamespaceType;


/**
   A module namespace is a dict subclass: the dict part is scratch that
   Python's raw dict API can write into and that the relaying slots
   never read; the module's bindings live in the core's binds dict.
   The core sits at the same offset as on the other kinds.

   Raw writes go into the scratch and stay there: exec's __builtins__
   insertion, STORE_GLOBAL from a global statement in exec'd code, and
   popitem. Mirrored dunders (mdl_ns_mirror) are written there on
   purpose. A purge is planned and not yet implemented: every relayed
   operation would start by testing dict.ma_used, one load, and when it
   is nonzero clear every scratch entry other than the mirrored dunders
   and __builtins__, which on 3.9 every frame takes its builtins from.
   A dict watcher cannot do this instead: it is told before the write
   and must not touch the dict.
*/
typedef struct KosModuleNamespace {
  KosNamespaceHeadPad head;  // .dict is the live PyDictObject
  KosNamespaceCore core;
  PyObject *builtins;      // PyDictObject: the module's builtin values
  PyObject *builtin_refs;  // PyDictObject: name -> Ref seeded with the
                           // builtin, handed to functions and ref()
                           // callers; apart from BINDS until the module
                           // binds the name itself
  PyObject *weakreflist;   // weak references; a gensym and an extern
                           // entry hold their origin module by one
} KosModuleNamespace;


PyObject *KosModuleNamespace_New(
    PyObject *name,
    PyObject *builtins);


/**
   The module namespace a weak reference stands for. New reference, or
   NULL with no exception set when weak is NULL or its referent is gone.
*/
PyObject *KosModuleNamespace_FromWeak(PyObject *weak);


#define KosModuleNamespace_BUILTINS(mdl)        \
  (((KosModuleNamespace *) mdl)->builtins)

#define KosModuleNamespace_BUILTIN_REFS(mdl)    \
  (((KosModuleNamespace *) mdl)->builtin_refs)

#define KosModuleNamespace_CheckExact(obj)     \
  ((obj) && ((obj)->ob_type == &KosModuleNamespaceType))


/* === Module === */


extern PyTypeObject KosModuleType;


/* A Module is a types.ModuleType whose dict slot holds its Koskari
   namespace: the module object carries no field of its own, and the
   namespace is read through PyModule_Type's dict offset. */


/**
  A Module is an object whose attributes are backed by lookups in a
  KosNamespace instance (including KosModuleNamespace)

  A Module has one additional attribute, __dict__, which is the
  underlying KosNamespace
 */
PyObject *KosModule_New(PyObject *namespace);


#define KosModule_NAMESPACE(mdl)                \
  (*(PyObject **) ((char *) (mdl) + PyModule_Type.tp_dictoffset))

#define KosModule_CheckExact(obj)     \
  ((obj) && ((obj)->ob_type == &KosModuleType))


/* === Unit lifecycle === */


int koskari_namespace_init(PyObject *mod);
int koskari_namespace_clear(PyObject *mod);


#endif


// The end.
