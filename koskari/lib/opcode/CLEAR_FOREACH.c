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
   CLEAR_FOREACH: arg unused. Disable the top FOREACH region (used when
   exiting normally before POP_FOREACH), and mark its iterator's close
   left: an exhausted iterator is not closed.
*/

KOS_OP_HANDLER(CLEAR_FOREACH) {
  KOS_SYNC_PC(ctx, insn);
  KosDynNode *region = KosContext_DYN_TOP(ctx);
  if (! region || ! KosDynNode_IS_FOREACH(region)) {
    PyErr_SetString(PyExc_RuntimeError,
                    "CLEAR_FOREACH: top is not a FOREACH region");
    RESULT_RAISE();
  }

  KosDynNode_CAPS(region) &= ~KOS_DYN_CAP_LOOP_REGION;
  /* the iterator is exhausted: the else clause has nothing to close */
  KosDynForeach_PHASE(region) = KOS_EXTENT_LEFT;
  if (KosContext_StackClear(ctx) < 0)
    RESULT_RAISE();

  (void) insn;
  RESULT_NEXT(ctx);
}


// The end.
