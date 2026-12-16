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
tests.reproducers.test_demand_entrances

Full-stack reproducer: every way Python has of running Koskari code
under demand puts it on the demand path, a coroutine's own demand
method and an awaitable that a Python callable returns among them. An
iterator with both protocols is stepped through its sync methods, and
a wait is refused where it is made

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import os
import unittest

import pytest

from koskari.lib import KoskariSyncViolation, demand, demand_call, map as kmap
from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'demand_entrances.ki')


SYNC = [['sync', 1], ['sync', 2]]
ASYNC = [['async', 1], ['async', 2]]


def entrances(fn):
    """
    The ways of running fn, a Koskari function, under demand
    """

    def returns():
        return fn()

    return (
        ('demand_call', lambda: demand_call(fn)),
        ('demand', lambda: demand(fn)()),
        ('coroutine.demand', lambda: fn().demand()),
        ('demand_call returned', lambda: demand_call(returns)),
        ('demand returned', lambda: demand(returns)()))


class TestDemandEntrances(unittest.IsolatedAsyncioTestCase):


    async def load(self):
        mod = new_module('tests.reproducers.demand_entrances')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return vars(mod)


    async def test_sync_protocol_under_demand(self):
        ns = await self.load()
        for form in ('collect', 'collect-nested'):
            for name, enter in entrances(ns[form]):
                with self.subTest(form=form, entrance=name):
                    self.assertEqual(enter(), SYNC)


    async def test_async_protocol_off_demand(self):
        ns = await self.load()
        self.assertEqual(await ns['collect'](), ASYNC)
        self.assertEqual(await ns['collect-nested'](), ASYNC)


    async def test_an_awaited_step_under_demand(self):
        ns = await self.load()
        make = ns['collect-gen']
        for name, step in (
                ('anext', lambda: make().__anext__()),
                ('asend', lambda: make().asend(None))):
            with self.subTest(step=name):
                self.assertEqual(demand_call(step), SYNC)
                self.assertEqual(demand(step)(), SYNC)
                self.assertEqual(demand_call(ns['call-it'], step), SYNC)
                self.assertEqual(await step(), ASYNC)


    async def test_a_wait_is_refused(self):
        ns = await self.load()
        for name, enter in (
                ('coroutine.demand', lambda c: c.demand()),
                ('returned', lambda c: demand_call(lambda: c))):
            with self.subTest(entrance=name):
                log = []
                made = ns['napping'](log)
                with self.assertRaises(KoskariSyncViolation):
                    enter(made)
                self.assertEqual(log, ['finally'])
                with self.assertRaises(RuntimeError):
                    made.send(None)


    async def test_a_body_may_catch_the_refusal(self):
        ns = await self.load()
        for name, enter in entrances(ns['catching']):
            with self.subTest(entrance=name):
                self.assertEqual(enter(), 'caught in body')


    async def test_a_started_coroutine_goes_on_under_demand(self):
        ns = await self.load()
        told = []

        async def waits():
            try:
                await asyncio.sleep(0)
            except KoskariSyncViolation:
                told.append('told')

        made = ns['collect-after'](waits)
        made.send(None)
        self.assertEqual(made.demand(), SYNC)


    async def test_a_started_coroutine_is_refused_at_the_boundary(self):
        ns = await self.load()
        made = ns['collect-after'](lambda: asyncio.sleep(0))
        made.send(None)
        with self.assertRaises(RuntimeError):
            demand_call(lambda: made)
        self.assertEqual(made.demand(), SYNC)


    async def test_python_code_between(self):
        ns = await self.load()

        async def awaits():
            return await ns['collect']()

        async def steps():
            return [x async for x in kmap(lambda x: x, ns['Both']())]

        for body in (awaits, steps):
            for name, enter in (
                    ('demand_call', lambda: demand_call(body)),
                    ('demand', lambda: demand(body)()),
                    ('koskari', lambda: demand_call(ns['call-it'], body))):
                with self.subTest(body=body.__name__, entrance=name):
                    self.assertEqual(enter(), SYNC)
            with self.subTest(body=body.__name__, entrance='await'):
                self.assertEqual(await body(), ASYNC)


    async def test_a_new_event_loop_is_outside_demand(self):
        ns = await self.load()
        collect = ns['collect']

        async def both():
            return await collect(), demand_call(collect)

        # in a thread with no event loop running, so that one may start
        found = await asyncio.to_thread(
            demand_call, lambda: asyncio.run(both()))
        self.assertEqual(found, (ASYNC, SYNC))


    async def test_a_task_made_under_demand_is_outside_it(self):
        ns = await self.load()
        made = []
        demand_call(
            lambda: made.append(asyncio.ensure_future(ns['collect']())))
        self.assertEqual(await made[0], ASYNC)


    async def test_stepped_by_hand_under_demand(self):
        ns = await self.load()
        log = []

        def step(coro):
            try:
                coro.send(None)
            except StopIteration as stop:
                return stop.value
            self.fail('the coroutine waited')

        self.assertEqual(demand_call(step, ns['collect']()), SYNC)
        with self.assertRaises(KoskariSyncViolation):
            demand_call(step, ns['napping'](log))
        self.assertEqual(log, ['finally'])


    async def test_a_generator_follows_each_stepper(self):
        ns = await self.load()
        agen = ns['collect-gen-twice']()
        self.assertEqual(demand_call(agen.__anext__), SYNC)
        self.assertEqual(await agen.__anext__(), ASYNC)


    async def test_a_returned_awaitable_is_settled_once(self):
        async def inner():
            return 7

        async def outer():
            return inner()

        made = demand_call(outer)
        self.assertEqual(await made, 7)


# The end.
