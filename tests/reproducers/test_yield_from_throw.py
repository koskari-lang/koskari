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
tests.reproducers.test_yield_from_throw

A throw into a generator suspended in yield-from is thrown into the
delegate, as CPython's yield from does: a delegate that catches it
answers with its next value, one that does not lets it propagate
through the delegating generator with its own cleanup run, and a
close still closes a sync delegate rather than throwing GeneratorExit
into it. An async or Koskari delegate finalizes through the
interpreter's asyncgen hooks, so its cleanup is not asserted here.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(import-from asyncio sleep)

(def relay [src] (yield-from src))

(def catching [src log]
  (try
    (yield-from src)
    ([e GeneratorExit]
      (log.append e)
      (yield "handled"))))

(def seeing [log]
  (try
    (yield 1)
    ([e BaseException]
      (log.append e)
      (yield "seen"))))

(def inner-waits [log]
  (try
    (yield 1)
    (finally:
      (sleep 0)
      (log.append "inner waited"))))

(def inner [log]
  (try
    (yield 1)
    ([e ValueError]
      (log.append "inner caught")
      (yield "caught"))
    (finally:
      (log.append "inner finally"))))

(def knext [g] (next g))
(def kforeach1 [g] (for-each [x g] (return x)))
(def kthrow [g] (await (g.athrow (ValueError "boom"))))

(def then-after [src]
  (yield-from src)
  (yield "after"))

(def answering [src]
  (try
    (yield-from src)
    ([e ValueError]
      (yield (str e)))))

class Ones []:
    def __iter__ [self]:
        self
    def __next__ [self]:
        1

class Changing [Ones]:
    def throw [self exc]:
        set! Changing.changed True
        raise (ValueError "from throw")
"""


def sync_delegate(log):
    try:
        yield 1
    except ValueError:
        log.append("sync caught")
        yield "caught"
    finally:
        log.append("sync finally")


async def async_delegate(log):
    try:
        yield 1
    except ValueError:
        log.append("async caught")
        yield "caught"
    finally:
        log.append("async finally")


def sync_uncaught(log):
    try:
        yield 1
    finally:
        log.append("sync finally")


async def async_seeing(log):
    try:
        yield 1
    except BaseException as e:
        log.append(e)
        yield "seen"


async def async_uncaught(log):
    try:
        yield 1
    finally:
        log.append("async finally")


class Leaving(GeneratorExit):
    pass


class TestYieldFromThrow(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        module = new_module("yield_from_throw")
        vars(module)["__file__"] = "<yield_from_throw>"
        await load_module_source_async(module, SRC)
        return vars(module)

    async def test_throw_reaches_sync_generator_delegate(self):
        v = await self.load()
        log = []
        agen = v["relay"](sync_delegate(log))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["sync caught"])
        await agen.aclose()
        self.assertEqual(log, ["sync caught", "sync finally"])

    async def test_throw_reaches_async_generator_delegate(self):
        v = await self.load()
        log = []
        agen = v["relay"](async_delegate(log))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["async caught"])
        await agen.aclose()

    async def test_throw_reaches_koskari_generator_delegate(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["inner"](log))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["inner caught"])
        await agen.aclose()

    async def test_uncaught_throw_propagates_after_delegate_cleanup(self):
        v = await self.load()
        log = []
        agen = v["relay"](sync_uncaught(log))
        self.assertEqual(await agen.__anext__(), 1)
        with self.assertRaises(ValueError):
            await agen.athrow(ValueError("boom"))
        self.assertEqual(log, ["sync finally"])

    async def test_close_closes_the_delegate(self):
        v = await self.load()
        log = []
        agen = v["relay"](sync_delegate(log))
        self.assertEqual(await agen.__anext__(), 1)
        await agen.aclose()
        self.assertEqual(log, ["sync finally"])

    async def test_throw_reaches_a_delegate_two_relays_down(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["relay"](sync_delegate(log)))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["sync caught"])
        await agen.aclose()
        self.assertEqual(log, ["sync caught", "sync finally"])

    async def test_uncaught_throw_two_relays_down_propagates(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["relay"](sync_uncaught(log)))
        self.assertEqual(await agen.__anext__(), 1)
        with self.assertRaises(ValueError):
            await agen.athrow(ValueError("boom"))
        self.assertEqual(log, ["sync finally"])


class TestThrowAfterAKoskariStep(unittest.IsolatedAsyncioTestCase):
    """
    A relay first stepped from Koskari, by next or by a for-each step,
    forwards a later throw to its delegate the same as one first
    stepped from Python; the Koskari-side athrow does too
    """

    async def load(self):
        module = new_module("yield_from_throw_kstep")
        vars(module)["__file__"] = "<yield_from_throw_kstep>"
        await load_module_source_async(module, SRC)
        return vars(module)

    async def test_koskari_next_then_python_athrow(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["inner"](log))
        self.assertEqual(await v["knext"](agen), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["inner caught"])
        await agen.aclose()

    async def test_koskari_foreach_step_then_python_athrow(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["inner"](log))
        self.assertEqual(await v["kforeach1"](agen), 1)
        self.assertEqual(await agen.athrow(ValueError("boom")), "caught")
        self.assertEqual(log, ["inner caught"])
        await agen.aclose()

    async def test_koskari_next_then_koskari_athrow(self):
        v = await self.load()
        log = []
        agen = v["relay"](v["inner"](log))
        self.assertEqual(await v["knext"](agen), 1)
        self.assertEqual(await v["kthrow"](agen), "caught")
        self.assertEqual(log, ["inner caught"])
        await agen.aclose()


class TestThrownEndOfIteration(unittest.IsolatedAsyncioTestCase):
    """
    A StopAsyncIteration thrown at a delegating generator is thrown
    into the delegate as any exception is, never read as its end
    """

    async def load(self):
        module = new_module("yield_from_throw_end")
        vars(module)["__file__"] = "<yield_from_throw_end>"
        await load_module_source_async(module, SRC)
        return vars(module)

    async def test_koskari_delegate_sees_it(self):
        v = await self.load()
        log = []
        exc = StopAsyncIteration("x")
        agen = v["relay"](v["seeing"](log))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(exc), "seen")
        self.assertEqual(log, [exc])
        await agen.aclose()

    async def test_python_async_delegate_sees_it(self):
        v = await self.load()
        log = []
        exc = StopAsyncIteration("x")
        agen = v["relay"](async_seeing(log))
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(exc), "seen")
        self.assertEqual(log, [exc])
        await agen.aclose()

    async def test_uncaught_in_a_koskari_delegate_is_an_error(self):
        v = await self.load()
        log = []
        exc = StopAsyncIteration("x")
        agen = v["relay"](v["inner"](log))
        self.assertEqual(await agen.__anext__(), 1)
        with self.assertRaises(RuntimeError) as caught:
            await agen.athrow(exc)
        self.assertEqual(
            str(caught.exception), "generator raised StopAsyncIteration")
        self.assertIs(caught.exception.__cause__, exc)
        self.assertEqual(log, ["inner finally"])

    async def test_uncaught_in_a_python_async_delegate_is_an_error(self):
        v = await self.load()
        log = []
        agen = v["relay"](async_uncaught(log))
        self.assertEqual(await agen.__anext__(), 1)
        with self.assertRaises(RuntimeError):
            await agen.athrow(StopAsyncIteration("x"))
        self.assertEqual(log, ["async finally"])


class TestThrownGeneratorExit(unittest.IsolatedAsyncioTestCase):
    """
    A GeneratorExit thrown at a delegating generator closes the
    delegate and is then raised at the yield-from, the object thrown
    """

    async def load(self):
        module = new_module("yield_from_throw_exit")
        vars(module)["__file__"] = "<yield_from_throw_exit>"
        await load_module_source_async(module, SRC)
        return vars(module)

    async def check(self, make, closed):
        v = await self.load()
        log = []
        exc = Leaving("why")
        agen = v["catching"](make(v, log), log)
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(exc), "handled")
        self.assertEqual(log[:-1], [closed])
        self.assertIs(log[-1], exc)
        await agen.aclose()

    async def test_over_a_python_generator(self):
        await self.check(
            lambda v, log: sync_uncaught(log), "sync finally")

    async def test_over_a_koskari_generator(self):
        await self.check(
            lambda v, log: v["inner"](log), "inner finally")

    async def test_over_a_delegate_whose_close_awaits(self):
        await self.check(
            lambda v, log: v["inner-waits"](log), "inner waited")

    async def test_over_a_python_async_generator(self):
        await self.check(
            lambda v, log: async_uncaught(log), "async finally")


class TestThrowChangesTheDelegateClass(unittest.IsolatedAsyncioTestCase):
    """
    A delegate's throw that writes a class attribute and then raises:
    what it raised is what the delegating generator sees
    """

    async def load(self):
        module = new_module("yield_from_throw_class")
        vars(module)["__file__"] = "<yield_from_throw_class>"
        await load_module_source_async(module, SRC)
        return vars(module)

    async def test_an_error_from_a_koskari_class(self):
        v = await self.load()
        agen = v["answering"](v["Changing"]())
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(KeyError("k")), "from throw")
        await agen.aclose()

    async def test_the_end_from_a_python_class(self):

        class Ones:
            def __iter__(self):
                return self

            def __next__(self):
                return 1

        class Changing(Ones):
            def throw(self, exc):
                type(self).changed = True
                raise StopIteration(7)

        v = await self.load()
        agen = v["then-after"](Changing())
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.athrow(KeyError("k")), "after")
        await agen.aclose()


# The end.
