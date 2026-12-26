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
Tests for koskari.compile for-each.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import pytest

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


def _append(seq, x):
    seq.append(x)
    return None


class TestForEachSpecial(SpecialsTestCase):

    async def test_foreach_basic(self):
        col = []
        src = """
        (for-each [i x]
          (call append col (call add 100 i)))
        """
        expr, mod = self.compile_expr(
            src, x=range(0, 5), col=col,
            append=_append, add=lambda a, b: a + b)
        result = await expr()
        self.assertIsNone(result)
        self.assertEqual(col, [100, 101, 102, 103, 104])


    async def test_foreach_unpack_pair(self):
        sums = []
        src = """
        (for-each [[a b] pairs]
          (call append sums (call add a b)))
        """
        expr, mod = self.compile_expr(
            src,
            pairs=[(1, 2), (3, 4), (10, 20)],
            sums=sums,
            append=_append,
            add=lambda a, b: a + b)
        result = await expr()
        self.assertIsNone(result)
        self.assertEqual(sums, [3, 7, 30])


    async def test_foreach_unpack_non_iterable_raises(self):
        src = """
        (for-each [[a b] items]
          (call use a b))
        """
        expr, mod = self.compile_expr(
            src,
            items=[5],
            use=lambda a, b: None)
        with self.assertRaises(TypeError) as ctx:
            await expr()
        self.assertIn("non-iterable int", str(ctx.exception))


    async def test_foreach_unused_else(self):
        col = []
        src = """
        (for-each [i x]
          (call append col (call add 100 i))
          [else: None])
        """
        expr, mod = self.compile_expr(
            src, x=range(0, 5), col=col,
            append=_append, add=lambda a, b: a + b)
        result = await expr()
        self.assertIsNone(result)
        self.assertEqual(col, [100, 101, 102, 103, 104])


    async def test_foreach_else_fires_on_exhaustion(self):
        col = []
        src = """
        (for-each [i x]
          (cond
            [(call gt i 4) (break)]
            [else: (call append col (call add 100 i))])
          [else: "unmatched"])
        """
        expr, mod = self.compile_expr(
            src, x=range(0, 4), col=col,
            gt=lambda a, b: a > b,
            append=_append, add=lambda a, b: a + b)
        result = await expr()
        self.assertEqual(result, "unmatched")
        self.assertEqual(col, [100, 101, 102, 103])


    async def test_foreach_else_skipped_on_break(self):
        col = []
        src = """
        (for-each [i x]
          (cond
            [(call gt i 4) (break)]
            [else: (call append col (call add 100 i))])
          [else: "unmatched"])
        """
        expr, mod = self.compile_expr(
            src, x=range(0, 10), col=col,
            gt=lambda a, b: a > b,
            append=_append, add=lambda a, b: a + b)
        result = await expr()
        self.assertIsNone(result)
        self.assertEqual(col, [100, 101, 102, 103, 104])


    async def test_foreach_empty_iterable_returns_none(self):
        col = []
        src = """
        (for-each [i x]
          (call append col i))
        """
        expr, mod = self.compile_expr(
            src, x=[], col=col, append=_append)
        result = await expr()
        self.assertIsNone(result)
        self.assertEqual(col, [])


    async def test_foreach_break_with_value(self):
        src = """
        (for-each [i x]
          (cond
            [(call gt i 2) (break "found")]
            [else: None]))
        """
        expr, mod = self.compile_expr(
            src, x=range(0, 10), gt=lambda a, b: a > b)
        result = await expr()
        self.assertEqual(result, "found")


    async def test_foreach_else_multiple_forms(self):
        """
        every form after the else marker runs, in order, and the last
        one is the loop's value
        """

        col = []
        src = """
        (for-each [i x]
          (call append col i)
          [else: (call append col "first") (call append col "second") "done"])
        """
        expr, mod = self.compile_expr(
            src, x=[1, 2], col=col, append=_append)
        result = await expr()
        self.assertEqual(result, "done")
        self.assertEqual(col, [1, 2, "first", "second"])


    async def test_foreach_binding_names_a_symbol(self):
        col = []
        src = """
        (for-each [taco tacos]
          (call append col taco))
        """
        expr, mod = self.compile_expr(
            src, tacos=range(0, 3), col=col, append=_append)
        self.assertIsNone(await expr())
        self.assertEqual(col, [0, 1, 2])


    async def test_foreach_as_form_names_a_symbol(self):
        col = []
        src = """
        (for-each [tacos as: taco]
          (call append col taco))
        """
        expr, mod = self.compile_expr(
            src, tacos=range(0, 3), col=col, append=_append)
        self.assertIsNone(await expr())
        self.assertEqual(col, [0, 1, 2])


# The end.


class TestLoopElseTransfers(SpecialsTestCase):
    """
    A break or continue inside a loop's else clause belongs to the
    enclosing loop: the loop whose else is running has finished
    """

    async def test_break_in_foreach_else_exits_the_outer_loop(self):
        col = []
        src = """
        (for-each [i outer]
          (for-each [j inner]
            None
            [else: (break)])
          (call append col i))
        """
        expr, mod = self.compile_expr(
            src, outer=range(3), inner=range(2), col=col, append=_append)
        await expr()
        self.assertEqual(col, [])


    async def test_continue_in_foreach_else_continues_the_outer_loop(self):
        col = []
        src = """
        (for-each [i outer]
          (for-each [j inner]
            None
            [else: (continue)])
          (call append col i))
        """
        expr, mod = self.compile_expr(
            src, outer=range(3), inner=range(2), col=col, append=_append)
        await expr()
        self.assertEqual(col, [])


    async def test_break_in_while_else_exits_the_outer_loop(self):
        col = []
        src = """
        (for-each [i outer]
          (while (call lt i 0)
            None
            [else: (break)])
          (call append col i))
        """
        expr, mod = self.compile_expr(
            src, outer=range(3), col=col, append=_append,
            lt=lambda a, b: a < b)
        await expr()
        self.assertEqual(col, [])


    async def test_continue_in_while_else_continues_the_outer_loop(self):
        col = []
        src = """
        (for-each [i outer]
          (while (call lt i 0)
            None
            [else: (continue)])
          (call append col i))
        """
        expr, mod = self.compile_expr(
            src, outer=range(3), col=col, append=_append,
            lt=lambda a, b: a < b)
        await expr()
        self.assertEqual(col, [])


    async def test_break_in_else_with_no_outer_loop_raises(self):
        src = """
        (for-each [i inner]
          None
          [else: (break)])
        """
        expr, mod = self.compile_expr(src, inner=range(2))
        with self.assertRaises(RuntimeError):
            await expr()
