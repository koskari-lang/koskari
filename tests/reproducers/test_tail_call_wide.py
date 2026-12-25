# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
Wide tail calls through the install slot

A tail call that the call core cannot install itself goes through the
callee's install slot after the caller's frame is popped or reset.
When the argument window is wide enough to live in a heap segment
rather than an inline one, and the frame it sits on is freed rather
than cached, the storage the arguments were read from is gone before
the callee binds them, so the callee must be handed a vector that
outlives the frame. Each case here makes such a call with 20 arguments
from a function whose namespace a closure has captured, so its frame
cannot be cached. Correct results here are only proof under ASan,
where a read from the freed segment faults.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import pytest

from koskari.lib import KosPartial as partial
from koskari.lib import demand_iter
from tests.compile.specials import SpecialsTestCase


pytestmark = pytest.mark.phase_reproducers


NUMS = " ".join(str(i) for i in range(20))


class TestTailCallWide(SpecialsTestCase):

    async def test_tail_call_partial_wide(self):
        """
        A tail call to a partial, which wants no frame of its own, so
        the caller's frame is popped before the partial forwards the
        arguments to its target
        """

        src = f"""
        (begin
          (define [target *: xs] xs)
          (define p (partial target))
          (define [inner]
              (define [keep] 1)
              (p {NUMS}))
          (define [outer] (inner))
          (outer))
        """

        expr, _mod = self.compile_expr(src, partial=partial)
        self.assertEqual(await expr(), tuple(range(20)))


    async def test_tail_call_partial_wide_from_nested_caller(self):
        """
        The same tail call reached from a frame that has a parent, so
        the pop the docstring above describes actually happens and the
        result must still come back to that parent
        """

        src = f"""
        (begin
          (define [target *: xs] xs)
          (define p (partial target))
          (define [inner] (p {NUMS}))
          (define [outer] (len (inner)))
          (outer))
        """
        expr, mod = self.compile_expr(src, partial=partial, len=len)
        self.assertEqual(20, await expr())


    async def test_tail_call_in_let_wide_positional(self):
        """
        A let-body tail call to a Koskari function: the window sits on
        the let's segment, which the tail install tears down
        """

        src = f"""
        (begin
          (define [target *: xs] xs)
          (define [inner]
              (define [keep] 1)
              (let [[k 1]] (target {NUMS})))
          (inner))
        """

        expr, _mod = self.compile_expr(src)
        self.assertEqual(await expr(), tuple(range(20)))


    async def test_tail_call_in_let_wide_keywords(self):
        """
        The let-body case with keywords, which takes the general
        namespace build
        """

        src = f"""
        (begin
          (define [target *: xs **: kw] #(xs (sorted (kw.items))))
          (define [inner]
              (define [keep] 1)
              (let [[k 1]] (target {NUMS} a: 1 b: 2)))
          (inner))
        """

        expr, _mod = self.compile_expr(src, sorted=sorted)
        self.assertEqual(await expr(),
                         (tuple(range(20)), [("a", 1), ("b", 2)]))



class TestTailCallUnheldCaller(SpecialsTestCase):
    """
    Tail calls with keywords from a function that nothing holds but
    the frame it runs in, so the frame's release frees its code
    """

    async def unheld(self, src, **values):
        # the function's code went with the expression that made it
        expr, _mod = self.compile_expr(src, **values)
        return [await expr()]


    async def call_unheld(self, box, **values):
        # go's tail call hands the function its only other reference,
        # the frame it then runs in, whose parent is a plain frame
        src = """
        (begin
          (define [go] ((box.pop)))
          (list (go)))
        """
        expr, _mod = self.compile_expr(src, box=box, list=list, **values)
        return await expr()


    async def test_python_callable_keywords_by_name(self):
        box = await self.unheld(
            "(lambda [] (dict alpha_key: 1 beta_key: 2))", dict=dict)
        self.assertEqual(await self.call_unheld(box),
                         ["alpha_key", "beta_key"])


    async def test_python_callable_keywords_fast(self):
        box = await self.unheld(
            "(call (lambda [f] (lambda [] (f alpha_key: 1 beta_key: 2)))"
            " dict)", dict=dict)
        self.assertEqual(await self.call_unheld(box),
                         ["alpha_key", "beta_key"])


    async def test_python_method_keywords(self):
        box = await self.unheld(
            "(lambda [] (fmt.format alpha_key: 1 beta_key: 2))",
            fmt="{alpha_key}{beta_key}")
        self.assertEqual(await self.call_unheld(box), ["1", "2"])


    async def test_demand_iter_keywords(self):
        expr, _mod = self.compile_expr(
            "(lambda [**: kw] (sorted (kw.items)))", sorted=sorted)
        target = demand_iter(await expr(), decorate=True)
        box = await self.unheld(
            "(lambda [] (target alpha_key: 1 beta_key: 2))", target=target)
        self.assertEqual(await self.call_unheld(box),
                         [("alpha_key", 1), ("beta_key", 2)])


# The end.
