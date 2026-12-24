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
yield-from over delegates whose methods are Koskari callables

A delegating generator steps, sends to, throws into and closes its
delegate on its own evaluator, whatever the delegate is. A method of a
class written in Koskari therefore reads the dynamic state of the
generator that delegates to it: the sync methods refuse to suspend,
the async methods suspend the generator's consumer.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import new_module

from tests import needs_native_stack


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'yield_from_class.ki')


class Sender:
    """
    A sync iterator that is no generator and takes a sent value
    """

    def __init__(self):
        self.got = []


    def __iter__(self):
        return self


    def __next__(self):
        return "first"


    def send(self, value):
        self.got.append(value)
        return ("sent", value)


def echo():
    """
    A Python generator that answers each send with what was sent
    """

    got = yield "first"
    while True:
        got = yield ("sent", got)


class ExitPy:
    """
    A Python sync iterator whose second step raises GeneratorExit, and
    whose close is recorded in log
    """

    def __init__(self, log):
        self.log = log
        self.n = 0


    def __iter__(self):
        return self


    def __next__(self):
        if self.n >= 1:
            raise GeneratorExit()
        self.n += 1
        return 0


    def close(self):
        self.log.append("closed")


def py_relay_exit(src):
    """
    Python's yield from over src, a GeneratorExit out of it yielded as
    one more element
    """

    try:
        yield from src
    except GeneratorExit:
        yield "exited"


class TestYieldFromClass(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.yield_from_class')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    # === the sync methods ===


    async def test_next_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        gen = ns['relay'](ns['Sync'](ns['idle']))
        self.assertEqual(await ns['collect'](gen), [10, 20, 30])


    async def test_next_refuses_suspension(self):
        ns = await self.load()
        gen = ns['relay'](ns['Sync'](ns['nap']))
        with self.assertRaises(KoskariSyncViolation):
            await ns['collect'](gen)


    async def test_send_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        gen = ns['relay'](ns['Sync'](ns['idle']))
        self.assertEqual(await ns['send-through'](gen, 5), ["sent", 5, 10])


    async def test_throw_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        gen = ns['relay'](ns['Sync'](ns['idle']))
        self.assertEqual(
            await ns['throw-through'](gen, ValueError("boom")),
            ["thrown", "boom", 10])


    async def test_close_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        src = ns['Sync'](ns['idle'])
        gen = ns['relay'](src)
        self.assertIsNone(await ns['close-through'](gen))
        self.assertEqual(src.log, [10])


    # === the async methods ===


    async def test_anext_suspends_the_consumer(self):
        ns = await self.load()
        gen = ns['relay'](ns['Async'](ns['nap']))
        self.assertEqual(await ns['collect'](gen), [10, 20, 30])


    async def test_asend_suspends_the_consumer(self):
        ns = await self.load()
        gen = ns['relay'](ns['Async'](ns['nap']))
        self.assertEqual(await ns['send-through'](gen, 5), ["sent", 5, 10])


    async def test_athrow_suspends_the_consumer(self):
        ns = await self.load()
        gen = ns['relay'](ns['Async'](ns['nap']))
        self.assertEqual(
            await ns['throw-through'](gen, ValueError("boom")),
            ["thrown", "boom", 10])


    async def test_aclose_suspends_the_consumer(self):
        ns = await self.load()
        src = ns['Async'](ns['nap'])
        gen = ns['relay'](src)
        self.assertIsNone(await ns['close-through'](gen))
        self.assertEqual(src.log, [10])


    # === a delegate with both families ===


    async def test_both_prefers_async(self):
        ns = await self.load()
        gen = ns['relay'](ns['Both'](ns['nap']))
        self.assertEqual(
            await ns['collect'](gen),
            [["async", 1], ["async", 2], ["async", 3]])


    async def test_both_under_demand_prefers_sync(self):
        ns = await self.load()
        gen = ns['relay'](ns['Both'](ns['idle']))
        self.assertEqual(demand_call(ns['collect'], gen), [10, 20, 30])


    # === the acquire ===


    async def test_iter_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        src = ns['Acquired']()
        self.assertEqual(await ns['collect'](ns['relay'](src)), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_aiter_alone_is_an_operand(self):
        ns = await self.load()
        src = ns['AsyncAcquired']()
        self.assertEqual(await ns['collect'](ns['relay'](src)), [10, 20, 30])
        self.assertEqual(src.seen, 10)


    async def test_callable_runs_on_the_generators_evaluator(self):
        ns = await self.load()
        log = []
        gen = ns['relay'](await ns['maker'](log))
        self.assertEqual(await ns['collect'](gen), [10, 20, 30])
        self.assertEqual(log, [10])


    async def test_an_operand_that_is_neither_is_refused(self):
        ns = await self.load()
        with self.assertRaises(TypeError):
            await ns['collect'](ns['relay'](5))


    # === depth, and delegates of other kinds at one site ===


    @needs_native_stack
    async def test_nested_delegation_stays_on_one_evaluator(self):
        ns = await self.load()
        self.assertEqual(await ns['collect'](await ns['nest'](2000)), [1, 2, 3])


    async def test_send_reaches_an_iterator_that_is_no_generator(self):
        ns = await self.load()
        src = Sender()
        gen = ns['relay-plain'](src)
        self.assertEqual(await ns['send-through'](gen, 5), ("sent", 5))
        self.assertEqual(src.got, [5])


    async def test_one_site_takes_delegates_of_every_kind(self):
        ns = await self.load()
        relay = ns['relay-plain']
        for _ in range(40):
            self.assertEqual(
                await ns['send-through'](relay(echo()), 5), ("sent", 5))
            self.assertEqual(await ns['collect'](relay([1, 2])), [1, 2])
            self.assertEqual(
                await ns['collect'](relay(iter((3, 4)))), [3, 4])
            self.assertEqual(
                await ns['collect'](relay(ns['Sync'](ns['idle']))),
                [1, 2, 3])
            self.assertEqual(
                await ns['collect'](relay(ns['Async'](ns['nap']))),
                [1, 2, 3])
            self.assertEqual(
                await ns['collect'](relay(relay((5, 6)))), [5, 6])


    async def test_a_generator_site_keeps_sending(self):
        ns = await self.load()
        relay = ns['relay-plain']
        for n in range(40):
            self.assertEqual(
                await ns['send-through'](relay(echo()), n), ("sent", n))


    # === the other protocol's end is no end ===


    WRONG = (('WrongSync', StopAsyncIteration),
             ('WrongAsync', StopIteration))


    async def test_wrong_end_raises_at_the_delegation(self):
        ns = await self.load()
        relay = ns['relay-caught']
        for cls, end in self.WRONG:
            with self.subTest(cls=cls):
                self.assertEqual(
                    await ns['collect'](relay(ns[cls]())),
                    [0, 1, ["raised", end]])


    async def test_wrong_end_of_a_send(self):
        ns = await self.load()
        for cls, end in self.WRONG:
            with self.subTest(cls=cls):
                self.assertEqual(
                    await ns['send-caught'](ns[cls]()), ["raised", end])


    async def test_wrong_end_of_a_throw(self):
        ns = await self.load()
        for cls, end in self.WRONG:
            with self.subTest(cls=cls):
                self.assertEqual(
                    await ns['throw-caught'](ns[cls]()), ["raised", end])


    async def test_delegate_close_error_replaces_the_exit(self):
        ns = await self.load()
        for cls, end in self.WRONG:
            with self.subTest(cls=cls):
                self.assertEqual(await ns['close-noted'](ns[cls]()), [end])
        self.assertEqual(
            await ns['close-noted'](ns['Sync'](ns['idle'])), [])


    # === a delegate's own GeneratorExit ===


    async def test_delegate_exit_does_not_close_it(self):
        ns = await self.load()
        py_log = []
        want = list(py_relay_exit(ExitPy(py_log)))
        self.assertEqual((want, py_log), ([0, "exited"], []))

        for make in (ns['ExitSync'], ExitPy):
            with self.subTest(delegate=make.__name__):
                log = []
                got = await ns['collect'](ns['relay-exit'](make(log)))
                self.assertEqual((list(got), log), (want, py_log))


# The end.
