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
   OBJECT_NEXT: arg = 1 or 2. Stack: [iter] or [iter, default]. One
   request for the next element of iter (the
   arity picking the resume's kind), the element pushed by the
   request's resume, which runs at once when the element is in hand
   and when it arrives otherwise. The iterator comes off the stack and
   is the resume's owned state; the default stays on the stack under
   the halted instruction and is the result at the end, and the
   one-argument form raises StopIteration there. A request that fails
   before it defers sets no resume, so the iterator is released here.
   Prologue only: tail-call the body the site's elector slot elected
   (the next family, eval/eval_electors.c), which makes the request;
   an empty slot takes the generic body, which elects. Two cache
   slots: what the site remembers of the iterator's type, then
   KOS_CACHE_ELECTOR. Auto-await.
*/
KOS_OP_HANDLER(OBJECT_NEXT) {
  KosCacheSlot *slot = KosOp_SLOT(insn);

  if (likely(slot && slot[1].kind == KOS_CACHE_ELECTOR))
    TAILCALL(slot[1].u.elector.fn, ctx, insn, NULL);
  TAILCALL(el_object_next_generic, ctx, insn, NULL);
}


// The end.
