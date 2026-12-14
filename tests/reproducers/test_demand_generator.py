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
tests.reproducers.test_demand_generator

Full-stack reproducer: a generator function under demand gives a
generator of the sync protocol only, stepped on the demand path by a
Python caller and a Koskari one alike.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest

import pytest

from koskari.lib import KoskariSyncViolation, demand_apply, demand_call
from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'demand_generator.ki')


async def async_list(obj):
    return [x async for x in obj]


class TestDemandGenerator(unittest.IsolatedAsyncioTestCase):


    async def load(self):
        mod = new_module('tests.reproducers.demand_generator')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return vars(mod)


    async def test_python_is_given_a_sync_iterator(self):
        ns = await self.load()
        made = ns['counted'](3)
        self.assertIs(iter(made), made)
        self.assertEqual(next(made), 0)
        self.assertEqual(list(made), [1, 2])
        self.assertEqual(list(ns['counted'](3)), [0, 1, 2])


    async def test_send_and_the_return_value(self):
        ns = await self.load()
        made = ns['echo']()
        self.assertEqual(next(made), 1)
        self.assertEqual(made.send("a"), "a")
        with self.assertRaises(StopIteration) as caught:
            made.send("b")
        self.assertEqual(caught.exception.value, "b")
        with self.assertRaises(StopIteration):
            next(made)


    async def test_throw_runs_the_cleanup(self):
        ns = await self.load()
        log = []
        made = ns['guarded'](log)
        self.assertEqual(next(made), 1)
        with self.assertRaises(KeyError):
            made.throw(KeyError("x"))
        self.assertEqual(log, ["closed"])
        with self.assertRaises(StopIteration):
            next(made)


    async def test_close_runs_the_cleanup(self):
        ns = await self.load()
        log = []
        made = ns['guarded'](log)
        self.assertEqual(next(made), 1)
        self.assertIsNone(made.close())
        self.assertEqual(log, ["closed"])
        self.assertIsNone(made.close())
        with self.assertRaises(StopIteration):
            next(made)


    async def test_one_dropped_unfinished_is_closed(self):
        ns = await self.load()
        log = []
        made = ns['guarded'](log)
        self.assertEqual(next(made), 1)
        del made
        self.assertEqual(log, ["closed"])


    async def test_a_step_from_its_own_body_is_refused(self):
        ns = await self.load()
        held = []
        made = ns['reentrant'](lambda: next(held[0]))
        held.append(made)
        with self.assertRaises(ValueError):
            next(made)


    async def test_one_function_called_both_ways(self):
        # a finished generator is kept by its function for the next
        # call, which may be of the other kind
        ns = await self.load()
        for _ in range(3):
            self.assertEqual(list(ns['demand-counted'](2)), [0, 1])
            self.assertEqual(
                await async_list(ns['plain-counted'](2)), [0, 1])
            with self.assertRaises(TypeError):
                await async_list(ns['demand-counted'](2))
            with self.assertRaises(TypeError):
                next(ns['plain-counted'](2))


    async def test_python_is_given_no_async_iterator(self):
        ns = await self.load()
        with self.assertRaises(TypeError):
            await async_list(ns['counted'](3))


    async def test_koskari_is_given_the_same(self):
        ns = await self.load()
        self.assertEqual(list(await ns['make-counted'](3)), [0, 1, 2])
        with self.assertRaises(TypeError):
            await async_list(await ns['make-counted'](3))
        self.assertEqual(await ns['each-counted'](3), [0, 1, 2])


    async def test_a_wait_is_refused_for_python(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            list(ns['waiting']())


    async def test_a_wait_is_refused_for_every_koskari_consumer(self):
        # none of these callers is on the demand path itself
        ns = await self.load()
        for name in (
                'each-waiting', 'splice-waiting', 'each-relay',
                'next-waiting'):
            with self.subTest(form=name):
                with self.assertRaises(KoskariSyncViolation):
                    await ns[name]()


    async def test_demand_call_and_apply_give_python_the_same(self):
        # each demand form calls as the wrapper does
        ns = await self.load()
        counted = ns['plain-counted']
        for label, made in (
                ('call', demand_call(counted, 3)),
                ('call keyword', demand_call(counted, n=3)),
                ('apply', demand_apply(counted, (3,))),
                ('apply keyword', demand_apply(counted, (), {'n': 3}))):
            with self.subTest(form=label):
                self.assertIs(type(made), type(ns['counted'](0)))
                self.assertIs(iter(made), made)
                self.assertFalse(hasattr(made, '__aiter__'))
                self.assertEqual(list(made), [0, 1, 2])


    async def test_demand_call_and_apply_give_koskari_the_same(self):
        ns = await self.load()
        for name in ('call-counted', 'apply-counted'):
            with self.subTest(form=name):
                made = await ns[name](3)
                self.assertIs(iter(made), made)
                self.assertEqual(list(made), [0, 1, 2])
        self.assertEqual(await ns['each-call-counted'](3), [0, 1, 2])
        self.assertEqual(await ns['each-apply-counted'](3), [0, 1, 2])


    async def test_a_wait_is_refused_under_demand_call_and_apply(self):
        ns = await self.load()
        waiting = ns['plain-waiting']
        with self.assertRaises(KoskariSyncViolation):
            list(demand_call(waiting))
        with self.assertRaises(KoskariSyncViolation):
            list(demand_apply(waiting, ()))
        for name in ('each-call-waiting', 'each-apply-waiting'):
            with self.subTest(form=name):
                with self.assertRaises(KoskariSyncViolation):
                    await ns[name]()


    async def test_demand_call_binds_the_arguments_at_the_call(self):
        ns = await self.load()
        with self.assertRaises(TypeError):
            demand_call(ns['plain-counted'])
        with self.assertRaises(TypeError):
            demand_apply(ns['plain-counted'], (1, 2))


    async def test_a_generator_with_no_demand_may_wait(self):
        ns = await self.load()
        self.assertEqual(await ns['each-plain-waiting'](), [1, 2])
        self.assertEqual(await async_list(ns['plain-waiting']()), [1, 2])


    async def test_a_generator_reversed(self):
        ns = await self.load()
        self.assertEqual(list(reversed(ns['Backward']())), [3, 2, 1])


    async def test_a_generator_aiter_may_wait(self):
        ns = await self.load()
        self.assertEqual(await async_list(ns['AsyncWaiting']()), [1, 2])
        self.assertEqual(await ns['each-async-waiting'](), [1, 2])


# The end.
