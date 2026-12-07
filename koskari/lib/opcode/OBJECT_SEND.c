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
   OBJECT_SEND: stack [iter, value] -> [element]. One step of iter
   with value sent in, for any iterator. Prologue only: tail-call the
   body the site's elector slot elected (eval/eval_electors.c); an
   empty slot or an ungated site takes the electing function. A python
   generator, or a type with an am_send slot, is answered in hand by
   its body; one stepped through its methods takes a body that keeps
   its kind at the site; every other iterator takes the request
   (KosContext_SendResumeRequest), a provider through its suite and a
   python iterator through send or asend, with the element pushed by
   the next kind's resume. The end raises StopIteration as it arrived,
   carrying a return value when the iterator gave one. Two cache
   slots: the method cache the request resolves a python method
   through, then KOS_CACHE_ELECTOR. Auto-await.
*/
KOS_OP_HANDLER(OBJECT_SEND) {
  KosCacheSlot *slot = KosOp_SLOT(insn);

  if (likely(slot && slot[1].kind == KOS_CACHE_ELECTOR))
    TAILCALL(slot[1].u.elector.fn, ctx, insn, NULL);
  TAILCALL(el_send_elect, ctx, insn, NULL);
}


// The end.
