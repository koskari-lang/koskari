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
tests.reproducers.test_collect_iterators

The collecting forms over iterators whose steps are Koskari code

Unpacking, a star call, a list splat, a quasiquote splice and apply
take the elements of a generator, or of a class written in Koskari, on
the evaluator that runs the form: a step that awaits suspends the
caller, and the demand path refuses it.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import os
import unittest
from collections import namedtuple

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, apply, demand_call
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'collect_iterators.ki')


def pylogged(log, n):
    """
    A Python generator that records each step it is asked for
    """

    for i in range(n):
        log.append(["py", i])
        yield i


class PyTuple(tuple):
    """
    A tuple whose __iter__ yields other than what it holds
    """

    def __iter__(self):
        return iter((0, 1, 2))


class PyList(list):
    """
    A list whose __iter__ yields other than what it holds
    """

    def __iter__(self):
        return iter((0, 1, 2))


class PlainTuple(tuple):
    """
    A tuple subclass that iterates as a tuple does
    """


class PlainList(list):
    """
    A list subclass that iterates as a list does
    """


class PyListChild(PyList):
    """
    A class that inherits a python __iter__ and writes none
    """


Triple = namedtuple("Triple", "a b c")


class PyRefusing:
    """
    A python class whose __iter__ raises a TypeError of its own
    """

    def __iter__(self):
        raise TypeError("boom")


def pytake(*xs):
    """
    The positionals it was called with
    """

    return xs


class TestCollectIterators(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.collect_iterators')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    # === a generator whose body awaits ===


    async def test_star_call(self):
        ns = await self.load()
        self.assertEqual(await ns['star'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    async def test_star_call_in_tail_position(self):
        ns = await self.load()
        self.assertEqual(
            await ns['star-tail'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    async def test_star_call_of_two_operands(self):
        ns = await self.load()
        res = await ns['star-two'](
            ns['gen'](ns['nap'], 2), ns['gen'](ns['nap'], 2))
        self.assertEqual(res, ("head", 0, 1, 0, 1))


    async def test_star_call_of_a_method(self):
        ns = await self.load()
        self.assertEqual(
            await ns['star-method'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    async def test_star_call_of_a_local(self):
        ns = await self.load()
        self.assertEqual(
            await ns['star-local'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    async def test_star_call_reads_its_callee_first(self):
        ns = await self.load()
        self.assertEqual(await ns['star-rebind'](ns['nap']), (1,))
        self.assertEqual(await ns['star-rebind'](ns['idle']), (1,))


    async def test_unpack(self):
        ns = await self.load()
        self.assertEqual(
            await ns['unpack'](ns['gen'](ns['nap'], 3)), [0, 1, 2])


    async def test_unpack_of_two(self):
        ns = await self.load()
        self.assertEqual(
            await ns['unpack-pair'](ns['gen'](ns['nap'], 2)), [0, 1])


    async def test_unpack_with_a_rest(self):
        ns = await self.load()
        self.assertEqual(
            await ns['unpack-rest'](ns['gen'](ns['nap'], 3)), [0, (1, 2)])


    async def test_unpack_with_a_middle(self):
        ns = await self.load()
        self.assertEqual(
            await ns['unpack-middle'](ns['gen'](ns['nap'], 4)),
            [0, (1, 2), 3])


    async def test_list_splat(self):
        ns = await self.load()
        self.assertEqual(
            await ns['splat'](ns['gen'](ns['nap'], 3)), [9, 0, 1, 2, 8])


    async def test_splice(self):
        ns = await self.load()
        res = await ns['splice'](ns['gen'](ns['nap'], 3))
        self.assertEqual(str(res), "(a 0 1 2 z)")


    async def test_splice_of_two_operands(self):
        ns = await self.load()
        res = await ns['splice-two'](
            ns['gen'](ns['nap'], 2), ns['gen'](ns['nap'], 2))
        self.assertEqual(str(res), "(0 1 mid 0 1)")


    async def test_splice_with_a_tail(self):
        ns = await self.load()
        res = await ns['splice-tail'](ns['gen'](ns['nap'], 3))
        self.assertEqual(str(res), "(a 0 1 2 . z)")


    async def test_bracket_splice(self):
        ns = await self.load()
        res = await ns['splice-bracket'](ns['gen'](ns['nap'], 3))
        self.assertEqual(str(res), "[a 0 1 2]")


    async def test_apply(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-it'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    async def test_apply_in_tail_position(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-tail'](ns['gen'](ns['nap'], 3)), (0, 1, 2))


    # === classes written in Koskari ===


    async def test_async_class(self):
        ns = await self.load()
        for name, want in (
                ('star', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('splat', [9, 0, 1, 2, 8]),
                ('apply-it', (0, 1, 2))):
            with self.subTest(form=name):
                self.assertEqual(
                    await ns[name](ns['Async'](ns['nap'])), want)


    async def test_sync_class(self):
        ns = await self.load()
        for name, want in (
                ('star', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('splat', [9, 0, 1, 2, 8]),
                ('apply-it', (0, 1, 2))):
            with self.subTest(form=name):
                self.assertEqual(
                    await ns[name](ns['Sync'](ns['idle'])), want)


    async def test_sync_class_refuses_suspension(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            await ns['star'](ns['Sync'](ns['nap']))


    async def test_iterable_class(self):
        ns = await self.load()
        for name, want in (
                ('star', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('splat', [9, 0, 1, 2, 8]),
                ('apply-it', (0, 1, 2))):
            with self.subTest(form=name):
                self.assertEqual(
                    await ns[name](ns['Source'](ns['nap'])), want)


    async def check_generator_method_class(self, src):
        ns = await self.load()

        for name, want in (
                ('star', (0, 1, 2)),
                ('star-tail', (0, 1, 2)),
                ('star-method', (0, 1, 2)),
                ('star-local', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('unpack-rest', [0, (1, 2)]),
                ('splat', [9, 0, 1, 2, 8]),
                ('apply-it', (0, 1, 2)),
                ('apply-tail', (0, 1, 2))):
            with self.subTest(form=name):
                self.assertEqual(await ns[name](src(ns)), want)

        with self.subTest(form='star-two'):
            self.assertEqual(
                await ns['star-two'](src(ns), src(ns)),
                ("head", 0, 1, 2, 0, 1, 2))

        for name, want in (
                ('splice', "(a 0 1 2 z)"),
                ('splice-tail', "(a 0 1 2 . z)"),
                ('splice-bracket', "[a 0 1 2]")):
            with self.subTest(form=name):
                self.assertEqual(str(await ns[name](src(ns))), want)

        with self.subTest(form='splice-two'):
            res = await ns['splice-two'](src(ns), src(ns))
            self.assertEqual(str(res), "(0 1 2 mid 0 1 2)")


    async def test_generator_iter_class(self):
        await self.check_generator_method_class(
            lambda ns: ns['Yielding'](ns['idle']))


    async def test_generator_iter_class_refuses_suspension(self):
        # __iter__ is a demand method: its generator is stepped on the
        # demand path by every collecting form
        ns = await self.load()
        for name in (
                'star', 'star-tail', 'star-method', 'star-local',
                'unpack', 'unpack-rest', 'splat', 'apply-it',
                'apply-tail', 'splice', 'splice-tail', 'splice-bracket'):
            with self.subTest(form=name):
                with self.assertRaises(KoskariSyncViolation):
                    await ns[name](ns['Yielding'](ns['nap']))


    async def test_generator_aiter_class(self):
        # the generator of an __aiter__ may wait in every form
        await self.check_generator_method_class(
            lambda ns: ns['AsyncYielding'](ns['nap']))


    async def test_generator_iter_class_from_python(self):
        ns = await self.load()
        obj = ns['Yielding'](ns['idle'])
        self.assertEqual(tuple(obj), (0, 1, 2))
        self.assertEqual(list(obj), [0, 1, 2])
        a, b, c = obj
        self.assertEqual([a, b, c], [0, 1, 2])
        self.assertEqual([x for x in obj], [0, 1, 2])
        with self.assertRaises(KoskariSyncViolation):
            tuple(ns['Yielding'](ns['nap']))


    async def test_tuple_subclass_with_generator_iter(self):
        ns = await self.load()

        def src():
            return ns['Stacked']((7, 8, 9))

        for name, want in (
                ('apply-it', (0, 1, 2)),
                ('apply-tail', (0, 1, 2)),
                ('star', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('splat', [9, 0, 1, 2, 8])):
            with self.subTest(form=name):
                self.assertEqual(await ns[name](src()), want)

        with self.subTest(form='splice'):
            self.assertEqual(str(await ns['splice'](src())), "(a 0 1 2 z)")


    async def test_apply_honours_a_python_iter_on_a_subclass(self):
        ns = await self.load()
        for cls in (PyTuple, PyList):
            for name in ('apply-it', 'apply-tail'):
                with self.subTest(cls=cls.__name__, form=name):
                    self.assertEqual(
                        await ns[name](cls((7, 8, 9))), (0, 1, 2))
            with self.subTest(cls=cls.__name__, form='python apply'):
                self.assertEqual(apply(pytake, cls((7, 8, 9))), (0, 1, 2))


    async def test_a_subclass_iterates_as_its_builtin_base(self):
        ns = await self.load()
        for make in (Triple._make, PlainTuple, PlainList):
            src = make((7, 8, 9))
            for name, want in (
                    ('apply-it', (7, 8, 9)),
                    ('star', (7, 8, 9)),
                    ('unpack', [7, 8, 9]),
                    ('splat', [9, 7, 8, 9, 8])):
                with self.subTest(cls=type(src).__name__, form=name):
                    self.assertEqual(await ns[name](src), want)
            with self.subTest(cls=type(src).__name__, form='splice'):
                self.assertEqual(
                    str(await ns['splice'](src)), "(a 7 8 9 z)")


    async def test_an_inherited_python_iter_is_honoured(self):
        ns = await self.load()
        for name, want in (
                ('apply-it', (0, 1, 2)),
                ('star', (0, 1, 2)),
                ('unpack', [0, 1, 2]),
                ('splat', [9, 0, 1, 2, 8])):
            with self.subTest(form=name):
                self.assertEqual(
                    await ns[name](PyListChild((7, 8, 9))), want)
        with self.subTest(form='splice'):
            self.assertEqual(
                str(await ns['splice'](PyListChild((7, 8, 9)))),
                "(a 0 1 2 z)")


    async def test_iterator_with_another_iter(self):
        ns = await self.load()
        want = tuple(ns['Twin']())
        self.assertEqual(want, (10, 20, 30))
        self.assertEqual(await ns['each'](ns['Twin']()), list(want))
        self.assertEqual(await ns['star'](ns['Twin']()), want)
        self.assertEqual(await ns['apply-it'](ns['Twin']()), want)
        self.assertEqual(
            await ns['splat'](ns['Twin']()), [9, *want, 8])


    # === what stays as it was ===


    async def test_demand_path_refuses_suspension(self):
        ns = await self.load()
        for name in ('star', 'unpack', 'splat', 'splice', 'apply-it'):
            with self.subTest(form=name):
                with self.assertRaises(KoskariSyncViolation):
                    demand_call(ns[name], ns['gen'](ns['nap'], 3))
                with self.assertRaises(KoskariSyncViolation):
                    demand_call(ns[name], ns['Yielding'](ns['nap']))


    async def test_demand_path_collects(self):
        ns = await self.load()
        self.assertEqual(
            demand_call(ns['star'], ns['gen'](ns['idle'], 3)), (0, 1, 2))
        self.assertEqual(
            demand_call(ns['unpack'], ns['gen'](ns['idle'], 3)), [0, 1, 2])


    async def test_unpack_stops_at_the_extra_element(self):
        ns = await self.load()
        log = []
        with self.assertRaisesRegex(
                ValueError, r"too many values to unpack \(expected 2\)"):
            await ns['unpack-pair'](ns['logged'](log, 5))
        self.assertEqual(log, [["ki", 0], ["ki", 1], ["ki", 2]])


    async def test_unpack_of_too_few(self):
        ns = await self.load()
        with self.assertRaisesRegex(
                ValueError,
                r"not enough values to unpack \(expected 3, got 2\)"):
            await ns['unpack'](ns['gen'](ns['nap'], 2))


    async def test_operands_are_read_in_order(self):
        ns = await self.load()
        log = []
        res = await ns['star-two'](pylogged(log, 2), ns['logged'](log, 2))
        self.assertEqual(res, ("head", 0, 1, 0, 1))
        self.assertEqual(
            log, [["py", 0], ["py", 1], ["ki", 0], ["ki", 1]])

        log = []
        res = await ns['splice-two'](pylogged(log, 2), ns['logged'](log, 2))
        self.assertEqual(str(res), "(0 1 mid 0 1)")
        self.assertEqual(
            log, [["py", 0], ["py", 1], ["ki", 0], ["ki", 1]])


    async def test_an_error_while_iterating_is_raised_as_itself(self):
        ns = await self.load()

        def failing():
            yield 1
            raise TypeError("from the iterator")

        with self.assertRaisesRegex(TypeError, "from the iterator"):
            await ns['star'](failing())
        with self.assertRaisesRegex(TypeError, "must be an iterable"):
            await ns['star'](5)


    async def test_a_class_with_no_iter_is_refused_as_any_non_iterable(self):
        ns = await self.load()

        async def refusal(form, operand):
            with self.assertRaises(TypeError) as caught:
                await ns[form](operand)
            return str(caught.exception)

        for form in ('star', 'star-tail', 'splat', 'apply-it', 'apply-tail',
                     'unpack', 'unpack-rest', 'splice'):
            with self.subTest(form=form):
                plain = await refusal(form, 5)
                self.assertIn("int", plain)
                self.assertEqual(
                    await refusal(form, ns['NextOnly']()),
                    plain.replace("int", "NextOnly"))


    async def test_a_type_error_from_a_python_iter_is_raised_as_itself(self):
        ns = await self.load()
        for form in ('star', 'star-tail', 'splat', 'apply-it', 'apply-tail',
                     'unpack', 'unpack-rest', 'splice'):
            with self.subTest(form=form):
                with self.assertRaises(TypeError) as caught:
                    await ns[form](PyRefusing())
                self.assertEqual(str(caught.exception), "boom")


    # === a continuation captured during the collection ===


    async def test_each_application_keeps_the_leading_elements(self):
        ns = await self.load()
        self.assertEqual(
            await ns['reapply'](ns['star']),
            [(1, 2, 3), (1, 2, 30), (1, 2, 40)])
        self.assertEqual(
            await ns['reapply'](ns['unpack']),
            [[1, 2, 3], [1, 2, 30], [1, 2, 40]])
        self.assertEqual(
            await ns['reapply'](ns['unpack-rest']),
            [[1, (2, 3)], [1, (2, 30)], [1, (2, 40)]])
        self.assertEqual(
            await ns['reapply'](ns['apply-it']),
            [(1, 2, 3), (1, 2, 30), (1, 2, 40)])
        self.assertEqual(
            [str(res) for res in await ns['reapply'](ns['splice'])],
            ["(a 1 2 3 z)", "(a 1 2 30 z)", "(a 1 2 40 z)"])


    async def test_list_literal_is_built_for_each_application(self):
        ns = await self.load()
        cases = (
            ('literal-short', [0, 2], [0, 3]),
            ('literal-long',
             [0, 1, 2, 3, 4, 5, 0, 2, 8, 9],
             [0, 1, 2, 3, 4, 5, 0, 3, 8, 9]),
            ('literal-run-after-seed',
             [0, 1, 2, 3, 4, 5, 0, 0, 2],
             [0, 1, 2, 3, 4, 5, 0, 0, 3]),
            ('literal-splat-operand', [0, 2, 9], [0, 3, 9]),
            ('literal-splat-step', [0, 1, 2, 9], [0, 1, 3, 9]),
            ('literal-splat-first', [1, 2, 9, 1], [1, 3, 9, 1]),
            ('literal-splat-last', [0, 0, 1, 2], [0, 0, 1, 3]))
        for name, second, third in cases:
            with self.subTest(literal=name):
                got = await ns['applied-twice'](ns[name])
                self.assertEqual(got, (second, third))
                self.assertIsNot(got[0], got[1])


    async def test_tuple_literal_is_built_for_each_application(self):
        ns = await self.load()
        got = await ns['applied-twice'](ns['tuple-splat-step'])
        self.assertEqual(got, ((0, 1, 2, 9), (0, 1, 3, 9)))
        got = await ns['applied-twice'](ns['tuple-plain'])
        self.assertEqual(got, ((0, 0, 2, 9), (0, 0, 3, 9)))


    async def applied_cases(self, cases):
        ns = await self.load()
        for name, second, third in cases:
            with self.subTest(form=name):
                got = await ns['applied-twice'](ns[name])
                self.assertEqual(got, (second, third))
                self.assertIsNot(got[0], got[1])


    async def test_quasiquote_is_built_for_each_application(self):
        await self.applied_cases((
            ('quasi-unquote', "(a 0 2 z)", "(a 0 3 z)"),
            ('quasi-splice-operand', "(a 0 2 z)", "(a 0 3 z)"),
            ('quasi-splice-step', "(a 1 2 z)", "(a 1 3 z)")))


    async def test_set_and_dict_are_built_for_each_application(self):
        await self.applied_cases((
            ('set-plain', {0, 2, 9}, {0, 3, 9}),
            ('set-splat-step', {0, 1, 2, 9}, {0, 1, 3, 9}),
            ('dict-value',
             {"a": 0, "b": 2, "c": 9}, {"a": 0, "b": 3, "c": 9}),
            ('dict-splat-operand',
             {"a": 0, "c": 0, "b": 2}, {"a": 0, "c": 0, "b": 3})))


    async def test_call_arguments_are_built_for_each_application(self):
        await self.applied_cases((
            ('call-positional', ((0, 0, 2, 9), {}), ((0, 0, 3, 9), {})),
            ('call-splat-operand',
             ((0, 0, 2, 9), {}), ((0, 0, 3, 9), {})),
            ('call-splat-step', ((0, 1, 2, 9), {}), ((0, 1, 3, 9), {})),
            ('call-two-splats',
             ((0, 0, 1, 2, 9), {}), ((0, 0, 1, 3, 9), {})),
            ('call-keyword-value',
             ((0,), {"a": 0, "b": 2}), ((0,), {"a": 0, "b": 3})),
            ('call-keyword-splat-operand',
             ((0,), {"a": 5, "b": 2}), ((0,), {"a": 5, "b": 3})),
            # the keyword splat is evaluated after the positional one
            # is stepped, so it sees the continuation already kept
            ('call-splat-step-and-keywords',
             ((1, 2), {"b": 1}), ((1, 3), {"b": 1}))))


    async def test_list_append_reaches_the_list_an_expression_gives(self):
        ns = await self.load()
        result, items = await ns['append-to-held'](7)
        self.assertIsNone(result)
        self.assertEqual(items, [7])
        mine = [1]
        also_mine = mine
        self.assertIsNone(await ns['append-to-expression'](mine, 2))
        self.assertIs(mine, also_mine)
        self.assertEqual(mine, [1, 2])


    async def test_list_append_refuses_what_is_not_a_list(self):
        ns = await self.load()
        with self.assertRaisesRegex(
                TypeError, "#list-append requires a list, not tuple"):
            await ns['append-to-expression']((1,), 2)


    async def test_a_freed_continuation_leaves_a_running_step(self):
        ns = await self.load()
        cases = (
            ('star', (1, 20, 3, 4, 5)),
            ('apply-it', (1, 20, 3, 4, 5)),
            ('unpack-rest', [1, (20, 3, 4, 5)]))
        for name, result in cases:
            with self.subTest(form=name):
                self.assertEqual(
                    await ns['freed-in-a-step'](ns[name]),
                    ["aborted", result, ["refused"]])


    async def test_an_unapplied_continuation_gives_the_iterator_back(self):
        ns = await self.load()
        for name in ('star', 'apply-it', 'unpack-rest'):
            with self.subTest(form=name):
                self.assertEqual(
                    await ns['discarded'](ns[name]), ["aborted", 3])


    # === the other protocol's end is no end ===


    async def test_wrong_end_propagates(self):
        ns = await self.load()
        for form in ('each', 'unpack-pair', 'star', 'splat', 'apply-it',
                     'splice'):
            for cls, end in (('WrongSync', StopAsyncIteration),
                             ('WrongAsync', StopIteration)):
                with self.subTest(form=form, cls=cls):
                    self.assertEqual(
                        await ns['caught'](ns[form], ns[cls]()),
                        ["raised", end])


    async def test_mapped_function_end(self):
        ns = await self.load()
        with self.subTest(fn='stop-async'):
            self.assertEqual(
                await ns['caught'](ns['splat-mapped'], ns['stop-async']),
                ["raised", StopAsyncIteration])
        with self.subTest(fn='stop-sync'):
            self.assertEqual(
                await ns['caught'](ns['splat-mapped'], ns['stop-sync']),
                ["value", [0]])


# The end.
