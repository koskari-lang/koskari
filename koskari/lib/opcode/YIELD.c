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
  YIELD: arg = 0 (None), 1 (single value), or N (tuple of N values).
  Pop the value(s) from the stack and tail-call kos_yield_deliver, which
  freezes the generator and delivers the value to its consumer, or
  leaves the evaluator with the terminal yield.
  The next step's install pushes a placeholder for the yield
  expression's value, and the revive replaces it with what was sent
  (revive_yield).
*/
KOS_OP_HANDLER(YIELD) {
  KOS_SYNC_PC(ctx, insn);
  unsigned opa = KosOp_ARG(insn);
  PyObject *val = NULL;

  if (opa == 0) {
    val = Py_None;
    Py_INCREF(val);

  } else if (opa == 1) {
    val = KosContext_StackPopRef(ctx);
    if (unlikely(! val)) {
      SAY("[eval] YIELD pop underrun\n");
      RESULT_RAISE();
    }

  } else {
    val = KosContext_StackPopTail(ctx, (size_t) opa);
    if (unlikely(! val)) {
      SAY("[eval] YIELD PopTail underrun\n");
      RESULT_RAISE();
    }
  }

  TAILCALL(kos_yield_deliver, ctx, insn, val);
}


// The end.
