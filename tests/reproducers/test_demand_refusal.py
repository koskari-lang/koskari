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
tests.reproducers.test_demand_refusal

Full-stack reproducer: a Python awaitable that tries to suspend on the
demand path has KoskariSyncViolation thrown into it. It may answer
with a value, which the wait then delivers; left uncaught the violation
is raised and the awaitable is finished, never left mid-step. The
demand path is reached through demand-call, a demand generator, and a
coroutine's own demand method.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import os
import unittest

import pytest

from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'demand_refusal.ki')


async def recovering(log):
    try:
        await asyncio.sleep(0)
    except KoskariSyncViolation:
        log.append('told')
    return 'recovered'


async def refusing(log):
    try:
        await asyncio.sleep(0)
    finally:
        log.append('cleanup')
    return 'never'


async def insisting(log):
    try:
        await asyncio.sleep(0)
    except KoskariSyncViolation:
        log.append('told')
    try:
        await asyncio.sleep(0)
    finally:
        log.append('cleanup')
    return 'never'


async def persisting(log, times):
    for _ in range(times):
        try:
            await asyncio.sleep(0)
        except KoskariSyncViolation:
            log.append('told')
    return 'recovered'


async def stream_persisting(log, times):
    yield 1
    for _ in range(times):
        try:
            await asyncio.sleep(0)
        except KoskariSyncViolation:
            log.append('told')
    yield 2


async def stream_recovering():
    yield 1
    try:
        await asyncio.sleep(0)
    except KoskariSyncViolation:
        yield 'told'
    yield 3


async def stream_refusing(log):
    yield 1
    try:
        await asyncio.sleep(0)
    finally:
        log.append('cleanup')
    yield 2


class TestDemandRefusal(unittest.IsolatedAsyncioTestCase):


    async def load(self):
        mod = new_module('tests.reproducers.demand_refusal')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return vars(mod)


    async def test_an_awaited_coroutine_may_answer_the_refusal(self):
        ns = await self.load()
        log = []
        got = demand_call(ns['await-it'], lambda: recovering(log))
        self.assertEqual(list(got), ['recovered', 'after'])
        self.assertEqual(log, ['told'])


    async def test_an_uncaught_refusal_is_raised_through_the_coroutine(self):
        ns = await self.load()
        log = []
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['await-it'], lambda: refusing(log))
        self.assertEqual(log, ['cleanup'])


    async def test_a_second_suspension_is_refused_as_the_first(self):
        ns = await self.load()
        log = []
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['await-it'], lambda: insisting(log))
        self.assertEqual(log, ['told', 'cleanup'])


    async def test_every_suspension_is_refused_until_an_answer(self):
        ns = await self.load()
        log = []
        got = demand_call(ns['await-it'], lambda: persisting(log, 3))
        self.assertEqual(list(got), ['recovered', 'after'])
        self.assertEqual(log, ['told', 'told', 'told'])


    async def test_a_returned_awaitable_is_refused_until_an_answer(self):
        log = []
        self.assertEqual(
            demand_call(lambda: persisting(log, 3)), 'recovered')
        self.assertEqual(log, ['told', 'told', 'told'])


    async def test_a_stream_refused_twice_in_one_step_goes_on(self):
        ns = await self.load()
        log = []
        stream = stream_persisting(log, 2)
        self.assertEqual(list(ns['stepped'](stream)), [1, 2])
        self.assertEqual(log, ['told', 'told'])
        await stream.aclose()


    async def test_a_returned_awaitable_may_answer_the_refusal(self):
        ns = await self.load()
        log = []
        got = demand_call(ns['return-it'], lambda: recovering(log))
        self.assertEqual(got, 'recovered')
        self.assertEqual(log, ['told'])


    async def test_a_wait_in_a_finally_may_answer_the_refusal(self):
        ns = await self.load()
        told, log = [], []
        got = demand_call(
            ns['await-in-finally'], lambda: recovering(told), log)
        self.assertEqual(got, 'done')
        self.assertEqual(log, ['body', 'recovered'])
        self.assertEqual(told, ['told'])


    async def test_an_async_generator_may_answer_the_refusal(self):
        ns = await self.load()
        got = demand_call(ns['gather'], stream_recovering())
        self.assertEqual(list(got), [1, 'told', 3])


    async def test_a_refused_async_generator_is_not_left_running(self):
        ns = await self.load()
        log = []
        stream = stream_refusing(log)
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['gather'], stream)
        self.assertEqual(log, ['cleanup'])
        self.assertFalse(stream.ag_running)
        await stream.aclose()


    async def test_a_demand_generator_steps_by_the_same_rule(self):
        ns = await self.load()
        self.assertEqual(
            list(ns['stepped'](stream_recovering())), [1, 'told', 3])

        log = []
        stream = stream_refusing(log)
        with self.assertRaises(KoskariSyncViolation):
            list(ns['stepped'](stream))
        self.assertEqual(log, ['cleanup'])
        self.assertFalse(stream.ag_running)
        await stream.aclose()


    async def test_a_coroutine_demand_lets_the_awaitable_answer(self):
        ns = await self.load()
        log = []
        made = ns['await-it'](lambda: recovering(log))
        self.assertEqual(list(made.demand()), ['recovered', 'after'])
        self.assertEqual(log, ['told'])


    async def test_a_coroutine_demand_refuses_each_wait_in_turn(self):
        ns = await self.load()
        log = []
        made = ns['await-two'](
            lambda: recovering(log), lambda: recovering(log))
        self.assertEqual(list(made.demand()), ['recovered', 'recovered'])
        self.assertEqual(log, ['told', 'told'])


    async def test_a_coroutine_demand_raises_the_refusal_in_the_body(self):
        ns = await self.load()
        log = []
        made = ns['catch-it'](lambda: refusing(log))
        self.assertEqual(made.demand(), 'caught in body')
        self.assertEqual(log, ['cleanup'])


    async def test_a_coroutine_demand_raises_an_uncaught_refusal(self):
        ns = await self.load()
        log = []
        made = ns['await-it'](lambda: refusing(log))
        with self.assertRaises(KoskariSyncViolation):
            made.demand()
        self.assertEqual(log, ['cleanup'])
        with self.assertRaises(RuntimeError):
            made.send(None)


    async def test_a_coroutine_demand_refuses_a_second_suspension(self):
        ns = await self.load()
        log = []
        made = ns['await-it'](lambda: insisting(log))
        with self.assertRaises(KoskariSyncViolation):
            made.demand()
        self.assertEqual(log, ['told', 'cleanup'])
        with self.assertRaises(RuntimeError):
            made.send(None)


    async def test_a_coroutine_demand_refuses_until_an_answer(self):
        ns = await self.load()
        log = []
        made = ns['await-it'](lambda: persisting(log, 3))
        self.assertEqual(list(made.demand()), ['recovered', 'after'])
        self.assertEqual(log, ['told', 'told', 'told'])


    async def test_with_no_demand_the_wait_is_made(self):
        ns = await self.load()
        log = []
        got = await ns['gather'](stream_refusing(log))
        self.assertEqual(list(got), [1, 2])
        self.assertEqual(log, ['cleanup'])


# The end.
