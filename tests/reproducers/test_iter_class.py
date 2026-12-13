# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
tests.reproducers.test_iter_class

Full-stack reproducer: an iterator written as a Koskari class is
stepped on its caller's evaluator. Its sync methods are a demand path
for every caller, and its async methods suspend the caller unless the
caller is itself under demand.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import collections
import gc
import os
import sys
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'iter_class.ki')


async def quick():
    """
    An awaitable that finishes without suspending
    """

    return None


class PyAsyncOnly:
    """
    An iterator with only the async step
    """

    def __init__(self):
        self.n = 0

    async def __anext__(self):
        self.n += 1
        if self.n > 2:
            raise StopAsyncIteration
        return self.n


class PyAiterGivesFive:

    def __aiter__(self):
        return 5


class PyAiterGivesSync:

    def __aiter__(self):
        return iter([1, 2])


class PyIterGivesAsync:

    def __iter__(self):
        return PyAsyncOnly()


class PyIterGivesHeld:

    def __init__(self, held):
        self.held = held

    def __iter__(self):
        return self.held


class TestIterClass(unittest.IsolatedAsyncioTestCase):
    """
    The sync and async methods of a Koskari class iterator
    """

    async def load(self):
        mod = new_module('tests.reproducers.iter_class')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    # === the sync methods: demand begins at the method ===


    async def test_next(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(await ns['next-all'](it), [1, 2, 3, "end"])


    async def test_next_runs_on_the_callers_evaluator(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(await ns['next-leveled'](it), 10)


    async def test_next_refuses_suspension(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['next-all'](it)


    async def test_next_takes_an_await_that_does_not_suspend(self):
        ns = await self.load()
        it = ns['Sync'](quick)
        self.assertEqual(await ns['next-all'](it), [1, 2, 3, "end"])


    async def test_next_end_carries_its_value(self):
        ns = await self.load()
        self.assertEqual(
            await ns['next-to-end'](ns['Returner']()), ["stop", 9])


    async def test_for_each(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(await ns['collect'](it), [1, 2, 3])


    async def test_for_each_refuses_suspension(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['collect'](it)


    async def test_transform_source(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(await ns['collect-mapped'](it), [101, 102, 103])


    async def test_inherited_next(self):
        ns = await self.load()
        it = ns['Inherits'](ns['idle'])
        self.assertEqual(await ns['next-leveled'](it), 10)
        self.assertEqual(await ns['collect'](it), [2, 3])


    async def test_next_replaced_on_the_class(self):
        ns = await self.load()
        cls = ns['Inherits']
        it = cls(ns['idle'])
        self.assertEqual(await ns['next-leveled'](it), 10)
        cls.__next__ = lambda self: 42
        self.assertEqual(await ns['next-leveled'](it), 42)


    # === a method found where it is used, however the class got it ===


    async def check_steps(self, ns, make, expected):
        """
        Every way a caller steps make()'s iterator runs its method on
        the caller's evaluator, shown by the caller's level reaching
        it. expected is the whole iteration under that level
        """

        self.assertEqual(await ns['next-leveled'](make()), expected[0])
        self.assertEqual(await ns['collect-leveled'](make()), expected)
        self.assertEqual(await ns['relay-leveled'](make()), expected)
        self.assertEqual(await ns['unpack-leveled'](make()), expected)


    async def test_koskari_next_set_on_the_class_later(self):
        ns = await self.load()
        cls = ns['Inherits']
        cls.__next__ = ns['late-next']
        await self.check_steps(ns, lambda: cls(ns['idle']), [1000, 2000])


    async def test_koskari_next_replaced_after_a_step(self):
        ns = await self.load()
        cls = ns['Inherits']
        it = cls(ns['idle'])
        self.assertEqual(await ns['next-leveled'](it), 10)
        cls.__next__ = ns['late-next']
        self.assertEqual(await ns['next-leveled'](it), 2000)


    async def test_python_iterable_hands_out_a_koskari_iterator(self):
        ns = await self.load()

        class Wraps:
            def __iter__(self):
                return ns['Sync'](ns['idle'])

        for name in ('unpack-leveled', 'star-leveled', 'apply-leveled',
                     'targets-leveled', 'collect-leveled'):
            with self.subTest(form=name):
                self.assertEqual(await ns[name](Wraps()), [10, 20, 30])


    async def test_builtin_iter_subclasses_collect_as_before(self):
        ns = await self.load()

        class Numbers(list):
            pass

        Triple = collections.namedtuple('Triple', 'a b c')

        for operand in (Numbers([1, 2, 3]), Triple(1, 2, 3)):
            for name in ('unpack-leveled', 'star-leveled', 'apply-leveled',
                         'targets-leveled'):
                with self.subTest(form=name, kind=type(operand).__name__):
                    self.assertEqual(await ns[name](operand), [1, 2, 3])


    # === a transform's source ===


    async def test_transform_acquires_its_source_in_the_evaluator(self):
        ns = await self.load()
        cases = (
            ('mapped-of', [10, 20, 30]),
            ('filtered-of', [10, 20, 30]),
            ('zipped-of', [(10, 7), (20, 8), (30, 9)]),
            ('sliced-of', [10, 20]),
            ('chained-of', [0, 10, 20, 30]))
        for name, expected in cases:
            with self.subTest(transform=name):
                src = ns['Acquired'](ns['idle'])
                self.assertEqual(
                    await ns['over-leveled'](ns[name], src), expected)
                self.assertEqual(src.seen, 10)


    async def test_transform_acquires_an_async_source_the_same(self):
        ns = await self.load()
        src = ns['AsyncAcquired'](ns['idle'])
        self.assertEqual(
            await ns['over-leveled'](ns['mapped-of'], src), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_transform_source_is_acquired_at_the_first_step(self):
        ns = await self.load()
        for name in ('mapped-of', 'filtered-of', 'zipped-of', 'sliced-of'):
            with self.subTest(transform=name):
                src = ns['Acquired'](ns['idle'])
                self.assertEqual(
                    await ns['built-then-stepped'](ns[name], src),
                    [None, 1])


    async def test_transform_source_that_is_no_iterator(self):
        ns = await self.load()
        built = await ns['mapped-of'](ns['Broken']())
        with self.assertRaisesRegex(TypeError, "non-iterator"):
            await ns['collect'](built)


    async def test_transform_refuses_a_non_iterable_when_built(self):
        ns = await self.load()
        for name in ('mapped-of', 'filtered-of', 'zipped-of', 'sliced-of'):
            with self.subTest(transform=name):
                with self.assertRaises(TypeError):
                    await ns[name](5)


    def rebinding(self, late):
        """
        An iterator whose first step sets late as its class's __next__
        """

        class Rebinds:
            def __init__(self):
                self.n = 0

            def __iter__(self):
                return self

            def __next__(self):
                type(self).__next__ = late
                return "python"

        return Rebinds()


    async def test_next_replaced_while_a_loop_runs(self):
        ns = await self.load()
        it = self.rebinding(ns['late-next'])
        self.assertEqual(await ns['collect'](it), ["python", 100, 200])


    async def test_next_replaced_while_a_delegation_runs(self):
        ns = await self.load()
        it = self.rebinding(ns['late-next'])
        self.assertEqual(
            await ns['collect'](ns['relay'](it)), ["python", 100, 200])


    async def test_class_replaced_while_a_loop_runs(self):
        ns = await self.load()
        late = ns['late-next']

        class Later:
            def __iter__(self):
                return self

        Later.__next__ = late

        class First:
            def __init__(self):
                self.n = 0

            def __iter__(self):
                return self

            def __next__(self):
                self.__class__ = Later
                return "python"

        self.assertEqual(await ns['collect'](First()), ["python", 100, 200])


    async def test_python_subclass_inherits_next(self):
        ns = await self.load()

        class Declared(ns['Sync']):
            pass

        await self.check_steps(
            ns, lambda: Declared(ns['idle']), [10, 20, 30])


    async def test_python_subclass_overrides_next(self):
        ns = await self.load()

        class Declared(ns['Sync']):
            def __next__(self):
                if self.n >= 2:
                    raise StopIteration
                self.n += 1
                return 42

        await self.check_steps(ns, lambda: Declared(ns['idle']), [42, 42])


    async def test_python_class_holding_a_koskari_next(self):
        ns = await self.load()

        class Declared:
            def __init__(self):
                self.n = 0

            def __iter__(self):
                return self

        Declared.__next__ = ns['late-next']
        await self.check_steps(ns, Declared, [1000, 2000])


    async def test_koskari_anext_set_on_the_class_later(self):
        ns = await self.load()
        cls = ns['Async']
        cls.__anext__ = ns['late-anext']
        await self.check_steps(ns, lambda: cls(ns['nap']), [1000, 2000])


    async def test_python_class_holding_a_koskari_anext(self):
        ns = await self.load()
        nap = ns['nap']

        class Declared:
            def __init__(self):
                self.n = 0
                self.pause = nap

            def __aiter__(self):
                return self

        Declared.__anext__ = ns['late-anext']
        await self.check_steps(ns, Declared, [1000, 2000])


    async def test_koskari_iter_set_on_the_class_later(self):
        ns = await self.load()
        cls = ns['Acquired']
        cls.__iter__ = ns['late-iter']
        src = cls(ns['idle'])
        self.assertEqual(await ns['collect-leveled'](src), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_koskari_aiter_set_on_the_class_later(self):
        ns = await self.load()
        cls = ns['AsyncAcquired']
        cls.__aiter__ = ns['late-aiter']
        src = cls(ns['idle'])
        self.assertEqual(await ns['collect-leveled'](src), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_send(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(await ns['send-one'](it, 5), ["sent", 5])


    async def test_send_suspends_its_caller(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        self.assertEqual(await ns['send-one'](it, 5), ["sent", 5])


    async def test_demand_send_refuses_suspension(self):
        ns = await self.load()
        it = ns['Demanded'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['send-one'](it, 5)


    async def test_throw(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")),
            ["thrown", "boom"])


    async def test_throw_suspends_its_caller(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")),
            ["thrown", "boom"])


    async def test_demand_throw_refuses_suspension(self):
        ns = await self.load()
        it = ns['Demanded'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['throw-one'](it, ValueError("boom"))


    async def test_close(self):
        ns = await self.load()
        it = ns['Sync'](ns['idle'])
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(it.log, ["closed"])


    async def test_close_suspends_its_caller(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(it.log, ["closed"])


    async def test_demand_close_refuses_suspension(self):
        ns = await self.load()
        it = ns['Demanded'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['close-one'](it)


    # === a verb under the other protocol's name ===


    async def test_verbs_find_the_sync_names_on_an_async_iterator(self):
        ns = await self.load()
        for pause in ('idle', 'nap'):
            with self.subTest(pause=pause):
                it = ns['AsyncPlainNames'](ns[pause])
                self.assertEqual(await ns['send-one'](it, 5), ["send", 5])
                self.assertEqual(
                    await ns['throw-one'](it, ValueError("boom")),
                    ["throw", "boom"])
                self.assertIsNone(await ns['close-one'](it))
                self.assertEqual(it.log, ["close"])


    async def test_verbs_find_the_async_names_on_a_sync_iterator(self):
        ns = await self.load()
        for pause in ('idle', 'nap'):
            with self.subTest(pause=pause):
                it = ns['SyncAsyncNames'](ns[pause])
                self.assertEqual(await ns['send-one'](it, 5), ["asend", 5])
                self.assertEqual(
                    await ns['throw-one'](it, ValueError("boom")),
                    ["athrow", "boom"])
                self.assertIsNone(await ns['close-one'](it))
                self.assertEqual(it.log, ["aclose"])


    async def test_verbs_find_the_other_name_under_demand(self):
        ns = await self.load()
        it = ns['AsyncPlainNames'](ns['idle'])
        self.assertEqual(demand_call(ns['send-one'], it, 5), ["send", 5])
        it = ns['SyncAsyncNames'](ns['idle'])
        self.assertEqual(demand_call(ns['send-one'], it, 5), ["asend", 5])
        self.assertIsNone(demand_call(ns['close-one'], it))
        self.assertEqual(it.log, ["aclose"])


    async def test_one_site_takes_both_names(self):
        ns = await self.load()
        its = [ns['Sync'](ns['idle']), ns['AsyncPlainNames'](ns['idle']),
               ns['SyncAsyncNames'](ns['idle']), ns['Sync'](ns['idle'])]
        got = [await ns['send-one'](it, 5) for it in its]
        self.assertEqual(
            got, [["sent", 5], ["send", 5], ["asend", 5], ["sent", 5]])


    # === the sync methods from Python ===


    async def test_python_steps_the_sync_methods(self):
        ns = await self.load()
        it = ns['Demanded'](ns['idle'])
        self.assertEqual(list(it), [1, 2, 3])
        self.assertEqual(it.send(5), ["sent", 5])
        self.assertEqual(it.throw(ValueError("boom")), ["thrown", "boom"])
        self.assertEqual(it.close(), "done")


    async def test_python_awaits_the_plain_verbs(self):
        ns = await self.load()
        it = ns['Sync'](ns['nap'])
        self.assertEqual(await it.send(5), ["sent", 5])
        self.assertEqual(
            await it.throw(ValueError("boom")), ["thrown", "boom"])
        self.assertEqual(await it.close(), "done")


    async def test_python_next_refuses_suspension(self):
        ns = await self.load()
        it = ns['Demanded'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            next(it)
        with self.assertRaises(KoskariSyncViolation):
            it.send(5)


    # === the async methods: no demand of their own ===


    async def test_anext_suspends_its_caller(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        self.assertEqual(await ns['next-all'](it), [1, 2, 3, "end"])


    async def test_anext_runs_on_the_callers_evaluator(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        self.assertEqual(await ns['next-leveled'](it), 10)


    async def test_async_for_each(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        self.assertEqual(await ns['collect'](it), [1, 2, 3])


    async def test_async_transform_source(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        self.assertEqual(await ns['collect-mapped'](it), [101, 102, 103])


    async def test_asend_athrow_aclose_suspend_their_caller(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        self.assertEqual(await ns['send-one'](it, 5), ["sent", 5])
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")),
            ["thrown", "boom"])
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(it.log, ["closed"])


    async def test_python_steps_the_async_methods(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        out = []
        async for x in it:
            out.append(x)
        self.assertEqual(out, [1, 2, 3])
        self.assertEqual(await it.asend(5), ["sent", 5])


    # === the acquire: __iter__ and __aiter__ are demand paths ===


    async def test_iter_runs_on_the_callers_evaluator(self):
        ns = await self.load()
        src = ns['Acquired'](ns['idle'])
        self.assertEqual(await ns['collect-leveled'](src), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_iter_refuses_suspension(self):
        ns = await self.load()
        src = ns['Acquired'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['collect'](src)


    async def test_iter_special(self):
        ns = await self.load()
        src = ns['Acquired'](ns['idle'])
        it = await ns['iter-of'](src)
        self.assertIsInstance(it, ns['Sync'])


    async def test_iter_must_return_an_iterator(self):
        ns = await self.load()
        with self.assertRaisesRegex(TypeError, "non-iterator"):
            await ns['collect'](ns['Broken']())
        with self.assertRaisesRegex(TypeError, "non-iterator"):
            await ns['iter-of'](ns['Broken']())


    async def test_iter_as_a_value(self):
        ns = await self.load()
        for form in ('iter-value-of', 'iter-applied'):
            with self.subTest(form=form):
                it = await ns[form](ns['Acquired'](ns['idle']))
                self.assertIsInstance(it, ns['Sync'])
                it = await ns[form](ns['AsyncAcquired'](ns['idle']))
                self.assertIsInstance(it, ns['Async'])
                sync = ns['Sync'](ns['idle'])
                self.assertIs(await ns[form](sync), sync)


    async def test_iter_as_a_value_runs_on_the_callers_evaluator(self):
        ns = await self.load()
        for cls in ('Acquired', 'AsyncAcquired'):
            with self.subTest(cls=cls):
                src = ns[cls](ns['idle'])
                await ns['iter-value-leveled'](src)
                self.assertEqual(src.seen, 10)


    async def test_iter_as_a_value_refuses_suspension(self):
        ns = await self.load()
        for cls in ('Acquired', 'AsyncAcquired'):
            with self.subTest(cls=cls):
                with self.assertRaises(KoskariSyncViolation):
                    await ns['iter-value-of'](ns[cls](ns['nap']))


    async def test_iter_as_a_value_must_return_an_iterator(self):
        ns = await self.load()
        with self.assertRaisesRegex(TypeError, "non-iterator"):
            await ns['iter-value-of'](ns['Broken']())


    async def test_iter_as_a_value_takes_aiter_alone(self):
        ns = await self.load()

        class Declared:
            def __aiter__(self):
                return self

            async def __anext__(self):
                raise StopAsyncIteration

        src = Declared()
        self.assertIs(await ns['iter-value-of'](src), src)


    async def test_aiter_runs_on_the_callers_evaluator(self):
        ns = await self.load()
        src = ns['AsyncAcquired'](ns['idle'])
        self.assertEqual(await ns['collect-leveled'](src), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_aiter_refuses_suspension(self):
        ns = await self.load()
        src = ns['AsyncAcquired'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            await ns['collect'](src)


    async def test_aiter_as_a_transform_source(self):
        ns = await self.load()
        src = ns['AsyncAcquired'](ns['idle'])
        self.assertEqual(await ns['collect-mapped'](src), [101, 102, 103])


    async def test_python_async_for_over_aiter(self):
        ns = await self.load()
        src = ns['AsyncAcquired'](ns['idle'])
        out = []
        async for x in src:
            out.append(x)
        self.assertEqual(out, [1, 2, 3])


    async def test_python_for_over_iter(self):
        ns = await self.load()
        self.assertEqual(list(ns['Acquired'](ns['idle'])), [1, 2, 3])


    # === a caller already under demand ===


    async def test_demand_caller_inherits_into_anext(self):
        ns = await self.load()
        it = ns['Async'](ns['idle'])
        self.assertEqual(
            demand_call(ns['next-all'], it), [1, 2, 3, "end"])


    async def test_demand_caller_anext_refuses_suspension(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['next-all'], it)


    async def test_demand_caller_asend_refuses_suspension(self):
        ns = await self.load()
        it = ns['Async'](ns['nap'])
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['send-one'], it, 5)


    # === a class with both families ===


    async def test_both_prefers_async(self):
        ns = await self.load()
        it = ns['Both'](ns['nap'])
        self.assertEqual(
            await ns['next-all'](it),
            [["async", 1], ["async", 2], ["async", 3], "end"])


    async def test_both_for_each_prefers_async(self):
        ns = await self.load()
        it = ns['Both'](ns['nap'])
        self.assertEqual(
            await ns['collect'](it),
            [["async", 1], ["async", 2], ["async", 3]])


    async def test_both_send_prefers_async(self):
        ns = await self.load()
        it = ns['Both'](ns['nap'])
        self.assertEqual(await ns['send-one'](it, 5), ["asent", 5])


    async def test_both_under_demand_prefers_sync(self):
        ns = await self.load()
        it = ns['Both'](ns['idle'])
        self.assertEqual(
            demand_call(ns['next-all'], it), [1, 2, 3, "end"])


    async def test_both_for_each_under_demand_prefers_sync(self):
        ns = await self.load()
        it = ns['Both'](ns['idle'])
        self.assertEqual(demand_call(ns['collect'], it), [1, 2, 3])


    async def test_both_send_under_demand_prefers_sync(self):
        ns = await self.load()
        it = ns['Both'](ns['idle'])
        self.assertEqual(
            demand_call(ns['send-one'], it, 5), ["sent", 5])


    # === the other protocol's end is no end ===


    async def assert_wrong_end(self, form):
        ns = await self.load()
        for cls, end in (('WrongSync', StopAsyncIteration),
                         ('WrongAsync', StopIteration)):
            with self.subTest(form=form, cls=cls):
                self.assertEqual(
                    await ns['caught'](ns[form], ns[cls]()),
                    ["raised", end])


    async def test_for_each_wrong_end(self):
        await self.assert_wrong_end('collect')


    async def test_next_wrong_end(self):
        await self.assert_wrong_end('third')


    async def test_next_default_wrong_end(self):
        await self.assert_wrong_end('third-or')


    async def test_called_next_wrong_end(self):
        await self.assert_wrong_end('apply-third')


    async def test_called_next_default_wrong_end(self):
        await self.assert_wrong_end('apply-third-or')


    async def test_send_wrong_end(self):
        await self.assert_wrong_end('send-five')
        await self.assert_wrong_end('apply-send-five')


    async def test_throw_wrong_end(self):
        await self.assert_wrong_end('throw-value-error')
        await self.assert_wrong_end('apply-throw-value-error')


    async def test_close_method_end_propagates(self):
        await self.assert_wrong_end('close-one')
        await self.assert_wrong_end('apply-close')
        ns = await self.load()
        for form in ('close-one', 'apply-close'):
            with self.subTest(form=form):
                self.assertEqual(
                    await ns['caught'](ns[form], ns['StopClose'](ns['idle'])),
                    ["raised", StopIteration])


    async def test_generator_close_is_clean(self):
        ns = await self.load()
        self.assertEqual(
            await ns['closed-generator'](None), [None, None, "done"])


    async def test_transform_source_wrong_end(self):
        ns = await self.load()
        self.assertEqual(
            await ns['caught'](ns['collect-mapped'], ns['WrongSync']()),
            ["raised", StopAsyncIteration])


    async def test_send_under_demand_takes_the_async_end(self):
        ns = await self.load()
        self.assertEqual(
            demand_call(ns['caught'], ns['send-five'],
                        ns['AsyncSendOnly']()),
            ["raised", StopIteration])


    async def test_python_aiter_result_has_to_be_an_iterator(self):
        ns = await self.load()
        forms = ('iter-of', 'iter-value-of', 'iter-applied', 'collect',
                 'acquired-splat', 'acquired-star', 'mapped-of')
        for form in forms:
            with self.subTest(form=form):
                with self.assertRaisesRegex(
                        TypeError,
                        r"iter\(\) returned non-iterator of type 'int'"):
                    await ns[form](PyAiterGivesFive())


    async def test_either_method_may_give_an_iterator_of_either_protocol(self):
        ns = await self.load()
        for source in (PyAiterGivesSync, PyIterGivesAsync):
            with self.subTest(source=source.__name__):
                self.assertEqual(await ns['collect'](source()), [1, 2])
                self.assertEqual(
                    await ns['acquired-splat'](source()), [1, 2])
                self.assertEqual(
                    await ns['acquired-star'](source()), [1, 2])
                self.assertEqual(
                    await ns['collect-mapped'](source()), [101, 102])


    async def test_a_native_next_answers_in_hand(self):
        ns = await self.load()
        got = await ns['native-two'](ns['NativeNext']())
        self.assertEqual(len(got), 2)
        self.assertIsNotNone(got[0])
        self.assertIsNotNone(await ns['native-next'](ns['NativeNext']()))


    async def test_a_native_next_that_fails_in_hand_raises_at_the_step(self):
        ns = await self.load()
        for name in ('native-two', 'native-next'):
            with self.subTest(form=name):
                with self.assertRaises(TypeError):
                    await ns[name](ns['NativeFails']())


    async def test_a_native_iter_answering_no_iterator_is_refused(self):
        ns = await self.load()
        for name in ('native-iter', 'native-two', 'native-splice'):
            with self.subTest(form=name):
                with self.assertRaises(TypeError):
                    await ns[name](ns['NativeIter']())


    async def test_a_dropped_step_of_both_protocols_may_end_on_either(self):
        # dropping the coroutine marks its frames as unable to wait
        # with the async step still in flight, so the loop cannot ask
        # the frame which end that step has: either ends it
        ns = await self.load()
        for name, first in (('loop-then-log', 1),
                            ('mapped-loop-then-log', 101)):
            with self.subTest(loop=name):
                log = []
                seen = []
                fut = asyncio.get_running_loop().create_future()
                coro = ns[name](ns['EndsOnExit'](fut), log)
                waiting = coro.send(None)
                prior = sys.unraisablehook
                sys.unraisablehook = lambda u: seen.append(repr(u.exc_value))
                try:
                    del coro, waiting
                    gc.collect()
                finally:
                    sys.unraisablehook = prior
                fut.cancel()
                self.assertEqual(seen, [])
                self.assertEqual(log, [first, 'after'])


    async def test_a_python_iter_may_give_a_koskari_generator(self):
        # the generator awaits between its yields, so each form steps
        # it itself and waits with it
        ns = await self.load()

        def held():
            return PyIterGivesHeld(ns['waiting-pair']())

        gen = ns['waiting-pair']()
        self.assertIs(await ns['iter-of'](PyIterGivesHeld(gen)), gen)

        for name in ('collect', 'acquired-splat', 'acquired-star',
                     'acquired-unpack'):
            with self.subTest(form=name):
                self.assertEqual(list(await ns[name](held())), [1, 2])

        self.assertEqual(
            await ns['collect-mapped'](held()), [101, 102])
        relayed = ns['relay'](held())
        self.assertEqual(await ns['collect'](relayed), [1, 2])


# The end.
