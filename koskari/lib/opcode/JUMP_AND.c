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
  JUMP_AND: arg = target PC. Short-circuit and: if TOS is falsy, leave on
  stack and jump; else pop and continue.
*/
KOS_OP_HANDLER(JUMP_AND) {
  KOS_SYNC_PC(ctx, insn);

  /* TOS is tested where it sits and stays there on the jump. The
     stack holds the reference across the test, as across SWITCH_EQ's
     compare: code the test runs cannot reach this frame's operands.
     The drop finds the slot by length. */
  PyObject *const *top = KosContext_StackTailPtr(ctx, 1);
  if (unlikely(! top))
    RESULT_RAISE();

  int res = kos_object_not(*top);
  if (unlikely(res < 0)) {
    KosContext_StackDropNoErr(ctx, 1);
    RESULT_RAISE();
  }

  if (res)
    RESULT_JUMP_AT(ctx, KosOp_TARGET(insn));

  KosContext_StackDropNoErr(ctx, 1);
  RESULT_NEXT(ctx);
}


// The end.
