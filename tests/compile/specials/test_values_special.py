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
tests.compile.specials.test_values_special

The #values special and the forms that build a values object through
it: return and yield given a keyword or a **: argument. None of them
reads the name values.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import pytest

from koskari.lib import values

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


class TestHashValues(SpecialsTestCase):
    """
    (#values ...) builds the object with no values name in reach
    """

    async def check(self, src, expected, **defns):
        expr, mod = self.compile_expr(src, **defns)
        result = await expr()
        self.assertIs(type(result), values)
        self.assertEqual(result, expected)


    async def test_zero(self):
        await self.check("(#values)", values())


    async def test_positionals(self):
        await self.check(
            '(#values "pizza" "beer" "tacos")',
            values("pizza", "beer", "tacos"))


    async def test_keywords(self):
        await self.check(
            "(#values pizza: 1 beer: 2)", values(pizza=1, beer=2))


    async def test_mixed(self):
        await self.check(
            '(#values "pizza" x beer: 2)', values("pizza", 9, beer=2), x=9)


    async def test_splat(self):
        await self.check(
            "(#values *: xs)", values("pizza", "beer"),
            xs=["pizza", "beer"])


    async def test_splat_among_positionals(self):
        await self.check(
            "(#values 1 *: xs 2)", values(1, "pizza", "beer", 2),
            xs=["pizza", "beer"])


    async def test_double_splat(self):
        await self.check(
            "(#values **: kw)", values(tacos=3), kw={"tacos": 3})


    async def test_keyword_then_double_splat(self):
        await self.check(
            "(#values pizza: 1 **: kw)", values(pizza=1, tacos=3),
            kw={"tacos": 3})


    async def test_everything(self):
        await self.check(
            "(#values 1 *: xs 2 pizza: 1 **: kw)",
            values(1, "beer", 2, pizza=1, tacos=3),
            xs=["beer"], kw={"tacos": 3})


    async def test_empty_splats(self):
        await self.check("(#values *: xs **: kw)", values(), xs=[], kw={})


    async def test_non_str_key_is_the_class_error(self):
        expr, mod = self.compile_expr("(#values **: kw)", kw={7: "pizza"})
        with self.assertRaisesRegex(TypeError, "keywords must be strings"):
            await expr()


    async def test_operands_run_left_to_right(self):
        log = []

        def note(tag, result):
            log.append(tag)
            return result

        await self.check(
            '(#values (note 1 "pizza") *: (note 2 xs) (note 3 "beer")'
            ' tacos: (note 4 1) **: (note 5 kw))',
            values("pizza", "x", "beer", tacos=1, salsa=2),
            note=note, xs=["x"], kw={"salsa": 2})
        self.assertEqual(log, [1, 2, 3, 4, 5])


    async def test_not_captured_by_a_formal(self):
        await self.check(
            "((lambda [#values] (#values 1 tacos: 2)) 0)",
            values(1, tacos=2))


    async def test_not_captured_by_a_var(self):
        await self.check(
            "((lambda [] (var #values 0) (#values 1 tacos: 2)))",
            values(1, tacos=2))


class ReturnShapes:
    """
    The result of return and of yield by the shape of its arguments:
    nothing is None, one value is itself, several are a tuple, a *:
    argument makes a tuple whatever its length, and a keyword or a
    **: argument makes a values object. KIND names the form and
    result takes what the function gave
    """

    KIND = None


    async def result(self, body, **defns):
        raise NotImplementedError


    async def check(self, args, expected, **defns):
        result = await self.result(f"({self.KIND} {args})", **defns)
        self.assertIs(type(result), type(expected))
        self.assertEqual(result, expected)


    async def test_nothing(self):
        await self.check("", None)


    async def test_one(self):
        await self.check('"pizza"', "pizza")


    async def test_several(self):
        await self.check('"pizza" "beer"', ("pizza", "beer"))


    async def test_keywords(self):
        await self.check("pizza: 1 beer: 2", values(pizza=1, beer=2))


    async def test_positional_and_keyword(self):
        await self.check('"pizza" beer: 2', values("pizza", beer=2))


    async def test_splat_of_several(self):
        await self.check(
            "*: xs", ("pizza", "beer"), xs=["pizza", "beer"])


    async def test_splat_of_one(self):
        await self.check("*: xs", ("pizza",), xs=["pizza"])


    async def test_splat_of_none(self):
        await self.check("*: xs", (), xs=[])


    async def test_splat_of_a_tuple(self):
        await self.check(
            "*: xs", ("pizza", "beer"), xs=("pizza", "beer"))


    async def test_positional_then_splat(self):
        await self.check(
            '"tacos" *: xs', ("tacos", "pizza", "beer"),
            xs=["pizza", "beer"])


    async def test_splat_then_positional(self):
        await self.check(
            '*: xs "tacos"', ("pizza", "tacos"), xs=["pizza"])


    async def test_positional_then_empty_splat(self):
        await self.check('"tacos" *: xs', ("tacos",), xs=[])


    async def test_double_splat(self):
        await self.check("**: kw", values(tacos=3), kw={"tacos": 3})


    async def test_empty_double_splat(self):
        await self.check("**: kw", values(), kw={})


    async def test_keyword_then_double_splat(self):
        await self.check(
            "pizza: 1 **: kw", values(pizza=1, tacos=3), kw={"tacos": 3})


    async def test_splat_and_double_splat(self):
        await self.check(
            "*: xs **: kw", values("pizza", tacos=3),
            xs=["pizza"], kw={"tacos": 3})


    async def test_splat_and_keyword(self):
        await self.check(
            "*: xs beer: 2", values("pizza", beer=2), xs=["pizza"])


    async def test_everything(self):
        await self.check(
            '"a" *: xs "b" pizza: 1 **: kw',
            values("a", "beer", "b", pizza=1, tacos=3),
            xs=["beer"], kw={"tacos": 3})


    async def test_non_str_key_is_the_class_error(self):
        with self.assertRaisesRegex(TypeError, "keywords must be strings"):
            await self.result(f"({self.KIND} **: kw)", kw={7: "pizza"})


    async def test_formal_named_values(self):
        result = await self.result(
            f"({self.KIND} pizza: 1)", formal="values")
        self.assertEqual(result, values(pizza=1))


    async def test_var_named_values(self):
        result = await self.result(
            f"(var values 0) ({self.KIND} pizza: 1)")
        self.assertEqual(result, values(pizza=1))


    async def test_double_splat_with_formal_named_values(self):
        result = await self.result(
            f"({self.KIND} **: kw)", formal="values", kw={"tacos": 3})
        self.assertEqual(result, values(tacos=3))


class TestReturnShapes(ReturnShapes, SpecialsTestCase):

    KIND = "return"


    async def result(self, body, formal="unused", **defns):
        expr, mod = self.compile_expr(
            f"((lambda [{formal}] {body}) 0)", **defns)
        return await expr()


class TestYieldShapes(ReturnShapes, SpecialsTestCase):

    KIND = "yield"


    async def result(self, body, formal="unused", **defns):
        expr, mod = self.compile_expr(
            f"(next ((lambda [{formal}] {body}) 0))", **defns)
        return await expr()


# The end.
