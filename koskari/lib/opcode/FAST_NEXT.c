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
  FAST_NEXT: fused FAST + OBJECT_NEXT. Arg = extra index. Schema
  FASTVAR (iterator slot), COUNT (n = 1 or 2). Stack: [] or [default]
  per n. Load the iterator from its fast slot and make the next request
  (the arity picking the resume's kind). The
  iterator is the resume's owned state; the default stays on the stack
  under the halted instruction and is the result at the end. A request
  that fails before it defers sets no resume, so the iterator is
  released here. Prologue only: tail-call the body the site's
  elector slot elected (the next family, eval/eval_electors.c), which
  loads the iterator and makes the request; an empty slot takes the
  generic body, which elects. Two cache slots: what the site
  remembers of the iterator's type, then KOS_CACHE_ELECTOR.
  Auto-await.
*/
KOS_OP_HANDLER(FAST_NEXT) {
  KosCacheSlot *slot = KosOp_SLOT(insn);

  if (likely(slot && slot[1].kind == KOS_CACHE_ELECTOR))
    TAILCALL(slot[1].u.elector.fn, ctx, insn, NULL);
  TAILCALL(el_fast_next_generic, ctx, insn, NULL);
}


// The end.
