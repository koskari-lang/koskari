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
   CHECK_EXCEPTION: arg = target PC (label index). Pop TOS (the tuple of
   an except clause's type operands). If the exception being handled
   matches one, leave PC unchanged; else set PC to arg and continue
   (branch to handler). An operand that is neither an exception class
   nor a tuple of them raises TypeError, as Python's except does.
*/

KOS_OP_HANDLER(CHECK_EXCEPTION) {
  KOS_SYNC_PC(ctx, insn);

  PyObject *match = KosContext_StackPopRef(ctx);
  if (! match)
    RESULT_RAISE();

  int ret = kos_handled_exception_matches(match);
  if (ret < 0)
    RESULT_RAISE();

  if (! ret) {
    RESULT_JUMP_AT(ctx, KosOp_TARGET(insn));
  }

  RESULT_NEXT(ctx);
}


// The end.
