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
  koskari/lib/eval/eval_obj.c

  Object-operator opcode helpers, gathered out of eval.c: the parameterized
  arithmetic operand family (OBJECT_OPERAND), the in-place families
  (OBJECT_INPLACE and the FAST / VAR slot variants), and the comparison /
  predicate result helpers. Included into eval.c as a segment (see the eval/
  includes there); relies on eval.c's includes and is pulled in ahead of the
  opcode handlers that call these.

  :author: Christopher O'Brien <obriencj@preoccupied.net>
  :license: GNU General Public License v3
*/


/* Defined in eval.c: the frame-namespace deref/store helpers, shared with the
   VAR / CALL_VAR / IMPORT opcode families. Forward-declared here because this
   segment is included ahead of their definitions. */
static PyObject *frame_ns_deref(KosContext *ctx, PyObject *name);
static int frame_ns_store(KosContext *ctx, PyObject *name, PyObject *val);


/* === The list a list literal is building === */


/**
   The list in slot, for an instruction of the list builder to join
   onto: the list itself while this stack alone holds it, else a copy,
   which takes its place in the slot. A count above one is another
   stack's reference, a continuation's copy captured while an element
   of the literal was being evaluated, so each application of that
   continuation joins onto a list of its own and the captured one
   stays as it was. slot holds a list.

   :return: the list, borrowed from the slot, or NULL with PyErr set
*/
static inline PyObject *kos_build_list_own(PyObject **slot) {

  PyObject *list = *slot;
  PyObject *copy;

  if (likely(Py_REFCNT(list) == 1))
    return list;

  copy = PyList_GetSlice(list, 0, PyList_GET_SIZE(list));
  if (unlikely(! copy))
    return NULL;
  Py_SETREF(*slot, copy);
  return copy;
}


/* === Operand cores; OBJECT_OPERAND / OBJECT_INPLACE dispatch === */


/**
   Reducing operator core: pop `count` values (via StackTailPtr for count > 0),
   call fn, drop them, push the result.  count is supplied by the caller (the
   OPCOUNT low byte for OBJECT_OPERAND, or KosOp_ARG for the insn wrapper).
   Faithful to ceval _obj_op.
 */
static int obj_op_reduce_n(
    KosContext *ctx,
    int count,
    KosOperatorReducing *fn) {

  PyObject *res;

  if (count < 0) {
    PyErr_Format(PyExc_RuntimeError,
                 "Negative count argument to reducing operator: %i", count);
    return -1;
  }

  if (count == 0) {
    res = fn(NULL, 0);
  } else {
    PyObject *const *args = KosContext_StackTailPtr(ctx, (size_t) count);
    if (! args)
      return -1;
    res = fn(args, (size_t) count);
    KosContext_StackDropNoErr(ctx, (size_t) count);
  }

  if (! res)
    return -1;
  return KosContext_StackPUSH(ctx, res);
}


/* insn-based wrapper: count from KosOp_ARG.  Used by OBJECT_STR
   (KosOperator_BuildStr), the one COUNT-style reducing handler not
   consolidated into OBJECT_OPERAND. */
static int obj_op_reducing(
    KosContext *ctx,
    KosOp *insn,
    KosOperatorReducing *fn) {

  return obj_op_reduce_n(ctx, (int) KosOp_ARG(insn), fn);
}


/* The operator-selector dispatchers kos_operand_reduce / kos_inplace_reduce
   live in operator.c (declared in operator.h) alongside the per-operator cores
   they switch into; the handlers below dispatch through them. */


/* Reduce `count` stack values through op and push the result. Peeks the count
   values (obj_operand: seed is values[0]), applies the reducing operator, drops
   them, pushes. Forced noinline: the switch stays out of the dispatch loop. */
static KOS_NOINLINE int kos_object_operand(
    KosContext *ctx,
    KosOperand op,
    int count) {

  PyObject *const *args = NULL;
  if (count > 0) {
    args = KosContext_StackTailPtr(ctx, (size_t) count);
    if (! args)
      return -1;
  }

  PyObject *res = kos_operand_reduce(op, args, (size_t) count);

  if (count > 0)
    KosContext_StackDropNoErr(ctx, (size_t) count);
  if (! res)
    return -1;
  return KosContext_StackPUSH(ctx, res);
}


/* Stack-based OBJECT_INPLACE: reduce `count` stack values through the in-place
   operator and push the result -- the accumulator form used by inplace-item. */
static KOS_NOINLINE int kos_object_inplace(
    KosContext *ctx,
    KosOperand op,
    int count) {

  PyObject *const *args = NULL;
  if (count > 0) {
    args = KosContext_StackTailPtr(ctx, (size_t) count);
    if (! args)
      return -1;
  }

  PyObject *res = kos_inplace_reduce(op, args, (size_t) count);

  if (count > 0)
    KosContext_StackDropNoErr(ctx, (size_t) count);
  if (! res)
    return -1;
  return KosContext_StackPUSH(ctx, res);
}


/* === In-place slot and name cores === */


/* Augmented assignment to a fast-slot binding with a borrowed rhs:
   obj = deref(slot); obj OP= rhs; store back. Routes through the
   in-place reducing operator. Returns 0/-1. The core behind
   FAST_INPLACE (rhs popped off the stack) and FAST_INPLACE_CONST (rhs
   a pool constant). */
static KOS_NOINLINE int kos_fast_inplace_apply(
    KosContext *ctx, KosOperand op, size_t idx, PyObject *rhs) {

  PyObject *ns = KosContext_NAMESPACE(ctx);
  PyObject *obj = kos_ns_fast_deref(ns, idx);
  if (unlikely(! obj))
    return -1;

  PyObject *pair[2] = { obj, rhs };
  PyObject *result = kos_inplace_reduce(op, pair, 2);

  Py_DECREF(obj);
  if (unlikely(! result))
    return -1;

  return kos_ns_fast_store_steal(ns, idx, result);
}


/* Augmented assignment to a fast-slot binding from the stack: one rhs
   popped, then the apply. Returns 0/-1. */
static KOS_NOINLINE int kos_fast_inplace_operand(
    KosContext *ctx, KosOperand op, size_t idx) {

  PyObject *rhs = KosContext_StackPopRef(ctx);
  if (unlikely(! rhs))
    return -1;

  int res = kos_fast_inplace_apply(ctx, op, idx, rhs);
  Py_DECREF(rhs);
  return res;
}


/* Augmented assignment to a frame-namespace binding: mirror of
   kos_fast_inplace_operand for names resolved through the frame namespace.
   Returns 0/-1. */
static KOS_NOINLINE int kos_var_inplace_operand(
    KosContext *ctx, KosOperand op, PyObject *name) {

  PyObject *obj = frame_ns_deref(ctx, name);
  if (unlikely(! obj))
    return -1;

  PyObject *rhs = KosContext_StackPopRef(ctx);
  if (unlikely(! rhs)) {
    Py_DECREF(obj);
    return -1;
  }

  PyObject *pair[2] = { obj, rhs };
  PyObject *result = kos_inplace_reduce(op, pair, 2);

  Py_DECREF(obj);
  Py_DECREF(rhs);
  if (unlikely(! result))
    return -1;

  int res = frame_ns_store(ctx, name, result);
  Py_DECREF(result);
  return res;
}


/* Fold acc in place over the count reduction values: acc = acc OP= args[i],
   left to right.  Consumes the (owned) acc reference and returns the owned
   result, or NULL on error (acc already dropped).  Each step routes through the
   in-place reducing operator, so this matches a single reduction seeded with
   acc.  Shared by the getattr/setattr generic path, the field-cache fast
   path (eval_cache.c) and the item protocol path (kos_item_inplace_reduce),
   which differ only in how acc is loaded and stored. */
static PyObject *attr_inplace_fold(
    PyObject *acc,
    KosOperand op,
    PyObject *const *args,
    int count) {

  for (int i = 0; i < count; i++) {
    PyObject *pair[2] = { acc, args[i] };
    PyObject *n = kos_inplace_reduce(op, pair, 2);
    Py_DECREF(acc);
    acc = n;
    if (! acc)
      return NULL;
  }

  return acc;
}


/* Shared core for the augmented attribute-assignment family (ATTR_INPLACE and
   the FAST / VAR slot variants).  Reduces obj.attr in place:

     acc = getattr(obj, attr)
     acc = fold(acc) over the count values in args
     setattr(obj, attr, acc)

   args points at the count reduction values (typically a stack tail); this
   function neither pops them nor touches obj's ref -- the caller owns both and
   drops the stack afterwards.  Returns 0/-1. */
static int kos_attr_inplace_reduce(
    PyObject *obj,
    PyObject *attr,
    KosOperand op,
    PyObject *const *args,
    int count) {

  PyObject *acc = PyObject_GetAttr(obj, attr);
  if (! acc)
    return -1;

  acc = attr_inplace_fold(acc, op, args, count);
  if (! acc)
    return -1;

  int res = PyObject_SetAttr(obj, attr, acc);
  Py_DECREF(acc);
  return res;
}


/* Shared core for the augmented item-assignment family (ITEM_INPLACE and
   the CONST / VAR / FAST variants).  Reduces obj[key] in place:

     acc = obj[key]
     acc = fold(acc) over the count values in args
     obj[key] = acc

   args points at the count reduction values (a stack tail or a row
   constant); this function neither pops them nor touches obj or key --
   the caller owns them and drops the stack afterwards.  Returns 0/-1. */
static int kos_item_inplace_reduce(
    PyObject *obj,
    PyObject *key,
    KosOperand op,
    PyObject *const *args,
    int count) {

  PyObject *acc = PyObject_GetItem(obj, key);
  if (! acc)
    return -1;

  acc = attr_inplace_fold(acc, op, args, count);
  if (! acc)
    return -1;

  int res = PyObject_SetItem(obj, key, acc);
  Py_DECREF(acc);
  return res;
}


// The end.
