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
Tests for koskari.compile quasiquote special form, covering:
- atom quasi-quote (symbols, keywords, numbers)
- proper list quasi-quote (all-constant tuple-optimisation path)
- unquote (,) in various positions
- unquote-splicing (,@) single and multiple splice sites
- dotted pair with unquote tail
- nested quasiquote (level > 0 keeps inner unquote as data)
- unquote and unquote-splicing outside quasiquote raise SpecialError

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""

from textwrap import dedent

import unittest

import pytest

from koskari.exceptions import SpecialError
from koskari.lib import OpCode, bracket_pair, cons, kos_repr, nil, symbol
from koskari.types import is_pair

from . import SpecialsTestCase, _register_specials
from .test_quote import inserting


pytestmark = pytest.mark.phase_specials


class TestQuasiquoteAtoms(SpecialsTestCase):
    """
    Quasi-quoting atomic values
    """

    async def test_quasiquote_symbol(self):
        """
        `foo yields the symbol foo
        """

        expr, mod = self.compile_expr("`foo")
        result = await expr()
        self.assertEqual(result, symbol("foo"))


    async def test_quasiquote_number(self):
        """
        `42 yields the integer 42
        """

        expr, mod = self.compile_expr("`42")
        result = await expr()
        self.assertEqual(result, 42)


    async def test_quasiquote_nil(self):
        """
        `() yields nil
        """

        expr, mod = self.compile_expr("`()")
        result = await expr()
        self.assertIs(result, nil)


class TestQuasiquoteProperList(SpecialsTestCase):
    """
    Quasi-quoting proper lists with no unquote (all-constant tuple path)
    """

    async def test_quasiquote_simple_list(self):
        """
        `(a b c) yields (a b c) as a proper list
        """

        expr, mod = self.compile_expr("`(a b c)")
        result = await expr()
        self.assertEqual(
            [symbol("a"), symbol("b"), symbol("c")],
            list(result.unpack()))


    async def test_quasiquote_nested_list(self):
        """
        `(a (b c)) yields a nested proper list
        """

        expr, mod = self.compile_expr("`(a (b c))")
        result = await expr()
        outer = list(result.unpack())
        self.assertEqual(symbol("a"), outer[0])
        self.assertEqual(
            [symbol("b"), symbol("c")],
            list(outer[1].unpack()))


    async def test_quasiquote_list_is_proper(self):
        """
        `(a b) produces a proper list
        """

        expr, mod = self.compile_expr("`(a b)")
        result = await expr()
        self.assertTrue(result.is_proper())


class TestQuasiquoteUnquote(SpecialsTestCase):
    """
    Quasi-quoting lists containing unquote (,expr)
    """

    async def test_unquote_single_element(self):
        """
        `(,x) with x=99 yields (99)
        """

        expr, mod = self.compile_expr("`(,x)", x=99)
        result = await expr()
        self.assertEqual([99], list(result.unpack()))


    async def test_unquote_head_of_list(self):
        """
        `(,x b c) evaluates x and keeps b, c as symbols
        """

        expr, mod = self.compile_expr("`(,x b c)", x=1)
        result = await expr()
        self.assertEqual(
            [1, symbol("b"), symbol("c")],
            list(result.unpack()))


    async def test_unquote_middle_of_list(self):
        """
        `(a ,x c) evaluates x in the middle position
        """

        expr, mod = self.compile_expr("`(a ,x c)", x=2)
        result = await expr()
        self.assertEqual(
            [symbol("a"), 2, symbol("c")],
            list(result.unpack()))


    async def test_unquote_tail_of_list(self):
        """
        `(a b ,x) evaluates x as last element
        """

        expr, mod = self.compile_expr("`(a b ,x)", x=3)
        result = await expr()
        self.assertEqual(
            [symbol("a"), symbol("b"), 3],
            list(result.unpack()))


    async def test_unquote_expression(self):
        """
        `(a ,(+ x 1)) evaluates the sub-expression at runtime
        """

        expr, mod = self.compile_expr("`(a ,(+ x 1))", x=10)
        result = await expr()
        self.assertEqual(
            [symbol("a"), 11],
            list(result.unpack()))


class TestQuasiquoteSplice(SpecialsTestCase):
    """
    Quasi-quoting lists containing unquote-splicing (,@expr)
    """

    def _make_list(self, *vals):
        result = nil
        for v in reversed(vals):
            result = cons(v, result)
        return result


    async def test_splice_only(self):
        """
        `(,@lst) with lst=(1 2 3) yields (1 2 3)
        """

        lst = self._make_list(1, 2, 3)
        expr, mod = self.compile_expr("`(,@lst)", lst=lst)
        result = await expr()
        self.assertEqual([1, 2, 3], list(result.unpack()))


    async def test_splice_only_python_list(self):
        """
        Lone ,@ must still run PAIR_SPLICE so a Python list splices to a proper
        Koskari list, not a raw list object.
        """

        expr, mod = self.compile_expr("`(,@lst)", lst=[1, 2, 3])
        result = await expr()
        self.assertEqual(cons(1, 2, 3, nil), result)
        self.assertTrue(result.is_proper())


    async def test_splice_only_python_tuple(self):
        """
        Same for tuple — PAIR_SPLICE normalizes tuple segments to cons cells.
        """

        expr, mod = self.compile_expr("`(,@t)", t=(1, 2, 3))
        result = await expr()
        self.assertEqual(cons(1, 2, 3, nil), result)


    async def test_splice_python_list_after_fixed_prefix(self):
        """
        `(foo ,@lst) with lst a Python list — splices as cons cells, not nested list
        """

        expr, mod = self.compile_expr(
            "`(foo ,@lst)",
            lst=[0, 1, 2, 3, 4],
        )
        result = await expr()
        self.assertEqual(
            [symbol("foo"), 0, 1, 2, 3, 4],
            list(result.unpack()),
        )


    async def test_splice_at_front(self):
        """
        `(,@lst b c) prepends lst before b, c
        """

        lst = self._make_list(1, 2)
        expr, mod = self.compile_expr("`(,@lst b c)", lst=lst)
        result = await expr()
        self.assertEqual(
            [1, 2, symbol("b"), symbol("c")],
            list(result.unpack()))


    async def test_splice_in_middle(self):
        """
        `(a ,@lst c) inserts lst after a
        """

        lst = self._make_list(10, 20)
        expr, mod = self.compile_expr("`(a ,@lst c)", lst=lst)
        result = await expr()
        self.assertEqual(
            [symbol("a"), 10, 20, symbol("c")],
            list(result.unpack()))


    async def test_splice_at_end(self):
        """
        `(a b ,@lst) appends lst after a, b
        """

        lst = self._make_list(3, 4)
        expr, mod = self.compile_expr("`(a b ,@lst)", lst=lst)
        result = await expr()
        self.assertEqual(
            [symbol("a"), symbol("b"), 3, 4],
            list(result.unpack()))


    async def test_splice_two_sites(self):
        """
        `(,@x ,@y) with x=(1 2) and y=(3 4) yields (1 2 3 4)
        """

        x = self._make_list(1, 2)
        y = self._make_list(3, 4)
        expr, mod = self.compile_expr("`(,@x ,@y)", x=x, y=y)
        result = await expr()
        self.assertEqual([1, 2, 3, 4], list(result.unpack()))


    async def test_splice_with_unquote(self):
        """
        `(a ,v ,@lst b) mixes unquote and splice
        """

        lst = self._make_list(10, 20)
        expr, mod = self.compile_expr("`(a ,v ,@lst b)", v=99, lst=lst)
        result = await expr()
        self.assertEqual(
            [symbol("a"), 99, 10, 20, symbol("b")],
            list(result.unpack()))


    async def test_splice_empty_list(self):
        """
        `(a ,@lst b) with lst=nil yields (a b)
        """

        expr, mod = self.compile_expr("`(a ,@lst b)", lst=nil)
        result = await expr()
        self.assertEqual(
            [symbol("a"), symbol("b")],
            list(result.unpack()))


    async def test_splice_result_is_proper(self):
        """
        Splice always produces a proper list
        """

        lst = self._make_list(1, 2)
        expr, mod = self.compile_expr("`(,@lst)", lst=lst)
        result = await expr()
        self.assertTrue(result.is_proper())


class TestQuasiquoteBracketSplice(SpecialsTestCase):
    """
    Quasi-quoting bracket lists containing unquote-splicing
    """

    async def test_shadowed_bracket_splice_name(self):
        """
        A local named bracket-splice does not change a bracket splice
        """

        expr, mod = self.compile_expr(
            "(let [[bracket-splice other]] `[a ,@lst b])",
            lst=cons(1, 2, nil), other=list)
        result = await expr()
        self.assertIsInstance(result, bracket_pair)
        self.assertEqual("[a 1 2 b]", kos_repr(result))


    def test_no_call_emitted(self):
        """
        A bracket splice compiles to BRACKET_SPLICE and calls no name
        """

        code = self.compile_to_code("`[a ,@lst b]")
        self.assertEqual([], self.call_ops(code))
        ops = [code.oparg(i)[0] for i in range(code.length())]
        self.assertIn(OpCode.BRACKET_SPLICE, ops)


class TestQuasiquoteDottedPair(SpecialsTestCase):
    """
    Quasi-quoting improper (dotted) lists.

    Note: `(a . ,x) at the reader level becomes the three-element proper list
    (quasiquote (a unquote x)) because the dotted-pair syntax
    `(X . (Y Z))` is identical to the list `(X Y Z)`.  Only atomic (non-pair)
    dotted tails produce genuine improper pairs.
    """

    async def test_dotted_constant_tail(self):
        """
        `(a . b) yields (a . b) as an improper pair
        """

        expr, mod = self.compile_expr("`(a . b)")
        result = await expr()
        self.assertEqual(symbol("a"), result[0])
        self.assertEqual(symbol("b"), result[1])
        self.assertFalse(result.is_proper())


    async def test_dotted_number_tail(self):
        """
        `(a . 42) yields (a . 42) as an improper pair (atom tail)
        """

        expr, mod = self.compile_expr("`(a . 42)")
        result = await expr()
        self.assertEqual(symbol("a"), result[0])
        self.assertEqual(42, result[1])
        self.assertFalse(result.is_proper())


    async def test_dotted_multi_element_constant_tail(self):
        """
        `(a b . c) yields the improper list (a b . c)
        """

        expr, mod = self.compile_expr("`(a b . c)")
        result = await expr()
        self.assertEqual(symbol("a"), result[0])
        self.assertEqual(symbol("b"), result[1][0])
        self.assertEqual(symbol("c"), result[1][1])
        self.assertFalse(result.is_proper())


    async def test_dotted_tail_unquote_pair(self):
        """
        `(,x . ,y) with x='foo and y=5 yields improper (foo . 5)
        """

        expr, mod = self.compile_expr("`(,x . ,y)", x="foo", y=5)
        result = await expr()
        self.assertEqual("foo", result[0])
        self.assertEqual(5, result[1])
        self.assertFalse(result.is_proper())


    async def test_splice_before_atom_tail(self):
        """
        `(a ,@xs . b) with xs=(1 2) yields (a 1 2 . b)
        """

        expr, mod = self.compile_expr("`(a ,@xs . b)", xs=cons(1, 2, nil))
        result = await expr()
        self.assertEqual(cons(symbol("a"), 1, 2, symbol("b")), result)
        self.assertFalse(result.is_proper())


    async def test_splice_before_unquote_tail(self):
        """
        `(a ,@xs . ,y) with xs=(1 2) and y=5 yields (a 1 2 . 5)
        """

        expr, mod = self.compile_expr(
            "`(a ,@xs . ,y)", xs=cons(1, 2, nil), y=5)
        result = await expr()
        self.assertEqual(cons(symbol("a"), 1, 2, 5), result)
        self.assertFalse(result.is_proper())


    async def test_empty_splice_before_tail(self):
        """
        `(a ,@xs . b) with xs empty yields (a . b)
        """

        expr, mod = self.compile_expr("`(a ,@xs . b)", xs=nil)
        result = await expr()
        self.assertEqual(cons(symbol("a"), symbol("b")), result)


    async def test_bracket_splice_before_tail(self):
        """
        `[a ,@xs . b] with xs=(1 2) yields the bracket pair [a 1 2 . b]
        """

        expr, mod = self.compile_expr("`[a ,@xs . b]", xs=cons(1, 2, nil))
        result = await expr()
        self.assertIsInstance(result, bracket_pair)
        self.assertEqual("[a 1 2 . b]", kos_repr(result))


    def test_splice_in_tail_position_raises(self):
        """
        `(a . ,@xs) raises SpecialError
        """

        self.assertRaises(
            SpecialError, self.compile_expr, "`(a . ,@xs)", xs=nil)


class TestQuasiquoteSpliceOrder(SpecialsTestCase):
    """
    Operands of a quasiquote run left to right, and a splice is iterated
    where it is written. A constant splice after a generator splice
    changes neither: each form is run as written, with ,@#("beer"), and
    again with ,@(side) in its place, a call that returns the same tuple
    """

    def compile_logged(self, source):
        """
        Compile source with these names bound, each appending to a log
        when it runs:

        - (steps) a generator of "pizza", logging "steps" at its first step
        - (after) returns "tacos", logging "after"
        - (more) returns a list of "nachos", logging "more"
        - (side) returns the tuple of "beer", logging nothing

        :param source: the quasiquote form
        :return: the compiled expression, and the log
        """

        log = []

        def steps():
            log.append("steps")
            yield "pizza"

        def after():
            log.append("after")
            return "tacos"

        def more():
            log.append("more")
            return ["nachos"]

        def side():
            return ("beer",)

        expr, mod = self.compile_expr(
            source, steps=steps, after=after, more=more, side=side)
        return expr, log


    async def run_logged(self, source):
        """
        Evaluate source by compile_logged

        :param source: the quasiquote form
        :return: the repr of the result, and the log
        """

        expr, log = self.compile_logged(source)
        result = await expr()
        return kos_repr(result), log


    async def check_both(self, source, value, log):
        """
        Run source, and source with its constant splice made a call, and
        expect the same value and log of both
        """

        for form in (source, source.replace(',@#("beer")', ",@(side)")):
            with self.subTest(form=form):
                self.assertEqual(await self.run_logged(form), (value, log))


    async def test_constant_splice_then_unquote(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") ,(after))',
            '("pizza" "beer" "tacos")', ["steps", "after"])


    async def test_two_constant_splices_then_unquote(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") ,@#("salsa") ,(after))',
            '("pizza" "beer" "salsa" "tacos")', ["steps", "after"])


    async def test_constant_splice_then_splice_of_a_call(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") ,@(more))',
            '("pizza" "beer" "nachos")', ["steps", "more"])


    async def test_constant_splice_then_unquote_tail(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") . ,(after))',
            '("pizza" "beer" . "tacos")', ["steps", "after"])


    async def test_constants_around_a_constant_splice(self):
        await self.check_both(
            '`(,@(steps) with ,@#("beer") and ,(after))',
            '("pizza" with "beer" and "tacos")', ["steps", "after"])


    async def test_constant_splice_then_unquote_in_a_sublist(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") (then ,(after)))',
            '("pizza" "beer" (then "tacos"))', ["steps", "after"])


    async def test_bracket_constant_splice_then_unquote(self):
        await self.check_both(
            '`[,@(steps) ,@#("beer") ,(after)]',
            '["pizza" "beer" "tacos"]', ["steps", "after"])


    async def test_unquote_before_and_after(self):
        await self.check_both(
            '`(,(after) ,@(steps) ,@#("beer") ,(after))',
            '("tacos" "pizza" "beer" "tacos")', ["after", "steps", "after"])


    async def test_constant_splice_last(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer"))',
            '("pizza" "beer")', ["steps"])


    async def test_constant_splice_then_constant_tail(self):
        await self.check_both(
            '`(,@(steps) ,@#("beer") . tacos)',
            '("pizza" "beer" . tacos)', ["steps"])


    async def test_constant_splice_first(self):
        await self.check_both(
            '`(,@#("beer") ,@(steps) ,(after))',
            '("beer" "pizza" "tacos")', ["steps", "after"])


    async def test_splice_of_a_number_raises_before_later_code(self):
        for form in ('`(,@5 ,@#("beer") ,(after))', "`(,@5 ,(after))"):
            with self.subTest(form=form):
                expr, log = self.compile_logged(form)
                with self.assertRaises(TypeError):
                    await expr()
                self.assertEqual(log, [])



class TestQuasiquoteNested(SpecialsTestCase):
    """
    Nested quasi-quote: inner quasiquotes increment the nesting level so
    inner unquotes are not evaluated until the outer quasiquote is active
    """

    async def test_nested_quasiquote_inner_unquote_not_evaluated(self):
        """
        ``(a ,(+ 1 2)) at the outer level yields (quasiquote (a (unquote (+ 1 2))))
        as a literal data structure — the inner unquote is NOT evaluated
        """

        expr, mod = self.compile_expr("``(a ,(+ 1 2))")
        result = await expr()
        # result is (quasiquote (a (unquote (+ 1 2))))
        self.assertEqual(symbol("quasiquote"), result[0])
        inner = result[1][0]
        self.assertEqual(symbol("a"), inner[0])
        unquote_form = inner[1][0]
        self.assertEqual(symbol("unquote"), unquote_form[0])


    async def test_nested_quasiquote_level_tracking(self):
        """
        ``x yields (quasiquote x) as a literal pair
        """

        expr, mod = self.compile_expr("``x")
        result = await expr()
        self.assertEqual(symbol("quasiquote"), result[0])
        self.assertEqual(symbol("x"), result[1][0])


    async def test_nested_quasiquote_inner_splice_kept_as_data(self):
        """
        ``(a ,@xs) yields (quasiquote (a (unquote-splicing xs))) as data,
        with xs neither evaluated nor spliced
        """

        expr, mod = self.compile_expr("``(a ,@xs)")
        result = await expr()
        self.assertEqual(
            cons(symbol("quasiquote"),
                 cons(symbol("a"),
                      cons(symbol("unquote-splicing"), symbol("xs"), nil),
                      nil),
                 nil),
            result)


class TestQuasiquoteErrors(SpecialsTestCase):
    """
    Error cases: unquote and unquote-splicing outside quasiquote
    """

    async def test_unquote_outside_quasiquote_raises(self):
        """
        (unquote x) at top level raises SpecialError
        """

        self.assertRaises(SpecialError, self.compile_expr, "(unquote x)")


    async def test_unquote_splicing_outside_quasiquote_raises(self):
        """
        (unquote-splicing x) at top level raises SpecialError
        """

        self.assertRaises(
            SpecialError,
            self.compile_expr,
            "(unquote-splicing x)")


    async def test_unquote_splicing_outside_quasiquote_also_raises(self):
        """
        (unquote-splicing x) at top level raises SpecialError
        """

        self.assertRaises(
            SpecialError,
            self.compile_expr,
            "(unquote-splicing x)")


from koskari.bootstrap import _BUILTIN_REGISTRY
from koskari.compile import Compiler
from koskari.lib import Module, ModuleNamespace
from koskari.lib import keyword as _kw_type
from koskari.layout import IndentAwareStream, LayoutReader
from koskari.reader import source_str
from koskari.layout import apply_layout as _apply_layout_macro
from koskari.types import is_pair


_keyword_block = _kw_type('#block')
_keyword_splice = _kw_type('#splice')
_keyword_line = _kw_type('#line')


def _make_block(head_args_tuple, body_tuple):
    """
    Build a :#block: cons from Python tuples.

    head_args_tuple is a tuple of atoms (head, arg0, arg1, ...),
    body_tuple is a tuple of body forms, each becoming a one-element
    :#line: cons, or nested blocks and prebuilt lines taken as they are.
    """

    head_args = cons(*head_args_tuple, nil)
    entries = [form if _is_entry(form) else cons(_keyword_line, form, nil)
               for form in body_tuple]
    return cons(_keyword_block, head_args, *entries, nil)


def _is_entry(form):
    """
    A nested block, or a line already built, goes in as it is
    """

    return (is_pair(form)
            and (form.car is _keyword_block
                 or form.car == _keyword_line
                 or form.car == _keyword_splice))


def _splice_line(form):
    """
    The line the reader gives a lone ,@FORM in a deferred block
    """

    return cons(_kw_type('#splice'), form, nil)


class QuasiquoteBlockTestCase(unittest.IsolatedAsyncioTestCase):
    """
    Base for quasiquote-block tests.

    quasiquote-block rewrites to quasiquote on the raw :#block:
    cons. When compiled and run, it produces a :#block: cons with all unquote
    slots filled in — the same shape the reader uses for blocks, without an
    embedded layout wrapper in the datum. Macro expansion applies
    koskari.layout.apply_layout to such output; these tests mirror
    that for the second compile+run phase.
    """

    def make_module(self, **defns):
        """
        Create a module with specials and layout handlers registered.

        :param defns: name->value bindings
        :return: (module, mod_ns, compiler)
        """

        mod_ns = ModuleNamespace("test", defns)
        module = Module(mod_ns)
        ns = vars(module)
        _register_specials(ns, _BUILTIN_REGISTRY)
        compiler = Compiler("<unittest>", module, filename=__file__)
        return module, mod_ns, compiler


    async def compile_cons_to_source(self, source, **defns):
        """
        Compile a cons source form and run it to obtain the filled :#block:
        cons produced by quasiquote-block (via quasiquote).

        :param source: a cons to compile (typically quasiquote-block ...)
        :param defns: name->value bindings placed in the module namespace
        :return: (intermediate :#block: cons, module, mod_ns, compiler)
        """

        module, mod_ns, compiler = self.make_module(**defns)
        fragment = compiler.full_compile(source)
        expr = fragment.as_expression(mod_ns)
        intermediate = await expr()
        return intermediate, module, mod_ns, compiler


    async def compile_layout_src_to_source(self, src_str, **defns):
        """
        Read a layout-syntax source string, compile it, and run it to obtain
        the filled :#block: cons produced by quasiquote-block.

        Uses a LayoutReader with all layout handlers registered so block syntax
        (e.g. `begin: ...) is correctly parsed.

        :param src_str: koskari layout source containing a quasiquote-block form
        :param defns: name->value bindings placed in the module namespace
        :return: (intermediate :#block: cons, module, mod_ns, compiler)
        """

        module, mod_ns, compiler = self.make_module(**defns)
        layout_builtins = dict(_BUILTIN_REGISTRY)
        reader = LayoutReader(layout_builtins)
        stream = IndentAwareStream.from_source(
            source_str(dedent(src_str), __file__))
        source = reader.read(stream)
        fragment = compiler.full_compile(source)
        expr = fragment.as_expression(mod_ns)
        intermediate = await expr()
        return intermediate, module, mod_ns, compiler


    async def run_source(self, intermediate, module, mod_ns, compiler):
        """
        Compile and run the second phase: expand :#block: through layouts
        (as macro output does via apply_layout), then evaluate.

        :param intermediate: the :#block: cons from the first phase
        :param module: the module with specials and layouts registered
        :param mod_ns: the module namespace
        :param compiler: the compiler to reuse
        :return: the final evaluated value
        """

        expanded = _apply_layout_macro(intermediate, vars(module))
        fragment2 = compiler.full_compile(expanded)
        expr2 = fragment2.as_expression(mod_ns)
        return await expr2()


class TestQuasiquoteBlockShape(QuasiquoteBlockTestCase):
    """
    Type-1 tests: verify the shape of the intermediate :#block: cons produced
    by running compiled quasiquote-block code (unquote slots filled).
    """

    async def test_static_begin_block_shape(self):
        """
        Static block with no unquotes produces
        (:#block: (begin) (:#line: 42))
        """

        block = _make_block((symbol('begin'),), (42,))
        source = cons(symbol('quasiquote'), block, nil)
        intermediate, _, _, _ = await self.compile_cons_to_source(source)

        self.assertTrue(is_pair(intermediate))
        kw, block_tail = intermediate
        self.assertIs(kw, _keyword_block)
        self.assertTrue(is_pair(block_tail))
        head_args, body_tail = block_tail
        self.assertTrue(is_pair(head_args))
        self.assertEqual(head_args[0], symbol('begin'))
        self.assertEqual(body_tail, cons(cons(_keyword_line, 42, nil), nil))


    async def test_unquote_slot_filled(self):
        """
        A ,x unquote site is filled with the runtime value of x in the
        intermediate source cons
        """

        unquote_x = cons(symbol('unquote'), symbol('x'), nil)
        block = _make_block((symbol('begin'),), (unquote_x,))
        source = cons(symbol('quasiquote'), block, nil)
        intermediate, _, _, _ = await self.compile_cons_to_source(source, x=99)

        self.assertTrue(is_pair(intermediate))
        block_kw, block_tail = intermediate
        self.assertIs(block_kw, _keyword_block)
        _, entries = block_tail
        first_line, _ = entries
        self.assertEqual(first_line, cons(_keyword_line, 99, nil))


    async def test_unquote_splicing_slot_filled(self):
        """
        A ,@forms unquote-splicing site on its own line is spliced into
        that line's :#splice: marker in the intermediate source cons
        """

        splice = cons(symbol('unquote-splicing'), symbol('forms'), nil)
        block = _make_block((symbol('begin'),), (_splice_line(splice),))
        source = cons(symbol('quasiquote'), block, nil)
        forms = cons(10, 20, nil)
        intermediate, _, _, _ = await self.compile_cons_to_source(source, forms=forms)

        self.assertTrue(is_pair(intermediate))
        block_kw, block_tail = intermediate
        self.assertIs(block_kw, _keyword_block)
        _, entries = block_tail
        splice_line, rest = entries
        self.assertIs(rest, nil)
        self.assertEqual(
            splice_line, cons(_kw_type('#splice'), 10, 20, nil))


class TestQuasiquoteBlockTwoPhase(QuasiquoteBlockTestCase):
    """
    Type-2 tests: two-phase compile of quasiquote-block forms.

    Phase 1 compiles and runs the quasiquote-block, producing a :#block: cons
    with slots filled. Phase 2 runs koskari.layout.apply_layout,
    then compiles and runs to obtain the final value.
    """

    async def test_static_begin_block(self):
        """
        Static block with no unquotes; two-phase result is 42
        """

        block = _make_block((symbol('begin'),), (42,))
        source = cons(symbol('quasiquote'), block, nil)
        intermediate, module, mod_ns, compiler = await self.compile_cons_to_source(source)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 42)


    async def test_unquote_in_body(self):
        """
        ,x unquote in body; with x=99 two-phase result is 99
        """

        unquote_x = cons(symbol('unquote'), symbol('x'), nil)
        block = _make_block((symbol('begin'),), (unquote_x,))
        source = cons(symbol('quasiquote'), block, nil)
        intermediate, module, mod_ns, compiler = await self.compile_cons_to_source(
            source, x=99)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 99)


    async def test_unquote_splicing_in_body(self):
        """
        ,@forms splice in body; with forms=(1 2 3) two-phase result is 3
        """

        splice = cons(symbol('unquote-splicing'), symbol('forms'), nil)
        block = _make_block((symbol('begin'),), (_splice_line(splice),))
        source = cons(symbol('quasiquote'), block, nil)
        forms = cons(1, 2, 3, nil)
        intermediate, module, mod_ns, compiler = await self.compile_cons_to_source(
            source, forms=forms)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 3)


    async def test_if_else_peers_true_branch(self):
        """
        begin block with if/else peer siblings; with cond=True result is 1
        """

        unquote_cond = cons(symbol('unquote'), symbol('cond'), nil)
        if_block = _make_block((symbol('if'), unquote_cond), (1,))
        else_block = _make_block((symbol('else'),), (2,))
        outer = _make_block((symbol('begin'),), (if_block, else_block))
        source = cons(symbol('quasiquote'), outer, nil)
        intermediate, module, mod_ns, compiler = await self.compile_cons_to_source(
            source, cond=True)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 1)


    async def test_if_else_peers_false_branch(self):
        """
        begin block with if/else peer siblings; with cond=False result is 2
        """

        unquote_cond = cons(symbol('unquote'), symbol('cond'), nil)
        if_block = _make_block((symbol('if'), unquote_cond), (1,))
        else_block = _make_block((symbol('else'),), (2,))
        outer = _make_block((symbol('begin'),), (if_block, else_block))
        source = cons(symbol('quasiquote'), outer, nil)
        intermediate, module, mod_ns, compiler = await self.compile_cons_to_source(
            source, cond=False)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 2)


class TestQuasiquoteBlockFullStack(QuasiquoteBlockTestCase):
    """
    Full-stack integration tests: read layout source via the default reader,
    compile, run (producing the filled :#block: cons), then apply_layout plus
    compile+run again to obtain the final value.
    """

    async def test_static_begin_block(self):
        """
        `begin: 42 — two-phase result is 42
        """

        src = """
        `begin:
          42
        """
        intermediate, module, mod_ns, compiler = await self.compile_layout_src_to_source(src)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 42)


    async def test_unquote_body(self):
        """
        `begin: ,x — with x=99 two-phase result is 99
        """

        src = """
        `begin:
          ,x
        """
        intermediate, module, mod_ns, compiler = await self.compile_layout_src_to_source(
            src, x=99)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 99)


    async def test_unquote_splicing_body(self):
        """
        `begin: ,@forms — with forms=(1 2 3) two-phase result is 3
        """

        src = """
        `begin:
          ,@forms
        """
        forms = cons(1, 2, 3, nil)
        intermediate, module, mod_ns, compiler = await self.compile_layout_src_to_source(
            src, forms=forms)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 3)


    async def test_if_else_unquote_true(self):
        """
        `begin: if ,cond: ,yes else: ,no — with cond=True two-phase result is 1
        """

        src = """
        `begin:
          if ,cond:
            ,yes
          else:
            ,no
        """
        intermediate, module, mod_ns, compiler = await self.compile_layout_src_to_source(
            src, cond=True, yes=1, no=2)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 1)


    async def test_if_else_unquote_false(self):
        """
        `begin: if ,cond: ,yes else: ,no — with cond=False two-phase result is 2
        """

        src = """
        `begin:
          if ,cond:
            ,yes
          else:
            ,no
        """
        intermediate, module, mod_ns, compiler = await self.compile_layout_src_to_source(
            src, cond=False, yes=1, no=2)
        result = await self.run_source(intermediate, module, mod_ns, compiler)
        self.assertEqual(result, 2)


class TestQuasiquoteRefusesNonPoolData(SpecialsTestCase):

    def check_refused(self, quoted):
        syn = inserting("qql", cons(symbol("quasiquote"), quoted, nil))
        with self.assertRaises(SpecialError):
            self.compile_expr("(qql)", **{"compile/qql": syn})


    def test_refuses_a_list(self):
        self.check_refused([1, 2])


    def test_refuses_a_list_element(self):
        self.check_refused(cons(1, [1, 2], nil))


    def test_refuses_a_list_dotted_tail(self):
        self.check_refused(cons(1, [1, 2]))


# The end.
