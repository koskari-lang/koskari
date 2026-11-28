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
tests.lib.test_kostransform_close

A transform closes the sources it holds alone, as part of its own close
and of an end of its own that leaves a source unfinished. The close
runs in the evaluator that is running the transform: a cleanup that
awaits completes, and a cleanup that raises is raised to whoever closed
or stepped the transform. A source something else holds is left open

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import sys
import unittest

import pytest

import koskari.lib as kl
from koskari.lib import KosISlice, KosMap, KosTakeWhile, KosZip
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_lib


SRC = """
import-from asyncio sleep

define [many record]:
    try:
        (yield 1)
        (yield 2)
        (yield 3)
    finally:
        (record "finally")

define [many_waits record]:
    try:
        (yield 1)
        (yield 2)
        (yield 3)
    finally:
        (await (sleep 0))
        (record "finally")

define [one record]:
    (yield 1)
    (record "one ended")

define [fails record tag]:
    try:
        (yield 1)
        (yield 2)
    finally:
        (record tag)
        raise (ValueError tag)

define [close_it t]:
    (await (t.aclose))
"""


class Unraisables:
    """
    Collects sys.unraisablehook reports for the extent of a block, each
    as the exception type and message
    """

    def __init__(self):
        self.seen = []

    def record(self, u):
        self.seen.append((type(u.exc_value), str(u.exc_value)))

    def __enter__(self):
        self.prior = sys.unraisablehook
        sys.unraisablehook = self.record
        return self

    def __exit__(self, *exc):
        sys.unraisablehook = self.prior
        return False


class TransformCloseTest(unittest.IsolatedAsyncioTestCase):
    """
    Loads the Koskari generators the tests close
    """

    async def load(self):
        mod = new_module("kostransform_close")
        vars(mod)["__file__"] = "<kostransform_close>"
        await load_module_source_async(mod, SRC)
        return vars(mod)

    async def rows(self, transform):
        return [row async for row in transform]


class TestTransformExplicitClose(TransformCloseTest):
    """
    A close of the transform closes each source it holds alone
    """

    async def test_await_of_aclose_from_koskari_returns_none(self):
        mod = await self.load()
        log = []
        m = KosMap(str, mod["many"](log.append))

        self.assertEqual(await m.__anext__(), "1")
        self.assertIsNone(await mod["close_it"](m))
        self.assertEqual(log, ["finally"])

    async def test_await_of_aclose_from_koskari_with_nothing_to_close(self):
        mod = await self.load()
        m = KosMap(str, [1, 2, 3])

        self.assertEqual(await m.__anext__(), "1")
        self.assertIsNone(await mod["close_it"](m))
        with self.assertRaises(StopAsyncIteration):
            await m.__anext__()

    async def test_cleanup_that_awaits_completes(self):
        mod = await self.load()
        log = []
        m = KosMap(str, mod["many_waits"](log.append))

        self.assertEqual(await m.__anext__(), "1")
        with Unraisables() as reports:
            self.assertIsNone(await m.aclose())
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_cleanup_that_awaits_completes_from_koskari(self):
        mod = await self.load()
        log = []
        m = KosMap(str, mod["many_waits"](log.append))

        self.assertEqual(await m.__anext__(), "1")
        with Unraisables() as reports:
            self.assertIsNone(await mod["close_it"](m))
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_source_held_elsewhere_is_left_open(self):
        mod = await self.load()
        log = []
        source = mod["many"](log.append)
        m = KosMap(str, source)

        self.assertEqual(await m.__anext__(), "1")
        self.assertIsNone(await m.aclose())
        self.assertEqual(log, [])
        self.assertEqual(await source.__anext__(), 2)

    async def test_every_source_is_closed_when_a_cleanup_raises(self):
        mod = await self.load()
        log = []
        z = KosZip(mod["fails"](log.append, "first"),
                   mod["fails"](log.append, "second"))

        self.assertEqual(await z.__anext__(), (1, 1))
        with Unraisables() as reports:
            with self.assertRaises(ValueError) as caught:
                await z.aclose()
        self.assertEqual(log, ["first", "second"])
        self.assertEqual(str(caught.exception), "second")
        self.assertIsInstance(caught.exception.__context__, ValueError)
        self.assertEqual(str(caught.exception.__context__), "first")
        self.assertEqual(reports.seen, [])

    async def test_chain_closes_its_series(self):
        log = []

        def series():
            try:
                yield [1, 2]
                yield [3]
            finally:
                log.append("series closed")

        c = getattr(kl, 'chain-from-iterable')(series())

        self.assertEqual(await c.__anext__(), 1)
        self.assertIsNone(await c.aclose())
        self.assertEqual(log, ["series closed"])

    async def test_chain_closes_its_series_through_the_sync_view(self):
        log = []

        def series():
            try:
                yield [1, 2]
                yield [3]
            finally:
                log.append("series closed")

        step = iter(getattr(kl, 'chain-from-iterable')(series()))

        self.assertEqual(next(step), 1)
        step.close()
        self.assertEqual(log, ["series closed"])


class TestTransformOwnEnd(TransformCloseTest):
    """
    A transform that ends while a source is unfinished closes that
    source, when it holds it alone, before it reports its end
    """

    async def test_zip_closes_the_longer_source(self):
        mod = await self.load()
        log = []
        z = KosZip(mod["one"](log.append), mod["many"](log.append))

        self.assertEqual(await self.rows(z), [(1, 1)])
        self.assertEqual(log, ["one ended", "finally"])

    async def test_zip_closes_a_longer_source_whose_cleanup_awaits(self):
        mod = await self.load()
        log = []
        z = KosZip(mod["one"](log.append), mod["many_waits"](log.append))

        with Unraisables() as reports:
            self.assertEqual(await self.rows(z), [(1, 1)])
        self.assertEqual(log, ["one ended", "finally"])
        self.assertEqual(reports.seen, [])

    async def test_zip_leaves_a_longer_source_held_elsewhere(self):
        mod = await self.load()
        log = []
        longer = mod["many"](log.append)
        z = KosZip(mod["one"](log.append), longer)

        self.assertEqual(await self.rows(z), [(1, 1)])
        self.assertEqual(log, ["one ended"])
        self.assertEqual(await longer.__anext__(), 2)

    async def test_zip_over_sync_sources_closes_the_longer_one(self):
        mod = await self.load()
        log = []
        z = KosZip([1], mod["many"](log.append))

        self.assertEqual(await self.rows(z), [(1, 1)])
        self.assertEqual(log, ["finally"])

    async def test_islice_closes_its_source_at_its_stop(self):
        mod = await self.load()
        log = []
        s = KosISlice(mod["many"](log.append), 1)

        self.assertEqual(await self.rows(s), [1])
        self.assertEqual(log, ["finally"])

    async def test_islice_closes_a_source_whose_cleanup_awaits(self):
        mod = await self.load()
        log = []
        s = KosISlice(mod["many_waits"](log.append), 1)

        with Unraisables() as reports:
            self.assertEqual(await self.rows(s), [1])
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_islice_leaves_a_source_held_elsewhere(self):
        mod = await self.load()
        log = []
        source = mod["many"](log.append)
        s = KosISlice(source, 1)

        self.assertEqual(await self.rows(s), [1])
        self.assertEqual(log, [])
        self.assertEqual(await source.__anext__(), 2)

    async def test_takewhile_closes_its_source_at_a_rejection(self):
        mod = await self.load()
        log = []
        t = KosTakeWhile(lambda x: x < 2, mod["many"](log.append))

        self.assertEqual(await self.rows(t), [1])
        self.assertEqual(log, ["finally"])

    async def test_takewhile_closes_a_source_whose_cleanup_awaits(self):
        mod = await self.load()
        log = []
        t = KosTakeWhile(lambda x: x < 2, mod["many_waits"](log.append))

        with Unraisables() as reports:
            self.assertEqual(await self.rows(t), [1])
        self.assertEqual(log, ["finally"])
        self.assertEqual(reports.seen, [])

    async def test_takewhile_leaves_a_source_held_elsewhere(self):
        mod = await self.load()
        log = []
        source = mod["many"](log.append)
        t = KosTakeWhile(lambda x: x < 2, source)

        self.assertEqual(await self.rows(t), [1])
        self.assertEqual(log, [])
        self.assertEqual(await source.__anext__(), 3)

    async def test_cleanup_error_at_an_own_end_is_raised_from_the_step(self):
        mod = await self.load()
        log = []
        s = KosISlice(mod["fails"](log.append, "cleanup"), 1)

        self.assertEqual(await s.__anext__(), 1)
        with self.assertRaises(ValueError) as caught:
            await s.__anext__()
        self.assertEqual(str(caught.exception), "cleanup")
        self.assertEqual(log, ["cleanup"])
        with self.assertRaises(StopAsyncIteration):
            await s.__anext__()


# The end.
